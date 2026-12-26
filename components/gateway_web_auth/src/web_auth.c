#include "web_auth.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    bool used;
    char token[WEB_AUTH_TOKEN_LEN + 1];
    int64_t last_seen_ms;
} web_auth_session_t;

typedef struct {
    uint64_t id;
    uint32_t failed_attempts; /* 0 marks a free entry */
    int64_t last_failure_ms;
    int64_t locked_until_ms;
} failed_client_t;

struct web_auth {
    web_auth_ops_t ops;
    web_auth_record_t record;
    bool configured;
    bool storage_failed;
    web_auth_session_t sessions[WEB_AUTH_MAX_SESSIONS];
    failed_client_t clients[WEB_AUTH_MAX_CLIENTS];
    /* Each wrong password moves this one interval further; it may be at most WEB_AUTH_SHARED_ATTEMPTS ahead. */
    int64_t shared_used_until_ms;
};

static bool equal_constant_time(const void *a, const void *b, size_t len)
{
    const volatile uint8_t *x = (const volatile uint8_t *)a;
    const volatile uint8_t *y = (const volatile uint8_t *)b;
    uint8_t diff = 0;
    for (size_t i = 0; i < len; i++) {
        diff |= (uint8_t)(x[i] ^ y[i]);
    }
    return diff == 0;
}

static bool password_length_ok(const char *password)
{
    if (!password) {
        return false;
    }
    size_t len = strlen(password);
    return len >= WEB_AUTH_PASSWORD_MIN_LEN && len <= WEB_AUTH_PASSWORD_MAX_LEN;
}

web_auth_handle_t web_auth_create(const web_auth_ops_t *ops)
{
    if (!ops || !ops->fill_random || !ops->now_ms || !ops->derive || !ops->mac || !ops->load ||
        !ops->save || ops->iterations == 0) {
        return NULL;
    }
    struct web_auth *auth = (struct web_auth *)calloc(1, sizeof(*auth));
    if (!auth) {
        return NULL;
    }
    auth->ops = *ops;

    bool found = false;
    if (!ops->load(&auth->record, &found)) {
        auth->storage_failed = true;
    } else if (found) {
        if (auth->record.version == WEB_AUTH_RECORD_VERSION && auth->record.iterations > 0) {
            auth->configured = true;
        } else {
            auth->storage_failed = true;
        }
    }
    return auth;
}

void web_auth_destroy(web_auth_handle_t auth)
{
    free(auth);
}

bool web_auth_is_configured(web_auth_handle_t auth)
{
    return !auth || auth->configured || auth->storage_failed;
}

static failed_client_t *find_client(struct web_auth *auth, uint64_t id)
{
    for (int i = 0; i < WEB_AUTH_MAX_CLIENTS; i++) {
        if (auth->clients[i].failed_attempts > 0 && auth->clients[i].id == id) {
            return &auth->clients[i];
        }
    }
    return NULL;
}

static void to_hex(const uint8_t *in, size_t len, char *out)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[2 * i] = hex[in[i] >> 4];
        out[2 * i + 1] = hex[in[i] & 0x0F];
    }
    out[2 * len] = '\0';
}

/* The password hash is the key, so a new password makes all device tokens invalid. */
static bool sign_device_id(const struct web_auth *auth, const char *id, char out[2 * WEB_AUTH_MAC_LEN + 1])
{
    uint8_t mac[WEB_AUTH_MAC_LEN];
    if (!auth->ops.mac(auth->record.hash, sizeof(auth->record.hash), id, WEB_AUTH_DEVICE_ID_LEN, mac)) {
        return false;
    }
    to_hex(mac, sizeof(mac), out);
    return true;
}

static bool known_device(const struct web_auth *auth, const char *device)
{
    char expected[2 * WEB_AUTH_MAC_LEN + 1];
    return auth->configured && device && strlen(device) == WEB_AUTH_DEVICE_LEN && sign_device_id(auth, device, expected) &&
           equal_constant_time(device + WEB_AUTH_DEVICE_ID_LEN, expected, 2 * WEB_AUTH_MAC_LEN);
}

static bool session_expired(const web_auth_session_t *session, int64_t now_ms)
{
    return now_ms - session->last_seen_ms > WEB_AUTH_SESSION_IDLE_MS;
}

static web_auth_session_t *find_session(struct web_auth *auth, const char *token)
{
    if (!auth || !token || strlen(token) != WEB_AUTH_TOKEN_LEN) {
        return NULL;
    }
    int64_t now_ms = auth->ops.now_ms();
    for (int i = 0; i < WEB_AUTH_MAX_SESSIONS; i++) {
        web_auth_session_t *session = &auth->sessions[i];
        if (session->used && !session_expired(session, now_ms) &&
            equal_constant_time(session->token, token, WEB_AUTH_TOKEN_LEN)) {
            return session;
        }
    }
    return NULL;
}

typedef struct {
    uint64_t id;
    bool shared_limit;
} counted_client_t;

/* Clients with a valid token are counted by it: others cannot lock them, and a new address does not help them. */
static counted_client_t identify(struct web_auth *auth, const web_auth_client_t *client)
{
    counted_client_t who = {.id = client->address, .shared_limit = true};
    const char *token = find_session(auth, client->session)     ? client->session
                        : known_device(auth, client->device) ? client->device
                                                             : NULL;
    if (token) {
        memcpy(&who.id, token, sizeof(who.id));
        who.shared_limit = false;
    }
    return who;
}

static int64_t wait_ms(struct web_auth *auth, counted_client_t who)
{
    int64_t now_ms = auth->ops.now_ms();
    const failed_client_t *entry = find_client(auth, who.id);
    int64_t left_ms = entry ? entry->locked_until_ms - now_ms : 0;
    if (who.shared_limit) {
        int64_t shared_ms = auth->shared_used_until_ms - now_ms - (WEB_AUTH_SHARED_ATTEMPTS - 1) * WEB_AUTH_SHARED_INTERVAL_MS;
        left_ms = shared_ms > left_ms ? shared_ms : left_ms;
    }
    return left_ms > 0 ? left_ms : 0;
}

uint32_t web_auth_retry_after_s(web_auth_handle_t auth, const web_auth_client_t *client)
{
    if (!auth || !client) {
        return 0;
    }
    return (uint32_t)((wait_ms(auth, identify(auth, client)) + 999) / 1000);
}

static void note_shared_attempt(struct web_auth *auth)
{
    int64_t now_ms = auth->ops.now_ms();
    if (auth->shared_used_until_ms < now_ms) {
        auth->shared_used_until_ms = now_ms;
    }
    auth->shared_used_until_ms += WEB_AUTH_SHARED_INTERVAL_MS;
}

static void note_failed_attempt(struct web_auth *auth, uint64_t id)
{
    int64_t now_ms = auth->ops.now_ms();
    failed_client_t *entry = find_client(auth, id);
    if (!entry) {
        entry = &auth->clients[0];
        for (int i = 0; i < WEB_AUTH_MAX_CLIENTS; i++) {
            failed_client_t *candidate = &auth->clients[i];
            if (candidate->failed_attempts == 0) {
                entry = candidate;
                break;
            }
            if (candidate->last_failure_ms < entry->last_failure_ms) {
                entry = candidate;
            }
        }
        memset(entry, 0, sizeof(*entry));
        entry->id = id;
    }

    entry->failed_attempts++;
    entry->last_failure_ms = now_ms;
    if (entry->failed_attempts < WEB_AUTH_FREE_ATTEMPTS) {
        return;
    }
    int64_t lock_ms = WEB_AUTH_LOCK_BASE_MS;
    for (uint32_t i = WEB_AUTH_FREE_ATTEMPTS; i < entry->failed_attempts && lock_ms < WEB_AUTH_LOCK_MAX_MS; i++) {
        lock_ms *= 2;
    }
    if (lock_ms > WEB_AUTH_LOCK_MAX_MS) {
        lock_ms = WEB_AUTH_LOCK_MAX_MS;
    }
    entry->locked_until_ms = now_ms + lock_ms;
}

static web_auth_result_t verify_password(struct web_auth *auth, const web_auth_client_t *client, const char *password)
{
    if (auth->storage_failed) {
        return WEB_AUTH_STORAGE_ERROR;
    }
    if (!auth->configured) {
        return WEB_AUTH_NOT_CONFIGURED;
    }
    counted_client_t who = identify(auth, client);
    if (wait_ms(auth, who) > 0) {
        return WEB_AUTH_LOCKED;
    }

    bool match = false;
    /* A password of impossible length cannot match, so skip the slow hash but still count the attempt. */
    if (password_length_ok(password)) {
        uint8_t hash[WEB_AUTH_HASH_LEN];
        if (!auth->ops.derive(password, auth->record.salt, sizeof(auth->record.salt), auth->record.iterations, hash)) {
            return WEB_AUTH_INTERNAL_ERROR;
        }
        match = equal_constant_time(hash, auth->record.hash, sizeof(hash));
    }
    if (!match) {
        note_failed_attempt(auth, who.id);
        if (who.shared_limit) {
            note_shared_attempt(auth);
        }
        return WEB_AUTH_WRONG_PASSWORD;
    }
    failed_client_t *entry = find_client(auth, who.id);
    if (entry) {
        memset(entry, 0, sizeof(*entry));
    }
    return WEB_AUTH_OK;
}

static web_auth_result_t store_password(struct web_auth *auth, const char *password)
{
    web_auth_record_t record = {
        .version = WEB_AUTH_RECORD_VERSION,
        .iterations = auth->ops.iterations,
    };
    auth->ops.fill_random(record.salt, sizeof(record.salt));
    if (!auth->ops.derive(password, record.salt, sizeof(record.salt), record.iterations, record.hash)) {
        return WEB_AUTH_INTERNAL_ERROR;
    }
    if (!auth->ops.save(&record)) {
        return WEB_AUTH_STORAGE_ERROR;
    }
    auth->record = record;
    auth->configured = true;
    return WEB_AUTH_OK;
}

static void open_session(struct web_auth *auth, web_auth_tokens_t *out)
{
    int64_t now_ms = auth->ops.now_ms();
    web_auth_session_t *slot = &auth->sessions[0];
    for (int i = 0; i < WEB_AUTH_MAX_SESSIONS; i++) {
        web_auth_session_t *candidate = &auth->sessions[i];
        if (!candidate->used || session_expired(candidate, now_ms)) {
            slot = candidate;
            break;
        }
        if (candidate->last_seen_ms < slot->last_seen_ms) {
            slot = candidate;
        }
    }

    uint8_t raw[WEB_AUTH_TOKEN_LEN / 2];
    auth->ops.fill_random(raw, WEB_AUTH_DEVICE_ID_LEN / 2);
    to_hex(raw, WEB_AUTH_DEVICE_ID_LEN / 2, out->device);
    if (!sign_device_id(auth, out->device, out->device + WEB_AUTH_DEVICE_ID_LEN)) {
        out->device[0] = '\0'; /* the session works without it */
    }

    auth->ops.fill_random(raw, sizeof(raw));
    to_hex(raw, sizeof(raw), slot->token);
    slot->used = true;
    slot->last_seen_ms = now_ms;
    memcpy(out->session, slot->token, sizeof(out->session));
}

web_auth_result_t web_auth_setup(web_auth_handle_t auth, const char *password, web_auth_tokens_t *out)
{
    if (!auth || !out) {
        return WEB_AUTH_INTERNAL_ERROR;
    }
    if (auth->storage_failed) {
        return WEB_AUTH_STORAGE_ERROR;
    }
    if (auth->configured) {
        return WEB_AUTH_ALREADY_CONFIGURED;
    }
    if (!password_length_ok(password)) {
        return WEB_AUTH_INVALID_PASSWORD;
    }
    web_auth_result_t ret = store_password(auth, password);
    if (ret == WEB_AUTH_OK) {
        open_session(auth, out);
    }
    return ret;
}

web_auth_result_t web_auth_login(web_auth_handle_t auth, const web_auth_client_t *client, const char *password,
                                 web_auth_tokens_t *out)
{
    if (!auth || !client || !out) {
        return WEB_AUTH_INTERNAL_ERROR;
    }
    web_auth_result_t ret = verify_password(auth, client, password);
    if (ret == WEB_AUTH_OK) {
        open_session(auth, out);
    }
    return ret;
}

web_auth_result_t web_auth_change_password(web_auth_handle_t auth, const web_auth_client_t *client,
                                           const char *old_password, const char *new_password, web_auth_tokens_t *out)
{
    if (!auth || !client || !out) {
        return WEB_AUTH_INTERNAL_ERROR;
    }
    if (!password_length_ok(new_password)) {
        return WEB_AUTH_INVALID_PASSWORD;
    }
    web_auth_result_t ret = verify_password(auth, client, old_password);
    if (ret != WEB_AUTH_OK) {
        return ret;
    }
    ret = store_password(auth, new_password);
    if (ret == WEB_AUTH_OK) {
        memset(auth->sessions, 0, sizeof(auth->sessions));
        open_session(auth, out);
    }
    return ret;
}

bool web_auth_check(web_auth_handle_t auth, const char *token)
{
    web_auth_session_t *session = find_session(auth, token);
    if (!session) {
        return false;
    }
    session->last_seen_ms = auth->ops.now_ms();
    return true;
}

void web_auth_logout(web_auth_handle_t auth, const char *token)
{
    web_auth_session_t *session = find_session(auth, token);
    if (session) {
        memset(session, 0, sizeof(*session));
    }
}

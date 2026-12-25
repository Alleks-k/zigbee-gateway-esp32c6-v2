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
} web_auth_client_t;

struct web_auth {
    web_auth_ops_t ops;
    web_auth_record_t record;
    bool configured;
    bool storage_failed;
    web_auth_session_t sessions[WEB_AUTH_MAX_SESSIONS];
    web_auth_client_t clients[WEB_AUTH_MAX_CLIENTS];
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
    if (!ops || !ops->fill_random || !ops->now_ms || !ops->derive || !ops->load || !ops->save || ops->iterations == 0) {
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

static web_auth_client_t *find_client(struct web_auth *auth, uint64_t id)
{
    for (int i = 0; i < WEB_AUTH_MAX_CLIENTS; i++) {
        if (auth->clients[i].failed_attempts > 0 && auth->clients[i].id == id) {
            return &auth->clients[i];
        }
    }
    return NULL;
}

uint32_t web_auth_retry_after_s(web_auth_handle_t auth, uint64_t client)
{
    const web_auth_client_t *entry = auth ? find_client(auth, client) : NULL;
    if (!entry) {
        return 0;
    }
    int64_t left_ms = entry->locked_until_ms - auth->ops.now_ms();
    return left_ms > 0 ? (uint32_t)((left_ms + 999) / 1000) : 0;
}

static void note_failed_attempt(struct web_auth *auth, uint64_t id)
{
    int64_t now_ms = auth->ops.now_ms();
    web_auth_client_t *entry = find_client(auth, id);
    if (!entry) {
        entry = &auth->clients[0];
        for (int i = 0; i < WEB_AUTH_MAX_CLIENTS; i++) {
            web_auth_client_t *candidate = &auth->clients[i];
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

static web_auth_result_t verify_password(struct web_auth *auth, uint64_t client, const char *password)
{
    if (auth->storage_failed) {
        return WEB_AUTH_STORAGE_ERROR;
    }
    if (!auth->configured) {
        return WEB_AUTH_NOT_CONFIGURED;
    }
    if (web_auth_retry_after_s(auth, client) > 0) {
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
        note_failed_attempt(auth, client);
        return WEB_AUTH_WRONG_PASSWORD;
    }
    web_auth_client_t *entry = find_client(auth, client);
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

static bool session_expired(const web_auth_session_t *session, int64_t now_ms)
{
    return now_ms - session->last_seen_ms > WEB_AUTH_SESSION_IDLE_MS;
}

static void open_session(struct web_auth *auth, char out_token[WEB_AUTH_TOKEN_LEN + 1])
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

    static const char hex[] = "0123456789abcdef";
    uint8_t raw[WEB_AUTH_TOKEN_LEN / 2];
    auth->ops.fill_random(raw, sizeof(raw));
    for (size_t i = 0; i < sizeof(raw); i++) {
        slot->token[2 * i] = hex[raw[i] >> 4];
        slot->token[2 * i + 1] = hex[raw[i] & 0x0F];
    }
    slot->token[WEB_AUTH_TOKEN_LEN] = '\0';
    slot->used = true;
    slot->last_seen_ms = now_ms;
    memcpy(out_token, slot->token, WEB_AUTH_TOKEN_LEN + 1);
}

web_auth_result_t web_auth_setup(web_auth_handle_t auth, const char *password, char out_token[WEB_AUTH_TOKEN_LEN + 1])
{
    if (!auth || !out_token) {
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
        open_session(auth, out_token);
    }
    return ret;
}

web_auth_result_t web_auth_login(web_auth_handle_t auth, uint64_t client, const char *password,
                                 char out_token[WEB_AUTH_TOKEN_LEN + 1])
{
    if (!auth || !out_token) {
        return WEB_AUTH_INTERNAL_ERROR;
    }
    web_auth_result_t ret = verify_password(auth, client, password);
    if (ret == WEB_AUTH_OK) {
        open_session(auth, out_token);
    }
    return ret;
}

web_auth_result_t web_auth_change_password(web_auth_handle_t auth, uint64_t client, const char *old_password,
                                           const char *new_password, char out_token[WEB_AUTH_TOKEN_LEN + 1])
{
    if (!auth || !out_token) {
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
        open_session(auth, out_token);
    }
    return ret;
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

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "web_auth.h"

#define CLIENT 1ULL

static const web_auth_client_t *from(uint64_t address)
{
    static web_auth_client_t client;
    client = (web_auth_client_t){.address = address};
    return &client;
}

static const web_auth_client_t *from_device(uint64_t address, const char *device)
{
    static web_auth_client_t client;
    client = (web_auth_client_t){.address = address, .device = device};
    return &client;
}

static int64_t g_now_ms;
static uint8_t g_random;
static int g_derive_calls;
static bool g_load_ok;
static bool g_save_ok;
static bool g_found;
static bool g_mac_ok;
static web_auth_record_t g_stored;

static const web_auth_client_t *from_session(uint64_t address, const char *session)
{
    static web_auth_client_t client;
    client = (web_auth_client_t){.address = address, .session = session};
    return &client;
}

static void fake_random(void *buf, size_t len)
{
    memset(buf, ++g_random, len);
}

static int64_t fake_now(void)
{
    return g_now_ms;
}

static bool fake_derive(const char *password, const uint8_t *salt, size_t salt_len, uint32_t iterations,
                        uint8_t out[WEB_AUTH_HASH_LEN])
{
    (void)salt_len;
    g_derive_calls++;
    memset(out, salt[0], WEB_AUTH_HASH_LEN);
    out[1] ^= (uint8_t)iterations;
    for (size_t i = 0; password[i]; i++) {
        out[i % WEB_AUTH_HASH_LEN] = (uint8_t)(out[i % WEB_AUTH_HASH_LEN] * 31 + password[i]);
    }
    return true;
}

/* Not a real MAC, but it depends on the key and the data. */
static bool fake_mac(const uint8_t *key, size_t key_len, const void *data, size_t len, uint8_t out[WEB_AUTH_MAC_LEN])
{
    const uint8_t *bytes = data;
    memset(out, 0, WEB_AUTH_MAC_LEN);
    for (size_t i = 0; i < key_len; i++) {
        out[i % WEB_AUTH_MAC_LEN] = (uint8_t)(out[i % WEB_AUTH_MAC_LEN] * 31 + key[i]);
    }
    for (size_t i = 0; i < len; i++) {
        out[i % WEB_AUTH_MAC_LEN] = (uint8_t)(out[i % WEB_AUTH_MAC_LEN] * 31 + bytes[i]);
    }
    return g_mac_ok;
}

static bool fake_load(web_auth_record_t *out, bool *found)
{
    *out = g_stored;
    *found = g_found;
    return g_load_ok;
}

static bool fake_save(const web_auth_record_t *record)
{
    if (!g_save_ok) {
        return false;
    }
    g_stored = *record;
    g_found = true;
    return true;
}

static const web_auth_ops_t g_ops = {
    .iterations = 10,
    .fill_random = fake_random,
    .now_ms = fake_now,
    .derive = fake_derive,
    .mac = fake_mac,
    .load = fake_load,
    .save = fake_save,
};

static void reset(void)
{
    g_now_ms = 1000;
    g_random = 0;
    g_derive_calls = 0;
    g_load_ok = true;
    g_save_ok = true;
    g_found = false;
    g_mac_ok = true;
    memset(&g_stored, 0, sizeof(g_stored));
}

static void test_setup_once_then_login_after_reboot(void)
{
    reset();
    web_auth_tokens_t token = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(auth && !web_auth_is_configured(auth));
    assert(!web_auth_check(auth, "") && !web_auth_check(auth, NULL));
    assert(!web_auth_check(auth, "00000000000000000000000000000000"));
    assert(web_auth_login(auth, from(CLIENT), "password1", &token) == WEB_AUTH_NOT_CONFIGURED);
    assert(web_auth_setup(auth, "short", &token) == WEB_AUTH_INVALID_PASSWORD);
    assert(web_auth_setup(auth, "password1", &token) == WEB_AUTH_OK);
    assert(web_auth_is_configured(auth) && web_auth_check(auth, token.session));
    assert(web_auth_setup(auth, "attacker1", &token) == WEB_AUTH_ALREADY_CONFIGURED);
    web_auth_destroy(auth);

    auth = web_auth_create(&g_ops);
    assert(web_auth_is_configured(auth));
    assert(!web_auth_check(auth, token.session));
    assert(web_auth_login(auth, from(CLIENT), "password2", &token) == WEB_AUTH_WRONG_PASSWORD);
    assert(web_auth_login(auth, from(CLIENT), "password1", &token) == WEB_AUTH_OK);
    assert(web_auth_check(auth, token.session));
    web_auth_logout(auth, token.session);
    assert(!web_auth_check(auth, token.session));
    web_auth_destroy(auth);
}

static void test_length_limits(void)
{
    reset();
    web_auth_tokens_t token = {0};
    char longest[WEB_AUTH_PASSWORD_MAX_LEN + 2];
    memset(longest, 'a', sizeof(longest));
    longest[WEB_AUTH_PASSWORD_MAX_LEN + 1] = '\0';
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, longest, &token) == WEB_AUTH_INVALID_PASSWORD);
    longest[WEB_AUTH_PASSWORD_MAX_LEN] = '\0';
    assert(web_auth_setup(auth, longest, &token) == WEB_AUTH_OK);
    assert(web_auth_login(auth, from(CLIENT), longest, &token) == WEB_AUTH_OK);
    web_auth_destroy(auth);
}

static void test_repeated_failures_lock(void)
{
    reset();
    web_auth_tokens_t token = {0};
    web_auth_tokens_t other = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, "password1", &token) == WEB_AUTH_OK);
    for (int i = 0; i < WEB_AUTH_FREE_ATTEMPTS; i++) {
        assert(web_auth_retry_after_s(auth, from(CLIENT)) == 0);
        assert(web_auth_login(auth, from(CLIENT), i % 2 ? "wrong-password" : "", &other) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_retry_after_s(auth, from(CLIENT)) == 30);
    int calls = g_derive_calls;
    assert(web_auth_login(auth, from(CLIENT), "password1", &other) == WEB_AUTH_LOCKED);
    assert(web_auth_change_password(auth, from(CLIENT), "password1", "password2", &other) == WEB_AUTH_LOCKED);
    assert(g_derive_calls == calls);
    assert(web_auth_check(auth, token.session)); /* existing sessions keep working */

    g_now_ms += WEB_AUTH_LOCK_BASE_MS;
    assert(web_auth_login(auth, from(CLIENT), "wrong-password", &other) == WEB_AUTH_WRONG_PASSWORD);
    assert(web_auth_retry_after_s(auth, from(CLIENT)) == 60);
    for (int i = 0; i < 40; i++) {
        g_now_ms += WEB_AUTH_LOCK_MAX_MS;
        assert(web_auth_login(auth, from(CLIENT), "wrong-password", &other) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_retry_after_s(auth, from(CLIENT)) == WEB_AUTH_LOCK_MAX_MS / 1000);
    g_now_ms += WEB_AUTH_LOCK_MAX_MS;
    assert(web_auth_login(auth, from(CLIENT), "password1", &other) == WEB_AUTH_OK);
    assert(web_auth_login(auth, from(CLIENT), "wrong-password", &other) == WEB_AUTH_WRONG_PASSWORD);
    assert(web_auth_retry_after_s(auth, from(CLIENT)) == 0);
    web_auth_destroy(auth);
}

static void test_lock_is_per_client(void)
{
    reset();
    web_auth_tokens_t token = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, "password1", &token) == WEB_AUTH_OK);
    for (int i = 0; i < WEB_AUTH_FREE_ATTEMPTS; i++) {
        assert(web_auth_login(auth, from(2), "wrong-password", &token) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_login(auth, from(2), "password1", &token) == WEB_AUTH_LOCKED);
    assert(web_auth_login(auth, from(CLIENT), "password1", &token) == WEB_AUTH_OK);
    assert(web_auth_change_password(auth, from(CLIENT), "password1", "password2", &token) == WEB_AUTH_OK);
    assert(web_auth_retry_after_s(auth, from(2)) == 30); /* the owner's success does not unlock the other client */

    /* A full table forgets the client that failed longest ago. */
    for (uint64_t id = 3; id < 3 + WEB_AUTH_MAX_CLIENTS - 1; id++) {
        g_now_ms++;
        assert(web_auth_login(auth, from(id), "wrong-password", &token) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_retry_after_s(auth, from(2)) == 30);
    g_now_ms++;
    assert(web_auth_login(auth, from(100), "wrong-password", &token) == WEB_AUTH_WRONG_PASSWORD);
    assert(web_auth_retry_after_s(auth, from(2)) == 0);
    web_auth_destroy(auth);
}

static void test_changing_addresses_does_not_help(void)
{
    reset();
    web_auth_tokens_t owner = {0};
    web_auth_tokens_t other = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, "password1", &owner) == WEB_AUTH_OK);

    /* A few typing errors, then nothing for a while: the shared limit is not reached. */
    for (int i = 0; i < 3 * WEB_AUTH_SHARED_ATTEMPTS; i++) {
        g_now_ms += WEB_AUTH_SHARED_INTERVAL_MS;
        assert(web_auth_login(auth, from(1000 + (uint64_t)i), "wrong-password", &other) == WEB_AUTH_WRONG_PASSWORD);
    }
    g_now_ms += WEB_AUTH_SHARED_ATTEMPTS * WEB_AUTH_SHARED_INTERVAL_MS;

    /* A new address for each attempt, one attempt per second for an hour. */
    int calls = g_derive_calls;
    for (int i = 0; i < 3600; i++) {
        g_now_ms += 1000;
        (void)web_auth_login(auth, from(5000 + (uint64_t)i), "wrong-password", &other);
    }
    int guesses = g_derive_calls - calls;
    assert(guesses >= WEB_AUTH_SHARED_ATTEMPTS && guesses <= WEB_AUTH_SHARED_ATTEMPTS + 3600 / 30);

    /* After a quiet time the full number is available again, not one more. */
    g_now_ms += (WEB_AUTH_SHARED_ATTEMPTS + 1) * WEB_AUTH_SHARED_INTERVAL_MS;
    for (int i = 0; i < WEB_AUTH_SHARED_ATTEMPTS; i++) {
        assert(web_auth_login(auth, from(8000 + (uint64_t)i), "wrong-password", &other) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_login(auth, from(8500), "wrong-password", &other) == WEB_AUTH_LOCKED);

    while (web_auth_retry_after_s(auth, from(9000)) == 0) {
        assert(web_auth_login(auth, from(9001 + (uint64_t)g_derive_calls), "wrong-password", &other) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_retry_after_s(auth, from(9000)) <= WEB_AUTH_SHARED_INTERVAL_MS / 1000);
    assert(web_auth_login(auth, from(9000), "password1", &other) == WEB_AUTH_LOCKED);

    /* The owner's browser signed in before: it can sign in from any address, also after a restart. */
    assert(web_auth_check(auth, owner.session));
    assert(web_auth_retry_after_s(auth, from_device(9000, owner.device)) == 0);
    assert(web_auth_login(auth, from_device(9000, owner.device), "password1", &other) == WEB_AUTH_OK);
    assert(web_auth_change_password(auth, from_session(9000, owner.session), "password1", "password1", &other) == WEB_AUTH_OK);
    web_auth_destroy(auth);
    auth = web_auth_create(&g_ops);
    assert(web_auth_login(auth, from_device(1, other.device), "password1", &owner) == WEB_AUTH_OK);
    web_auth_destroy(auth);
}

static void test_device_token(void)
{
    reset();
    web_auth_tokens_t owner = {0};
    web_auth_tokens_t other = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, "password1", &owner) == WEB_AUTH_OK);
    assert(strlen(owner.device) == WEB_AUTH_DEVICE_LEN && !web_auth_check(auth, owner.device));

    /* Someone else at the owner's address does not lock the owner. */
    for (int i = 0; i < WEB_AUTH_FREE_ATTEMPTS; i++) {
        assert(web_auth_login(auth, from(CLIENT), "wrong-password", &other) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_login(auth, from(CLIENT), "password1", &other) == WEB_AUTH_LOCKED);
    assert(web_auth_login(auth, from_device(CLIENT, owner.device), "password1", &other) == WEB_AUTH_OK);

    /* The token does not allow unlimited guessing, whatever the address. */
    for (int i = 0; i < WEB_AUTH_FREE_ATTEMPTS; i++) {
        assert(web_auth_login(auth, from_device((uint64_t)i, owner.device), "wrong-password", &other) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_retry_after_s(auth, from_device(77, owner.device)) == 30);
    assert(web_auth_login(auth, from_device(77, owner.device), "password1", &other) == WEB_AUTH_LOCKED);

    /* Changed, short or outdated tokens count as none. */
    for (uint64_t i = 0; web_auth_retry_after_s(auth, from(3000)) == 0; i++) {
        assert(web_auth_login(auth, from(2000 + i), "wrong-password", &other) == WEB_AUTH_WRONG_PASSWORD);
    }
    g_now_ms += WEB_AUTH_LOCK_BASE_MS - 1;
    web_auth_tokens_t bad = owner;
    bad.device[WEB_AUTH_DEVICE_LEN - 1] ^= 1;
    assert(web_auth_retry_after_s(auth, from_device(3000, bad.device)) > 0);
    bad = owner;
    bad.device[0] ^= 1;
    assert(web_auth_retry_after_s(auth, from_device(3000, bad.device)) > 0);
    assert(web_auth_retry_after_s(auth, from_device(3000, "")) > 0);
    bad = owner;
    bad.device[WEB_AUTH_DEVICE_LEN - 1] = '\0';
    assert(web_auth_retry_after_s(auth, from_device(3000, bad.device)) > 0);
    g_now_ms++;
    assert(web_auth_retry_after_s(auth, from_device(3000, owner.device)) == 0);
    web_auth_tokens_t changed = {0};
    assert(web_auth_change_password(auth, from_device(1, owner.device), "password1", "password2", &changed) == WEB_AUTH_OK);
    while (web_auth_retry_after_s(auth, from(3000)) == 0) {
        assert(web_auth_login(auth, from(4000 + (uint64_t)g_derive_calls), "wrong-password", &other) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_retry_after_s(auth, from_device(3000, owner.device)) > 0);
    assert(web_auth_retry_after_s(auth, from_device(3000, changed.device)) == 0);
    web_auth_destroy(auth);
}

static void test_known_clients_do_not_use_up_the_shared_limit(void)
{
    reset();
    web_auth_tokens_t owner = {0};
    web_auth_tokens_t other = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, "password1", &owner) == WEB_AUTH_OK);
    /* More wrong passwords than the shared limit allows, but too few for each device to be locked. */
    for (int device = 0; device < 6; device++) {
        web_auth_tokens_t known = {0};
        assert(web_auth_login(auth, from(CLIENT), "password1", &known) == WEB_AUTH_OK);
        for (int i = 0; i < WEB_AUTH_FREE_ATTEMPTS - 1; i++) {
            assert(web_auth_login(auth, from_device(CLIENT, known.device), "wrong-password", &other) == WEB_AUTH_WRONG_PASSWORD);
        }
    }
    assert(web_auth_retry_after_s(auth, from(3000)) == 0);

    /* Each sign-in makes another device token. */
    assert(web_auth_login(auth, from(3000), "password1", &other) == WEB_AUTH_OK);
    assert(memcmp(owner.device, other.device, WEB_AUTH_DEVICE_ID_LEN) != 0);
    web_auth_destroy(auth);
}

static void test_a_session_does_not_allow_unlimited_guessing(void)
{
    reset();
    web_auth_tokens_t owner = {0};
    web_auth_tokens_t other = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, "password1", &owner) == WEB_AUTH_OK);
    int calls = g_derive_calls;
    for (int i = 0; i < 1000; i++) {
        (void)web_auth_change_password(auth, from_session((uint64_t)i, owner.session), "wrong-password", "password2", &other);
    }
    assert(g_derive_calls - calls == WEB_AUTH_FREE_ATTEMPTS);
    assert(web_auth_retry_after_s(auth, from_session(5, owner.session)) == 30);
    /* It does not block signing in, and a session that does not exist is no exception to the shared limit. */
    assert(web_auth_login(auth, from(5), "password1", &other) == WEB_AUTH_OK);
    for (uint64_t i = 0; web_auth_retry_after_s(auth, from(3000)) == 0; i++) {
        assert(web_auth_login(auth, from(2000 + i), "wrong-password", &other) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_retry_after_s(auth, from_session(3000, "00000000000000000000000000000000")) > 0);
    web_auth_destroy(auth);
}

static void test_sign_in_works_without_a_device_token(void)
{
    reset();
    web_auth_tokens_t owner = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    g_mac_ok = false;
    assert(web_auth_setup(auth, "password1", &owner) == WEB_AUTH_OK);
    assert(web_auth_check(auth, owner.session) && owner.device[0] == '\0');
    web_auth_destroy(auth);
}

static void test_change_password_revokes_sessions(void)
{
    reset();
    web_auth_tokens_t first = {0};
    web_auth_tokens_t second = {0};
    web_auth_tokens_t changed = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, "password1", &first) == WEB_AUTH_OK);
    assert(web_auth_login(auth, from(CLIENT), "password1", &second) == WEB_AUTH_OK);
    assert(web_auth_change_password(auth, from(CLIENT), "password1", "short", &changed) == WEB_AUTH_INVALID_PASSWORD);
    assert(web_auth_change_password(auth, from(CLIENT), "nope-nope", "password2", &changed) == WEB_AUTH_WRONG_PASSWORD);
    g_save_ok = false;
    assert(web_auth_change_password(auth, from(CLIENT), "password1", "password2", &changed) == WEB_AUTH_STORAGE_ERROR);
    assert(web_auth_check(auth, first.session) && web_auth_check(auth, second.session));
    g_save_ok = true;
    assert(web_auth_change_password(auth, from(CLIENT), "password1", "password2", &changed) == WEB_AUTH_OK);
    assert(!web_auth_check(auth, first.session) && !web_auth_check(auth, second.session) && web_auth_check(auth, changed.session));
    assert(web_auth_login(auth, from(CLIENT), "password1", &first) == WEB_AUTH_WRONG_PASSWORD);
    assert(web_auth_login(auth, from(CLIENT), "password2", &first) == WEB_AUTH_OK);
    web_auth_destroy(auth);
}

static void test_sessions_expire_and_evict_least_recent(void)
{
    reset();
    web_auth_tokens_t tokens[WEB_AUTH_MAX_SESSIONS + 1] = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, "password1", &tokens[0]) == WEB_AUTH_OK);
    for (int i = 1; i < WEB_AUTH_MAX_SESSIONS; i++) {
        g_now_ms++;
        assert(web_auth_login(auth, from(CLIENT), "password1", &tokens[i]) == WEB_AUTH_OK);
    }
    g_now_ms++;
    assert(web_auth_check(auth, tokens[0].session)); /* now the most recent one */
    g_now_ms++;
    assert(web_auth_login(auth, from(CLIENT), "password1", &tokens[WEB_AUTH_MAX_SESSIONS]) == WEB_AUTH_OK);
    assert(web_auth_check(auth, tokens[0].session) && !web_auth_check(auth, tokens[1].session) && web_auth_check(auth, tokens[2].session));
    g_now_ms += WEB_AUTH_SESSION_IDLE_MS + 1;
    for (int i = 0; i <= WEB_AUTH_MAX_SESSIONS; i++) {
        assert(!web_auth_check(auth, tokens[i].session));
    }
    web_auth_destroy(auth);
}

static void test_unreadable_record_stays_locked(void)
{
    web_auth_tokens_t token = {0};
    for (int variant = 0; variant < 2; variant++) {
        reset();
        if (variant == 0) {
            g_load_ok = false;
        } else {
            g_found = true;
            g_stored.version = 99;
            g_stored.iterations = 1;
        }
        web_auth_handle_t auth = web_auth_create(&g_ops);
        assert(auth && web_auth_is_configured(auth));
        assert(web_auth_setup(auth, "password1", &token) == WEB_AUTH_STORAGE_ERROR);
        assert(web_auth_login(auth, from(CLIENT), "password1", &token) == WEB_AUTH_STORAGE_ERROR);
        web_auth_destroy(auth);
    }
}

int main(void)
{
    test_setup_once_then_login_after_reboot();
    test_length_limits();
    test_repeated_failures_lock();
    test_lock_is_per_client();
    test_changing_addresses_does_not_help();
    test_device_token();
    test_known_clients_do_not_use_up_the_shared_limit();
    test_a_session_does_not_allow_unlimited_guessing();
    test_sign_in_works_without_a_device_token();
    test_change_password_revokes_sessions();
    test_sessions_expire_and_evict_least_recent();
    test_unreadable_record_stays_locked();
    printf("Host tests passed: web_auth_host_test\n");
    return 0;
}

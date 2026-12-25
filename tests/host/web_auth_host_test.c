#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "web_auth.h"

#define CLIENT 1ULL

static int64_t g_now_ms;
static uint8_t g_random;
static int g_derive_calls;
static bool g_load_ok;
static bool g_save_ok;
static bool g_found;
static web_auth_record_t g_stored;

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
    memset(&g_stored, 0, sizeof(g_stored));
}

static void test_setup_once_then_login_after_reboot(void)
{
    reset();
    char token[WEB_AUTH_TOKEN_LEN + 1] = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(auth && !web_auth_is_configured(auth));
    assert(!web_auth_check(auth, "") && !web_auth_check(auth, NULL));
    assert(!web_auth_check(auth, "00000000000000000000000000000000"));
    assert(web_auth_login(auth, CLIENT, "password1", token) == WEB_AUTH_NOT_CONFIGURED);
    assert(web_auth_setup(auth, "short", token) == WEB_AUTH_INVALID_PASSWORD);
    assert(web_auth_setup(auth, "password1", token) == WEB_AUTH_OK);
    assert(web_auth_is_configured(auth) && web_auth_check(auth, token));
    assert(web_auth_setup(auth, "attacker1", token) == WEB_AUTH_ALREADY_CONFIGURED);
    web_auth_destroy(auth);

    auth = web_auth_create(&g_ops);
    assert(web_auth_is_configured(auth));
    assert(!web_auth_check(auth, token));
    assert(web_auth_login(auth, CLIENT, "password2", token) == WEB_AUTH_WRONG_PASSWORD);
    assert(web_auth_login(auth, CLIENT, "password1", token) == WEB_AUTH_OK);
    assert(web_auth_check(auth, token));
    web_auth_logout(auth, token);
    assert(!web_auth_check(auth, token));
    web_auth_destroy(auth);
}

static void test_length_limits(void)
{
    reset();
    char token[WEB_AUTH_TOKEN_LEN + 1] = {0};
    char longest[WEB_AUTH_PASSWORD_MAX_LEN + 2];
    memset(longest, 'a', sizeof(longest));
    longest[WEB_AUTH_PASSWORD_MAX_LEN + 1] = '\0';
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, longest, token) == WEB_AUTH_INVALID_PASSWORD);
    longest[WEB_AUTH_PASSWORD_MAX_LEN] = '\0';
    assert(web_auth_setup(auth, longest, token) == WEB_AUTH_OK);
    assert(web_auth_login(auth, CLIENT, longest, token) == WEB_AUTH_OK);
    web_auth_destroy(auth);
}

static void test_repeated_failures_lock(void)
{
    reset();
    char token[WEB_AUTH_TOKEN_LEN + 1] = {0};
    char other[WEB_AUTH_TOKEN_LEN + 1] = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, "password1", token) == WEB_AUTH_OK);
    for (int i = 0; i < WEB_AUTH_FREE_ATTEMPTS; i++) {
        assert(web_auth_retry_after_s(auth, CLIENT) == 0);
        assert(web_auth_login(auth, CLIENT, i % 2 ? "wrong-password" : "", other) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_retry_after_s(auth, CLIENT) == 30);
    int calls = g_derive_calls;
    assert(web_auth_login(auth, CLIENT, "password1", other) == WEB_AUTH_LOCKED);
    assert(web_auth_change_password(auth, CLIENT, "password1", "password2", other) == WEB_AUTH_LOCKED);
    assert(g_derive_calls == calls);
    assert(web_auth_check(auth, token)); /* existing sessions keep working */

    g_now_ms += WEB_AUTH_LOCK_BASE_MS;
    assert(web_auth_login(auth, CLIENT, "wrong-password", other) == WEB_AUTH_WRONG_PASSWORD);
    assert(web_auth_retry_after_s(auth, CLIENT) == 60);
    for (int i = 0; i < 40; i++) {
        g_now_ms += WEB_AUTH_LOCK_MAX_MS;
        assert(web_auth_login(auth, CLIENT, "wrong-password", other) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_retry_after_s(auth, CLIENT) == WEB_AUTH_LOCK_MAX_MS / 1000);
    g_now_ms += WEB_AUTH_LOCK_MAX_MS;
    assert(web_auth_login(auth, CLIENT, "password1", other) == WEB_AUTH_OK);
    assert(web_auth_login(auth, CLIENT, "wrong-password", other) == WEB_AUTH_WRONG_PASSWORD);
    assert(web_auth_retry_after_s(auth, CLIENT) == 0);
    web_auth_destroy(auth);
}

static void test_lock_is_per_client(void)
{
    reset();
    char token[WEB_AUTH_TOKEN_LEN + 1] = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, "password1", token) == WEB_AUTH_OK);
    for (int i = 0; i < WEB_AUTH_FREE_ATTEMPTS; i++) {
        assert(web_auth_login(auth, 2, "wrong-password", token) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_login(auth, 2, "password1", token) == WEB_AUTH_LOCKED);
    assert(web_auth_login(auth, CLIENT, "password1", token) == WEB_AUTH_OK);
    assert(web_auth_change_password(auth, CLIENT, "password1", "password2", token) == WEB_AUTH_OK);
    assert(web_auth_retry_after_s(auth, 2) == 30); /* the owner's success does not unlock the other client */

    /* A full table forgets the client that failed longest ago. */
    for (uint64_t id = 3; id < 3 + WEB_AUTH_MAX_CLIENTS - 1; id++) {
        g_now_ms++;
        assert(web_auth_login(auth, id, "wrong-password", token) == WEB_AUTH_WRONG_PASSWORD);
    }
    assert(web_auth_retry_after_s(auth, 2) == 30);
    g_now_ms++;
    assert(web_auth_login(auth, 100, "wrong-password", token) == WEB_AUTH_WRONG_PASSWORD);
    assert(web_auth_retry_after_s(auth, 2) == 0);
    web_auth_destroy(auth);
}

static void test_change_password_revokes_sessions(void)
{
    reset();
    char first[WEB_AUTH_TOKEN_LEN + 1] = {0};
    char second[WEB_AUTH_TOKEN_LEN + 1] = {0};
    char changed[WEB_AUTH_TOKEN_LEN + 1] = {0};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, "password1", first) == WEB_AUTH_OK);
    assert(web_auth_login(auth, CLIENT, "password1", second) == WEB_AUTH_OK);
    assert(web_auth_change_password(auth, CLIENT, "password1", "short", changed) == WEB_AUTH_INVALID_PASSWORD);
    assert(web_auth_change_password(auth, CLIENT, "nope-nope", "password2", changed) == WEB_AUTH_WRONG_PASSWORD);
    g_save_ok = false;
    assert(web_auth_change_password(auth, CLIENT, "password1", "password2", changed) == WEB_AUTH_STORAGE_ERROR);
    assert(web_auth_check(auth, first) && web_auth_check(auth, second));
    g_save_ok = true;
    assert(web_auth_change_password(auth, CLIENT, "password1", "password2", changed) == WEB_AUTH_OK);
    assert(!web_auth_check(auth, first) && !web_auth_check(auth, second) && web_auth_check(auth, changed));
    assert(web_auth_login(auth, CLIENT, "password1", first) == WEB_AUTH_WRONG_PASSWORD);
    assert(web_auth_login(auth, CLIENT, "password2", first) == WEB_AUTH_OK);
    web_auth_destroy(auth);
}

static void test_sessions_expire_and_evict_least_recent(void)
{
    reset();
    char tokens[WEB_AUTH_MAX_SESSIONS + 1][WEB_AUTH_TOKEN_LEN + 1] = {{0}};
    web_auth_handle_t auth = web_auth_create(&g_ops);
    assert(web_auth_setup(auth, "password1", tokens[0]) == WEB_AUTH_OK);
    for (int i = 1; i < WEB_AUTH_MAX_SESSIONS; i++) {
        g_now_ms++;
        assert(web_auth_login(auth, CLIENT, "password1", tokens[i]) == WEB_AUTH_OK);
    }
    g_now_ms++;
    assert(web_auth_check(auth, tokens[0])); /* now the most recent one */
    g_now_ms++;
    assert(web_auth_login(auth, CLIENT, "password1", tokens[WEB_AUTH_MAX_SESSIONS]) == WEB_AUTH_OK);
    assert(web_auth_check(auth, tokens[0]) && !web_auth_check(auth, tokens[1]) && web_auth_check(auth, tokens[2]));
    g_now_ms += WEB_AUTH_SESSION_IDLE_MS + 1;
    for (int i = 0; i <= WEB_AUTH_MAX_SESSIONS; i++) {
        assert(!web_auth_check(auth, tokens[i]));
    }
    web_auth_destroy(auth);
}

static void test_unreadable_record_stays_locked(void)
{
    char token[WEB_AUTH_TOKEN_LEN + 1] = {0};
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
        assert(web_auth_setup(auth, "password1", token) == WEB_AUTH_STORAGE_ERROR);
        assert(web_auth_login(auth, CLIENT, "password1", token) == WEB_AUTH_STORAGE_ERROR);
        web_auth_destroy(auth);
    }
}

int main(void)
{
    test_setup_once_then_login_after_reboot();
    test_length_limits();
    test_repeated_failures_lock();
    test_lock_is_per_client();
    test_change_password_revokes_sessions();
    test_sessions_expire_and_evict_least_recent();
    test_unreadable_record_stays_locked();
    printf("Host tests passed: web_auth_host_test\n");
    return 0;
}

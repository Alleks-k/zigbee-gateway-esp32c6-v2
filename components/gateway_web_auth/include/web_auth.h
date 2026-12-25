#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Single administrator password with cookie sessions.
 *
 * The password is stored only as a salted PBKDF2 hash. Sessions live in RAM, so a reboot signs everyone out.
 * Not thread-safe: call it only from the HTTP server task.
 */

#define WEB_AUTH_PASSWORD_MIN_LEN 8
#define WEB_AUTH_PASSWORD_MAX_LEN 64
#define WEB_AUTH_TOKEN_LEN 32
#define WEB_AUTH_MAX_SESSIONS 8
#define WEB_AUTH_SESSION_IDLE_MS (7LL * 24 * 60 * 60 * 1000)
#define WEB_AUTH_FREE_ATTEMPTS 5
#define WEB_AUTH_LOCK_BASE_MS (30LL * 1000)
#define WEB_AUTH_LOCK_MAX_MS (5LL * 60 * 1000)
#define WEB_AUTH_MAX_CLIENTS 8
#define WEB_AUTH_SALT_LEN 16
#define WEB_AUTH_HASH_LEN 32
#define WEB_AUTH_RECORD_VERSION 1

typedef enum {
    WEB_AUTH_OK = 0,
    WEB_AUTH_WRONG_PASSWORD,
    WEB_AUTH_LOCKED,
    WEB_AUTH_INVALID_PASSWORD, /* does not meet the length limits */
    WEB_AUTH_NOT_CONFIGURED,
    WEB_AUTH_ALREADY_CONFIGURED,
    WEB_AUTH_STORAGE_ERROR,
    WEB_AUTH_INTERNAL_ERROR,
} web_auth_result_t;

/* Stored in NVS as is. */
typedef struct {
    uint32_t version;
    uint32_t iterations;
    uint8_t salt[WEB_AUTH_SALT_LEN];
    uint8_t hash[WEB_AUTH_HASH_LEN];
} web_auth_record_t;

typedef struct {
    uint32_t iterations; /* used for new passwords */
    void (*fill_random)(void *buf, size_t len);
    int64_t (*now_ms)(void);
    bool (*derive)(const char *password, const uint8_t *salt, size_t salt_len, uint32_t iterations,
                   uint8_t out[WEB_AUTH_HASH_LEN]);
    /* Returns false on a storage error. A missing record is success with *found == false. */
    bool (*load)(web_auth_record_t *out, bool *found);
    bool (*save)(const web_auth_record_t *record);
} web_auth_ops_t;

typedef struct web_auth *web_auth_handle_t;

/* NULL when out of memory. An unreadable password record keeps everything locked. */
web_auth_handle_t web_auth_create(const web_auth_ops_t *ops);
web_auth_handle_t web_auth_create_default(void);
void web_auth_destroy(web_auth_handle_t auth);

/* False until the first password is set. True when the record cannot be read, so setup stays closed. */
bool web_auth_is_configured(web_auth_handle_t auth);
/*
 * Wrong passwords are counted per client (any stable id, such as its address), so one device that keeps guessing
 * cannot lock out the owner. Returns the remaining lock, 0 when attempts are allowed.
 */
uint32_t web_auth_retry_after_s(web_auth_handle_t auth, uint64_t client);

/* On WEB_AUTH_OK these three write a new session token. */
web_auth_result_t web_auth_setup(web_auth_handle_t auth, const char *password, char out_token[WEB_AUTH_TOKEN_LEN + 1]);
web_auth_result_t web_auth_login(web_auth_handle_t auth, uint64_t client, const char *password,
                                 char out_token[WEB_AUTH_TOKEN_LEN + 1]);
/* Also signs out every other session. */
web_auth_result_t web_auth_change_password(web_auth_handle_t auth, uint64_t client, const char *old_password,
                                           const char *new_password, char out_token[WEB_AUTH_TOKEN_LEN + 1]);

bool web_auth_check(web_auth_handle_t auth, const char *token);
void web_auth_logout(web_auth_handle_t auth, const char *token);

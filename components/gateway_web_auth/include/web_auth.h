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
/* Wrong passwords of all unknown clients together: this many at once, then one more per interval. */
#define WEB_AUTH_SHARED_ATTEMPTS 20
#define WEB_AUTH_SHARED_INTERVAL_MS (30LL * 1000)
#define WEB_AUTH_DEVICE_ID_LEN 16
#define WEB_AUTH_MAC_LEN 32
#define WEB_AUTH_DEVICE_LEN (WEB_AUTH_DEVICE_ID_LEN + 2 * WEB_AUTH_MAC_LEN)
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
    /* HMAC-SHA256 */
    bool (*mac)(const uint8_t *key, size_t key_len, const void *data, size_t len, uint8_t out[WEB_AUTH_MAC_LEN]);
    /* Returns false on a storage error. A missing record is success with *found == false. */
    bool (*load)(web_auth_record_t *out, bool *found);
    bool (*save)(const web_auth_record_t *record);
} web_auth_ops_t;

typedef struct web_auth *web_auth_handle_t;

typedef struct {
    uint64_t address;    /* any stable id of the client, such as its IP address */
    const char *device;  /* device token from an earlier sign-in, or NULL */
    const char *session; /* session token if the client is signed in, or NULL */
} web_auth_client_t;

typedef struct {
    char session[WEB_AUTH_TOKEN_LEN + 1];
    char device[WEB_AUTH_DEVICE_LEN + 1]; /* empty if it could not be made */
} web_auth_tokens_t;

/* NULL when out of memory. An unreadable password record keeps everything locked. */
web_auth_handle_t web_auth_create(const web_auth_ops_t *ops);
web_auth_handle_t web_auth_create_default(void);
void web_auth_destroy(web_auth_handle_t auth);

/* False until the first password is set. True when the record cannot be read, so setup stays closed. */
bool web_auth_is_configured(web_auth_handle_t auth);
/*
 * Wrong passwords are counted per client, so one device that keeps guessing cannot lock out the owner. A device that
 * changes its address all the time is stopped by a limit that all clients share. A browser that signed in before shows
 * its device token and is not subject to the shared limit; the token stays valid until the password changes. The same
 * holds for a client with a valid session. Both are counted by their token, whatever their address.
 * Returns the remaining wait, 0 when attempts are allowed.
 */
uint32_t web_auth_retry_after_s(web_auth_handle_t auth, const web_auth_client_t *client);

/* On WEB_AUTH_OK these three write a new session token and a new device token. */
web_auth_result_t web_auth_setup(web_auth_handle_t auth, const char *password, web_auth_tokens_t *out);
web_auth_result_t web_auth_login(web_auth_handle_t auth, const web_auth_client_t *client, const char *password,
                                 web_auth_tokens_t *out);
/* Also signs out every other session. */
web_auth_result_t web_auth_change_password(web_auth_handle_t auth, const web_auth_client_t *client,
                                           const char *old_password, const char *new_password, web_auth_tokens_t *out);

bool web_auth_check(web_auth_handle_t auth, const char *token);
void web_auth_logout(web_auth_handle_t auth, const char *token);

#include "web_auth.h"

#include "config_service.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"

#include <string.h>

/* The hash runs in the HTTP task; this count keeps a login well under a second on ESP32-C6. */
#define WEB_AUTH_PBKDF2_ITERATIONS 3000

static int64_t port_now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static bool port_derive(const char *password, const uint8_t *salt, size_t salt_len, uint32_t iterations,
                        uint8_t out[WEB_AUTH_HASH_LEN])
{
    return mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, (const unsigned char *)password, strlen(password), salt,
                                         salt_len, iterations, WEB_AUTH_HASH_LEN, out) == 0;
}

static bool port_mac(const uint8_t *key, size_t key_len, const void *data, size_t len, uint8_t out[WEB_AUTH_MAC_LEN])
{
    return mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, key_len, (const unsigned char *)data, len,
                           out) == 0;
}

static bool port_load(web_auth_record_t *out, bool *found)
{
    size_t len = 0;
    if (config_service_load_web_auth(out, sizeof(*out), &len, found) != GATEWAY_STATUS_OK) {
        return false;
    }
    return !*found || len == sizeof(*out);
}

static bool port_save(const web_auth_record_t *record)
{
    return config_service_save_web_auth(record, sizeof(*record)) == GATEWAY_STATUS_OK;
}

web_auth_handle_t web_auth_create_default(void)
{
    static const web_auth_ops_t ops = {
        .iterations = WEB_AUTH_PBKDF2_ITERATIONS,
        .fill_random = esp_fill_random,
        .now_ms = port_now_ms,
        .derive = port_derive,
        .mac = port_mac,
        .load = port_load,
        .save = port_save,
    };
    return web_auth_create(&ops);
}

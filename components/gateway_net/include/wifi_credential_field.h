#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The Wi-Fi driver's SSID and password fields need no terminating zero when the value fills them completely. */
static inline void wifi_credential_to_field(uint8_t *field, size_t field_size, const char *value)
{
    const char *end = memchr(value, '\0', field_size);
    size_t len = end ? (size_t)(end - value) : field_size;
    memcpy(field, value, len);
    memset(field + len, 0, field_size - len);
}

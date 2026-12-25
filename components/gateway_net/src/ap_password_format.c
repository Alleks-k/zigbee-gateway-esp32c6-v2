#include "ap_password.h"

void ap_password_format(const uint8_t random[AP_PASSWORD_RANDOM_LEN], char out[AP_PASSWORD_GENERATED_LEN + 1])
{
    static const char alphabet[32 + 1] = "abcdefghijkmnpqrstuvwxyz23456789";
    char *pos = out;
    for (int i = 0; i < AP_PASSWORD_RANDOM_LEN; i++) {
        if (i > 0 && i % 4 == 0) {
            *pos++ = '-';
        }
        *pos++ = alphabet[random[i] % 32];
    }
    *pos = '\0';
}

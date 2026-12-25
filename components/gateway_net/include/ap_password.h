#pragma once

#include <stdint.h>

#define AP_PASSWORD_RANDOM_LEN 12
#define AP_PASSWORD_GENERATED_LEN 14
#define AP_PASSWORD_MAX_LEN 63

/*
 * Loads the fallback AP password, creating a random one on the first boot. Call it once, before Wi-Fi is initialized:
 * the random generator needs the SAR ADC, which it cannot share with a running radio.
 */
void ap_password_prepare(void);
const char *ap_password_get(void);

/* Pure helper: 60 random bits as xxxx-xxxx-xxxx, without the look-alikes l, o, 0 and 1. */
void ap_password_format(const uint8_t random[AP_PASSWORD_RANDOM_LEN], char out[AP_PASSWORD_GENERATED_LEN + 1]);

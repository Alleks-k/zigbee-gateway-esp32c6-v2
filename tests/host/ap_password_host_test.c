#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "ap_password.h"

int main(void)
{
    char out[AP_PASSWORD_GENERATED_LEN + 1];
    uint8_t random[AP_PASSWORD_RANDOM_LEN] = {0, 1, 2, 3, 28, 29, 30, 31, 32, 63, 224, 255};
    ap_password_format(random, out);
    assert(strcmp(out, "abcd-6789-a9a9") == 0);

    /* Every value of the 5 random bits gives its own character. */
    char seen[33] = {0};
    for (int value = 0; value < 32; value++) {
        memset(random, value, sizeof(random));
        ap_password_format(random, out);
        assert(strlen(out) == AP_PASSWORD_GENERATED_LEN && out[4] == '-' && out[9] == '-');
        assert(!strchr("lo01-", out[0]) && !strchr(seen, out[0]));
        seen[value] = out[0];
    }
    printf("Host tests passed: ap_password_host_test\n");
    return 0;
}

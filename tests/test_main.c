#include <stdio.h>

typedef struct {
    const char *name;
    int (*fn)(int *passed, int *failed);
} suite_entry_t;

int run_crypto_tests(int *passed, int *failed);
int run_hid_keymap_tests(int *passed, int *failed);
int run_proximity_tests(int *passed, int *failed);
int run_touch_tests(int *passed, int *failed);
int run_cli_protocol_tests(int *passed, int *failed);

int main(void)
{
    const suite_entry_t suites[] = {
        {"crypto", run_crypto_tests},
        {"hid_keymap", run_hid_keymap_tests},
        {"proximity", run_proximity_tests},
        {"touch", run_touch_tests},
        {"cli_protocol", run_cli_protocol_tests}
    };
    int total_passed = 0;
    int total_failed = 0;
    size_t i;

    for (i = 0; i < sizeof(suites) / sizeof(suites[0]); i++) {
        int s_pass = 0;
        int s_fail = 0;
        suites[i].fn(&s_pass, &s_fail);
        total_passed += s_pass;
        total_failed += s_fail;
        printf("[%-12s] passed=%d failed=%d\n", suites[i].name, s_pass, s_fail);
    }

    printf("TOTAL: passed=%d failed=%d\n", total_passed, total_failed);
    return (total_failed == 0 && total_passed > 0) ? 0 : 1;
}

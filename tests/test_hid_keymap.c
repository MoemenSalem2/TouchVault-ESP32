#include "tv_hid_keymap.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (cond) {                                                          \
            (*passed)++;                                                     \
        } else {                                                             \
            (*failed)++;                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                    \
    } while (0)

static bool is_zero_report(const tv_hid_kbd_report_t *r)
{
    static const tv_hid_kbd_report_t zeros = {0};
    return memcmp(r, &zeros, sizeof(*r)) == 0;
}

static void test_lock_sequences(int *passed, int *failed)
{
    tv_hid_kbd_report_t rep[2];

    CHECK(sizeof(tv_hid_kbd_report_t) == 8U);

    CHECK(tv_hid_build_lock_sequence(TV_OS_WINDOWS, rep) == TV_OK);
    CHECK(rep[0].modifiers == TV_HID_MOD_LGUI);
    CHECK(rep[0].reserved == 0x00U);
    CHECK(rep[0].keys[0] == 0x0FU);
    CHECK(rep[0].keys[1] == 0x00U && rep[0].keys[5] == 0x00U);
    CHECK(is_zero_report(&rep[1]));

    CHECK(tv_hid_build_lock_sequence(TV_OS_MACOS, rep) == TV_OK);
    CHECK(rep[0].modifiers == (TV_HID_MOD_LCTRL | TV_HID_MOD_LGUI));
    CHECK(rep[0].reserved == 0x00U);
    CHECK(rep[0].keys[0] == 0x14U);
    CHECK(rep[0].keys[1] == 0x00U);
    CHECK(is_zero_report(&rep[1]));

    CHECK(tv_hid_build_lock_sequence(TV_OS_LINUX, rep) == TV_OK);
    CHECK(rep[0].modifiers == TV_HID_MOD_LGUI);
    CHECK(rep[0].reserved == 0x00U);
    CHECK(rep[0].keys[0] == 0x0FU);
    CHECK(is_zero_report(&rep[1]));

    CHECK(tv_hid_build_lock_sequence((tv_os_t)99, rep) == TV_ERR_INVALID_ARG);
    CHECK(tv_hid_build_lock_sequence(TV_OS_WINDOWS, NULL) == TV_ERR_INVALID_ARG);
}

static void test_ascii_mapping_and_validation(int *passed, int *failed)
{
    uint8_t mod = 0;
    uint8_t kc = 0;
    uint16_t ch;
    uint8_t all_printable[98];
    size_t idx = 0;

    for (ch = 0x20U; ch <= 0x7EU; ch++) {
        uint8_t m = 0;
        uint8_t k = 0;
        CHECK(tv_hid_ascii_to_key((uint8_t)ch, &m, &k) == TV_OK);
        CHECK(k != 0U);
        CHECK((m == 0U) || (m == TV_HID_MOD_LSHIFT));
        all_printable[idx++] = (uint8_t)ch;
    }
    all_printable[idx++] = '\n';
    all_printable[idx++] = '\r';
    all_printable[idx++] = '\t';
    CHECK(tv_hid_validate_ascii_macro(all_printable, idx) == TV_OK);

    /* Uniqueness check across all 95 printable characters. */
    {
        uint8_t mods[95];
        uint8_t codes[95];
        size_t a, b;
        for (a = 0; a < 95U; a++) {
            tv_hid_ascii_to_key((uint8_t)(0x20U + a), &mods[a], &codes[a]);
        }
        for (a = 0; a < 95U; a++) {
            for (b = a + 1U; b < 95U; b++) {
                CHECK(!(mods[a] == mods[b] && codes[a] == codes[b]));
            }
        }
    }

    CHECK(tv_hid_ascii_to_key('a', &mod, &kc) == TV_OK && mod == 0U && kc == 0x04U);
    CHECK(tv_hid_ascii_to_key('Z', &mod, &kc) == TV_OK && mod == TV_HID_MOD_LSHIFT && kc == 0x1DU);
    CHECK(tv_hid_ascii_to_key('1', &mod, &kc) == TV_OK && mod == 0U && kc == 0x1EU);
    CHECK(tv_hid_ascii_to_key('0', &mod, &kc) == TV_OK && mod == 0U && kc == 0x27U);
    CHECK(tv_hid_ascii_to_key('!', &mod, &kc) == TV_OK && mod == TV_HID_MOD_LSHIFT && kc == 0x1EU);
    CHECK(tv_hid_ascii_to_key(' ', &mod, &kc) == TV_OK && mod == 0U && kc == 0x2CU);
    CHECK(tv_hid_ascii_to_key('\n', &mod, &kc) == TV_OK && mod == 0U && kc == 0x28U);
    CHECK(tv_hid_ascii_to_key('\r', &mod, &kc) == TV_OK && mod == 0U && kc == 0x28U);
    CHECK(tv_hid_ascii_to_key('\t', &mod, &kc) == TV_OK && mod == 0U && kc == 0x2BU);

    /* Non-ASCII and control bytes must be rejected. */
    CHECK(tv_hid_ascii_to_key(0x80U, &mod, &kc) == TV_ERR_UNSUPPORTED_CHAR);
    CHECK(tv_hid_ascii_to_key(0x01U, &mod, &kc) == TV_ERR_UNSUPPORTED_CHAR);
    CHECK(tv_hid_ascii_to_key(0x7FU, &mod, &kc) == TV_ERR_UNSUPPORTED_CHAR);

    {
        const uint8_t bad1[] = {'o', 'k', 0x80U};
        const uint8_t bad2[] = {0x01U, 'a'};
        CHECK(tv_hid_validate_ascii_macro(bad1, sizeof(bad1)) == TV_ERR_UNSUPPORTED_CHAR);
        CHECK(tv_hid_validate_ascii_macro(bad2, sizeof(bad2)) == TV_ERR_UNSUPPORTED_CHAR);
        CHECK(tv_hid_validate_ascii_macro(bad1, 0U) == TV_OK);
    }
}

static void test_string_reports_and_repeats(int *passed, int *failed)
{
    tv_hid_kbd_report_t reports[16];
    size_t count = 99U;
    const uint8_t rep_chars[] = {'a', 'a', '1', '1'};
    const uint8_t non_ascii[] = {'h', 'i', 0x80U};

    CHECK(tv_hid_build_string_reports(rep_chars, sizeof(rep_chars), false,
                                      reports, 16U, &count) == TV_OK);
    CHECK(count == 8U);
    /* Repeated identical chars must remain separated by zero release reports. */
    CHECK(reports[0].modifiers == 0U && reports[0].keys[0] == 0x04U);
    CHECK(is_zero_report(&reports[1]));
    CHECK(reports[2].modifiers == 0U && reports[2].keys[0] == 0x04U);
    CHECK(is_zero_report(&reports[3]));
    CHECK(reports[4].modifiers == 0U && reports[4].keys[0] == 0x1EU);
    CHECK(is_zero_report(&reports[5]));
    CHECK(reports[6].modifiers == 0U && reports[6].keys[0] == 0x1EU);
    CHECK(is_zero_report(&reports[7]));

    /* append_enter adds [Enter press, release] after the payload. */
    CHECK(tv_hid_build_string_reports(rep_chars, 2U, true, reports, 16U, &count) == TV_OK);
    CHECK(count == 6U);
    CHECK(reports[4].modifiers == 0U && reports[4].keys[0] == 0x28U);
    CHECK(is_zero_report(&reports[5]));

    /* Capacity too small by 1 report must fail. */
    CHECK(tv_hid_build_string_reports(rep_chars, 2U, true, reports, 5U, &count) == TV_ERR_BUF_TOO_SMALL);
    CHECK(tv_hid_build_string_reports(non_ascii, sizeof(non_ascii), false, reports, 16U, &count) == TV_ERR_UNSUPPORTED_CHAR);

    /* Empty string with append_enter emits only Enter press + release. */
    CHECK(tv_hid_build_string_reports(NULL, 0U, true, reports, 16U, &count) == TV_OK);
    CHECK(count == 2U);
    CHECK(reports[0].keys[0] == 0x28U);
    CHECK(is_zero_report(&reports[1]));

    CHECK(tv_hid_build_string_reports(NULL, 0U, false, reports, 0U, &count) == TV_OK);
    CHECK(count == 0U);
}

int run_hid_keymap_tests(int *passed, int *failed)
{
    test_lock_sequences(passed, failed);
    test_ascii_mapping_and_validation(passed, failed);
    test_string_reports_and_repeats(passed, failed);
    return (*failed == 0) ? 0 : 1;
}

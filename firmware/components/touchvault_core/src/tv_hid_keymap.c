#include "tv_hid_keymap.h"

#include <string.h>

_Static_assert(sizeof(tv_hid_kbd_report_t) == 8U, "tv_hid_kbd_report_t must be 8 bytes");

tv_err_t tv_hid_build_lock_sequence(tv_os_t os, tv_hid_kbd_report_t out_reports[2])
{
    if (out_reports == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    memset(out_reports, 0, 2U * sizeof(tv_hid_kbd_report_t));

    switch (os) {
    case TV_OS_WINDOWS:
        out_reports[0].modifiers = TV_HID_MOD_LGUI;
        out_reports[0].keys[0] = 0x0FU; /* 'l' */
        return TV_OK;
    case TV_OS_MACOS:
        out_reports[0].modifiers = (uint8_t)(TV_HID_MOD_LCTRL | TV_HID_MOD_LGUI);
        out_reports[0].keys[0] = 0x14U; /* 'q' */
        return TV_OK;
    case TV_OS_LINUX:
        out_reports[0].modifiers = TV_HID_MOD_LGUI;
        out_reports[0].keys[0] = 0x0FU; /* 'l' */
        return TV_OK;
    default:
        return TV_ERR_INVALID_ARG;
    }
}

tv_err_t tv_hid_ascii_to_key(uint8_t ch, uint8_t *out_mod, uint8_t *out_keycode)
{
    uint8_t mod = 0U;
    uint8_t kc = 0U;

    if (out_mod == NULL || out_keycode == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    if (ch >= (uint8_t)'a' && ch <= (uint8_t)'z') {
        kc = (uint8_t)(0x04U + (ch - (uint8_t)'a'));
    } else if (ch >= (uint8_t)'A' && ch <= (uint8_t)'Z') {
        mod = TV_HID_MOD_LSHIFT;
        kc = (uint8_t)(0x04U + (ch - (uint8_t)'A'));
    } else if (ch >= (uint8_t)'1' && ch <= (uint8_t)'9') {
        kc = (uint8_t)(0x1EU + (ch - (uint8_t)'1'));
    } else {
        switch (ch) {
        case '0': kc = 0x27U; break;
        case '\n':
        case '\r': kc = 0x28U; break;
        case '\t': kc = 0x2BU; break;
        case ' ':  kc = 0x2CU; break;
        case '!':  mod = TV_HID_MOD_LSHIFT; kc = 0x1EU; break;
        case '@':  mod = TV_HID_MOD_LSHIFT; kc = 0x1FU; break;
        case '#':  mod = TV_HID_MOD_LSHIFT; kc = 0x20U; break;
        case '$':  mod = TV_HID_MOD_LSHIFT; kc = 0x21U; break;
        case '%':  mod = TV_HID_MOD_LSHIFT; kc = 0x22U; break;
        case '^':  mod = TV_HID_MOD_LSHIFT; kc = 0x23U; break;
        case '&':  mod = TV_HID_MOD_LSHIFT; kc = 0x24U; break;
        case '*':  mod = TV_HID_MOD_LSHIFT; kc = 0x25U; break;
        case '(':  mod = TV_HID_MOD_LSHIFT; kc = 0x26U; break;
        case ')':  mod = TV_HID_MOD_LSHIFT; kc = 0x27U; break;
        case '-':  kc = 0x2DU; break;
        case '_':  mod = TV_HID_MOD_LSHIFT; kc = 0x2DU; break;
        case '=':  kc = 0x2EU; break;
        case '+':  mod = TV_HID_MOD_LSHIFT; kc = 0x2EU; break;
        case '[':  kc = 0x2FU; break;
        case '{':  mod = TV_HID_MOD_LSHIFT; kc = 0x2FU; break;
        case ']':  kc = 0x30U; break;
        case '}':  mod = TV_HID_MOD_LSHIFT; kc = 0x30U; break;
        case '\\': kc = 0x31U; break;
        case '|':  mod = TV_HID_MOD_LSHIFT; kc = 0x31U; break;
        case ';':  kc = 0x33U; break;
        case ':':  mod = TV_HID_MOD_LSHIFT; kc = 0x33U; break;
        case '\'': kc = 0x34U; break;
        case '"':  mod = TV_HID_MOD_LSHIFT; kc = 0x34U; break;
        case '`':  kc = 0x35U; break;
        case '~':  mod = TV_HID_MOD_LSHIFT; kc = 0x35U; break;
        case ',':  kc = 0x36U; break;
        case '<':  mod = TV_HID_MOD_LSHIFT; kc = 0x36U; break;
        case '.':  kc = 0x37U; break;
        case '>':  mod = TV_HID_MOD_LSHIFT; kc = 0x37U; break;
        case '/':  kc = 0x38U; break;
        case '?':  mod = TV_HID_MOD_LSHIFT; kc = 0x38U; break;
        default:
            return TV_ERR_UNSUPPORTED_CHAR;
        }
    }

    *out_mod = mod;
    *out_keycode = kc;
    return TV_OK;
}

tv_err_t tv_hid_validate_ascii_macro(const uint8_t *text, size_t len)
{
    size_t i;

    if (text == NULL && len > 0U) {
        return TV_ERR_INVALID_ARG;
    }
    for (i = 0U; i < len; i++) {
        uint8_t mod;
        uint8_t kc;
        tv_err_t rc = tv_hid_ascii_to_key(text[i], &mod, &kc);
        if (rc != TV_OK) {
            return rc;
        }
    }
    return TV_OK;
}

tv_err_t tv_hid_build_string_reports(
    const uint8_t *text, size_t len, bool append_enter,
    tv_hid_kbd_report_t *out_reports, size_t cap, size_t *out_count)
{
    size_t needed;
    size_t i;
    size_t idx = 0U;
    tv_err_t rc;

    if (out_count == NULL || (text == NULL && len > 0U) ||
        (out_reports == NULL && cap > 0U)) {
        return TV_ERR_INVALID_ARG;
    }

    rc = tv_hid_validate_ascii_macro(text, len);
    if (rc != TV_OK) {
        return rc;
    }

    needed = (len + (append_enter ? 1U : 0U)) * 2U;
    *out_count = needed;
    if (cap < needed) {
        return TV_ERR_BUF_TOO_SMALL;
    }

    if (needed > 0U) {
        memset(out_reports, 0, needed * sizeof(tv_hid_kbd_report_t));
    }

    for (i = 0U; i < len; i++) {
        uint8_t mod = 0U;
        uint8_t kc = 0U;
        (void)tv_hid_ascii_to_key(text[i], &mod, &kc);
        out_reports[idx].modifiers = mod;
        out_reports[idx].keys[0] = kc;
        idx += 2U; /* Leave the following report zeroed as the key release. */
    }

    if (append_enter) {
        out_reports[idx].keys[0] = 0x28U;
    }

    return TV_OK;
}

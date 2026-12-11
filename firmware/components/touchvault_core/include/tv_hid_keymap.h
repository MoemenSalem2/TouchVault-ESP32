#ifndef TV_HID_KEYMAP_H
#define TV_HID_KEYMAP_H

#include "tv_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TV_HID_MOD_LCTRL  0x01U
#define TV_HID_MOD_LSHIFT 0x02U
#define TV_HID_MOD_LALT   0x04U
#define TV_HID_MOD_LGUI   0x08U

typedef struct {
    uint8_t modifiers;
    uint8_t reserved;
    uint8_t keys[6];
} tv_hid_kbd_report_t;

tv_err_t tv_hid_build_lock_sequence(tv_os_t os, tv_hid_kbd_report_t out_reports[2]);
tv_err_t tv_hid_ascii_to_key(uint8_t ch, uint8_t *out_mod, uint8_t *out_keycode);
tv_err_t tv_hid_validate_ascii_macro(const uint8_t *text, size_t len);
tv_err_t tv_hid_build_string_reports(
    const uint8_t *text, size_t len, bool append_enter,
    tv_hid_kbd_report_t *out_reports, size_t cap, size_t *out_count);

#ifdef __cplusplus
}
#endif

#endif

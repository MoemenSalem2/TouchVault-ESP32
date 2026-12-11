#ifndef BLE_HID_SERVICE_H
#define BLE_HID_SERVICE_H

#include "tv_hid_keymap.h"
#include "tv_types.h"

#ifdef __cplusplus
extern "C" {
#endif

struct ble_gap_event;

int ble_hid_service_init(void);
void ble_hid_on_gap_event(const struct ble_gap_event *event);
void ble_hid_set_conn_handle(uint16_t conn_handle);
uint16_t ble_hid_get_conn_handle(void);

bool ble_hid_is_connected(void);
bool ble_hid_is_encrypted(void);
bool ble_hid_is_ready(void);

tv_err_t ble_hid_send_report(const tv_hid_kbd_report_t *report);
tv_err_t ble_hid_send_lock_sequence(tv_os_t os);
tv_err_t ble_hid_send_string(const uint8_t *text, size_t len, bool append_enter);

#ifdef __cplusplus
}
#endif

#endif

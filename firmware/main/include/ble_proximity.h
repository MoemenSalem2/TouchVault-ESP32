#ifndef BLE_PROXIMITY_H
#define BLE_PROXIMITY_H

#include "esp_err.h"
#include "tv_cli_protocol.h"
#include "tv_proximity.h"
#include "tv_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*ble_prox_lock_cb_t)(void);

esp_err_t ble_proximity_init(const tv_device_config_t *cfg, ble_prox_lock_cb_t on_lock_cb);
tv_err_t ble_proximity_update_config(const tv_device_config_t *cfg);
void ble_proximity_reset(void);
void ble_proximity_tick(uint64_t now_ms);
void ble_proximity_get_status(
    bool *out_connected,
    tv_prox_state_t *out_state,
    int8_t *out_rssi,
    uint32_t *out_lock_count);
bool ble_proximity_is_peer_near(void);
tv_err_t ble_proximity_scan(
    tv_cli_scan_peer_t *out_peers,
    size_t max_peers,
    size_t *out_count,
    uint32_t duration_ms);
tv_err_t ble_proximity_list_bonds(
    tv_cli_bond_peer_t *out_bonds,
    size_t max_bonds,
    size_t *out_count);
tv_err_t ble_proximity_start_phone_pair(uint32_t duration_ms);
tv_err_t ble_proximity_clear_bonds(void);

#ifdef __cplusplus
}
#endif

#endif

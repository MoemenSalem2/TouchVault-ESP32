#ifndef TV_CLI_PROTOCOL_H
#define TV_CLI_PROTOCOL_H

#include "tv_proximity.h"
#include "tv_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TV_CLI_CMD_NONE = 0,
    TV_CLI_CMD_PING,
    TV_CLI_CMD_STATUS,
    TV_CLI_CMD_GET_CONFIG,
    TV_CLI_CMD_SET_OS,
    TV_CLI_CMD_SET_PROX,
    TV_CLI_CMD_SET_TOUCH,
    TV_CLI_CMD_VAULT_INIT,
    TV_CLI_CMD_VAULT_UNLOCK,
    TV_CLI_CMD_VAULT_LOCK,
    TV_CLI_CMD_MACRO_LIST,
    TV_CLI_CMD_MACRO_SET,
    TV_CLI_CMD_MACRO_DEL,
    TV_CLI_CMD_MACRO_INJECT,
    TV_CLI_CMD_BLE_STATUS,
    TV_CLI_CMD_BLE_SCAN,
    TV_CLI_CMD_BLE_BONDS,
    TV_CLI_CMD_BLE_PAIR_PHONE,
    TV_CLI_CMD_PROX_SET_PEER,
    TV_CLI_CMD_PROX_CLEAR_PEER,
    TV_CLI_CMD_BLE_CLEAR_BONDS,
    TV_CLI_CMD_SET_PROX_GATE,
    TV_CLI_CMD_FACTORY_RESET,
    TV_CLI_CMD_REBOOT
} tv_cli_cmd_id_t;

typedef struct {
    tv_cli_cmd_id_t id;
    tv_os_t os;
    tv_prox_config_t prox;
    tv_touch_config_t touch;
    uint8_t slot;
    uint8_t trigger;
    uint8_t append_enter;
    uint8_t addr_type;
    uint8_t peer_addr[6];
    uint8_t force;
    uint8_t prox_gate_unlock;
    char label[TV_MACRO_LABEL_MAX + 1];
    char pin[TV_PIN_MAX_LEN + 1];
    uint8_t secret[TV_MACRO_SECRET_MAX];
    size_t secret_len;
} tv_cli_cmd_t;

typedef struct {
    bool vault_initialized;
    bool vault_unlocked;
    tv_os_t target_os;
    bool ble_hid_connected;
    bool ble_hid_encrypted;
    bool ble_prox_connected;
    tv_prox_state_t prox_state;
    int8_t rssi_dbm;
    uint16_t touch_raw;
    uint16_t touch_baseline;
    bool touch_pressed;
    bool presence_active;
    uint8_t macro_count;
    uint32_t lock_count;
} tv_cli_status_t;

typedef struct {
    uint8_t addr_type;
    uint8_t addr[6];
    int8_t rssi;
    char name[32];
} tv_cli_scan_peer_t;

typedef struct {
    uint8_t addr_type;
    uint8_t addr[6];
    bool irk_present;
    bool is_hid_host;
} tv_cli_bond_peer_t;

tv_err_t tv_cli_parse_line(const char *line, tv_cli_cmd_t *out_cmd);
const char *tv_cli_cmd_name(tv_cli_cmd_id_t id);
tv_err_t tv_cli_format_error(tv_cli_cmd_id_t id, const char *err_code, const char *msg, char *out, size_t cap);
tv_err_t tv_cli_format_ok_simple(tv_cli_cmd_id_t id, char *out, size_t cap);
tv_err_t tv_cli_format_ping(char *out, size_t cap);
tv_err_t tv_cli_format_status(const tv_cli_status_t *st, char *out, size_t cap);
tv_err_t tv_cli_format_config(const tv_device_config_t *cfg, bool vault_init, bool vault_unlocked, char *out, size_t cap);
tv_err_t tv_cli_format_macro_list(const tv_macro_vault_t *vault, char *out, size_t cap);
tv_err_t tv_cli_format_ble_status(const tv_cli_status_t *st, const tv_device_config_t *cfg, char *out, size_t cap);
tv_err_t tv_cli_format_ble_scan(const tv_cli_scan_peer_t *peers, size_t count, char *out, size_t cap);
tv_err_t tv_cli_format_ble_bonds(const tv_cli_bond_peer_t *bonds, size_t count, char *out, size_t cap);

#ifdef __cplusplus
}
#endif

#endif

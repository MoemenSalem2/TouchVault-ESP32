#include "serial_cli.h"

#include "ble_hid_service.h"
#include "ble_proximity.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "nvs_vault.h"
#include "touch_driver.h"
#include "tv_cli_protocol.h"
#include "tv_crypto.h"

#include <string.h>

#define TV_UART_PORT        UART_NUM_0
#define TV_UART_BAUD        115200
#define TV_UART_RX_BUF      1024
#define TV_CLI_LINE_CAP     516U
#define TV_CLI_JSON_CAP     4096U
#define TV_BLE_SCAN_MAX     16U
#define TV_BLE_BONDS_MAX    8U
#define TV_BLE_SCAN_MS      3000U
#define TV_BLE_PAIR_MS      60000U

static const char *TAG = "tv_cli";

static tv_app_state_t *s_app_state = NULL;
static char s_json_out[TV_CLI_JSON_CAP];
static tv_cli_scan_peer_t s_scan_peers[TV_BLE_SCAN_MAX];
static tv_cli_bond_peer_t s_bond_peers[TV_BLE_BONDS_MAX];

static uint64_t now_millis(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000LL);
}

static void uart_send_json(const char *json)
{
    if (json != NULL && json[0] != '\0') {
        uart_write_bytes(TV_UART_PORT, json, strlen(json));
    }
}

static uint8_t count_active_macros(const tv_macro_vault_t *vault)
{
    uint8_t count = 0U;
    size_t i;

    for (i = 0U; i < TV_MAX_MACROS; i++) {
        if (vault->slots[i].active != 0U) {
            count++;
        }
    }
    return count;
}

static void build_status_snapshot(tv_app_state_t *st, tv_cli_status_t *out_st)
{
    uint64_t now_ms = now_millis();

    memset(out_st, 0, sizeof(*out_st));
    out_st->vault_initialized = nvs_vault_has_vault();
    out_st->vault_unlocked = st->vault_unlocked;
    out_st->target_os = st->cfg.target_os;
    out_st->ble_hid_connected = ble_hid_is_connected();
    out_st->ble_hid_encrypted = ble_hid_is_encrypted();
    ble_proximity_get_status(
        &out_st->ble_prox_connected,
        &out_st->prox_state,
        &out_st->rssi_dbm,
        &out_st->lock_count);
    touch_driver_get_telemetry(
        &out_st->touch_raw,
        &out_st->touch_baseline,
        &out_st->touch_pressed,
        &out_st->presence_active,
        now_ms);
    out_st->macro_count = st->vault_unlocked ? count_active_macros(&st->vault) : 0U;
}

void serial_cli_vault_lock(tv_app_state_t *state)
{
    if (state == NULL) {
        return;
    }
    tv_crypto_zeroize(&state->vault, sizeof(state->vault));
    tv_crypto_zeroize(state->active_pin, sizeof(state->active_pin));
    state->active_pin_len = 0U;
    state->vault_unlocked = false;
    touch_driver_clear_presence();
}

static void handle_command(tv_app_state_t *st, const char *line)
{
    tv_cli_cmd_t cmd;
    tv_err_t parse_rc;
    tv_err_t fmt_rc = TV_OK;
    bool reboot_after = false;

    parse_rc = tv_cli_parse_line(line, &cmd);
    if (parse_rc != TV_OK) {
        const char *err_code = (parse_rc == TV_ERR_UNSUPPORTED_CHAR)
            ? "unsupported_char"
            : (parse_rc == TV_ERR_INVALID_ARG ? "invalid_arg" : "parse_error");
        tv_cli_format_error(cmd.id, err_code, "Invalid command or arguments", s_json_out, sizeof(s_json_out));
        uart_send_json(s_json_out);
        tv_crypto_zeroize(&cmd, sizeof(cmd));
        return;
    }

    switch (cmd.id) {
    case TV_CLI_CMD_PING:
        fmt_rc = tv_cli_format_ping(s_json_out, sizeof(s_json_out));
        break;

    case TV_CLI_CMD_STATUS: {
        tv_cli_status_t status;
        xSemaphoreTake(st->lock, portMAX_DELAY);
        build_status_snapshot(st, &status);
        xSemaphoreGive(st->lock);
        fmt_rc = tv_cli_format_status(&status, s_json_out, sizeof(s_json_out));
        break;
    }

    case TV_CLI_CMD_GET_CONFIG: {
        tv_device_config_t cfg_copy;
        bool vault_init;
        bool vault_unlocked;

        xSemaphoreTake(st->lock, portMAX_DELAY);
        cfg_copy = st->cfg;
        vault_init = nvs_vault_has_vault();
        vault_unlocked = st->vault_unlocked;
        xSemaphoreGive(st->lock);
        fmt_rc = tv_cli_format_config(&cfg_copy, vault_init, vault_unlocked, s_json_out, sizeof(s_json_out));
        break;
    }

    case TV_CLI_CMD_SET_OS:
        xSemaphoreTake(st->lock, portMAX_DELAY);
        st->cfg.target_os = cmd.os;
        if (nvs_vault_save_config(&st->cfg) == TV_OK) {
            fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "nvs_error", "Failed to save config", s_json_out, sizeof(s_json_out));
        }
        xSemaphoreGive(st->lock);
        break;

    case TV_CLI_CMD_SET_PROX_GATE:
        xSemaphoreTake(st->lock, portMAX_DELAY);
        st->cfg.prox_gate_unlock = cmd.prox_gate_unlock;
        if (nvs_vault_save_config(&st->cfg) == TV_OK) {
            fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "nvs_error", "Failed to save config", s_json_out, sizeof(s_json_out));
        }
        xSemaphoreGive(st->lock);
        break;

    case TV_CLI_CMD_SET_PROX: {
        tv_device_config_t cfg_copy;
        tv_err_t rc;

        xSemaphoreTake(st->lock, portMAX_DELAY);
        st->cfg.prox = cmd.prox;
        rc = nvs_vault_save_config(&st->cfg);
        cfg_copy = st->cfg;
        xSemaphoreGive(st->lock);

        if (rc == TV_OK && ble_proximity_update_config(&cfg_copy) == TV_OK) {
            fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "config_error", "Failed to apply proximity config", s_json_out, sizeof(s_json_out));
        }
        break;
    }

    case TV_CLI_CMD_SET_TOUCH: {
        tv_err_t rc;

        xSemaphoreTake(st->lock, portMAX_DELAY);
        st->cfg.touch = cmd.touch;
        rc = touch_driver_reconfigure(&st->cfg.touch);
        if (rc == TV_OK) {
            rc = nvs_vault_save_config(&st->cfg);
        }
        xSemaphoreGive(st->lock);

        if (rc == TV_OK) {
            fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "config_error", "Failed to apply touch config", s_json_out, sizeof(s_json_out));
        }
        break;
    }

    case TV_CLI_CMD_VAULT_INIT: {
        tv_macro_vault_t empty_vault;
        tv_err_t rc;
        size_t pin_len = strlen(cmd.pin);

        xSemaphoreTake(st->lock, portMAX_DELAY);
        if (nvs_vault_has_vault() && cmd.force == 0U) {
            xSemaphoreGive(st->lock);
            fmt_rc = tv_cli_format_error(cmd.id, "invalid_arg", "Vault already initialized; pass FORCE", s_json_out, sizeof(s_json_out));
            break;
        }
        tv_macro_vault_init_empty(&empty_vault);
        rc = nvs_vault_save_vault(cmd.pin, pin_len, TV_KDF_DEFAULT_ITERS, &empty_vault);
        if (rc == TV_OK) {
            st->vault = empty_vault;
            memcpy(st->active_pin, cmd.pin, pin_len + 1U);
            st->active_pin_len = pin_len;
            st->vault_unlocked = true;
            st->unlock_fail_count = 0U;
            st->unlock_lockout_until_ms = 0ULL;
            fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "crypto_fail", "Failed to initialize vault", s_json_out, sizeof(s_json_out));
        }
        xSemaphoreGive(st->lock);
        tv_crypto_zeroize(&empty_vault, sizeof(empty_vault));
        break;
    }

    case TV_CLI_CMD_VAULT_UNLOCK: {
        tv_macro_vault_t loaded_vault;
        uint64_t now_ms = now_millis();
        size_t pin_len = strlen(cmd.pin);
        tv_err_t rc;

        tv_macro_vault_init_empty(&loaded_vault);
        xSemaphoreTake(st->lock, portMAX_DELAY);

        if (st->unlock_fail_count >= TV_UNLOCK_MAX_FAILS) {
            if (now_ms < st->unlock_lockout_until_ms) {
                xSemaphoreGive(st->lock);
                fmt_rc = tv_cli_format_error(cmd.id, "rate_limited", "Too many failed attempts; wait before retry", s_json_out, sizeof(s_json_out));
                break;
            }
            st->unlock_fail_count = 0U;
        }

        if (!nvs_vault_has_vault()) {
            xSemaphoreGive(st->lock);
            fmt_rc = tv_cli_format_error(cmd.id, "not_found", "Vault is not initialized", s_json_out, sizeof(s_json_out));
            break;
        }

        rc = nvs_vault_load_vault(cmd.pin, pin_len, &loaded_vault);
        if (rc == TV_OK) {
            st->vault = loaded_vault;
            memcpy(st->active_pin, cmd.pin, pin_len + 1U);
            st->active_pin_len = pin_len;
            st->vault_unlocked = true;
            st->unlock_fail_count = 0U;
            st->unlock_lockout_until_ms = 0ULL;
            fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        } else if (rc == TV_ERR_AUTH_FAILED) {
            st->unlock_fail_count++;
            if (st->unlock_fail_count >= TV_UNLOCK_MAX_FAILS) {
                st->unlock_lockout_until_ms = now_ms + TV_UNLOCK_LOCKOUT_MS;
                fmt_rc = tv_cli_format_error(cmd.id, "rate_limited", "PIN failed; 30s lockout active", s_json_out, sizeof(s_json_out));
            } else {
                fmt_rc = tv_cli_format_error(cmd.id, "auth_failed", "Invalid PIN", s_json_out, sizeof(s_json_out));
            }
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "corrupt_data", "Vault data unreadable", s_json_out, sizeof(s_json_out));
        }

        xSemaphoreGive(st->lock);
        tv_crypto_zeroize(&loaded_vault, sizeof(loaded_vault));
        break;
    }

    case TV_CLI_CMD_VAULT_LOCK:
        xSemaphoreTake(st->lock, portMAX_DELAY);
        serial_cli_vault_lock(st);
        xSemaphoreGive(st->lock);
        fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        break;

    case TV_CLI_CMD_MACRO_LIST:
        xSemaphoreTake(st->lock, portMAX_DELAY);
        if (!st->vault_unlocked) {
            fmt_rc = tv_cli_format_error(cmd.id, "vault_locked", "Unlock vault first", s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_macro_list(&st->vault, s_json_out, sizeof(s_json_out));
        }
        xSemaphoreGive(st->lock);
        break;

    case TV_CLI_CMD_MACRO_SET:
        xSemaphoreTake(st->lock, portMAX_DELAY);
        if (!st->vault_unlocked) {
            fmt_rc = tv_cli_format_error(cmd.id, "vault_locked", "Unlock vault first", s_json_out, sizeof(s_json_out));
        } else {
            tv_macro_slot_t prev = st->vault.slots[cmd.slot];
            tv_macro_slot_t *dst = &st->vault.slots[cmd.slot];

            tv_crypto_zeroize(dst, sizeof(*dst));
            dst->active = 1U;
            dst->trigger = cmd.trigger;
            dst->append_enter = cmd.append_enter;
            dst->secret_len = (uint8_t)cmd.secret_len;
            memcpy(dst->label, cmd.label, sizeof(dst->label));
            memcpy(dst->secret, cmd.secret, cmd.secret_len);

            if (nvs_vault_save_vault(st->active_pin, st->active_pin_len, TV_KDF_DEFAULT_ITERS, &st->vault) == TV_OK) {
                fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
            } else {
                *dst = prev;
                fmt_rc = tv_cli_format_error(cmd.id, "crypto_fail", "Failed to save vault", s_json_out, sizeof(s_json_out));
            }
            tv_crypto_zeroize(&prev, sizeof(prev));
        }
        xSemaphoreGive(st->lock);
        break;

    case TV_CLI_CMD_MACRO_DEL:
        xSemaphoreTake(st->lock, portMAX_DELAY);
        if (!st->vault_unlocked) {
            fmt_rc = tv_cli_format_error(cmd.id, "vault_locked", "Unlock vault first", s_json_out, sizeof(s_json_out));
        } else {
            tv_macro_slot_t prev = st->vault.slots[cmd.slot];
            tv_crypto_zeroize(&st->vault.slots[cmd.slot], sizeof(tv_macro_slot_t));
            if (nvs_vault_save_vault(st->active_pin, st->active_pin_len, TV_KDF_DEFAULT_ITERS, &st->vault) == TV_OK) {
                fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
            } else {
                st->vault.slots[cmd.slot] = prev;
                fmt_rc = tv_cli_format_error(cmd.id, "crypto_fail", "Failed to save vault", s_json_out, sizeof(s_json_out));
            }
            tv_crypto_zeroize(&prev, sizeof(prev));
        }
        xSemaphoreGive(st->lock);
        break;

    case TV_CLI_CMD_MACRO_INJECT: {
        uint8_t secret_copy[TV_MACRO_SECRET_MAX];
        size_t secret_len = 0U;
        bool append_enter = false;
        bool active = false;
        bool unlocked = false;
        bool prox_gate = false;
        uint64_t now_ms = now_millis();

        xSemaphoreTake(st->lock, portMAX_DELAY);
        unlocked = st->vault_unlocked;
        prox_gate = (st->cfg.prox_gate_unlock != 0U);
        if (unlocked && st->vault.slots[cmd.slot].active != 0U) {
            active = true;
            secret_len = st->vault.slots[cmd.slot].secret_len;
            append_enter = (st->vault.slots[cmd.slot].append_enter != 0U);
            memcpy(secret_copy, st->vault.slots[cmd.slot].secret, secret_len);
        }
        xSemaphoreGive(st->lock);

        if (!unlocked) {
            fmt_rc = tv_cli_format_error(cmd.id, "vault_locked", "Unlock vault first", s_json_out, sizeof(s_json_out));
        } else if (prox_gate && !ble_proximity_is_peer_near()) {
            fmt_rc = tv_cli_format_error(cmd.id, "prox_not_near", "Phone must be near to inject macro", s_json_out, sizeof(s_json_out));
        } else if (!ble_hid_is_ready()) {
            fmt_rc = tv_cli_format_error(cmd.id, "hid_not_ready", "BLE HID not connected, encrypted, or subscribed", s_json_out, sizeof(s_json_out));
        } else if (!touch_driver_has_presence(now_ms)) {
            fmt_rc = tv_cli_format_error(cmd.id, "touch_presence_required", "Touch pad confirmation required", s_json_out, sizeof(s_json_out));
        } else if (!active || secret_len == 0U) {
            fmt_rc = tv_cli_format_error(cmd.id, "not_found", "Macro slot is empty", s_json_out, sizeof(s_json_out));
        } else if (ble_hid_send_string(secret_copy, secret_len, append_enter) == TV_OK) {
            touch_driver_clear_presence();
            fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "hid_not_ready", "BLE HID report send failed", s_json_out, sizeof(s_json_out));
        }
        tv_crypto_zeroize(secret_copy, sizeof(secret_copy));
        break;
    }

    case TV_CLI_CMD_BLE_STATUS: {
        tv_cli_status_t status;
        tv_device_config_t cfg_copy;

        xSemaphoreTake(st->lock, portMAX_DELAY);
        build_status_snapshot(st, &status);
        cfg_copy = st->cfg;
        xSemaphoreGive(st->lock);
        fmt_rc = tv_cli_format_ble_status(&status, &cfg_copy, s_json_out, sizeof(s_json_out));
        break;
    }

    case TV_CLI_CMD_BLE_SCAN: {
        size_t count = 0U;
        tv_err_t rc = ble_proximity_scan(s_scan_peers, TV_BLE_SCAN_MAX, &count, TV_BLE_SCAN_MS);
        if (rc == TV_OK) {
            fmt_rc = tv_cli_format_ble_scan(s_scan_peers, count, s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "ble_error", "BLE scan failed", s_json_out, sizeof(s_json_out));
        }
        break;
    }

    case TV_CLI_CMD_BLE_BONDS: {
        size_t count = 0U;
        tv_err_t rc = ble_proximity_list_bonds(s_bond_peers, TV_BLE_BONDS_MAX, &count);
        if (rc == TV_OK) {
            fmt_rc = tv_cli_format_ble_bonds(s_bond_peers, count, s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "ble_error", "Failed to list BLE bonds", s_json_out, sizeof(s_json_out));
        }
        break;
    }

    case TV_CLI_CMD_BLE_PAIR_PHONE:
        if (ble_proximity_start_phone_pair(TV_BLE_PAIR_MS) == TV_OK) {
            fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "ble_error", "BLE stack not ready", s_json_out, sizeof(s_json_out));
        }
        break;

    case TV_CLI_CMD_PROX_SET_PEER: {
        tv_device_config_t cfg_copy;
        tv_err_t rc;

        xSemaphoreTake(st->lock, portMAX_DELAY);
        st->cfg.prox_peer_set = 1U;
        st->cfg.prox_peer_addr_type = cmd.addr_type;
        memcpy(st->cfg.prox_peer_addr, cmd.peer_addr, 6);
        rc = nvs_vault_save_config(&st->cfg);
        cfg_copy = st->cfg;
        xSemaphoreGive(st->lock);

        if (rc == TV_OK && ble_proximity_update_config(&cfg_copy) == TV_OK) {
            fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "config_error", "Failed to set proximity peer", s_json_out, sizeof(s_json_out));
        }
        break;
    }

    case TV_CLI_CMD_PROX_CLEAR_PEER: {
        tv_device_config_t cfg_copy;
        tv_err_t rc;

        xSemaphoreTake(st->lock, portMAX_DELAY);
        st->cfg.prox_peer_set = 0U;
        st->cfg.prox_peer_addr_type = 0U;
        memset(st->cfg.prox_peer_addr, 0, sizeof(st->cfg.prox_peer_addr));
        rc = nvs_vault_save_config(&st->cfg);
        cfg_copy = st->cfg;
        xSemaphoreGive(st->lock);

        if (rc == TV_OK) {
            ble_proximity_update_config(&cfg_copy);
            ble_proximity_reset();
            fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "config_error", "Failed to clear proximity peer", s_json_out, sizeof(s_json_out));
        }
        break;
    }

    case TV_CLI_CMD_BLE_CLEAR_BONDS:
        if (ble_proximity_clear_bonds() == TV_OK) {
            fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        } else {
            fmt_rc = tv_cli_format_error(cmd.id, "ble_error", "Failed to clear bonds", s_json_out, sizeof(s_json_out));
        }
        break;

    case TV_CLI_CMD_FACTORY_RESET: {
        tv_device_config_t cfg_copy;

        xSemaphoreTake(st->lock, portMAX_DELAY);
        serial_cli_vault_lock(st);
        st->unlock_fail_count = 0U;
        st->unlock_lockout_until_ms = 0ULL;
        nvs_vault_factory_reset();
        ble_proximity_clear_bonds();
        tv_device_config_init_defaults(&st->cfg);
        nvs_vault_save_config(&st->cfg);
        touch_driver_reconfigure(&st->cfg.touch);
        cfg_copy = st->cfg;
        xSemaphoreGive(st->lock);

        ble_proximity_update_config(&cfg_copy);
        ble_proximity_reset();
        fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        break;
    }

    case TV_CLI_CMD_REBOOT:
        fmt_rc = tv_cli_format_ok_simple(cmd.id, s_json_out, sizeof(s_json_out));
        reboot_after = (fmt_rc == TV_OK);
        break;

    default:
        fmt_rc = tv_cli_format_error(cmd.id, "parse_error", "Unsupported command", s_json_out, sizeof(s_json_out));
        break;
    }

    if (fmt_rc != TV_OK) {
        tv_cli_format_error(cmd.id, "format_error", "Response buffer overflow", s_json_out, sizeof(s_json_out));
    }
    uart_send_json(s_json_out);
    tv_crypto_zeroize(&cmd, sizeof(cmd));

    if (reboot_after) {
        uart_wait_tx_done(TV_UART_PORT, pdMS_TO_TICKS(100));
        vTaskDelay(pdMS_TO_TICKS(50));
        esp_restart();
    }
}

static void serial_cli_task(void *param)
{
    tv_app_state_t *st = (tv_app_state_t *)param;
    char line_buf[TV_CLI_LINE_CAP];
    size_t line_pos = 0U;
    bool overflow = false;
    uint8_t rx_chunk[64];

    for (;;) {
        int n = uart_read_bytes(TV_UART_PORT, rx_chunk, sizeof(rx_chunk), pdMS_TO_TICKS(50));
        int i;

        for (i = 0; i < n; i++) {
            char ch = (char)rx_chunk[i];

            if (ch == '\r') {
                continue;
            }
            if (ch == '\n') {
                if (overflow) {
                    tv_cli_format_error(
                        TV_CLI_CMD_NONE, "parse_error", "Line exceeds 512 bytes", s_json_out, sizeof(s_json_out));
                    uart_send_json(s_json_out);
                } else if (line_pos > 0U) {
                    line_buf[line_pos] = '\0';
                    handle_command(st, line_buf);
                }
                tv_crypto_zeroize(line_buf, sizeof(line_buf));
                line_pos = 0U;
                overflow = false;
            } else if (!overflow) {
                if (line_pos + 1U < sizeof(line_buf)) {
                    line_buf[line_pos++] = ch;
                } else {
                    overflow = true;
                }
            }
        }
    }
}

esp_err_t serial_cli_init(tv_app_state_t *state)
{
    uart_config_t uart_cfg = {
        .baud_rate = TV_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err;

    if (state == NULL || state->lock == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    s_app_state = state;
    err = uart_param_config(TV_UART_PORT, &uart_cfg);
    if (err != ESP_OK) {
        return err;
    }
    err = uart_driver_install(TV_UART_PORT, TV_UART_RX_BUF, 0, 0, NULL, 0);
    if (err != ESP_OK) {
        return err;
    }

    if (xTaskCreate(serial_cli_task, "tv_cli", 12288, s_app_state, 5, NULL) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create CLI task");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

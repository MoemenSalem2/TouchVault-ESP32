#include "tv_cli_protocol.h"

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

static void test_parse_all_20_commands(int *passed, int *failed)
{
    tv_cli_cmd_t cmd;

    CHECK(tv_cli_parse_line("PING\r\n", &cmd) == TV_OK && cmd.id == TV_CLI_CMD_PING);
    CHECK(tv_cli_parse_line("  STATUS \n", &cmd) == TV_OK && cmd.id == TV_CLI_CMD_STATUS);
    CHECK(tv_cli_parse_line("GET_CONFIG", &cmd) == TV_OK && cmd.id == TV_CLI_CMD_GET_CONFIG);

    CHECK(tv_cli_parse_line("SET_OS windows", &cmd) == TV_OK &&
          cmd.id == TV_CLI_CMD_SET_OS && cmd.os == TV_OS_WINDOWS);
    CHECK(tv_cli_parse_line("SET_OS macos", &cmd) == TV_OK &&
          cmd.id == TV_CLI_CMD_SET_OS && cmd.os == TV_OS_MACOS);
    CHECK(tv_cli_parse_line("SET_OS linux", &cmd) == TV_OK &&
          cmd.id == TV_CLI_CMD_SET_OS && cmd.os == TV_OS_LINUX);
    CHECK(tv_cli_parse_line("SET_OS freebsd", &cmd) != TV_OK);

    CHECK(tv_cli_parse_line("SET_PROX 1 2 -74 -62 6000 3000 15000 500 35 1", &cmd) == TV_OK);
    CHECK(cmd.id == TV_CLI_CMD_SET_PROX);
    CHECK(cmd.prox.enabled == 1U && cmd.prox.mode == 2U);
    CHECK(cmd.prox.lock_rssi_dbm == -74 && cmd.prox.unlock_rssi_dbm == -62);
    CHECK(cmd.prox.away_grace_ms == 6000U && cmd.prox.disconnect_grace_ms == 3000U);
    CHECK(cmd.prox.cooldown_ms == 15000U && cmd.prox.poll_interval_ms == 500U);
    CHECK(cmd.prox.ema_alpha_pct == 35U && cmd.prox.lock_on_disconnect == 1U);
    CHECK(tv_cli_parse_line("SET_PROX 1 2 -60 -62 6000 3000 15000 500 35 1", &cmd) != TV_OK);
    CHECK(tv_cli_parse_line("SET_PROX 1 2 -74 -62", &cmd) != TV_OK);

    CHECK(tv_cli_parse_line("SET_TOUCH 1 4 18 8 45 1200 20 10", &cmd) == TV_OK);
    CHECK(cmd.id == TV_CLI_CMD_SET_TOUCH);
    CHECK(cmd.touch.enabled == 1U && cmd.touch.touch_pad == 4U);
    CHECK(cmd.touch.threshold_pct == 18U && cmd.touch.hysteresis_pct == 8U);
    CHECK(cmd.touch.debounce_ms == 45U && cmd.touch.long_hold_ms == 1200U);
    CHECK(cmd.touch.baseline_alpha_pm == 20U && cmd.touch.presence_timeout_s == 10U);
    CHECK(tv_cli_parse_line("SET_TOUCH 1 10 18 8 45 1200 20 10", &cmd) != TV_OK);
    CHECK(tv_cli_parse_line("SET_TOUCH 1 4 10 12 45 1200 20 10", &cmd) != TV_OK);

    CHECK(tv_cli_parse_line("VAULT_INIT 1234", &cmd) == TV_OK &&
          cmd.id == TV_CLI_CMD_VAULT_INIT && cmd.force == 0U && strcmp(cmd.pin, "1234") == 0);
    CHECK(tv_cli_parse_line("VAULT_INIT mypin99 FORCE", &cmd) == TV_OK &&
          cmd.id == TV_CLI_CMD_VAULT_INIT && cmd.force == 1U && strcmp(cmd.pin, "mypin99") == 0);
    CHECK(tv_cli_parse_line("VAULT_INIT 12", &cmd) != TV_OK);
    CHECK(tv_cli_parse_line("VAULT_INIT 1234 NOW", &cmd) != TV_OK);

    CHECK(tv_cli_parse_line("VAULT_UNLOCK 1234", &cmd) == TV_OK &&
          cmd.id == TV_CLI_CMD_VAULT_UNLOCK && strcmp(cmd.pin, "1234") == 0);
    CHECK(tv_cli_parse_line("VAULT_UNLOCK", &cmd) != TV_OK);

    CHECK(tv_cli_parse_line("VAULT_LOCK", &cmd) == TV_OK && cmd.id == TV_CLI_CMD_VAULT_LOCK);
    CHECK(tv_cli_parse_line("MACRO_LIST", &cmd) == TV_OK && cmd.id == TV_CLI_CMD_MACRO_LIST);

    /* MACRO_SET plain and hex: */
    CHECK(tv_cli_parse_line("MACRO_SET 0 1 1 GitHub hunter2!", &cmd) == TV_OK);
    CHECK(cmd.id == TV_CLI_CMD_MACRO_SET && cmd.slot == 0U && cmd.trigger == 1U &&
          cmd.append_enter == 1U && strcmp(cmd.label, "GitHub") == 0 &&
          cmd.secret_len == 8U && memcmp(cmd.secret, "hunter2!", 8U) == 0);

    CHECK(tv_cli_parse_line("MACRO_SET 3 2 0 Shell hex:616220630a", &cmd) == TV_OK);
    CHECK(cmd.id == TV_CLI_CMD_MACRO_SET && cmd.slot == 3U && cmd.trigger == 2U &&
          cmd.append_enter == 0U && cmd.secret_len == 5U &&
          memcmp(cmd.secret, "ab c\n", 5U) == 0);

    CHECK(tv_cli_parse_line("MACRO_SET 0 1 1 Bad hex:80", &cmd) == TV_ERR_UNSUPPORTED_CHAR);
    CHECK(tv_cli_parse_line("MACRO_SET 0 1 1 Bad hex:01", &cmd) == TV_ERR_UNSUPPORTED_CHAR);
    CHECK(tv_cli_parse_line("MACRO_SET 0 1 1 Bad hex:abc", &cmd) != TV_OK);
    CHECK(tv_cli_parse_line("MACRO_SET 8 1 1 Bad secret", &cmd) != TV_OK);

    CHECK(tv_cli_parse_line("MACRO_DEL 7", &cmd) == TV_OK &&
          cmd.id == TV_CLI_CMD_MACRO_DEL && cmd.slot == 7U);
    CHECK(tv_cli_parse_line("MACRO_DEL 8", &cmd) != TV_OK);

    CHECK(tv_cli_parse_line("MACRO_INJECT 2", &cmd) == TV_OK &&
          cmd.id == TV_CLI_CMD_MACRO_INJECT && cmd.slot == 2U);
    CHECK(tv_cli_parse_line("MACRO_INJECT 9", &cmd) != TV_OK);

    CHECK(tv_cli_parse_line("BLE_STATUS", &cmd) == TV_OK && cmd.id == TV_CLI_CMD_BLE_STATUS);
    CHECK(tv_cli_parse_line("BLE_SCAN", &cmd) == TV_OK && cmd.id == TV_CLI_CMD_BLE_SCAN);

    /* PROX_SET_PEER converts MSB-first MAC text into little-endian [0..5]. */
    CHECK(tv_cli_parse_line("PROX_SET_PEER 1 aa:bb:cc:dd:ee:ff", &cmd) == TV_OK);
    CHECK(cmd.id == TV_CLI_CMD_PROX_SET_PEER && cmd.addr_type == 1U);
    CHECK(cmd.peer_addr[5] == 0xAAU && cmd.peer_addr[4] == 0xBBU &&
          cmd.peer_addr[3] == 0xCCU && cmd.peer_addr[2] == 0xDDU &&
          cmd.peer_addr[1] == 0xEEU && cmd.peer_addr[0] == 0xFFU);
    CHECK(tv_cli_parse_line("PROX_SET_PEER 2 aa:bb:cc:dd:ee:ff", &cmd) != TV_OK);
    CHECK(tv_cli_parse_line("PROX_SET_PEER 0 aa:bb:cc:dd:ee", &cmd) != TV_OK);
    CHECK(tv_cli_parse_line("PROX_SET_PEER 0 gg:bb:cc:dd:ee:ff", &cmd) != TV_OK);

    CHECK(tv_cli_parse_line("PROX_CLEAR_PEER", &cmd) == TV_OK && cmd.id == TV_CLI_CMD_PROX_CLEAR_PEER);
    CHECK(tv_cli_parse_line("BLE_CLEAR_BONDS", &cmd) == TV_OK && cmd.id == TV_CLI_CMD_BLE_CLEAR_BONDS);

    CHECK(tv_cli_parse_line("FACTORY_RESET CONFIRM", &cmd) == TV_OK &&
          cmd.id == TV_CLI_CMD_FACTORY_RESET);
    CHECK(tv_cli_parse_line("FACTORY_RESET", &cmd) != TV_OK);
    CHECK(tv_cli_parse_line("FACTORY_RESET YES", &cmd) != TV_OK);

    CHECK(tv_cli_parse_line("REBOOT", &cmd) == TV_OK && cmd.id == TV_CLI_CMD_REBOOT);
}

static void test_parse_malformed_and_oversized(int *passed, int *failed)
{
    tv_cli_cmd_t cmd;
    char long_line[530];

    CHECK(tv_cli_parse_line(NULL, &cmd) == TV_ERR_INVALID_ARG);
    CHECK(tv_cli_parse_line("", &cmd) != TV_OK);
    CHECK(tv_cli_parse_line("   \r\n", &cmd) != TV_OK);
    CHECK(tv_cli_parse_line("NO_SUCH_CMD", &cmd) == TV_ERR_PARSE);
    CHECK(tv_cli_parse_line("PING extra", &cmd) != TV_OK);

    memset(long_line, 'A', 520U);
    memcpy(long_line, "PING ", 5U);
    long_line[520] = '\0';
    CHECK(tv_cli_parse_line(long_line, &cmd) != TV_OK);
}

static void test_json_formatters(int *passed, int *failed)
{
    char out[1024];
    tv_cli_status_t st;
    tv_device_config_t cfg;
    tv_macro_vault_t vault;
    tv_cli_scan_peer_t peers[2];

    CHECK(strcmp(tv_cli_cmd_name(TV_CLI_CMD_NONE), "UNKNOWN") == 0);
    CHECK(strcmp(tv_cli_cmd_name(TV_CLI_CMD_PROX_SET_PEER), "PROX_SET_PEER") == 0);

    CHECK(tv_cli_format_ping(out, sizeof(out)) == TV_OK);
    CHECK(strstr(out, "\"ok\":true") != NULL);
    CHECK(strstr(out, "\"cmd\":\"PING\"") != NULL);
    CHECK(strstr(out, "\"version\":\"1.0.0\"") != NULL);
    CHECK(out[strlen(out) - 1U] == '\n');

    CHECK(tv_cli_format_ok_simple(TV_CLI_CMD_VAULT_LOCK, out, sizeof(out)) == TV_OK);
    CHECK(strstr(out, "\"ok\":true") != NULL && strstr(out, "\"cmd\":\"VAULT_LOCK\"") != NULL);

    memset(&st, 0, sizeof(st));
    st.vault_initialized = true;
    st.vault_unlocked = true;
    st.target_os = TV_OS_MACOS;
    st.ble_hid_connected = true;
    st.ble_hid_encrypted = true;
    st.ble_prox_connected = false;
    st.prox_state = TV_PROX_STATE_GRACE_WAIT;
    st.rssi_dbm = -76;
    st.touch_raw = 812U;
    st.touch_baseline = 1004U;
    st.touch_pressed = true;
    st.presence_active = true;
    st.macro_count = 2U;
    st.lock_count = 4U;

    CHECK(tv_cli_format_status(&st, out, sizeof(out)) == TV_OK);
    CHECK(strstr(out, "\"cmd\":\"STATUS\"") != NULL);
    CHECK(strstr(out, "\"os\":\"macos\"") != NULL);
    CHECK(strstr(out, "\"prox_state\":\"grace_wait\"") != NULL);
    CHECK(strstr(out, "\"rssi\":-76") != NULL);
    CHECK(strstr(out, "\"macro_count\":2") != NULL);
    CHECK(strstr(out, "\"lock_count\":4") != NULL);

    tv_device_config_init_defaults(&cfg);
    cfg.target_os = TV_OS_LINUX;
    cfg.prox_peer_set = 1U;
    cfg.prox_peer_addr_type = 1U;
    cfg.prox_peer_addr[5] = 0xAAU;
    cfg.prox_peer_addr[4] = 0xBBU;
    cfg.prox_peer_addr[3] = 0xCCU;
    cfg.prox_peer_addr[2] = 0xDDU;
    cfg.prox_peer_addr[1] = 0xEEU;
    cfg.prox_peer_addr[0] = 0xFFU;

    CHECK(tv_cli_format_config(&cfg, true, false, out, sizeof(out)) == TV_OK);
    CHECK(strstr(out, "\"cmd\":\"GET_CONFIG\"") != NULL);
    CHECK(strstr(out, "\"os\":\"linux\"") != NULL);
    CHECK(strstr(out, "\"addr\":\"aa:bb:cc:dd:ee:ff\"") != NULL);
    CHECK(strstr(out, "\"prox\":{") != NULL);
    CHECK(strstr(out, "\"touch\":{") != NULL);

    /* MACRO_LIST must expose metadata only and NEVER leak plaintext secrets. */
    tv_macro_vault_init_empty(&vault);
    vault.slots[0].active = 1U;
    vault.slots[0].trigger = TV_TRIGGER_SHORT_TAP;
    vault.slots[0].append_enter = 1U;
    snprintf(vault.slots[0].label, sizeof(vault.slots[0].label), "Work\"Login");
    memcpy(vault.slots[0].secret, "TOP_SECRET_DO_NOT_LEAK", 22U);
    vault.slots[0].secret_len = 22U;

    CHECK(tv_cli_format_macro_list(&vault, out, sizeof(out)) == TV_OK);
    CHECK(strstr(out, "\"cmd\":\"MACRO_LIST\"") != NULL);
    CHECK(strstr(out, "Work\\\"Login") != NULL);
    CHECK(strstr(out, "\"len\":22") != NULL);
    CHECK(strstr(out, "TOP_SECRET_DO_NOT_LEAK") == NULL);

    CHECK(tv_cli_format_ble_status(&st, &cfg, out, sizeof(out)) == TV_OK);
    CHECK(strstr(out, "\"cmd\":\"BLE_STATUS\"") != NULL);
    CHECK(strstr(out, "\"hid_conn\":true") != NULL);
    CHECK(strstr(out, "\"addr\":\"aa:bb:cc:dd:ee:ff\"") != NULL);

    memset(peers, 0, sizeof(peers));
    peers[0].addr_type = 1U;
    peers[0].addr[5] = 0x12U;
    peers[0].addr[4] = 0x34U;
    peers[0].addr[3] = 0x56U;
    peers[0].addr[2] = 0x78U;
    peers[0].addr[1] = 0x9AU;
    peers[0].addr[0] = 0xBCU;
    peers[0].rssi = -59;
    snprintf(peers[0].name, sizeof(peers[0].name), "Phone\"1\\A");
    peers[1].addr_type = 0U;
    peers[1].rssi = -82;

    CHECK(tv_cli_format_ble_scan(peers, 2U, out, sizeof(out)) == TV_OK);
    CHECK(strstr(out, "\"cmd\":\"BLE_SCAN\"") != NULL);
    CHECK(strstr(out, "\"addr\":\"12:34:56:78:9a:bc\"") != NULL);
    CHECK(strstr(out, "Phone\\\"1\\\\A") != NULL);

    CHECK(tv_cli_format_error(TV_CLI_CMD_MACRO_INJECT, "touch_presence_required",
                              "Need \"tap\"\nfirst\\", out, sizeof(out)) == TV_OK);
    CHECK(strstr(out, "\"ok\":false") != NULL);
    CHECK(strstr(out, "\"cmd\":\"MACRO_INJECT\"") != NULL);
    CHECK(strstr(out, "\"err\":\"touch_presence_required\"") != NULL);
    CHECK(strstr(out, "Need \\\"tap\\\"\\nfirst\\\\") != NULL);

    CHECK(tv_cli_format_ping(out, 10U) == TV_ERR_BUF_TOO_SMALL);

    {
        tv_cli_cmd_t cmd;
        tv_cli_bond_peer_t bond = {
            .addr_type = 0U,
            .addr = {0x41U, 0x18U, 0x5BU, 0xB4U, 0x5FU, 0xE8U},
            .irk_present = true,
            .is_hid_host = false,
        };

        CHECK(tv_cli_parse_line("BLE_BONDS", &cmd) == TV_OK);
        CHECK(cmd.id == TV_CLI_CMD_BLE_BONDS);
        CHECK(strcmp(tv_cli_cmd_name(cmd.id), "BLE_BONDS") == 0);
        CHECK(tv_cli_parse_line("BLE_PAIR_PHONE", &cmd) == TV_OK);
        CHECK(cmd.id == TV_CLI_CMD_BLE_PAIR_PHONE);
        CHECK(strcmp(tv_cli_cmd_name(cmd.id), "BLE_PAIR_PHONE") == 0);
        CHECK(tv_cli_parse_line("SET_PROX_GATE 1", &cmd) == TV_OK);
        CHECK(cmd.id == TV_CLI_CMD_SET_PROX_GATE);
        CHECK(cmd.prox_gate_unlock == 1U);
        CHECK(tv_cli_parse_line("SET_PROX_GATE 2", &cmd) == TV_ERR_INVALID_ARG);

        CHECK(tv_cli_format_ble_bonds(&bond, 1U, out, sizeof(out)) == TV_OK);
        CHECK(strstr(out, "\"cmd\":\"BLE_BONDS\"") != NULL);
        CHECK(strstr(out, "\"addr\":\"e8:5f:b4:5b:18:41\"") != NULL);
        CHECK(strstr(out, "\"irk\":true") != NULL);
        CHECK(strstr(out, "\"hid_host\":false") != NULL);
    }
}

int run_cli_protocol_tests(int *passed, int *failed)
{
    test_parse_all_20_commands(passed, failed);
    test_parse_malformed_and_oversized(passed, failed);
    test_json_formatters(passed, failed);
    return (*failed == 0) ? 0 : 1;
}

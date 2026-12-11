#include "tv_cli_protocol.h"
#include "tv_crypto.h"
#include "tv_hid_keymap.h"

#include <stdio.h>
#include <string.h>

#define TV_CLI_LINE_MAX 512U
#define TV_CLI_MAX_ARGS 12U

typedef struct {
    char *buf;
    size_t cap;
    size_t pos;
    bool overflow;
} json_writer_t;

static char ascii_tolower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static bool ascii_strieq(const char *a, const char *b)
{
    size_t i = 0U;
    while (a[i] != '\0' && b[i] != '\0') {
        if (ascii_tolower(a[i]) != ascii_tolower(b[i])) {
            return false;
        }
        i++;
    }
    return a[i] == '\0' && b[i] == '\0';
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return (int)(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (int)(c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (int)(c - 'A');
    }
    return -1;
}

static bool parse_i32_token(const char *tok, int32_t *out_val)
{
    size_t i = 0U;
    bool neg = false;
    int64_t acc = 0;

    if (tok == NULL || tok[0] == '\0') {
        return false;
    }
    if (tok[0] == '-') {
        neg = true;
        i = 1U;
        if (tok[1] == '\0') {
            return false;
        }
    }
    for (; tok[i] != '\0'; i++) {
        if (tok[i] < '0' || tok[i] > '9') {
            return false;
        }
        acc = acc * 10 + (int64_t)(tok[i] - '0');
        if ((!neg && acc > 2147483647LL) || (neg && -acc < -2147483648LL)) {
            return false;
        }
    }
    *out_val = neg ? (int32_t)(-acc) : (int32_t)acc;
    return true;
}

static bool parse_u32_token(const char *tok, uint32_t *out_val)
{
    size_t i;
    uint64_t acc = 0ULL;

    if (tok == NULL || tok[0] == '\0') {
        return false;
    }
    for (i = 0U; tok[i] != '\0'; i++) {
        if (tok[i] < '0' || tok[i] > '9') {
            return false;
        }
        acc = acc * 10ULL + (uint64_t)(tok[i] - '0');
        if (acc > 0xFFFFFFFFULL) {
            return false;
        }
    }
    *out_val = (uint32_t)acc;
    return true;
}

static bool parse_mac_le(const char *tok, uint8_t out_addr_le[6])
{
    size_t i;

    if (tok == NULL || strlen(tok) != 17U) {
        return false;
    }
    /* Wire/text format is MSB-first; store little-endian [0..5] to match NimBLE val[6]. */
    for (i = 0U; i < 6U; i++) {
        int hi = hex_nibble(tok[i * 3U]);
        int lo = hex_nibble(tok[i * 3U + 1U]);
        if (hi < 0 || lo < 0) {
            return false;
        }
        if (i < 5U && tok[i * 3U + 2U] != ':') {
            return false;
        }
        out_addr_le[5U - i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

static const char *os_to_str(tv_os_t os)
{
    switch (os) {
    case TV_OS_WINDOWS: return "windows";
    case TV_OS_MACOS:   return "macos";
    case TV_OS_LINUX:   return "linux";
    default:            return "unknown";
    }
}

static const char *prox_state_to_str(tv_prox_state_t st)
{
    switch (st) {
    case TV_PROX_STATE_DISCONNECTED: return "disconnected";
    case TV_PROX_STATE_NEAR:         return "near";
    case TV_PROX_STATE_GRACE_WAIT:   return "grace_wait";
    case TV_PROX_STATE_LOCKED:       return "locked";
    case TV_PROX_STATE_COOLDOWN:     return "cooldown";
    default:                         return "disconnected";
    }
}

static void jw_init(json_writer_t *jw, char *buf, size_t cap)
{
    jw->buf = buf;
    jw->cap = cap;
    jw->pos = 0U;
    jw->overflow = false;
    if (cap > 0U) {
        buf[0] = '\0';
    }
}

static void jw_char(json_writer_t *jw, char c)
{
    if (jw->overflow) {
        return;
    }
    if (jw->pos + 1U >= jw->cap) {
        jw->overflow = true;
        return;
    }
    jw->buf[jw->pos++] = c;
    jw->buf[jw->pos] = '\0';
}

static void jw_raw(json_writer_t *jw, const char *s)
{
    size_t len;

    if (jw->overflow || s == NULL) {
        return;
    }
    len = strlen(s);
    if (jw->pos + len >= jw->cap) {
        jw->overflow = true;
        return;
    }
    memcpy(jw->buf + jw->pos, s, len);
    jw->pos += len;
    jw->buf[jw->pos] = '\0';
}

static void jw_escaped_str(json_writer_t *jw, const char *s)
{
    static const char hex[] = "0123456789abcdef";
    const unsigned char *p = (const unsigned char *)(s != NULL ? s : "");

    jw_char(jw, '"');
    while (*p != '\0' && !jw->overflow) {
        unsigned char c = *p++;
        switch (c) {
        case '"':  jw_raw(jw, "\\\""); break;
        case '\\': jw_raw(jw, "\\\\"); break;
        case '\b': jw_raw(jw, "\\b"); break;
        case '\f': jw_raw(jw, "\\f"); break;
        case '\n': jw_raw(jw, "\\n"); break;
        case '\r': jw_raw(jw, "\\r"); break;
        case '\t': jw_raw(jw, "\\t"); break;
        default:
            if (c < 0x20U) {
                char esc[7];
                esc[0] = '\\';
                esc[1] = 'u';
                esc[2] = '0';
                esc[3] = '0';
                esc[4] = hex[(c >> 4) & 0x0FU];
                esc[5] = hex[c & 0x0FU];
                esc[6] = '\0';
                jw_raw(jw, esc);
            } else {
                jw_char(jw, (char)c);
            }
            break;
        }
    }
    jw_char(jw, '"');
}

static void jw_bool(json_writer_t *jw, bool v)
{
    jw_raw(jw, v ? "true" : "false");
}

static void jw_u32(json_writer_t *jw, uint32_t v)
{
    char tmp[16];
    int n = snprintf(tmp, sizeof(tmp), "%lu", (unsigned long)v);
    if (n < 0 || (size_t)n >= sizeof(tmp)) {
        jw->overflow = true;
        return;
    }
    jw_raw(jw, tmp);
}

static void jw_i32(json_writer_t *jw, int32_t v)
{
    char tmp[16];
    int n = snprintf(tmp, sizeof(tmp), "%ld", (long)v);
    if (n < 0 || (size_t)n >= sizeof(tmp)) {
        jw->overflow = true;
        return;
    }
    jw_raw(jw, tmp);
}

static void jw_mac_le(json_writer_t *jw, const uint8_t addr_le[6])
{
    char tmp[18];
    int n = snprintf(tmp, sizeof(tmp), "%02x:%02x:%02x:%02x:%02x:%02x",
                     addr_le[5], addr_le[4], addr_le[3],
                     addr_le[2], addr_le[1], addr_le[0]);
    if (n != 17) {
        jw->overflow = true;
        return;
    }
    jw_char(jw, '"');
    jw_raw(jw, tmp);
    jw_char(jw, '"');
}

static tv_err_t jw_finish(json_writer_t *jw)
{
    jw_char(jw, '\n');
    if (jw->overflow) {
        if (jw->cap > 0U) {
            jw->buf[0] = '\0';
        }
        return TV_ERR_BUF_TOO_SMALL;
    }
    return TV_OK;
}

const char *tv_cli_cmd_name(tv_cli_cmd_id_t id)
{
    switch (id) {
    case TV_CLI_CMD_PING:            return "PING";
    case TV_CLI_CMD_STATUS:          return "STATUS";
    case TV_CLI_CMD_GET_CONFIG:      return "GET_CONFIG";
    case TV_CLI_CMD_SET_OS:          return "SET_OS";
    case TV_CLI_CMD_SET_PROX:        return "SET_PROX";
    case TV_CLI_CMD_SET_TOUCH:       return "SET_TOUCH";
    case TV_CLI_CMD_VAULT_INIT:      return "VAULT_INIT";
    case TV_CLI_CMD_VAULT_UNLOCK:    return "VAULT_UNLOCK";
    case TV_CLI_CMD_VAULT_LOCK:      return "VAULT_LOCK";
    case TV_CLI_CMD_MACRO_LIST:      return "MACRO_LIST";
    case TV_CLI_CMD_MACRO_SET:       return "MACRO_SET";
    case TV_CLI_CMD_MACRO_DEL:       return "MACRO_DEL";
    case TV_CLI_CMD_MACRO_INJECT:    return "MACRO_INJECT";
    case TV_CLI_CMD_BLE_STATUS:      return "BLE_STATUS";
    case TV_CLI_CMD_BLE_SCAN:        return "BLE_SCAN";
    case TV_CLI_CMD_BLE_BONDS:       return "BLE_BONDS";
    case TV_CLI_CMD_BLE_PAIR_PHONE:  return "BLE_PAIR_PHONE";
    case TV_CLI_CMD_PROX_SET_PEER:   return "PROX_SET_PEER";
    case TV_CLI_CMD_PROX_CLEAR_PEER: return "PROX_CLEAR_PEER";
    case TV_CLI_CMD_BLE_CLEAR_BONDS: return "BLE_CLEAR_BONDS";
    case TV_CLI_CMD_SET_PROX_GATE:   return "SET_PROX_GATE";
    case TV_CLI_CMD_FACTORY_RESET:   return "FACTORY_RESET";
    case TV_CLI_CMD_REBOOT:          return "REBOOT";
    default:                         return "UNKNOWN";
    }
}

tv_err_t tv_cli_parse_line(const char *line, tv_cli_cmd_t *out_cmd)
{
    char buf[TV_CLI_LINE_MAX + 3U];
    char *tokens[TV_CLI_MAX_ARGS];
    size_t tok_count = 0U;
    size_t len = 0U;
    size_t pos = 0U;
    tv_err_t rc = TV_OK;

    if (line == NULL || out_cmd == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    tv_crypto_zeroize(out_cmd, sizeof(*out_cmd));

    while (len <= TV_CLI_LINE_MAX + 2U && line[len] != '\0') {
        len++;
    }
    while (len > 0U && (line[len - 1U] == '\n' || line[len - 1U] == '\r')) {
        len--;
    }
    if (len > TV_CLI_LINE_MAX) {
        return TV_ERR_PARSE;
    }

    memcpy(buf, line, len);
    buf[len] = '\0';

    while (pos < len) {
        while (pos < len && (buf[pos] == ' ' || buf[pos] == '\t')) {
            pos++;
        }
        if (pos >= len) {
            break;
        }
        if (tok_count >= TV_CLI_MAX_ARGS) {
            rc = TV_ERR_PARSE;
            goto cleanup;
        }
        tokens[tok_count++] = &buf[pos];
        while (pos < len && buf[pos] != ' ' && buf[pos] != '\t') {
            pos++;
        }
        if (pos < len) {
            buf[pos++] = '\0';
        }
    }

    if (tok_count == 0U) {
        rc = TV_ERR_PARSE;
        goto cleanup;
    }

    if (strcmp(tokens[0], "PING") == 0) {
        out_cmd->id = TV_CLI_CMD_PING;
        rc = (tok_count == 1U) ? TV_OK : TV_ERR_PARSE;
    } else if (strcmp(tokens[0], "STATUS") == 0) {
        out_cmd->id = TV_CLI_CMD_STATUS;
        rc = (tok_count == 1U) ? TV_OK : TV_ERR_PARSE;
    } else if (strcmp(tokens[0], "GET_CONFIG") == 0) {
        out_cmd->id = TV_CLI_CMD_GET_CONFIG;
        rc = (tok_count == 1U) ? TV_OK : TV_ERR_PARSE;
    } else if (strcmp(tokens[0], "VAULT_LOCK") == 0) {
        out_cmd->id = TV_CLI_CMD_VAULT_LOCK;
        rc = (tok_count == 1U) ? TV_OK : TV_ERR_PARSE;
    } else if (strcmp(tokens[0], "MACRO_LIST") == 0) {
        out_cmd->id = TV_CLI_CMD_MACRO_LIST;
        rc = (tok_count == 1U) ? TV_OK : TV_ERR_PARSE;
    } else if (strcmp(tokens[0], "BLE_STATUS") == 0) {
        out_cmd->id = TV_CLI_CMD_BLE_STATUS;
        rc = (tok_count == 1U) ? TV_OK : TV_ERR_PARSE;
    } else if (strcmp(tokens[0], "BLE_SCAN") == 0) {
        out_cmd->id = TV_CLI_CMD_BLE_SCAN;
        rc = (tok_count == 1U) ? TV_OK : TV_ERR_PARSE;
    } else if (strcmp(tokens[0], "BLE_BONDS") == 0) {
        out_cmd->id = TV_CLI_CMD_BLE_BONDS;
        rc = (tok_count == 1U) ? TV_OK : TV_ERR_PARSE;
    } else if (strcmp(tokens[0], "BLE_PAIR_PHONE") == 0) {
        out_cmd->id = TV_CLI_CMD_BLE_PAIR_PHONE;
        rc = (tok_count == 1U) ? TV_OK : TV_ERR_PARSE;
    } else if (strcmp(tokens[0], "PROX_CLEAR_PEER") == 0) {
        out_cmd->id = TV_CLI_CMD_PROX_CLEAR_PEER;
        rc = (tok_count == 1U) ? TV_OK : TV_ERR_PARSE;
    } else if (strcmp(tokens[0], "BLE_CLEAR_BONDS") == 0) {
        out_cmd->id = TV_CLI_CMD_BLE_CLEAR_BONDS;
        rc = (tok_count == 1U) ? TV_OK : TV_ERR_PARSE;
    } else if (strcmp(tokens[0], "REBOOT") == 0) {
        out_cmd->id = TV_CLI_CMD_REBOOT;
        rc = (tok_count == 1U) ? TV_OK : TV_ERR_PARSE;
    } else if (strcmp(tokens[0], "SET_PROX_GATE") == 0) {
        uint32_t gate_val;

        out_cmd->id = TV_CLI_CMD_SET_PROX_GATE;
        if (tok_count != 2U) {
            rc = TV_ERR_PARSE;
        } else if (!parse_u32_token(tokens[1], &gate_val)) {
            rc = TV_ERR_PARSE;
        } else if (gate_val > 1U) {
            rc = TV_ERR_INVALID_ARG;
        } else {
            out_cmd->prox_gate_unlock = (uint8_t)gate_val;
        }
    } else if (strcmp(tokens[0], "SET_OS") == 0) {
        out_cmd->id = TV_CLI_CMD_SET_OS;
        if (tok_count != 2U) {
            rc = TV_ERR_PARSE;
        } else if (ascii_strieq(tokens[1], "windows")) {
            out_cmd->os = TV_OS_WINDOWS;
        } else if (ascii_strieq(tokens[1], "macos")) {
            out_cmd->os = TV_OS_MACOS;
        } else if (ascii_strieq(tokens[1], "linux")) {
            out_cmd->os = TV_OS_LINUX;
        } else {
            rc = TV_ERR_INVALID_ARG;
        }
    } else if (strcmp(tokens[0], "SET_PROX") == 0) {
        uint32_t enabled, mode, away_ms, disc_ms, cool_ms, poll_ms, alpha, lock_disc;
        int32_t lock_rssi, unlock_rssi;

        out_cmd->id = TV_CLI_CMD_SET_PROX;
        if (tok_count != 11U) {
            rc = TV_ERR_PARSE;
        } else if (!parse_u32_token(tokens[1], &enabled) ||
                   !parse_u32_token(tokens[2], &mode) ||
                   !parse_i32_token(tokens[3], &lock_rssi) ||
                   !parse_i32_token(tokens[4], &unlock_rssi) ||
                   !parse_u32_token(tokens[5], &away_ms) ||
                   !parse_u32_token(tokens[6], &disc_ms) ||
                   !parse_u32_token(tokens[7], &cool_ms) ||
                   !parse_u32_token(tokens[8], &poll_ms) ||
                   !parse_u32_token(tokens[9], &alpha) ||
                   !parse_u32_token(tokens[10], &lock_disc)) {
            rc = TV_ERR_PARSE;
        } else if (enabled > 1U || mode > (uint32_t)TV_PROX_MODE_HYBRID ||
                   lock_rssi < -127 || unlock_rssi > 20 || lock_rssi >= unlock_rssi ||
                   away_ms > 120000U || disc_ms > 60000U ||
                   cool_ms < 1000U || cool_ms > 300000U ||
                   poll_ms < 100U || poll_ms > 5000U ||
                   alpha < 10U || alpha > 100U || lock_disc > 1U) {
            rc = TV_ERR_INVALID_ARG;
        } else {
            out_cmd->prox.enabled = (uint8_t)enabled;
            out_cmd->prox.mode = (uint8_t)mode;
            out_cmd->prox.lock_rssi_dbm = (int8_t)lock_rssi;
            out_cmd->prox.unlock_rssi_dbm = (int8_t)unlock_rssi;
            out_cmd->prox.away_grace_ms = away_ms;
            out_cmd->prox.disconnect_grace_ms = disc_ms;
            out_cmd->prox.cooldown_ms = cool_ms;
            out_cmd->prox.poll_interval_ms = (uint16_t)poll_ms;
            out_cmd->prox.ema_alpha_pct = (uint8_t)alpha;
            out_cmd->prox.lock_on_disconnect = (uint8_t)lock_disc;
        }
    } else if (strcmp(tokens[0], "SET_TOUCH") == 0) {
        uint32_t enabled, pad, thr, hyst, deb, hold, alpha, pres_s;

        out_cmd->id = TV_CLI_CMD_SET_TOUCH;
        if (tok_count != 9U) {
            rc = TV_ERR_PARSE;
        } else if (!parse_u32_token(tokens[1], &enabled) ||
                   !parse_u32_token(tokens[2], &pad) ||
                   !parse_u32_token(tokens[3], &thr) ||
                   !parse_u32_token(tokens[4], &hyst) ||
                   !parse_u32_token(tokens[5], &deb) ||
                   !parse_u32_token(tokens[6], &hold) ||
                   !parse_u32_token(tokens[7], &alpha) ||
                   !parse_u32_token(tokens[8], &pres_s)) {
            rc = TV_ERR_PARSE;
        } else if (enabled > 1U || pad > 9U ||
                   thr < 5U || thr > 60U ||
                   hyst < 2U || hyst > 40U || hyst >= thr ||
                   deb < 10U || deb > 500U ||
                   hold < 400U || hold > 5000U ||
                   alpha < 1U || alpha > 200U ||
                   pres_s < 1U || pres_s > 60U) {
            rc = TV_ERR_INVALID_ARG;
        } else {
            out_cmd->touch.enabled = (uint8_t)enabled;
            out_cmd->touch.touch_pad = (uint8_t)pad;
            out_cmd->touch.threshold_pct = (uint16_t)thr;
            out_cmd->touch.hysteresis_pct = (uint16_t)hyst;
            out_cmd->touch.debounce_ms = (uint16_t)deb;
            out_cmd->touch.long_hold_ms = (uint16_t)hold;
            out_cmd->touch.baseline_alpha_pm = (uint16_t)alpha;
            out_cmd->touch.presence_timeout_s = (uint8_t)pres_s;
        }
    } else if (strcmp(tokens[0], "VAULT_INIT") == 0) {
        out_cmd->id = TV_CLI_CMD_VAULT_INIT;
        if (tok_count < 2U || tok_count > 3U) {
            rc = TV_ERR_PARSE;
        } else if (tok_count == 3U && strcmp(tokens[2], "FORCE") != 0) {
            rc = TV_ERR_PARSE;
        } else {
            size_t plen = strlen(tokens[1]);
            if (plen < TV_PIN_MIN_LEN || plen > TV_PIN_MAX_LEN) {
                rc = TV_ERR_INVALID_ARG;
            } else {
                memcpy(out_cmd->pin, tokens[1], plen + 1U);
                out_cmd->force = (tok_count == 3U) ? 1U : 0U;
            }
        }
    } else if (strcmp(tokens[0], "VAULT_UNLOCK") == 0) {
        out_cmd->id = TV_CLI_CMD_VAULT_UNLOCK;
        if (tok_count != 2U) {
            rc = TV_ERR_PARSE;
        } else {
            size_t plen = strlen(tokens[1]);
            if (plen < TV_PIN_MIN_LEN || plen > TV_PIN_MAX_LEN) {
                rc = TV_ERR_INVALID_ARG;
            } else {
                memcpy(out_cmd->pin, tokens[1], plen + 1U);
            }
        }
    } else if (strcmp(tokens[0], "MACRO_SET") == 0) {
        uint32_t slot, trig, enter;
        size_t lbl_len;

        out_cmd->id = TV_CLI_CMD_MACRO_SET;
        if (tok_count != 6U) {
            rc = TV_ERR_PARSE;
        } else if (!parse_u32_token(tokens[1], &slot) ||
                   !parse_u32_token(tokens[2], &trig) ||
                   !parse_u32_token(tokens[3], &enter)) {
            rc = TV_ERR_PARSE;
        } else {
            lbl_len = strlen(tokens[4]);
            if (slot >= TV_MAX_MACROS || trig > (uint32_t)TV_TRIGGER_LONG_HOLD ||
                enter > 1U || lbl_len == 0U || lbl_len > TV_MACRO_LABEL_MAX) {
                rc = TV_ERR_INVALID_ARG;
            } else {
                const char *sec = tokens[5];
                size_t sec_len = strlen(sec);

                out_cmd->slot = (uint8_t)slot;
                out_cmd->trigger = (uint8_t)trig;
                out_cmd->append_enter = (uint8_t)enter;
                memcpy(out_cmd->label, tokens[4], lbl_len + 1U);

                if (sec_len >= 4U && memcmp(sec, "hex:", 4U) == 0) {
                    const char *hex_str = sec + 4;
                    size_t hex_len = sec_len - 4U;
                    size_t i;

                    if (hex_len == 0U || (hex_len % 2U) != 0U) {
                        rc = TV_ERR_PARSE;
                    } else if ((hex_len / 2U) > TV_MACRO_SECRET_MAX) {
                        rc = TV_ERR_INVALID_ARG;
                    } else {
                        for (i = 0U; i < hex_len / 2U; i++) {
                            int hi = hex_nibble(hex_str[i * 2U]);
                            int lo = hex_nibble(hex_str[i * 2U + 1U]);
                            if (hi < 0 || lo < 0) {
                                rc = TV_ERR_PARSE;
                                break;
                            }
                            out_cmd->secret[i] = (uint8_t)((hi << 4) | lo);
                        }
                        if (rc == TV_OK) {
                            out_cmd->secret_len = hex_len / 2U;
                        }
                    }
                } else {
                    if (sec_len == 0U || sec_len > TV_MACRO_SECRET_MAX) {
                        rc = TV_ERR_INVALID_ARG;
                    } else {
                        memcpy(out_cmd->secret, sec, sec_len);
                        out_cmd->secret_len = sec_len;
                    }
                }

                if (rc == TV_OK) {
                    rc = tv_hid_validate_ascii_macro(out_cmd->secret, out_cmd->secret_len);
                    if (rc != TV_OK) {
                        tv_crypto_zeroize(out_cmd->secret, sizeof(out_cmd->secret));
                        out_cmd->secret_len = 0U;
                    }
                }
            }
        }
    } else if (strcmp(tokens[0], "MACRO_DEL") == 0) {
        uint32_t slot;
        out_cmd->id = TV_CLI_CMD_MACRO_DEL;
        if (tok_count != 2U || !parse_u32_token(tokens[1], &slot)) {
            rc = TV_ERR_PARSE;
        } else if (slot >= TV_MAX_MACROS) {
            rc = TV_ERR_INVALID_ARG;
        } else {
            out_cmd->slot = (uint8_t)slot;
        }
    } else if (strcmp(tokens[0], "MACRO_INJECT") == 0) {
        uint32_t slot;
        out_cmd->id = TV_CLI_CMD_MACRO_INJECT;
        if (tok_count != 2U || !parse_u32_token(tokens[1], &slot)) {
            rc = TV_ERR_PARSE;
        } else if (slot >= TV_MAX_MACROS) {
            rc = TV_ERR_INVALID_ARG;
        } else {
            out_cmd->slot = (uint8_t)slot;
        }
    } else if (strcmp(tokens[0], "PROX_SET_PEER") == 0) {
        uint32_t addr_type;
        out_cmd->id = TV_CLI_CMD_PROX_SET_PEER;
        if (tok_count != 3U || !parse_u32_token(tokens[1], &addr_type)) {
            rc = TV_ERR_PARSE;
        } else if (addr_type > 1U) {
            rc = TV_ERR_INVALID_ARG;
        } else if (!parse_mac_le(tokens[2], out_cmd->peer_addr)) {
            rc = TV_ERR_PARSE;
        } else {
            out_cmd->addr_type = (uint8_t)addr_type;
        }
    } else if (strcmp(tokens[0], "FACTORY_RESET") == 0) {
        out_cmd->id = TV_CLI_CMD_FACTORY_RESET;
        if (tok_count != 2U) {
            rc = TV_ERR_PARSE;
        } else if (strcmp(tokens[1], "CONFIRM") != 0) {
            rc = TV_ERR_INVALID_ARG;
        } else {
            out_cmd->force = 1U;
        }
    } else {
        out_cmd->id = TV_CLI_CMD_NONE;
        rc = TV_ERR_PARSE;
    }

cleanup:
    /* Scrub local line buffer so PINs or macro secrets do not linger on stack. */
    tv_crypto_zeroize(buf, sizeof(buf));
    return rc;
}

tv_err_t tv_cli_format_error(tv_cli_cmd_id_t id, const char *err_code, const char *msg, char *out, size_t cap)
{
    json_writer_t jw;

    if (out == NULL || cap == 0U) {
        return TV_ERR_INVALID_ARG;
    }
    jw_init(&jw, out, cap);
    jw_raw(&jw, "{\"ok\":false,\"cmd\":");
    jw_escaped_str(&jw, tv_cli_cmd_name(id));
    jw_raw(&jw, ",\"err\":");
    jw_escaped_str(&jw, err_code != NULL ? err_code : "unknown_error");
    jw_raw(&jw, ",\"msg\":");
    jw_escaped_str(&jw, msg != NULL ? msg : "");
    jw_raw(&jw, "}");
    return jw_finish(&jw);
}

tv_err_t tv_cli_format_ok_simple(tv_cli_cmd_id_t id, char *out, size_t cap)
{
    json_writer_t jw;

    if (out == NULL || cap == 0U) {
        return TV_ERR_INVALID_ARG;
    }
    jw_init(&jw, out, cap);
    jw_raw(&jw, "{\"ok\":true,\"cmd\":");
    jw_escaped_str(&jw, tv_cli_cmd_name(id));
    jw_raw(&jw, "}");
    return jw_finish(&jw);
}

tv_err_t tv_cli_format_ping(char *out, size_t cap)
{
    json_writer_t jw;

    if (out == NULL || cap == 0U) {
        return TV_ERR_INVALID_ARG;
    }
    jw_init(&jw, out, cap);
    jw_raw(&jw, "{\"ok\":true,\"cmd\":\"PING\",\"version\":");
    jw_escaped_str(&jw, TV_VERSION_STR);
    jw_raw(&jw, "}");
    return jw_finish(&jw);
}

tv_err_t tv_cli_format_status(const tv_cli_status_t *st, char *out, size_t cap)
{
    json_writer_t jw;

    if (st == NULL || out == NULL || cap == 0U) {
        return TV_ERR_INVALID_ARG;
    }
    jw_init(&jw, out, cap);
    jw_raw(&jw, "{\"ok\":true,\"cmd\":\"STATUS\",\"vault_init\":");
    jw_bool(&jw, st->vault_initialized);
    jw_raw(&jw, ",\"vault_unlocked\":");
    jw_bool(&jw, st->vault_unlocked);
    jw_raw(&jw, ",\"os\":");
    jw_escaped_str(&jw, os_to_str(st->target_os));
    jw_raw(&jw, ",\"ble_hid_conn\":");
    jw_bool(&jw, st->ble_hid_connected);
    jw_raw(&jw, ",\"ble_hid_enc\":");
    jw_bool(&jw, st->ble_hid_encrypted);
    jw_raw(&jw, ",\"ble_prox_conn\":");
    jw_bool(&jw, st->ble_prox_connected);
    jw_raw(&jw, ",\"prox_state\":");
    jw_escaped_str(&jw, prox_state_to_str(st->prox_state));
    jw_raw(&jw, ",\"rssi\":");
    jw_i32(&jw, (int32_t)st->rssi_dbm);
    jw_raw(&jw, ",\"touch_raw\":");
    jw_u32(&jw, (uint32_t)st->touch_raw);
    jw_raw(&jw, ",\"touch_baseline\":");
    jw_u32(&jw, (uint32_t)st->touch_baseline);
    jw_raw(&jw, ",\"touch_pressed\":");
    jw_bool(&jw, st->touch_pressed);
    jw_raw(&jw, ",\"presence_active\":");
    jw_bool(&jw, st->presence_active);
    jw_raw(&jw, ",\"macro_count\":");
    jw_u32(&jw, (uint32_t)st->macro_count);
    jw_raw(&jw, ",\"lock_count\":");
    jw_u32(&jw, st->lock_count);
    jw_raw(&jw, "}");
    return jw_finish(&jw);
}

tv_err_t tv_cli_format_config(const tv_device_config_t *cfg, bool vault_init, bool vault_unlocked, char *out, size_t cap)
{
    json_writer_t jw;

    if (cfg == NULL || out == NULL || cap == 0U) {
        return TV_ERR_INVALID_ARG;
    }
    jw_init(&jw, out, cap);
    jw_raw(&jw, "{\"ok\":true,\"cmd\":\"GET_CONFIG\",\"vault_init\":");
    jw_bool(&jw, vault_init);
    jw_raw(&jw, ",\"vault_unlocked\":");
    jw_bool(&jw, vault_unlocked);
    jw_raw(&jw, ",\"os\":");
    jw_escaped_str(&jw, os_to_str(cfg->target_os));
    jw_raw(&jw, ",\"prox_gate_unlock\":");
    jw_bool(&jw, cfg->prox_gate_unlock != 0U);

    jw_raw(&jw, ",\"prox\":{\"enabled\":");
    jw_bool(&jw, cfg->prox.enabled != 0U);
    jw_raw(&jw, ",\"mode\":");
    jw_u32(&jw, (uint32_t)cfg->prox.mode);
    jw_raw(&jw, ",\"lock_rssi\":");
    jw_i32(&jw, (int32_t)cfg->prox.lock_rssi_dbm);
    jw_raw(&jw, ",\"unlock_rssi\":");
    jw_i32(&jw, (int32_t)cfg->prox.unlock_rssi_dbm);
    jw_raw(&jw, ",\"away_grace_ms\":");
    jw_u32(&jw, cfg->prox.away_grace_ms);
    jw_raw(&jw, ",\"disc_grace_ms\":");
    jw_u32(&jw, cfg->prox.disconnect_grace_ms);
    jw_raw(&jw, ",\"cooldown_ms\":");
    jw_u32(&jw, cfg->prox.cooldown_ms);
    jw_raw(&jw, ",\"poll_ms\":");
    jw_u32(&jw, (uint32_t)cfg->prox.poll_interval_ms);
    jw_raw(&jw, ",\"alpha_pct\":");
    jw_u32(&jw, (uint32_t)cfg->prox.ema_alpha_pct);
    jw_raw(&jw, ",\"lock_on_disc\":");
    jw_bool(&jw, cfg->prox.lock_on_disconnect != 0U);
    jw_raw(&jw, "}");

    jw_raw(&jw, ",\"touch\":{\"enabled\":");
    jw_bool(&jw, cfg->touch.enabled != 0U);
    jw_raw(&jw, ",\"pad\":");
    jw_u32(&jw, (uint32_t)cfg->touch.touch_pad);
    jw_raw(&jw, ",\"threshold_pct\":");
    jw_u32(&jw, (uint32_t)cfg->touch.threshold_pct);
    jw_raw(&jw, ",\"hysteresis_pct\":");
    jw_u32(&jw, (uint32_t)cfg->touch.hysteresis_pct);
    jw_raw(&jw, ",\"debounce_ms\":");
    jw_u32(&jw, (uint32_t)cfg->touch.debounce_ms);
    jw_raw(&jw, ",\"long_hold_ms\":");
    jw_u32(&jw, (uint32_t)cfg->touch.long_hold_ms);
    jw_raw(&jw, ",\"baseline_alpha_pm\":");
    jw_u32(&jw, (uint32_t)cfg->touch.baseline_alpha_pm);
    jw_raw(&jw, ",\"presence_s\":");
    jw_u32(&jw, (uint32_t)cfg->touch.presence_timeout_s);
    jw_raw(&jw, "}");

    jw_raw(&jw, ",\"prox_peer\":{\"set\":");
    jw_bool(&jw, cfg->prox_peer_set != 0U);
    jw_raw(&jw, ",\"addr_type\":");
    jw_u32(&jw, (uint32_t)cfg->prox_peer_addr_type);
    jw_raw(&jw, ",\"addr\":");
    jw_mac_le(&jw, cfg->prox_peer_addr);
    jw_raw(&jw, "}}");
    return jw_finish(&jw);
}

tv_err_t tv_cli_format_macro_list(const tv_macro_vault_t *vault, char *out, size_t cap)
{
    json_writer_t jw;
    size_t i;

    if (vault == NULL || out == NULL || cap == 0U) {
        return TV_ERR_INVALID_ARG;
    }
    jw_init(&jw, out, cap);
    jw_raw(&jw, "{\"ok\":true,\"cmd\":\"MACRO_LIST\",\"slots\":[");
    for (i = 0U; i < TV_MAX_MACROS; i++) {
        const tv_macro_slot_t *s = &vault->slots[i];
        char label_safe[TV_MACRO_LABEL_MAX + 1];

        if (i > 0U) {
            jw_char(&jw, ',');
        }
        memcpy(label_safe, s->label, TV_MACRO_LABEL_MAX);
        label_safe[TV_MACRO_LABEL_MAX] = '\0';

        jw_raw(&jw, "{\"slot\":");
        jw_u32(&jw, (uint32_t)i);
        jw_raw(&jw, ",\"active\":");
        jw_bool(&jw, s->active != 0U);
        jw_raw(&jw, ",\"trigger\":");
        jw_u32(&jw, (uint32_t)s->trigger);
        jw_raw(&jw, ",\"enter\":");
        jw_bool(&jw, s->append_enter != 0U);
        jw_raw(&jw, ",\"label\":");
        jw_escaped_str(&jw, s->active ? label_safe : "");
        jw_raw(&jw, ",\"len\":");
        jw_u32(&jw, s->active ? (uint32_t)s->secret_len : 0U);
        jw_raw(&jw, "}");
    }
    jw_raw(&jw, "]}");
    return jw_finish(&jw);
}

tv_err_t tv_cli_format_ble_status(const tv_cli_status_t *st, const tv_device_config_t *cfg, char *out, size_t cap)
{
    json_writer_t jw;

    if (st == NULL || cfg == NULL || out == NULL || cap == 0U) {
        return TV_ERR_INVALID_ARG;
    }
    jw_init(&jw, out, cap);
    jw_raw(&jw, "{\"ok\":true,\"cmd\":\"BLE_STATUS\",\"hid_conn\":");
    jw_bool(&jw, st->ble_hid_connected);
    jw_raw(&jw, ",\"hid_enc\":");
    jw_bool(&jw, st->ble_hid_encrypted);
    jw_raw(&jw, ",\"prox_conn\":");
    jw_bool(&jw, st->ble_prox_connected);
    jw_raw(&jw, ",\"prox_state\":");
    jw_escaped_str(&jw, prox_state_to_str(st->prox_state));
    jw_raw(&jw, ",\"rssi\":");
    jw_i32(&jw, (int32_t)st->rssi_dbm);
    jw_raw(&jw, ",\"lock_count\":");
    jw_u32(&jw, st->lock_count);
    jw_raw(&jw, ",\"prox_peer\":{\"set\":");
    jw_bool(&jw, cfg->prox_peer_set != 0U);
    jw_raw(&jw, ",\"addr_type\":");
    jw_u32(&jw, (uint32_t)cfg->prox_peer_addr_type);
    jw_raw(&jw, ",\"addr\":");
    jw_mac_le(&jw, cfg->prox_peer_addr);
    jw_raw(&jw, "}}");
    return jw_finish(&jw);
}

tv_err_t tv_cli_format_ble_scan(const tv_cli_scan_peer_t *peers, size_t count, char *out, size_t cap)
{
    json_writer_t jw;
    size_t i;

    if ((peers == NULL && count > 0U) || out == NULL || cap == 0U) {
        return TV_ERR_INVALID_ARG;
    }
    jw_init(&jw, out, cap);
    jw_raw(&jw, "{\"ok\":true,\"cmd\":\"BLE_SCAN\",\"peers\":[");
    for (i = 0U; i < count; i++) {
        char name_safe[sizeof(peers[i].name)];

        if (i > 0U) {
            jw_char(&jw, ',');
        }
        memcpy(name_safe, peers[i].name, sizeof(name_safe) - 1U);
        name_safe[sizeof(name_safe) - 1U] = '\0';

        jw_raw(&jw, "{\"addr\":");
        jw_mac_le(&jw, peers[i].addr);
        jw_raw(&jw, ",\"addr_type\":");
        jw_u32(&jw, (uint32_t)peers[i].addr_type);
        jw_raw(&jw, ",\"rssi\":");
        jw_i32(&jw, (int32_t)peers[i].rssi);
        jw_raw(&jw, ",\"name\":");
        jw_escaped_str(&jw, name_safe);
        jw_raw(&jw, "}");
    }
    jw_raw(&jw, "]}");
    return jw_finish(&jw);
}

tv_err_t tv_cli_format_ble_bonds(const tv_cli_bond_peer_t *bonds, size_t count, char *out, size_t cap)
{
    json_writer_t jw;
    size_t i;

    if ((bonds == NULL && count > 0U) || out == NULL || cap == 0U) {
        return TV_ERR_INVALID_ARG;
    }
    jw_init(&jw, out, cap);
    jw_raw(&jw, "{\"ok\":true,\"cmd\":\"BLE_BONDS\",\"bonds\":[");
    for (i = 0U; i < count; i++) {
        if (i > 0U) {
            jw_char(&jw, ',');
        }
        jw_raw(&jw, "{\"addr\":");
        jw_mac_le(&jw, bonds[i].addr);
        jw_raw(&jw, ",\"addr_type\":");
        jw_u32(&jw, (uint32_t)bonds[i].addr_type);
        jw_raw(&jw, ",\"irk\":");
        jw_bool(&jw, bonds[i].irk_present);
        jw_raw(&jw, ",\"hid_host\":");
        jw_bool(&jw, bonds[i].is_hid_host);
        jw_raw(&jw, "}");
    }
    jw_raw(&jw, "]}");
    return jw_finish(&jw);
}

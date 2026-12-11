#ifndef TV_TYPES_H
#define TV_TYPES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TV_VERSION_STR          "1.0.0"
#define TV_MAX_MACROS           8U
#define TV_MACRO_LABEL_MAX      24U
#define TV_MACRO_SECRET_MAX     128U
#define TV_PIN_MIN_LEN          4U
#define TV_PIN_MAX_LEN          64U
#define TV_VAULT_MAGIC          0x54564C54UL
#define TV_DEVCFG_MAGIC         0x54564346UL
#define TV_VAULT_FORMAT_VER     1U
#define TV_DEVCFG_FORMAT_VER    1U
#define TV_DEVCFG_PACKED_LEN    54U
#define TV_SALT_LEN             16U
#define TV_IV_LEN               12U
#define TV_TAG_LEN              16U
#define TV_KDF_MIN_ITERS        10000U
#define TV_KDF_DEFAULT_ITERS    20000U
#define TV_KDF_MAX_ITERS        200000U
#define TV_UNLOCK_MAX_FAILS     5U
#define TV_UNLOCK_LOCKOUT_MS    30000U

typedef enum {
    TV_OK = 0,
    TV_ERR_INVALID_ARG = -1,
    TV_ERR_BUF_TOO_SMALL = -2,
    TV_ERR_AUTH_FAILED = -3,
    TV_ERR_CORRUPT_DATA = -4,
    TV_ERR_LOCKED = -5,
    TV_ERR_NOT_FOUND = -6,
    TV_ERR_FULL = -7,
    TV_ERR_CRYPTO_FAIL = -8,
    TV_ERR_UNSUPPORTED_CHAR = -9,
    TV_ERR_PARSE = -10,
    TV_ERR_RATE_LIMITED = -11
} tv_err_t;

typedef enum {
    TV_OS_WINDOWS = 0,
    TV_OS_MACOS   = 1,
    TV_OS_LINUX   = 2
} tv_os_t;

typedef enum {
    TV_PROX_MODE_CONN_RSSI = 0,
    TV_PROX_MODE_IRK_SCAN  = 1,
    TV_PROX_MODE_HYBRID    = 2
} tv_prox_mode_t;

typedef enum {
    TV_TRIGGER_CLI_ONLY  = 0,
    TV_TRIGGER_SHORT_TAP = 1,
    TV_TRIGGER_LONG_HOLD = 2
} tv_macro_trigger_t;

typedef struct {
    int8_t lock_rssi_dbm;
    int8_t unlock_rssi_dbm;
    uint32_t away_grace_ms;
    uint32_t disconnect_grace_ms;
    uint32_t cooldown_ms;
    uint16_t poll_interval_ms;
    uint8_t ema_alpha_pct;
    uint8_t mode;
    uint8_t enabled;
    uint8_t lock_on_disconnect;
} tv_prox_config_t;

typedef struct {
    uint8_t touch_pad;
    uint16_t threshold_pct;
    uint16_t hysteresis_pct;
    uint16_t debounce_ms;
    uint16_t long_hold_ms;
    uint16_t baseline_alpha_pm;
    uint8_t presence_timeout_s;
    uint8_t enabled;
} tv_touch_config_t;

typedef struct {
    uint8_t active;
    uint8_t trigger;
    uint8_t append_enter;
    uint8_t secret_len;
    char label[TV_MACRO_LABEL_MAX + 1];
    uint8_t secret[TV_MACRO_SECRET_MAX];
} tv_macro_slot_t;

typedef struct {
    tv_os_t target_os;
    tv_prox_config_t prox;
    tv_touch_config_t touch;
    uint8_t prox_peer_set;
    uint8_t prox_peer_addr_type;
    uint8_t prox_peer_addr[6];
    uint8_t prox_gate_unlock;
} tv_device_config_t;

typedef struct {
    tv_macro_slot_t slots[TV_MAX_MACROS];
} tv_macro_vault_t;

void tv_device_config_init_defaults(tv_device_config_t *out);
void tv_macro_vault_init_empty(tv_macro_vault_t *out);
tv_err_t tv_device_config_pack(const tv_device_config_t *cfg, uint8_t *out_buf, size_t cap, size_t *out_len);
tv_err_t tv_device_config_unpack(const uint8_t *buf, size_t len, tv_device_config_t *out_cfg);

#ifdef __cplusplus
}
#endif

#endif

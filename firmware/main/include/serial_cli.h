#ifndef SERIAL_CLI_H
#define SERIAL_CLI_H

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "tv_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    SemaphoreHandle_t lock;
    tv_device_config_t cfg;
    tv_macro_vault_t vault;
    bool vault_unlocked;
    char active_pin[TV_PIN_MAX_LEN + 1];
    size_t active_pin_len;
    uint8_t unlock_fail_count;
    uint64_t unlock_lockout_until_ms;
} tv_app_state_t;

esp_err_t serial_cli_init(tv_app_state_t *state);
void serial_cli_vault_lock(tv_app_state_t *state);

#ifdef __cplusplus
}
#endif

#endif

#include "ble_hid_service.h"
#include "ble_proximity.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_vault.h"
#include "serial_cli.h"
#include "touch_driver.h"
#include "tv_crypto.h"

#include <string.h>

#define TV_MAIN_LOOP_PERIOD_MS 20U
#define TV_PROX_TICK_PERIOD_MS 100U

static const char *TAG = "tv_main";
static tv_app_state_t s_app_state;

static uint64_t now_millis(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000LL);
}

static void on_proximity_lock_triggered(void)
{
    tv_os_t target_os;

    xSemaphoreTake(s_app_state.lock, portMAX_DELAY);
    target_os = s_app_state.cfg.target_os;
    if (s_app_state.cfg.prox_gate_unlock == 0U) {
        serial_cli_vault_lock(&s_app_state);
    } else {
        touch_driver_clear_presence();
    }
    xSemaphoreGive(s_app_state.lock);

    if (ble_hid_is_ready()) {
        ble_hid_send_lock_sequence(target_os);
    }
}

static void dispatch_touch_macro(tv_macro_trigger_t trigger)
{
    uint8_t secret_copy[TV_MACRO_SECRET_MAX];
    size_t secret_len = 0U;
    bool append_enter = false;
    bool found = false;
    bool prox_gate = false;
    size_t i;

    xSemaphoreTake(s_app_state.lock, portMAX_DELAY);
    prox_gate = (s_app_state.cfg.prox_gate_unlock != 0U);
    xSemaphoreGive(s_app_state.lock);

    if (prox_gate && !ble_proximity_is_peer_near()) {
        return;
    }

    xSemaphoreTake(s_app_state.lock, portMAX_DELAY);
    if (s_app_state.vault_unlocked) {
        for (i = 0U; i < TV_MAX_MACROS; i++) {
            const tv_macro_slot_t *slot = &s_app_state.vault.slots[i];
            if (slot->active != 0U && slot->trigger == (uint8_t)trigger && slot->secret_len > 0U) {
                secret_len = slot->secret_len;
                append_enter = (slot->append_enter != 0U);
                memcpy(secret_copy, slot->secret, secret_len);
                found = true;
                break;
            }
        }
    }
    xSemaphoreGive(s_app_state.lock);

    if (found && ble_hid_is_ready()) {
        ble_hid_send_string(secret_copy, secret_len, append_enter);
    }
    tv_crypto_zeroize(secret_copy, sizeof(secret_copy));
}

void app_main(void)
{
    uint64_t last_prox_tick_ms = 0ULL;

    esp_log_level_set("*", ESP_LOG_WARN);

    memset(&s_app_state, 0, sizeof(s_app_state));
    tv_device_config_init_defaults(&s_app_state.cfg);
    tv_macro_vault_init_empty(&s_app_state.vault);
    s_app_state.lock = xSemaphoreCreateMutex();
    if (s_app_state.lock == NULL) {
        ESP_LOGE(TAG, "Failed to allocate app state mutex");
        return;
    }

    ESP_ERROR_CHECK(nvs_vault_init());
    if (nvs_vault_load_config(&s_app_state.cfg) != TV_OK) {
        ESP_LOGW(TAG, "Config invalid or corrupt; using defaults");
    }

    ESP_ERROR_CHECK(touch_driver_init(&s_app_state.cfg.touch));
    ESP_ERROR_CHECK(ble_proximity_init(&s_app_state.cfg, on_proximity_lock_triggered));
    ESP_ERROR_CHECK(serial_cli_init(&s_app_state));

    for (;;) {
        uint64_t now_ms = now_millis();
        tv_touch_event_t evt = touch_driver_poll(now_ms);

        if (evt == TV_TOUCH_EVT_SHORT_TAP) {
            dispatch_touch_macro(TV_TRIGGER_SHORT_TAP);
        } else if (evt == TV_TOUCH_EVT_LONG_HOLD) {
            dispatch_touch_macro(TV_TRIGGER_LONG_HOLD);
        }

        if (now_ms - last_prox_tick_ms >= TV_PROX_TICK_PERIOD_MS) {
            last_prox_tick_ms = now_ms;
            ble_proximity_tick(now_ms);
        }

        vTaskDelay(pdMS_TO_TICKS(TV_MAIN_LOOP_PERIOD_MS));
    }
}

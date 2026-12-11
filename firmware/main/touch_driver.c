#include "touch_driver.h"

#include "driver/touch_pad.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "tv_touch_drv";

static tv_touch_ctx_t s_touch_ctx;
static SemaphoreHandle_t s_touch_mutex = NULL;
static bool s_hw_initialized = false;
static uint16_t s_last_raw = 0U;

static esp_err_t configure_pad_hw(uint8_t pad_num)
{
    esp_err_t err;

    if (pad_num > 9U) {
        return ESP_ERR_INVALID_ARG;
    }
    if (pad_num == 1U || pad_num == 2U || pad_num == 5U) {
        ESP_LOGW(TAG, "Touch pad %u shares an ESP32 boot strapping pin", pad_num);
    }

    err = touch_pad_config((touch_pad_t)pad_num, 0);
    if (err != ESP_OK) {
        return err;
    }
    return ESP_OK;
}

esp_err_t touch_driver_init(const tv_touch_config_t *cfg)
{
    esp_err_t err;

    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_touch_mutex == NULL) {
        s_touch_mutex = xSemaphoreCreateMutex();
        if (s_touch_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    if (!s_hw_initialized) {
        err = touch_pad_init();
        if (err != ESP_OK) {
            return err;
        }
        touch_pad_set_fsm_mode(TOUCH_FSM_MODE_TIMER);
        touch_pad_set_voltage(TOUCH_HVOLT_2V7, TOUCH_LVOLT_0V5, TOUCH_HVOLT_ATTEN_1V);
        err = configure_pad_hw(cfg->touch_pad);
        if (err != ESP_OK) {
            return err;
        }
        err = touch_pad_filter_start(10);
        if (err != ESP_OK) {
            return err;
        }
        s_hw_initialized = true;
    }

    xSemaphoreTake(s_touch_mutex, portMAX_DELAY);
    tv_touch_init(&s_touch_ctx, cfg);
    s_last_raw = 0U;
    xSemaphoreGive(s_touch_mutex);

    return ESP_OK;
}

tv_err_t touch_driver_reconfigure(const tv_touch_config_t *cfg)
{
    uint8_t old_pad;
    tv_err_t rc;

    if (cfg == NULL || !s_hw_initialized || s_touch_mutex == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_touch_mutex, portMAX_DELAY);
    old_pad = s_touch_ctx.cfg.touch_pad;
    if (cfg->touch_pad != old_pad) {
        if (configure_pad_hw(cfg->touch_pad) != ESP_OK) {
            xSemaphoreGive(s_touch_mutex);
            return TV_ERR_INVALID_ARG;
        }
        rc = tv_touch_update_config(&s_touch_ctx, cfg);
        if (rc == TV_OK) {
            tv_touch_reset(&s_touch_ctx);
            s_last_raw = 0U;
        }
    } else {
        rc = tv_touch_update_config(&s_touch_ctx, cfg);
    }
    xSemaphoreGive(s_touch_mutex);
    return rc;
}

tv_touch_event_t touch_driver_poll(uint64_t now_ms)
{
    uint16_t raw = 0U;
    tv_touch_event_t evt = TV_TOUCH_EVT_NONE;
    uint8_t pad;

    if (!s_hw_initialized || s_touch_mutex == NULL) {
        return TV_TOUCH_EVT_NONE;
    }

    xSemaphoreTake(s_touch_mutex, portMAX_DELAY);
    pad = s_touch_ctx.cfg.touch_pad;
    if (s_touch_ctx.cfg.enabled && pad <= 9U) {
        if (touch_pad_read_filtered((touch_pad_t)pad, &raw) == ESP_OK) {
            s_last_raw = raw;
            evt = tv_touch_sample(&s_touch_ctx, raw, now_ms);
        }
    }
    xSemaphoreGive(s_touch_mutex);

    return evt;
}

bool touch_driver_has_presence(uint64_t now_ms)
{
    bool present;

    if (!s_hw_initialized || s_touch_mutex == NULL) {
        return false;
    }

    xSemaphoreTake(s_touch_mutex, portMAX_DELAY);
    present = tv_touch_has_presence(&s_touch_ctx, now_ms);
    xSemaphoreGive(s_touch_mutex);
    return present;
}

void touch_driver_clear_presence(void)
{
    if (!s_hw_initialized || s_touch_mutex == NULL) {
        return;
    }

    xSemaphoreTake(s_touch_mutex, portMAX_DELAY);
    tv_touch_clear_presence(&s_touch_ctx);
    xSemaphoreGive(s_touch_mutex);
}

void touch_driver_get_telemetry(
    uint16_t *out_raw,
    uint16_t *out_baseline,
    bool *out_pressed,
    bool *out_presence,
    uint64_t now_ms)
{
    if (!s_hw_initialized || s_touch_mutex == NULL) {
        if (out_raw) *out_raw = 0U;
        if (out_baseline) *out_baseline = 0U;
        if (out_pressed) *out_pressed = false;
        if (out_presence) *out_presence = false;
        return;
    }

    xSemaphoreTake(s_touch_mutex, portMAX_DELAY);
    if (out_raw) {
        *out_raw = s_last_raw;
    }
    if (out_baseline) {
        *out_baseline = tv_touch_get_baseline(&s_touch_ctx);
    }
    if (out_pressed) {
        *out_pressed = s_touch_ctx.is_pressed;
    }
    if (out_presence) {
        *out_presence = tv_touch_has_presence(&s_touch_ctx, now_ms);
    }
    xSemaphoreGive(s_touch_mutex);
}

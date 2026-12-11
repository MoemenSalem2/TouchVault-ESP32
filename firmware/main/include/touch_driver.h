#ifndef TOUCH_DRIVER_H
#define TOUCH_DRIVER_H

#include "esp_err.h"
#include "tv_touch.h"
#include "tv_types.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t touch_driver_init(const tv_touch_config_t *cfg);
tv_err_t touch_driver_reconfigure(const tv_touch_config_t *cfg);
tv_touch_event_t touch_driver_poll(uint64_t now_ms);
bool touch_driver_has_presence(uint64_t now_ms);
void touch_driver_clear_presence(void);
void touch_driver_get_telemetry(
    uint16_t *out_raw,
    uint16_t *out_baseline,
    bool *out_pressed,
    bool *out_presence,
    uint64_t now_ms);

#ifdef __cplusplus
}
#endif

#endif

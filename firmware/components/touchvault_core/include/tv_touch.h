#ifndef TV_TOUCH_H
#define TV_TOUCH_H

#include "tv_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TV_TOUCH_EVT_NONE        = 0,
    TV_TOUCH_EVT_PRESS_START = 1,
    TV_TOUCH_EVT_SHORT_TAP   = 2,
    TV_TOUCH_EVT_LONG_HOLD   = 3,
    TV_TOUCH_EVT_RELEASE     = 4
} tv_touch_event_t;

typedef struct {
    tv_touch_config_t cfg;
    uint32_t baseline_q8;
    uint16_t last_raw;
    uint8_t cal_count;
    bool calibrated;
    bool debouncing_press;
    bool debouncing_release;
    bool is_pressed;
    bool hold_emitted;
    bool presence_active;
    uint64_t debounce_start_ms;
    uint64_t press_confirmed_ms;
    uint64_t presence_confirmed_until_ms;
} tv_touch_ctx_t;

void tv_touch_init(tv_touch_ctx_t *ctx, const tv_touch_config_t *cfg);
tv_err_t tv_touch_update_config(tv_touch_ctx_t *ctx, const tv_touch_config_t *cfg);
tv_touch_event_t tv_touch_sample(tv_touch_ctx_t *ctx, uint16_t raw_val, uint64_t now_ms);
bool tv_touch_has_presence(const tv_touch_ctx_t *ctx, uint64_t now_ms);
void tv_touch_clear_presence(tv_touch_ctx_t *ctx);
void tv_touch_reset(tv_touch_ctx_t *ctx);
uint16_t tv_touch_get_baseline(const tv_touch_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif

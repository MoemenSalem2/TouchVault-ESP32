#include "tv_touch.h"

#include <string.h>

static bool touch_cfg_is_valid(const tv_touch_config_t *cfg)
{
    if (cfg == NULL) {
        return false;
    }
    if (cfg->touch_pad > 9U ||
        cfg->threshold_pct < 5U || cfg->threshold_pct > 60U ||
        cfg->hysteresis_pct < 2U || cfg->hysteresis_pct > 40U ||
        cfg->hysteresis_pct >= cfg->threshold_pct ||
        cfg->debounce_ms < 10U || cfg->debounce_ms > 500U ||
        cfg->long_hold_ms < 400U || cfg->long_hold_ms > 5000U ||
        cfg->baseline_alpha_pm < 1U || cfg->baseline_alpha_pm > 200U ||
        cfg->presence_timeout_s < 1U || cfg->presence_timeout_s > 60U ||
        cfg->enabled > 1U) {
        return false;
    }
    return true;
}

void tv_touch_init(tv_touch_ctx_t *ctx, const tv_touch_config_t *cfg)
{
    if (ctx == NULL) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    if (touch_cfg_is_valid(cfg)) {
        ctx->cfg = *cfg;
    } else {
        tv_device_config_t def;
        tv_device_config_init_defaults(&def);
        ctx->cfg = def.touch;
    }
}

tv_err_t tv_touch_update_config(tv_touch_ctx_t *ctx, const tv_touch_config_t *cfg)
{
    if (ctx == NULL || !touch_cfg_is_valid(cfg)) {
        return TV_ERR_INVALID_ARG;
    }
    ctx->cfg = *cfg;
    if (ctx->cfg.enabled == 0U) {
        ctx->debouncing_press = false;
        ctx->debouncing_release = false;
        ctx->is_pressed = false;
        ctx->hold_emitted = false;
        ctx->presence_active = false;
        ctx->presence_confirmed_until_ms = 0ULL;
    }
    return TV_OK;
}

tv_touch_event_t tv_touch_sample(tv_touch_ctx_t *ctx, uint16_t raw_val, uint64_t now_ms)
{
    uint32_t base;
    uint32_t press_level;
    uint32_t release_level;

    if (ctx == NULL || ctx->cfg.enabled == 0U || raw_val == 0U) {
        return TV_TOUCH_EVT_NONE;
    }

    ctx->last_raw = raw_val;

    if (!ctx->calibrated) {
        ctx->baseline_q8 += ((uint32_t)raw_val << 8);
        ctx->cal_count++;
        if (ctx->cal_count >= 8U) {
            ctx->baseline_q8 /= 8U;
            ctx->calibrated = true;
        }
        return TV_TOUCH_EVT_NONE;
    }

    base = (ctx->baseline_q8 + 128U) >> 8;
    press_level = (base * (100U - (uint32_t)ctx->cfg.threshold_pct)) / 100U;
    release_level = (base * (100U - (uint32_t)ctx->cfg.hysteresis_pct)) / 100U;

    if (!ctx->is_pressed) {
        if ((uint32_t)raw_val <= press_level) {
            if (!ctx->debouncing_press) {
                ctx->debouncing_press = true;
                ctx->debounce_start_ms = now_ms;
            } else if (now_ms >= ctx->debounce_start_ms &&
                       (now_ms - ctx->debounce_start_ms) >= ctx->cfg.debounce_ms) {
                ctx->debouncing_press = false;
                ctx->debouncing_release = false;
                ctx->is_pressed = true;
                ctx->hold_emitted = false;
                ctx->press_confirmed_ms = now_ms;
                return TV_TOUCH_EVT_PRESS_START;
            }
        } else {
            uint64_t sample_q8 = (uint64_t)raw_val << 8;
            uint64_t alpha = (uint64_t)ctx->cfg.baseline_alpha_pm;

            ctx->debouncing_press = false;
            /* Track slow environmental drift only while pad is idle and not debouncing. */
            ctx->baseline_q8 = (uint32_t)((alpha * sample_q8 +
                                           (1000ULL - alpha) * (uint64_t)ctx->baseline_q8) /
                                          1000ULL);
        }
        return TV_TOUCH_EVT_NONE;
    }

    if ((uint32_t)raw_val >= release_level) {
        if (!ctx->debouncing_release) {
            ctx->debouncing_release = true;
            ctx->debounce_start_ms = now_ms;
        } else if (now_ms >= ctx->debounce_start_ms &&
                   (now_ms - ctx->debounce_start_ms) >= ctx->cfg.debounce_ms) {
            ctx->debouncing_release = false;
            ctx->is_pressed = false;
            if (!ctx->hold_emitted) {
                ctx->presence_active = true;
                ctx->presence_confirmed_until_ms =
                    now_ms + (uint64_t)ctx->cfg.presence_timeout_s * 1000ULL;
                return TV_TOUCH_EVT_SHORT_TAP;
            }
            return TV_TOUCH_EVT_RELEASE;
        }
    } else {
        ctx->debouncing_release = false;
    }

    if (!ctx->hold_emitted && now_ms >= ctx->press_confirmed_ms &&
        (now_ms - ctx->press_confirmed_ms) >= ctx->cfg.long_hold_ms) {
        ctx->hold_emitted = true;
        ctx->presence_active = true;
        ctx->presence_confirmed_until_ms =
            now_ms + (uint64_t)ctx->cfg.presence_timeout_s * 1000ULL;
        return TV_TOUCH_EVT_LONG_HOLD;
    }

    return TV_TOUCH_EVT_NONE;
}

bool tv_touch_has_presence(const tv_touch_ctx_t *ctx, uint64_t now_ms)
{
    if (ctx == NULL || ctx->cfg.enabled == 0U) {
        return false;
    }
    if (ctx->is_pressed) {
        return true;
    }
    return ctx->presence_active && (now_ms <= ctx->presence_confirmed_until_ms);
}

void tv_touch_clear_presence(tv_touch_ctx_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
    ctx->presence_active = false;
    ctx->presence_confirmed_until_ms = 0ULL;
}

void tv_touch_reset(tv_touch_ctx_t *ctx)
{
    tv_touch_config_t saved;

    if (ctx == NULL) {
        return;
    }
    saved = ctx->cfg;
    memset(ctx, 0, sizeof(*ctx));
    ctx->cfg = saved;
}

uint16_t tv_touch_get_baseline(const tv_touch_ctx_t *ctx)
{
    if (ctx == NULL || !ctx->calibrated) {
        return 0U;
    }
    return (uint16_t)((ctx->baseline_q8 + 128U) >> 8);
}

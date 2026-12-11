#include "tv_touch.h"

#include <stdio.h>

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (cond) {                                                          \
            (*passed)++;                                                     \
        } else {                                                             \
            (*failed)++;                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                    \
    } while (0)

static tv_touch_config_t make_touch_cfg(void)
{
    tv_device_config_t dev;
    tv_device_config_init_defaults(&dev);
    return dev.touch;
}

static void calibrate_baseline(tv_touch_ctx_t *ctx, uint16_t level, uint64_t *now_ms)
{
    int i;
    for (i = 0; i < 8; i++) {
        tv_touch_sample(ctx, level, *now_ms);
        *now_ms += 20ULL;
    }
}

static void test_calibration_and_baseline_tracking(int *passed, int *failed)
{
    tv_touch_ctx_t ctx;
    tv_touch_config_t cfg = make_touch_cfg();
    uint64_t t = 0ULL;
    int i;
    uint16_t frozen_base;

    cfg.baseline_alpha_pm = 100U;
    tv_touch_init(&ctx, &cfg);

    /* Unconfirmed presence at t=0 before any touch must be false. */
    CHECK(tv_touch_has_presence(&ctx, 0ULL) == false);
    CHECK(ctx.calibrated == false);

    /* Raw sample 0 is invalid/shorted and must be ignored during calibration. */
    for (i = 0; i < 4; i++) {
        CHECK(tv_touch_sample(&ctx, 0U, t) == TV_TOUCH_EVT_NONE);
        t += 20ULL;
    }
    CHECK(ctx.cal_count == 0U);
    CHECK(ctx.calibrated == false);

    for (i = 0; i < 4; i++) {
        tv_touch_sample(&ctx, 900U, t);
        t += 20ULL;
    }
    for (i = 0; i < 3; i++) {
        tv_touch_sample(&ctx, 1100U, t);
        t += 20ULL;
    }
    CHECK(ctx.calibrated == false);
    tv_touch_sample(&ctx, 1100U, t);
    t += 20ULL;
    CHECK(ctx.calibrated == true);
    CHECK(tv_touch_get_baseline(&ctx) == 1000U);
    CHECK(tv_touch_has_presence(&ctx, 0ULL) == false);

    /* Drift tracking when untouched shifts baseline toward steady readings. */
    for (i = 0; i < 20; i++) {
        tv_touch_sample(&ctx, 1080U, t);
        t += 20ULL;
    }
    CHECK(tv_touch_get_baseline(&ctx) > 1030U);

    /* Baseline must freeze while debouncing_press or is_pressed. */
    frozen_base = tv_touch_get_baseline(&ctx);
    tv_touch_sample(&ctx, 600U, t);
    CHECK(ctx.debouncing_press == true);
    CHECK(tv_touch_get_baseline(&ctx) == frozen_base);
    t += cfg.debounce_ms;
    CHECK(tv_touch_sample(&ctx, 600U, t) == TV_TOUCH_EVT_PRESS_START);
    CHECK(ctx.is_pressed == true);
    CHECK(tv_touch_get_baseline(&ctx) == frozen_base);

    t += 20ULL;
    tv_touch_sample(&ctx, 600U, t);
    CHECK(tv_touch_get_baseline(&ctx) == frozen_base);
}

static void test_debounce_glitch_and_hysteresis(int *passed, int *failed)
{
    tv_touch_ctx_t ctx;
    tv_touch_config_t cfg = make_touch_cfg();
    uint64_t t = 100ULL;

    cfg.threshold_pct = 18U;  /* press_level = 820 for baseline 1000 */
    cfg.hysteresis_pct = 8U;  /* release_level = 920 for baseline 1000 */
    cfg.debounce_ms = 45U;
    cfg.long_hold_ms = 1200U;
    cfg.presence_timeout_s = 10U;

    tv_touch_init(&ctx, &cfg);
    calibrate_baseline(&ctx, 1000U, &t);

    /* Transient drop shorter than debounce_ms must be rejected. */
    CHECK(tv_touch_sample(&ctx, 750U, 500ULL) == TV_TOUCH_EVT_NONE);
    CHECK(tv_touch_sample(&ctx, 750U, 530ULL) == TV_TOUCH_EVT_NONE);
    CHECK(tv_touch_sample(&ctx, 980U, 540ULL) == TV_TOUCH_EVT_NONE);
    CHECK(ctx.is_pressed == false);
    CHECK(tv_touch_has_presence(&ctx, 540ULL) == false);

    /* Sustained press for >= debounce_ms triggers PRESS_START. */
    CHECK(tv_touch_sample(&ctx, 800U, 600ULL) == TV_TOUCH_EVT_NONE);
    CHECK(tv_touch_sample(&ctx, 800U, 644ULL) == TV_TOUCH_EVT_NONE);
    CHECK(tv_touch_sample(&ctx, 800U, 645ULL) == TV_TOUCH_EVT_PRESS_START);
    CHECK(ctx.is_pressed == true);
    CHECK(tv_touch_has_presence(&ctx, 645ULL) == true);

    /* Values in hysteresis deadband (820 < 870 < 920) must keep press active. */
    CHECK(tv_touch_sample(&ctx, 870U, 700ULL) == TV_TOUCH_EVT_NONE);
    CHECK(tv_touch_sample(&ctx, 870U, 780ULL) == TV_TOUCH_EVT_NONE);
    CHECK(ctx.is_pressed == true);

    /* Rising >= release_level (920) for >= debounce_ms emits SHORT_TAP. */
    CHECK(tv_touch_sample(&ctx, 925U, 800ULL) == TV_TOUCH_EVT_NONE);
    CHECK(tv_touch_sample(&ctx, 925U, 844ULL) == TV_TOUCH_EVT_NONE);
    CHECK(tv_touch_sample(&ctx, 925U, 845ULL) == TV_TOUCH_EVT_SHORT_TAP);
    CHECK(ctx.is_pressed == false);

    /* Presence stays active through presence_timeout_s (10s) and expires after. */
    CHECK(tv_touch_has_presence(&ctx, 845ULL) == true);
    CHECK(tv_touch_has_presence(&ctx, 10845ULL) == true);
    CHECK(tv_touch_has_presence(&ctx, 10846ULL) == false);
}

static void test_long_hold_and_presence_control(int *passed, int *failed)
{
    tv_touch_ctx_t ctx;
    tv_touch_config_t cfg = make_touch_cfg();
    uint64_t t = 0ULL;

    cfg.debounce_ms = 40U;
    cfg.long_hold_ms = 1200U;
    cfg.presence_timeout_s = 5U;

    tv_touch_init(&ctx, &cfg);
    calibrate_baseline(&ctx, 1000U, &t);

    CHECK(tv_touch_sample(&ctx, 700U, 1000ULL) == TV_TOUCH_EVT_NONE);
    CHECK(tv_touch_sample(&ctx, 700U, 1040ULL) == TV_TOUCH_EVT_PRESS_START);

    CHECK(tv_touch_sample(&ctx, 700U, 2239ULL) == TV_TOUCH_EVT_NONE);
    CHECK(tv_touch_sample(&ctx, 700U, 2240ULL) == TV_TOUCH_EVT_LONG_HOLD);

    /* Releasing after LONG_HOLD emits RELEASE (not SHORT_TAP). */
    CHECK(tv_touch_sample(&ctx, 990U, 2300ULL) == TV_TOUCH_EVT_NONE);
    CHECK(tv_touch_sample(&ctx, 990U, 2340ULL) == TV_TOUCH_EVT_RELEASE);
    CHECK(ctx.is_pressed == false);

    CHECK(tv_touch_has_presence(&ctx, 2340ULL) == true);
    tv_touch_clear_presence(&ctx);
    CHECK(tv_touch_has_presence(&ctx, 2340ULL) == false);

    /* Disabled mode ignores samples and reports no presence. */
    cfg.enabled = 0U;
    CHECK(tv_touch_update_config(&ctx, &cfg) == TV_OK);
    CHECK(tv_touch_sample(&ctx, 500U, 3000ULL) == TV_TOUCH_EVT_NONE);
    CHECK(tv_touch_has_presence(&ctx, 3000ULL) == false);

    /* Invalid config (hysteresis >= threshold) rejected. */
    cfg.enabled = 1U;
    cfg.hysteresis_pct = 20U;
    cfg.threshold_pct = 18U;
    CHECK(tv_touch_update_config(&ctx, &cfg) == TV_ERR_INVALID_ARG);

    tv_touch_reset(&ctx);
    CHECK(ctx.calibrated == false);
    CHECK(tv_touch_has_presence(&ctx, 0ULL) == false);
}

int run_touch_tests(int *passed, int *failed)
{
    test_calibration_and_baseline_tracking(passed, failed);
    test_debounce_glitch_and_hysteresis(passed, failed);
    test_long_hold_and_presence_control(passed, failed);
    return (*failed == 0) ? 0 : 1;
}

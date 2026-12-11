#include "tv_proximity.h"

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

static tv_prox_config_t make_cfg(uint8_t alpha_pct)
{
    tv_device_config_t dev;
    tv_device_config_init_defaults(&dev);
    dev.prox.ema_alpha_pct = alpha_pct;
    return dev.prox;
}

static void test_hysteresis_and_grace_expiry(int *passed, int *failed)
{
    tv_prox_ctx_t ctx;
    tv_prox_config_t cfg = make_cfg(100U);

    cfg.lock_rssi_dbm = -74;
    cfg.unlock_rssi_dbm = -62;
    cfg.away_grace_ms = 6000U;
    cfg.disconnect_grace_ms = 3000U;
    cfg.cooldown_ms = 15000U;
    cfg.enabled = 1U;
    cfg.lock_on_disconnect = 1U;

    tv_prox_init(&ctx, &cfg, 0ULL);
    CHECK(ctx.state == TV_PROX_STATE_DISCONNECTED);

    CHECK(tv_prox_on_rssi(&ctx, -60, 100ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_NEAR);

    /* Deadband [-74, -62) must not trigger GRACE_WAIT from NEAR. */
    CHECK(tv_prox_on_rssi(&ctx, -74, 200ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_NEAR);
    CHECK(tv_prox_on_rssi(&ctx, -63, 300ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_NEAR);

    /* Dropping below lock_rssi_dbm starts GRACE_WAIT. */
    CHECK(tv_prox_on_rssi(&ctx, -75, 1000ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_GRACE_WAIT);

    /* Deadband recovery (-63 < -62) must NOT cancel GRACE_WAIT. */
    CHECK(tv_prox_on_rssi(&ctx, -63, 1500ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_GRACE_WAIT);

    /* Reaching unlock_rssi_dbm cancels GRACE_WAIT back to NEAR. */
    CHECK(tv_prox_on_rssi(&ctx, -62, 2000ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_NEAR);

    /* Re-enter GRACE_WAIT and let away_grace_ms expire. */
    CHECK(tv_prox_on_rssi(&ctx, -80, 5000ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_GRACE_WAIT);
    CHECK(tv_prox_tick(&ctx, 10999ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_GRACE_WAIT);
    CHECK(tv_prox_tick(&ctx, 11000ULL) == TV_PROX_ACT_TRIGGER_LOCK);
    CHECK(ctx.state == TV_PROX_STATE_LOCKED);
    CHECK(ctx.lock_count == 1U);

    /* Immediate lock when away_grace_ms == 0. */
    cfg.away_grace_ms = 0U;
    tv_prox_init(&ctx, &cfg, 0ULL);
    CHECK(tv_prox_on_rssi(&ctx, -58, 100ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_NEAR);
    CHECK(tv_prox_on_rssi(&ctx, -80, 200ULL) == TV_PROX_ACT_TRIGGER_LOCK);
    CHECK(ctx.state == TV_PROX_STATE_LOCKED);
    CHECK(ctx.lock_count == 1U);
}

static void test_stale_rssi_timeout(int *passed, int *failed)
{
    tv_prox_ctx_t ctx;
    tv_prox_config_t cfg = make_cfg(100U);

    cfg.away_grace_ms = 6000U;
    cfg.disconnect_grace_ms = 3000U;
    cfg.lock_on_disconnect = 1U;
    tv_prox_init(&ctx, &cfg, 0ULL);

    CHECK(tv_prox_on_rssi(&ctx, -58, 1000ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_NEAR);

    /* Stale timeout uses disconnect_grace_ms (3000 ms) when > 0. */
    CHECK(tv_prox_tick(&ctx, 3999ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_NEAR);
    CHECK(tv_prox_tick(&ctx, 4000ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_GRACE_WAIT);

    CHECK(tv_prox_tick(&ctx, 9999ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_GRACE_WAIT);
    CHECK(tv_prox_tick(&ctx, 10000ULL) == TV_PROX_ACT_TRIGGER_LOCK);
    CHECK(ctx.state == TV_PROX_STATE_LOCKED);

    /* Stale timeout with away_grace_ms == 0 locks immediately upon scan loss. */
    cfg.away_grace_ms = 0U;
    cfg.disconnect_grace_ms = 2500U;
    tv_prox_init(&ctx, &cfg, 0ULL);
    tv_prox_on_rssi(&ctx, -55, 1000ULL);
    CHECK(tv_prox_tick(&ctx, 3499ULL) == TV_PROX_ACT_NONE);
    CHECK(tv_prox_tick(&ctx, 3500ULL) == TV_PROX_ACT_TRIGGER_LOCK);
    CHECK(ctx.state == TV_PROX_STATE_LOCKED);
}

static void test_cooldown_suppression_and_expiry(int *passed, int *failed)
{
    tv_prox_ctx_t ctx;
    tv_prox_config_t cfg = make_cfg(100U);

    cfg.away_grace_ms = 2000U;
    cfg.disconnect_grace_ms = 3000U;
    cfg.cooldown_ms = 15000U;
    tv_prox_init(&ctx, &cfg, 0ULL);

    tv_prox_on_rssi(&ctx, -55, 100ULL);
    tv_prox_on_rssi(&ctx, -85, 200ULL);
    CHECK(tv_prox_tick(&ctx, 2200ULL) == TV_PROX_ACT_TRIGGER_LOCK);
    CHECK(ctx.state == TV_PROX_STATE_LOCKED);

    /* Repeated weak samples in LOCKED must never double-trigger. */
    CHECK(tv_prox_on_rssi(&ctx, -90, 3000ULL) == TV_PROX_ACT_NONE);
    CHECK(tv_prox_tick(&ctx, 5000ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.lock_count == 1U);

    /* Strong RSSI moves LOCKED -> COOLDOWN. */
    CHECK(tv_prox_on_rssi(&ctx, -60, 10000ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_COOLDOWN);

    /* Weak RSSI during COOLDOWN suppresses lock trigger. */
    CHECK(tv_prox_on_rssi(&ctx, -90, 12000ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_COOLDOWN);
    CHECK(tv_prox_tick(&ctx, 24999ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_COOLDOWN);

    /* Refresh strong RSSI right before cooldown expiry -> NEAR. */
    CHECK(tv_prox_on_rssi(&ctx, -60, 24000ULL) == TV_PROX_ACT_NONE);
    CHECK(tv_prox_tick(&ctx, 25000ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_NEAR);

    /* Expiry when RSSI is weak or stale -> GRACE_WAIT. */
    tv_prox_on_rssi(&ctx, -85, 26000ULL);
    CHECK(tv_prox_tick(&ctx, 28000ULL) == TV_PROX_ACT_TRIGGER_LOCK);
    CHECK(ctx.lock_count == 2U);
    tv_prox_on_rssi(&ctx, -55, 30000ULL);
    CHECK(ctx.state == TV_PROX_STATE_COOLDOWN);
    /* No fresh RSSI until cooldown expiry at 45000 (>= stale_ms) -> GRACE_WAIT. */
    CHECK(tv_prox_tick(&ctx, 45000ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_GRACE_WAIT);
}

static void test_on_disconnect_all_states(int *passed, int *failed)
{
    tv_prox_ctx_t ctx;
    tv_prox_config_t cfg = make_cfg(100U);

    cfg.away_grace_ms = 6000U;
    cfg.disconnect_grace_ms = 0U;
    cfg.cooldown_ms = 15000U;
    cfg.lock_on_disconnect = 1U;

    /* DISCONNECTED state ignores disconnect. */
    tv_prox_init(&ctx, &cfg, 0ULL);
    CHECK(tv_prox_on_disconnect(&ctx, 100ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_DISCONNECTED);

    /* NEAR with disconnect_grace_ms == 0 transitions immediately to LOCKED. */
    tv_prox_on_rssi(&ctx, -58, 200ULL);
    CHECK(ctx.state == TV_PROX_STATE_NEAR);
    CHECK(tv_prox_on_disconnect(&ctx, 300ULL) == TV_PROX_ACT_TRIGGER_LOCK);
    CHECK(ctx.state == TV_PROX_STATE_LOCKED);
    CHECK(ctx.lock_count == 1U);

    /* LOCKED and COOLDOWN must never double-trigger on disconnect. */
    CHECK(tv_prox_on_disconnect(&ctx, 400ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_LOCKED);
    CHECK(ctx.lock_count == 1U);

    tv_prox_on_rssi(&ctx, -55, 500ULL);
    CHECK(ctx.state == TV_PROX_STATE_COOLDOWN);
    CHECK(tv_prox_on_disconnect(&ctx, 600ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_COOLDOWN);
    CHECK(ctx.lock_count == 1U);

    /* GRACE_WAIT clamps remaining wait to disconnect_grace_ms from disconnect. */
    cfg.disconnect_grace_ms = 2000U;
    tv_prox_init(&ctx, &cfg, 0ULL);
    tv_prox_on_rssi(&ctx, -58, 100ULL);
    tv_prox_on_rssi(&ctx, -85, 1000ULL);
    CHECK(ctx.state == TV_PROX_STATE_GRACE_WAIT);
    CHECK(tv_prox_on_disconnect(&ctx, 1500ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_GRACE_WAIT);
    CHECK(tv_prox_tick(&ctx, 3499ULL) == TV_PROX_ACT_NONE);
    CHECK(tv_prox_tick(&ctx, 3500ULL) == TV_PROX_ACT_TRIGGER_LOCK);
    CHECK(ctx.state == TV_PROX_STATE_LOCKED);

    /* Disabling lock_on_disconnect keeps NEAR state on peer disconnect. */
    cfg.lock_on_disconnect = 0U;
    tv_prox_init(&ctx, &cfg, 0ULL);
    tv_prox_on_rssi(&ctx, -58, 100ULL);
    CHECK(tv_prox_on_disconnect(&ctx, 200ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_NEAR);
}

static void test_disabled_invalid_rssi_and_ema(int *passed, int *failed)
{
    tv_prox_ctx_t ctx;
    tv_prox_config_t cfg = make_cfg(50U);

    /* Disabled mode stays DISCONNECTED. */
    cfg.enabled = 0U;
    tv_prox_init(&ctx, &cfg, 0ULL);
    CHECK(tv_prox_on_rssi(&ctx, -50, 100ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.state == TV_PROX_STATE_DISCONNECTED);
    CHECK(tv_prox_on_disconnect(&ctx, 200ULL) == TV_PROX_ACT_NONE);
    CHECK(tv_prox_tick(&ctx, 10000ULL) == TV_PROX_ACT_NONE);

    /* Invalid RSSI values (127, 21, -128) must be ignored. */
    cfg.enabled = 1U;
    tv_prox_init(&ctx, &cfg, 0ULL);
    CHECK(tv_prox_on_rssi(&ctx, 127, 100ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.has_rssi == false);
    CHECK(tv_prox_on_rssi(&ctx, 21, 200ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.has_rssi == false);
    CHECK(tv_prox_on_rssi(&ctx, -128, 300ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.has_rssi == false);

    /* Q8 EMA smoothing with alpha = 50%. */
    CHECK(tv_prox_on_rssi(&ctx, -60, 400ULL) == TV_PROX_ACT_NONE);
    CHECK(ctx.has_rssi == true);
    CHECK(tv_prox_get_smoothed_rssi(&ctx) == -60);

    CHECK(tv_prox_on_rssi(&ctx, -80, 500ULL) == TV_PROX_ACT_NONE);
    CHECK(tv_prox_get_smoothed_rssi(&ctx) == -70);

    /* Config validation rejects inverted hysteresis. */
    cfg.lock_rssi_dbm = -60;
    cfg.unlock_rssi_dbm = -62;
    CHECK(tv_prox_update_config(&ctx, &cfg) == TV_ERR_INVALID_ARG);

    tv_prox_reset(&ctx, 600ULL);
    CHECK(ctx.state == TV_PROX_STATE_DISCONNECTED);
    CHECK(ctx.has_rssi == false);
}

int run_proximity_tests(int *passed, int *failed)
{
    test_hysteresis_and_grace_expiry(passed, failed);
    test_stale_rssi_timeout(passed, failed);
    test_cooldown_suppression_and_expiry(passed, failed);
    test_on_disconnect_all_states(passed, failed);
    test_disabled_invalid_rssi_and_ema(passed, failed);
    return (*failed == 0) ? 0 : 1;
}

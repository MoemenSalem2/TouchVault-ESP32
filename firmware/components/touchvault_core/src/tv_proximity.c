#include "tv_proximity.h"

#include <string.h>

static bool prox_cfg_is_valid(const tv_prox_config_t *cfg)
{
    if (cfg == NULL) {
        return false;
    }
    if (cfg->lock_rssi_dbm < -127 || cfg->unlock_rssi_dbm > 20 ||
        cfg->lock_rssi_dbm >= cfg->unlock_rssi_dbm) {
        return false;
    }
    if (cfg->away_grace_ms > 120000U ||
        cfg->disconnect_grace_ms > 60000U ||
        cfg->cooldown_ms < 1000U || cfg->cooldown_ms > 300000U ||
        cfg->poll_interval_ms < 100U || cfg->poll_interval_ms > 5000U ||
        cfg->ema_alpha_pct < 10U || cfg->ema_alpha_pct > 100U ||
        cfg->mode > (uint8_t)TV_PROX_MODE_HYBRID ||
        cfg->enabled > 1U || cfg->lock_on_disconnect > 1U) {
        return false;
    }
    return true;
}

static uint32_t enter_locked(tv_prox_ctx_t *ctx, uint64_t now_ms)
{
    ctx->state = TV_PROX_STATE_LOCKED;
    ctx->cooldown_until_ms = now_ms + (uint64_t)ctx->cfg.cooldown_ms;
    ctx->lock_count++;
    return TV_PROX_ACT_TRIGGER_LOCK;
}

static uint32_t prox_stale_ms(const tv_prox_config_t *cfg)
{
    return (cfg->disconnect_grace_ms > 0U) ? cfg->disconnect_grace_ms : cfg->away_grace_ms;
}

void tv_prox_init(tv_prox_ctx_t *ctx, const tv_prox_config_t *cfg, uint64_t now_ms)
{
    if (ctx == NULL) {
        return;
    }
    memset(ctx, 0, sizeof(*ctx));
    if (prox_cfg_is_valid(cfg)) {
        ctx->cfg = *cfg;
    } else {
        tv_device_config_t def;
        tv_device_config_init_defaults(&def);
        ctx->cfg = def.prox;
    }
    ctx->state = TV_PROX_STATE_DISCONNECTED;
    ctx->last_seen_ms = now_ms;
}

tv_err_t tv_prox_update_config(tv_prox_ctx_t *ctx, const tv_prox_config_t *cfg)
{
    if (ctx == NULL || !prox_cfg_is_valid(cfg)) {
        return TV_ERR_INVALID_ARG;
    }
    ctx->cfg = *cfg;
    if (ctx->cfg.enabled == 0U) {
        ctx->state = TV_PROX_STATE_DISCONNECTED;
        ctx->has_rssi = false;
        ctx->peer_connected = false;
        ctx->ema_rssi_q8 = 0;
    }
    return TV_OK;
}

uint32_t tv_prox_on_rssi(tv_prox_ctx_t *ctx, int8_t rssi_dbm, uint64_t now_ms)
{
    int32_t sample_q8;
    int32_t lock_q8;
    int32_t unlock_q8;

    if (ctx == NULL || ctx->cfg.enabled == 0U) {
        if (ctx != NULL) {
            ctx->state = TV_PROX_STATE_DISCONNECTED;
        }
        return TV_PROX_ACT_NONE;
    }

    if (rssi_dbm == 127 || rssi_dbm > 20 || rssi_dbm < -127) {
        return TV_PROX_ACT_NONE;
    }

    sample_q8 = (int32_t)rssi_dbm * 256;
    if (!ctx->has_rssi) {
        ctx->ema_rssi_q8 = sample_q8;
        ctx->has_rssi = true;
    } else {
        int32_t alpha = (int32_t)ctx->cfg.ema_alpha_pct;
        ctx->ema_rssi_q8 = (alpha * sample_q8 + (100 - alpha) * ctx->ema_rssi_q8) / 100;
    }
    ctx->last_seen_ms = now_ms;

    lock_q8 = (int32_t)ctx->cfg.lock_rssi_dbm * 256;
    unlock_q8 = (int32_t)ctx->cfg.unlock_rssi_dbm * 256;

    switch (ctx->state) {
    case TV_PROX_STATE_DISCONNECTED:
        if (ctx->ema_rssi_q8 >= lock_q8) {
            ctx->state = TV_PROX_STATE_NEAR;
        } else {
            ctx->state = TV_PROX_STATE_GRACE_WAIT;
            ctx->grace_start_ms = now_ms;
            ctx->grace_target_ms = (uint64_t)ctx->cfg.away_grace_ms;
        }
        break;

    case TV_PROX_STATE_NEAR:
        if (ctx->ema_rssi_q8 < lock_q8) {
            if (ctx->cfg.away_grace_ms == 0U) {
                return enter_locked(ctx, now_ms);
            }
            ctx->state = TV_PROX_STATE_GRACE_WAIT;
            ctx->grace_start_ms = now_ms;
            ctx->grace_target_ms = (uint64_t)ctx->cfg.away_grace_ms;
        }
        break;

    case TV_PROX_STATE_GRACE_WAIT:
        /* Require unlock_rssi_dbm to cancel grace, preventing chatter near lock_rssi_dbm. */
        if (ctx->ema_rssi_q8 >= unlock_q8) {
            ctx->state = TV_PROX_STATE_NEAR;
        } else if (now_ms >= ctx->grace_start_ms &&
                   (now_ms - ctx->grace_start_ms) >= ctx->grace_target_ms) {
            return enter_locked(ctx, now_ms);
        }
        break;

    case TV_PROX_STATE_LOCKED:
        if (ctx->ema_rssi_q8 >= unlock_q8) {
            ctx->state = TV_PROX_STATE_COOLDOWN;
            ctx->cooldown_until_ms = now_ms + (uint64_t)ctx->cfg.cooldown_ms;
        }
        break;

    case TV_PROX_STATE_COOLDOWN:
        break;
    }

    return TV_PROX_ACT_NONE;
}

uint32_t tv_prox_on_disconnect(tv_prox_ctx_t *ctx, uint64_t now_ms)
{
    if (ctx == NULL) {
        return TV_PROX_ACT_NONE;
    }
    ctx->peer_connected = false;
    if (ctx->cfg.enabled == 0U) {
        return TV_PROX_ACT_NONE;
    }

    switch (ctx->state) {
    case TV_PROX_STATE_DISCONNECTED:
    case TV_PROX_STATE_LOCKED:
    case TV_PROX_STATE_COOLDOWN:
        return TV_PROX_ACT_NONE;

    case TV_PROX_STATE_NEAR:
        if (ctx->cfg.lock_on_disconnect == 0U) {
            return TV_PROX_ACT_NONE;
        }
        if (ctx->cfg.disconnect_grace_ms == 0U) {
            return enter_locked(ctx, now_ms);
        }
        ctx->state = TV_PROX_STATE_GRACE_WAIT;
        ctx->grace_start_ms = now_ms;
        ctx->grace_target_ms = (uint64_t)ctx->cfg.disconnect_grace_ms;
        return TV_PROX_ACT_NONE;

    case TV_PROX_STATE_GRACE_WAIT: {
        uint64_t elapsed;
        uint64_t remaining;

        if (ctx->cfg.lock_on_disconnect == 0U) {
            return TV_PROX_ACT_NONE;
        }
        if (ctx->cfg.disconnect_grace_ms == 0U) {
            return enter_locked(ctx, now_ms);
        }
        elapsed = (now_ms >= ctx->grace_start_ms) ? (now_ms - ctx->grace_start_ms) : 0ULL;
        remaining = (ctx->grace_target_ms > elapsed) ? (ctx->grace_target_ms - elapsed) : 0ULL;
        if (remaining > (uint64_t)ctx->cfg.disconnect_grace_ms) {
            ctx->grace_start_ms = now_ms;
            ctx->grace_target_ms = (uint64_t)ctx->cfg.disconnect_grace_ms;
        }
        return TV_PROX_ACT_NONE;
    }
    }

    return TV_PROX_ACT_NONE;
}

uint32_t tv_prox_tick(tv_prox_ctx_t *ctx, uint64_t now_ms)
{
    uint32_t stale_ms;

    if (ctx == NULL || ctx->cfg.enabled == 0U) {
        return TV_PROX_ACT_NONE;
    }

    stale_ms = prox_stale_ms(&ctx->cfg);

    switch (ctx->state) {
    case TV_PROX_STATE_DISCONNECTED:
    case TV_PROX_STATE_LOCKED:
        break;

    case TV_PROX_STATE_NEAR:
        if (ctx->has_rssi && ctx->cfg.lock_on_disconnect != 0U && stale_ms > 0U &&
            now_ms >= ctx->last_seen_ms && (now_ms - ctx->last_seen_ms) >= stale_ms) {
            if (ctx->cfg.away_grace_ms == 0U) {
                return enter_locked(ctx, now_ms);
            }
            ctx->state = TV_PROX_STATE_GRACE_WAIT;
            ctx->grace_start_ms = now_ms;
            ctx->grace_target_ms = (uint64_t)ctx->cfg.away_grace_ms;
        }
        break;

    case TV_PROX_STATE_GRACE_WAIT:
        if (now_ms >= ctx->grace_start_ms &&
            (now_ms - ctx->grace_start_ms) >= ctx->grace_target_ms) {
            return enter_locked(ctx, now_ms);
        }
        break;

    case TV_PROX_STATE_COOLDOWN:
        if (now_ms >= ctx->cooldown_until_ms) {
            bool rssi_fresh = ctx->has_rssi &&
                              (ctx->cfg.lock_on_disconnect == 0U || stale_ms == 0U ||
                               (now_ms >= ctx->last_seen_ms &&
                                (now_ms - ctx->last_seen_ms) < stale_ms));
            int32_t lock_q8 = (int32_t)ctx->cfg.lock_rssi_dbm * 256;

            if (rssi_fresh && ctx->ema_rssi_q8 >= lock_q8) {
                ctx->state = TV_PROX_STATE_NEAR;
            } else {
                ctx->state = TV_PROX_STATE_GRACE_WAIT;
                ctx->grace_start_ms = now_ms;
                ctx->grace_target_ms = (uint64_t)ctx->cfg.away_grace_ms;
            }
        }
        break;
    }

    return TV_PROX_ACT_NONE;
}

void tv_prox_reset(tv_prox_ctx_t *ctx, uint64_t now_ms)
{
    if (ctx == NULL) {
        return;
    }
    ctx->state = TV_PROX_STATE_DISCONNECTED;
    ctx->ema_rssi_q8 = 0;
    ctx->has_rssi = false;
    ctx->peer_connected = false;
    ctx->grace_start_ms = 0ULL;
    ctx->grace_target_ms = 0ULL;
    ctx->last_seen_ms = now_ms;
    ctx->cooldown_until_ms = 0ULL;
    ctx->lock_count = 0U;
}

int8_t tv_prox_get_smoothed_rssi(const tv_prox_ctx_t *ctx)
{
    int32_t rounded;

    if (ctx == NULL || !ctx->has_rssi) {
        return 0;
    }
    rounded = (ctx->ema_rssi_q8 >= 0) ? ((ctx->ema_rssi_q8 + 128) / 256)
                                      : ((ctx->ema_rssi_q8 - 128) / 256);
    if (rounded < -127) {
        return -127;
    }
    if (rounded > 20) {
        return 20;
    }
    return (int8_t)rounded;
}

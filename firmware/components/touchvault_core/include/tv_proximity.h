#ifndef TV_PROXIMITY_H
#define TV_PROXIMITY_H

#include "tv_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TV_PROX_STATE_DISCONNECTED = 0,
    TV_PROX_STATE_NEAR         = 1,
    TV_PROX_STATE_GRACE_WAIT   = 2,
    TV_PROX_STATE_LOCKED       = 3,
    TV_PROX_STATE_COOLDOWN     = 4
} tv_prox_state_t;

#define TV_PROX_ACT_NONE         0U
#define TV_PROX_ACT_TRIGGER_LOCK (1U << 0)

typedef struct {
    tv_prox_config_t cfg;
    tv_prox_state_t state;
    int32_t ema_rssi_q8;
    bool has_rssi;
    bool peer_connected;
    uint64_t grace_start_ms;
    uint64_t grace_target_ms;
    uint64_t last_seen_ms;
    uint64_t cooldown_until_ms;
    uint32_t lock_count;
} tv_prox_ctx_t;

void tv_prox_init(tv_prox_ctx_t *ctx, const tv_prox_config_t *cfg, uint64_t now_ms);
tv_err_t tv_prox_update_config(tv_prox_ctx_t *ctx, const tv_prox_config_t *cfg);
uint32_t tv_prox_on_rssi(tv_prox_ctx_t *ctx, int8_t rssi_dbm, uint64_t now_ms);
uint32_t tv_prox_on_disconnect(tv_prox_ctx_t *ctx, uint64_t now_ms);
uint32_t tv_prox_tick(tv_prox_ctx_t *ctx, uint64_t now_ms);
void tv_prox_reset(tv_prox_ctx_t *ctx, uint64_t now_ms);
int8_t tv_prox_get_smoothed_rssi(const tv_prox_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif

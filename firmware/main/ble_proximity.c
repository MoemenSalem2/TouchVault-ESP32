#include "ble_proximity.h"

#include "ble_hid_service.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/ble_hs_adv.h"
#include "host/ble_store.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "nvs_vault.h"
#include "store/config/ble_store_config.h"

#include <string.h>

void ble_store_config_init(void);

#define TV_PROX_MAX_CONNS          2U
#define TV_PROX_CONNECT_RETRY_MS   5000ULL
#define TV_PROX_CONNECT_TIMEOUT_MS 2500

static const char *TAG = "tv_ble_prox";

static SemaphoreHandle_t s_prox_mutex = NULL;
static SemaphoreHandle_t s_scan_mutex = NULL;
static SemaphoreHandle_t s_scan_sem = NULL;

static tv_device_config_t s_cfg;
static tv_prox_ctx_t s_prox_ctx;
static ble_prox_lock_cb_t s_on_lock_cb = NULL;

static uint8_t s_own_addr_type = BLE_OWN_ADDR_PUBLIC;
static bool s_ble_synced = false;
static uint8_t s_active_conns = 0U;
static uint16_t s_prox_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static bool s_prox_connecting = false;
static bool s_pending_lock = false;

static uint64_t s_last_rssi_poll_ms = 0ULL;
static uint64_t s_last_connect_try_ms = 0ULL;
static uint64_t s_phone_pair_until_ms = 0ULL;

static bool s_user_scan_active = false;
static tv_cli_scan_peer_t *s_scan_buf = NULL;
static size_t s_scan_max = 0U;
static size_t s_scan_count = 0U;

static int gap_event_cb(struct ble_gap_event *event, void *arg);

static uint64_t now_millis(void)
{
    return (uint64_t)(esp_timer_get_time() / 1000LL);
}

static uint8_t normalize_addr_type(uint8_t addr_type)
{
    if (addr_type == BLE_ADDR_PUBLIC_ID) {
        return BLE_ADDR_PUBLIC;
    }
    if (addr_type == BLE_ADDR_RANDOM_ID) {
        return BLE_ADDR_RANDOM;
    }
    return addr_type;
}

static void start_advertising(void)
{
    struct ble_hs_adv_fields fields;
    struct ble_gap_adv_params adv_params;
    ble_uuid16_t uuids[1];
    static const char dev_name[] = "TouchVault";
    bool allow_adv = false;
    uint64_t now_ms = now_millis();
    int rc;

    if (!s_ble_synced || s_prox_mutex == NULL) {
        return;
    }

    xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
    if (s_active_conns < TV_PROX_MAX_CONNS) {
        bool hid_free = (ble_hid_get_conn_handle() == BLE_HS_CONN_HANDLE_NONE);
        bool pair_open = (s_phone_pair_until_ms != 0ULL && now_ms < s_phone_pair_until_ms);
        bool peer_reconnect = (s_cfg.prox.enabled != 0U && s_cfg.prox_peer_set != 0U &&
                               s_prox_conn_handle == BLE_HS_CONN_HANDLE_NONE);
        allow_adv = hid_free || pair_open || peer_reconnect;
    }
    xSemaphoreGive(s_prox_mutex);

    if (!allow_adv || ble_gap_adv_active()) {
        return;
    }

    memset(&fields, 0, sizeof(fields));
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.appearance = 0x03C1;
    fields.appearance_is_present = 1U;
    uuids[0] = (ble_uuid16_t)BLE_UUID16_INIT(0x1812);
    fields.uuids16 = uuids;
    fields.num_uuids16 = 1U;
    fields.uuids16_is_complete = 1U;
    fields.name = (const uint8_t *)dev_name;
    fields.name_len = sizeof(dev_name) - 1U;
    fields.name_is_complete = 1U;

    rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGW(TAG, "adv_set_fields failed: %d", rc);
        return;
    }

    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;

    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER, &adv_params, gap_event_cb, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "adv_start failed: %d", rc);
    }
}

static bool match_prox_peer_disc(const struct ble_gap_disc_desc *disc)
{
    struct ble_store_key_sec key_sec;
    struct ble_store_value_sec val_sec;
    uint8_t irk_be[16];
    uint8_t base_type = normalize_addr_type(disc->addr.type);
    bool match = false;
    size_t i;

    if (s_cfg.prox_peer_set == 0U) {
        return false;
    }

    if (memcmp(disc->addr.val, s_cfg.prox_peer_addr, 6) == 0 &&
        base_type == s_cfg.prox_peer_addr_type) {
        return true;
    }

    /* Resolve unresolved RPAs solely against the configured proximity peer's stored IRK. */
    if (disc->addr.type != BLE_ADDR_RANDOM || (disc->addr.val[5] & 0xC0U) != 0x40U) {
        return false;
    }

    memset(&key_sec, 0, sizeof(key_sec));
    memset(&val_sec, 0, sizeof(val_sec));
    key_sec.peer_addr.type = s_cfg.prox_peer_addr_type;
    memcpy(key_sec.peer_addr.val, s_cfg.prox_peer_addr, 6);

    if (ble_store_read_peer_sec(&key_sec, &val_sec) != 0) {
        key_sec.peer_addr.type = (s_cfg.prox_peer_addr_type == BLE_ADDR_PUBLIC)
            ? BLE_ADDR_PUBLIC_ID : BLE_ADDR_RANDOM_ID;
        if (ble_store_read_peer_sec(&key_sec, &val_sec) != 0) {
            return false;
        }
    }
    if (val_sec.irk_present == 0U) {
        return false;
    }

    for (i = 0U; i < 16U; i++) {
        irk_be[i] = val_sec.irk[15U - i];
    }

    if (tv_crypto_verify_rpa(nvs_vault_crypto_ops(), irk_be, disc->addr.val, &match) != TV_OK) {
        match = false;
    }
    tv_crypto_zeroize(irk_be, sizeof(irk_be));
    tv_crypto_zeroize(&val_sec, sizeof(val_sec));
    return match;
}

static void record_user_scan_peer(const struct ble_gap_disc_desc *disc)
{
    struct ble_hs_adv_fields fields;
    uint8_t norm_type = normalize_addr_type(disc->addr.type);
    size_t i;
    size_t idx = s_scan_count;
    bool found = false;

    if (s_scan_buf == NULL || s_scan_max == 0U) {
        return;
    }

    for (i = 0U; i < s_scan_count; i++) {
        if (s_scan_buf[i].addr_type == norm_type &&
            memcmp(s_scan_buf[i].addr, disc->addr.val, 6) == 0) {
            idx = i;
            found = true;
            break;
        }
    }

    if (!found && s_scan_count >= s_scan_max) {
        return;
    }

    if (!found) {
        memset(&s_scan_buf[idx], 0, sizeof(s_scan_buf[idx]));
        s_scan_buf[idx].addr_type = norm_type;
        memcpy(s_scan_buf[idx].addr, disc->addr.val, 6);
        s_scan_count++;
    }
    s_scan_buf[idx].rssi = disc->rssi;

    if (disc->length_data > 0U &&
        ble_hs_adv_parse_fields(&fields, disc->data, disc->length_data) == 0 &&
        fields.name != NULL && fields.name_len > 0U) {
        size_t copy_len = fields.name_len;
        if (copy_len >= sizeof(s_scan_buf[idx].name)) {
            copy_len = sizeof(s_scan_buf[idx].name) - 1U;
        }
        memcpy(s_scan_buf[idx].name, fields.name, copy_len);
        s_scan_buf[idx].name[copy_len] = '\0';
    }
}

static int gap_event_cb(struct ble_gap_event *event, void *arg)
{
    struct ble_gap_conn_desc desc;
    (void)arg;

    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0 &&
            ble_gap_conn_find(event->connect.conn_handle, &desc) == 0) {
            bool initiate_phone_sec = false;
            uint64_t now_ms = now_millis();

            xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
            if (s_active_conns < TV_PROX_MAX_CONNS) {
                s_active_conns++;
            }
            if (desc.role == BLE_GAP_ROLE_MASTER) {
                s_prox_connecting = false;
                s_prox_conn_handle = event->connect.conn_handle;
                s_prox_ctx.peer_connected = true;
                s_last_rssi_poll_ms = 0ULL;
            } else {
                bool pair_open = (s_phone_pair_until_ms != 0ULL && now_ms < s_phone_pair_until_ms);
                bool hid_taken = (ble_hid_get_conn_handle() != BLE_HS_CONN_HANDLE_NONE);
                bool matches_peer = (s_cfg.prox_peer_set != 0U &&
                                     normalize_addr_type(desc.peer_id_addr.type) == s_cfg.prox_peer_addr_type &&
                                     memcmp(desc.peer_id_addr.val, s_cfg.prox_peer_addr, 6) == 0);

                if ((pair_open || hid_taken || matches_peer) &&
                    s_prox_conn_handle == BLE_HS_CONN_HANDLE_NONE) {
                    s_prox_conn_handle = event->connect.conn_handle;
                    s_prox_ctx.peer_connected = true;
                    s_last_rssi_poll_ms = 0ULL;
                    initiate_phone_sec = true;
                } else if (!hid_taken) {
                    ble_hid_set_conn_handle(event->connect.conn_handle);
                }
            }
            xSemaphoreGive(s_prox_mutex);

            if (initiate_phone_sec) {
                ble_gap_security_initiate(event->connect.conn_handle);
            }

            ESP_LOGW(TAG, "BLE connect handle=%u role=%u peer=%02x:%02x:%02x:%02x:%02x:%02x",
                     event->connect.conn_handle, desc.role,
                     desc.peer_id_addr.val[5], desc.peer_id_addr.val[4], desc.peer_id_addr.val[3],
                     desc.peer_id_addr.val[2], desc.peer_id_addr.val[1], desc.peer_id_addr.val[0]);

            if (s_active_conns >= TV_PROX_MAX_CONNS && ble_gap_adv_active()) {
                ble_gap_adv_stop();
            } else if (s_active_conns < TV_PROX_MAX_CONNS) {
                start_advertising();
            }
        } else {
            xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
            if (s_prox_connecting) {
                s_prox_connecting = false;
            }
            xSemaphoreGive(s_prox_mutex);

            if (s_active_conns < TV_PROX_MAX_CONNS) {
                start_advertising();
            }
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT: {
        uint16_t handle = event->disconnect.conn.conn_handle;
        bool is_prox = false;

        xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
        if (s_active_conns > 0U) {
            s_active_conns--;
        }
        if (handle == s_prox_conn_handle) {
            s_prox_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            is_prox = true;
            if (tv_prox_on_disconnect(&s_prox_ctx, now_millis()) & TV_PROX_ACT_TRIGGER_LOCK) {
                s_pending_lock = true;
            }
        }
        xSemaphoreGive(s_prox_mutex);

        if (!is_prox) {
            ble_hid_on_gap_event(event);
        }
        ESP_LOGW(TAG, "BLE disconnect handle=%u reason=0x%02x", handle, event->disconnect.reason);
        if (s_active_conns < TV_PROX_MAX_CONNS) {
            start_advertising();
        }
        return 0;
    }

    case BLE_GAP_EVENT_ENC_CHANGE: {
        bool is_prox_enc = false;

        ESP_LOGW(TAG, "BLE enc_change handle=%u status=%d",
                 event->enc_change.conn_handle, event->enc_change.status);
        xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
        if (event->enc_change.conn_handle == s_prox_conn_handle) {
            is_prox_enc = true;
            if (event->enc_change.status == 0) {
                s_phone_pair_until_ms = 0ULL;
            }
        }
        xSemaphoreGive(s_prox_mutex);

        if (is_prox_enc) {
            if (event->enc_change.status == 0 &&
                ble_gap_conn_find(event->enc_change.conn_handle, &desc) == 0) {
                ESP_LOGW(TAG, "Phone bonded id=%02x:%02x:%02x:%02x:%02x:%02x type=%u",
                         desc.peer_id_addr.val[5], desc.peer_id_addr.val[4], desc.peer_id_addr.val[3],
                         desc.peer_id_addr.val[2], desc.peer_id_addr.val[1], desc.peer_id_addr.val[0],
                         normalize_addr_type(desc.peer_id_addr.type));
            }
        } else {
            ble_hid_on_gap_event(event);
        }
        return 0;
    }

    case BLE_GAP_EVENT_SUBSCRIBE:
        ble_hid_on_gap_event(event);
        return 0;

    case BLE_GAP_EVENT_REPEAT_PAIRING:
        if (ble_gap_conn_find(event->repeat_pairing.conn_handle, &desc) == 0) {
            ble_store_util_delete_peer(&desc.peer_id_addr);
        }
        return BLE_GAP_REPEAT_PAIRING_RETRY;

    case BLE_GAP_EVENT_DISC:
        xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
        if (s_user_scan_active) {
            record_user_scan_peer(&event->disc);
        } else if (s_cfg.prox.enabled != 0U && s_cfg.prox_peer_set != 0U &&
                   (s_cfg.prox.mode == TV_PROX_MODE_IRK_SCAN ||
                    (s_cfg.prox.mode == TV_PROX_MODE_HYBRID &&
                     s_prox_conn_handle == BLE_HS_CONN_HANDLE_NONE))) {
            if (match_prox_peer_disc(&event->disc)) {
                if (tv_prox_on_rssi(&s_prox_ctx, event->disc.rssi, now_millis()) &
                    TV_PROX_ACT_TRIGGER_LOCK) {
                    s_pending_lock = true;
                }
            }
        }
        xSemaphoreGive(s_prox_mutex);
        return 0;

    case BLE_GAP_EVENT_DISC_COMPLETE:
        if (s_user_scan_active && s_scan_sem != NULL) {
            xSemaphoreGive(s_scan_sem);
        }
        return 0;

    default:
        return 0;
    }
}

static void on_ble_reset(int reason)
{
    ESP_LOGW(TAG, "NimBLE reset reason=%d", reason);
}

static void on_ble_sync(void)
{
    int rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_id_infer_auto failed: %d", rc);
        return;
    }
    s_ble_synced = true;
    start_advertising();
}

static void nimble_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t ble_proximity_init(const tv_device_config_t *cfg, ble_prox_lock_cb_t on_lock_cb)
{
    esp_err_t err;
    int rc;

    if (cfg == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    s_prox_mutex = xSemaphoreCreateMutex();
    s_scan_mutex = xSemaphoreCreateMutex();
    s_scan_sem = xSemaphoreCreateBinary();
    if (s_prox_mutex == NULL || s_scan_mutex == NULL || s_scan_sem == NULL) {
        return ESP_ERR_NO_MEM;
    }

    s_cfg = *cfg;
    s_on_lock_cb = on_lock_cb;
    tv_prox_init(&s_prox_ctx, &s_cfg.prox, now_millis());

    err = nimble_port_init();
    if (err != ESP_OK) {
        return err;
    }

    ble_hs_cfg.reset_cb = on_ble_reset;
    ble_hs_cfg.sync_cb = on_ble_sync;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;
    ble_hs_cfg.sm_bonding = 1U;
    ble_hs_cfg.sm_mitm = 0U;
    ble_hs_cfg.sm_sc = 1U;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;

    ble_store_config_init();

    rc = ble_hid_service_init();
    if (rc != 0) {
        return ESP_FAIL;
    }

    nimble_port_freertos_init(nimble_host_task);
    return ESP_OK;
}

tv_err_t ble_proximity_update_config(const tv_device_config_t *cfg)
{
    tv_err_t rc;
    bool peer_changed;
    uint16_t disc_handle = BLE_HS_CONN_HANDLE_NONE;

    if (cfg == NULL || s_prox_mutex == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
    peer_changed = (cfg->prox_peer_set != s_cfg.prox_peer_set) ||
                   (cfg->prox_peer_addr_type != s_cfg.prox_peer_addr_type) ||
                   (memcmp(cfg->prox_peer_addr, s_cfg.prox_peer_addr, 6) != 0);
    s_cfg = *cfg;
    rc = tv_prox_update_config(&s_prox_ctx, &s_cfg.prox);
    if (peer_changed || s_cfg.prox_peer_set == 0U || s_cfg.prox.enabled == 0U) {
        struct ble_gap_conn_desc desc;
        bool keep_existing = false;

        if (s_cfg.prox_peer_set != 0U && s_cfg.prox.enabled != 0U &&
            s_prox_conn_handle != BLE_HS_CONN_HANDLE_NONE &&
            ble_gap_conn_find(s_prox_conn_handle, &desc) == 0 &&
            normalize_addr_type(desc.peer_id_addr.type) == s_cfg.prox_peer_addr_type &&
            memcmp(desc.peer_id_addr.val, s_cfg.prox_peer_addr, 6) == 0) {
            keep_existing = true;
        }

        tv_prox_reset(&s_prox_ctx, now_millis());
        if (keep_existing) {
            s_prox_ctx.peer_connected = true;
        } else {
            disc_handle = s_prox_conn_handle;
        }
    }
    xSemaphoreGive(s_prox_mutex);

    if (disc_handle != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(disc_handle, BLE_ERR_REM_USER_CONN_TERM);
    }
    return rc;
}

void ble_proximity_reset(void)
{
    uint16_t disc_handle = BLE_HS_CONN_HANDLE_NONE;

    if (s_prox_mutex == NULL) {
        return;
    }

    xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
    tv_prox_reset(&s_prox_ctx, now_millis());
    s_pending_lock = false;
    disc_handle = s_prox_conn_handle;
    xSemaphoreGive(s_prox_mutex);

    if (disc_handle != BLE_HS_CONN_HANDLE_NONE) {
        ble_gap_terminate(disc_handle, BLE_ERR_REM_USER_CONN_TERM);
    }
}

void ble_proximity_tick(uint64_t now_ms)
{
    bool trigger_lock = false;
    bool want_connect = false;
    bool want_scan = false;
    bool stop_scan = false;
    bool poll_rssi = false;
    uint16_t prox_handle = BLE_HS_CONN_HANDLE_NONE;
    ble_addr_t target_addr = {0};

    if (!s_ble_synced || s_prox_mutex == NULL) {
        return;
    }

    xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
    if (s_phone_pair_until_ms != 0ULL && now_ms >= s_phone_pair_until_ms) {
        s_phone_pair_until_ms = 0ULL;
        if (ble_hid_get_conn_handle() != BLE_HS_CONN_HANDLE_NONE &&
            s_cfg.prox_peer_set == 0U && ble_gap_adv_active()) {
            ble_gap_adv_stop();
        }
    }
    if (s_pending_lock) {
        s_pending_lock = false;
        trigger_lock = true;
    }

    if (!s_user_scan_active) {
        if (s_cfg.prox.enabled == 0U || s_cfg.prox_peer_set == 0U) {
            stop_scan = true;
        } else if (s_prox_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
            if (now_ms - s_last_rssi_poll_ms >= s_cfg.prox.poll_interval_ms) {
                s_last_rssi_poll_ms = now_ms;
                poll_rssi = true;
                prox_handle = s_prox_conn_handle;
            }
        } else {
            uint8_t mode = s_cfg.prox.mode;
            if ((mode == TV_PROX_MODE_CONN_RSSI || mode == TV_PROX_MODE_HYBRID) &&
                !s_prox_connecting && s_active_conns < TV_PROX_MAX_CONNS &&
                (now_ms - s_last_connect_try_ms >= TV_PROX_CONNECT_RETRY_MS)) {
                s_last_connect_try_ms = now_ms;
                want_connect = true;
                target_addr.type = s_cfg.prox_peer_addr_type;
                memcpy(target_addr.val, s_cfg.prox_peer_addr, 6);
            } else if ((mode == TV_PROX_MODE_IRK_SCAN || mode == TV_PROX_MODE_HYBRID) &&
                       !s_prox_connecting) {
                want_scan = true;
            }
        }
    }
    xSemaphoreGive(s_prox_mutex);

    if (stop_scan && ble_gap_disc_active()) {
        ble_gap_disc_cancel();
    }

    if (poll_rssi && prox_handle != BLE_HS_CONN_HANDLE_NONE) {
        int8_t rssi = 127;
        if (ble_gap_conn_rssi(prox_handle, &rssi) == 0) {
            xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
            if (tv_prox_on_rssi(&s_prox_ctx, rssi, now_ms) & TV_PROX_ACT_TRIGGER_LOCK) {
                trigger_lock = true;
            }
            xSemaphoreGive(s_prox_mutex);
        }
    }

    if (want_connect) {
        /* NimBLE rejects ble_gap_connect until async discovery cancellation finishes. */
        if (ble_gap_disc_active()) {
            ble_gap_disc_cancel();
        } else if (!ble_gap_conn_active()) {
            xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
            s_prox_connecting = true;
            xSemaphoreGive(s_prox_mutex);

            int rc = ble_gap_connect(
                s_own_addr_type, &target_addr, TV_PROX_CONNECT_TIMEOUT_MS, NULL, gap_event_cb, NULL);
            if (rc != 0) {
                xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
                s_prox_connecting = false;
                xSemaphoreGive(s_prox_mutex);
            }
        }
    } else if (want_scan && !ble_gap_disc_active()) {
        struct ble_gap_disc_params disc_params = {0};
        disc_params.itvl = 0x50;
        disc_params.window = 0x30;
        disc_params.passive = 1U;
        disc_params.filter_duplicates = 0U;
        ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &disc_params, gap_event_cb, NULL);
    }

    xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
    if (tv_prox_tick(&s_prox_ctx, now_ms) & TV_PROX_ACT_TRIGGER_LOCK) {
        trigger_lock = true;
    }
    xSemaphoreGive(s_prox_mutex);

    if (trigger_lock && s_on_lock_cb != NULL) {
        s_on_lock_cb();
    }
}

void ble_proximity_get_status(
    bool *out_connected,
    tv_prox_state_t *out_state,
    int8_t *out_rssi,
    uint32_t *out_lock_count)
{
    if (s_prox_mutex == NULL) {
        if (out_connected) *out_connected = false;
        if (out_state) *out_state = TV_PROX_STATE_DISCONNECTED;
        if (out_rssi) *out_rssi = 0;
        if (out_lock_count) *out_lock_count = 0U;
        return;
    }

    xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
    if (out_connected) {
        *out_connected = (s_prox_conn_handle != BLE_HS_CONN_HANDLE_NONE);
    }
    if (out_state) {
        *out_state = s_prox_ctx.state;
    }
    if (out_rssi) {
        *out_rssi = tv_prox_get_smoothed_rssi(&s_prox_ctx);
    }
    if (out_lock_count) {
        *out_lock_count = s_prox_ctx.lock_count;
    }
    xSemaphoreGive(s_prox_mutex);
}

bool ble_proximity_is_peer_near(void)
{
    bool near = false;

    if (s_prox_mutex == NULL) {
        return false;
    }

    xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
    if (s_cfg.prox.enabled != 0U && s_cfg.prox_peer_set != 0U) {
        if (s_prox_ctx.state == TV_PROX_STATE_NEAR) {
            near = true;
        } else if (s_prox_ctx.state == TV_PROX_STATE_COOLDOWN &&
                   tv_prox_get_smoothed_rssi(&s_prox_ctx) >= s_cfg.prox.unlock_rssi_dbm) {
            near = true;
        }
    }
    xSemaphoreGive(s_prox_mutex);
    return near;
}

tv_err_t ble_proximity_scan(
    tv_cli_scan_peer_t *out_peers,
    size_t max_peers,
    size_t *out_count,
    uint32_t duration_ms)
{
    struct ble_gap_disc_params disc_params = {0};
    int rc;

    if (out_peers == NULL || max_peers == 0U || out_count == NULL) {
        return TV_ERR_INVALID_ARG;
    }
    if (!s_ble_synced || s_scan_mutex == NULL) {
        return TV_ERR_LOCKED;
    }

    xSemaphoreTake(s_scan_mutex, portMAX_DELAY);

    xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
    s_scan_buf = out_peers;
    s_scan_max = max_peers;
    s_scan_count = 0U;
    s_user_scan_active = true;
    xSemaphoreGive(s_prox_mutex);

    /* Cancel both discovery and pending initiator connects; NimBLE returns EBUSY (15) otherwise. */
    if (ble_gap_disc_active()) {
        ble_gap_disc_cancel();
    }
    if (ble_gap_conn_active()) {
        ble_gap_conn_cancel();
    }
    for (int wait_step = 0; wait_step < 25 && (ble_gap_disc_active() || ble_gap_conn_active()); wait_step++) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }

    xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
    s_prox_connecting = false;
    xSemaphoreGive(s_prox_mutex);

    /* Drain any stale completion token before starting bounded scan. */
    xSemaphoreTake(s_scan_sem, 0);

    disc_params.itvl = 0x50;
    disc_params.window = 0x30;
    disc_params.passive = 0U;
    disc_params.filter_duplicates = 0U;

    rc = ble_gap_disc(s_own_addr_type, (int32_t)duration_ms, &disc_params, gap_event_cb, NULL);
    if (rc != 0) {
        xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
        s_user_scan_active = false;
        s_scan_buf = NULL;
        xSemaphoreGive(s_prox_mutex);
        xSemaphoreGive(s_scan_mutex);
        return TV_ERR_CRYPTO_FAIL;
    }

    xSemaphoreTake(s_scan_sem, pdMS_TO_TICKS(duration_ms + 1000U));
    if (ble_gap_disc_active()) {
        ble_gap_disc_cancel();
    }

    xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
    s_user_scan_active = false;
    *out_count = s_scan_count;
    s_scan_buf = NULL;
    s_scan_max = 0U;
    xSemaphoreGive(s_prox_mutex);

    xSemaphoreGive(s_scan_mutex);
    return TV_OK;
}

typedef struct {
    tv_cli_bond_peer_t *buf;
    size_t max;
    size_t count;
    bool has_hid;
    ble_addr_t hid_addr;
} bond_iter_ctx_t;

static int bond_iter_cb(int obj_type, union ble_store_value *val, void *cookie)
{
    bond_iter_ctx_t *ctx = (bond_iter_ctx_t *)cookie;
    uint8_t norm_type;
    size_t i;

    if (obj_type != BLE_STORE_OBJ_TYPE_PEER_SEC || val == NULL || ctx == NULL) {
        return 0;
    }
    if (ctx->count >= ctx->max) {
        return 1;
    }

    norm_type = normalize_addr_type(val->sec.peer_addr.type);
    for (i = 0U; i < ctx->count; i++) {
        if (ctx->buf[i].addr_type == norm_type &&
            memcmp(ctx->buf[i].addr, val->sec.peer_addr.val, 6) == 0) {
            if (val->sec.irk_present != 0U) {
                ctx->buf[i].irk_present = true;
            }
            return 0;
        }
    }

    memset(&ctx->buf[ctx->count], 0, sizeof(ctx->buf[ctx->count]));
    ctx->buf[ctx->count].addr_type = norm_type;
    memcpy(ctx->buf[ctx->count].addr, val->sec.peer_addr.val, 6);
    ctx->buf[ctx->count].irk_present = (val->sec.irk_present != 0U);
    ctx->buf[ctx->count].is_hid_host =
        ctx->has_hid &&
        normalize_addr_type(ctx->hid_addr.type) == norm_type &&
        memcmp(ctx->hid_addr.val, val->sec.peer_addr.val, 6) == 0;
    ctx->count++;
    return 0;
}

tv_err_t ble_proximity_list_bonds(
    tv_cli_bond_peer_t *out_bonds,
    size_t max_bonds,
    size_t *out_count)
{
    bond_iter_ctx_t ctx;
    struct ble_gap_conn_desc desc;
    uint16_t hid_handle;

    if (out_bonds == NULL || max_bonds == 0U || out_count == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    memset(&ctx, 0, sizeof(ctx));
    ctx.buf = out_bonds;
    ctx.max = max_bonds;

    hid_handle = ble_hid_get_conn_handle();
    if (hid_handle != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_find(hid_handle, &desc) == 0) {
        ctx.has_hid = true;
        ctx.hid_addr = desc.peer_id_addr;
    }

    ble_store_iterate(BLE_STORE_OBJ_TYPE_PEER_SEC, bond_iter_cb, &ctx);
    *out_count = ctx.count;
    return TV_OK;
}

tv_err_t ble_proximity_start_phone_pair(uint32_t duration_ms)
{
    if (!s_ble_synced || s_prox_mutex == NULL) {
        return TV_ERR_LOCKED;
    }

    xSemaphoreTake(s_prox_mutex, portMAX_DELAY);
    s_phone_pair_until_ms = now_millis() + (uint64_t)duration_ms;
    xSemaphoreGive(s_prox_mutex);

    start_advertising();
    return TV_OK;
}

tv_err_t ble_proximity_clear_bonds(void)
{
    int rc = ble_store_clear();
    return (rc == 0) ? TV_OK : TV_ERR_CRYPTO_FAIL;
}

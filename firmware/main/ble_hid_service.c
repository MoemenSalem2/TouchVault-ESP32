#include "ble_hid_service.h"

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "host/ble_gap.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "os/os_mbuf.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "tv_crypto.h"

#include <string.h>

#define TV_HID_INTER_REPORT_DELAY_MS 15U
#define TV_HID_MAX_STRING_REPORTS    ((TV_MACRO_SECRET_MAX + 1U) * 2U)

static const char *TAG = "tv_ble_hid";

static uint16_t s_hid_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_hid_input_handle = 0U;
static uint16_t s_boot_input_handle = 0U;
static uint16_t s_bas_handle = 0U;

static bool s_input_notify_enabled = false;
static bool s_boot_notify_enabled = false;
static bool s_encrypted = false;

static uint8_t s_protocol_mode = 1U;
static uint8_t s_led_state = 0U;
static tv_hid_kbd_report_t s_last_input_report = {0};
/* Keep state access separate from s_hid_send_mutex so NimBLE callbacks never block on pacing. */
static SemaphoreHandle_t s_hid_state_mutex = NULL;
static SemaphoreHandle_t s_hid_send_mutex = NULL;
static tv_hid_kbd_report_t s_report_buf[TV_HID_MAX_STRING_REPORTS];

static const uint8_t s_hid_info[4] = {0x11, 0x01, 0x00, 0x03};
static const uint8_t s_report_ref_input[2] = {0x01, 0x01};
static const uint8_t s_report_ref_output[2] = {0x01, 0x02};
static const uint8_t s_pnp_id[7] = {0x02, 0xE5, 0x02, 0x01, 0x00, 0x01, 0x00};

static const uint8_t s_hid_report_map[] = {
    0x05, 0x01, /* Usage Page (Generic Desktop) */
    0x09, 0x06, /* Usage (Keyboard) */
    0xA1, 0x01, /* Collection (Application) */
    0x85, 0x01, /* Report ID (1) */
    0x05, 0x07, /* Usage Page (Key Codes) */
    0x19, 0xE0, /* Usage Minimum (224) */
    0x29, 0xE7, /* Usage Maximum (231) */
    0x15, 0x00, /* Logical Minimum (0) */
    0x25, 0x01, /* Logical Maximum (1) */
    0x75, 0x01, /* Report Size (1) */
    0x95, 0x08, /* Report Count (8) */
    0x81, 0x02, /* Input (Data, Variable, Absolute) */
    0x95, 0x01, /* Report Count (1) */
    0x75, 0x08, /* Report Size (8) */
    0x81, 0x01, /* Input (Constant) */
    0x95, 0x05, /* Report Count (5) */
    0x75, 0x01, /* Report Size (1) */
    0x05, 0x08, /* Usage Page (LEDs) */
    0x19, 0x01, /* Usage Minimum (1) */
    0x29, 0x05, /* Usage Maximum (5) */
    0x91, 0x02, /* Output (Data, Variable, Absolute) */
    0x95, 0x01, /* Report Count (1) */
    0x75, 0x03, /* Report Size (3) */
    0x91, 0x01, /* Output (Constant) */
    0x95, 0x06, /* Report Count (6) */
    0x75, 0x08, /* Report Size (8) */
    0x15, 0x00, /* Logical Minimum (0) */
    0x25, 0x65, /* Logical Maximum (101) */
    0x05, 0x07, /* Usage Page (Key Codes) */
    0x19, 0x00, /* Usage Minimum (0) */
    0x29, 0x65, /* Usage Maximum (101) */
    0x81, 0x00, /* Input (Data, Array) */
    0xC0        /* End Collection */
};

static int mbuf_write_u8(struct os_mbuf *om, uint8_t *out_val)
{
    uint16_t len = OS_MBUF_PKTLEN(om);
    if (len != 1U) {
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    }
    return (os_mbuf_copydata(om, 0, 1, out_val) == 0) ? 0 : BLE_ATT_ERR_UNLIKELY;
}

static int dis_access_cb(
    uint16_t conn_handle, uint16_t attr_handle,
    struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    uint16_t uuid16 = ble_uuid_u16(ctxt->chr->uuid);
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;

    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }

    switch (uuid16) {
    case 0x2A29: {
        static const char mfg[] = "TouchVault";
        return os_mbuf_append(ctxt->om, mfg, sizeof(mfg) - 1U) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    case 0x2A24: {
        static const char model[] = "ESP32-U";
        return os_mbuf_append(ctxt->om, model, sizeof(model) - 1U) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    case 0x2A50:
        return os_mbuf_append(ctxt->om, s_pnp_id, sizeof(s_pnp_id)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    default:
        return BLE_ATT_ERR_ATTR_NOT_FOUND;
    }
}

static int bas_access_cb(
    uint16_t conn_handle, uint16_t attr_handle,
    struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    static const uint8_t level = 100U;
    (void)conn_handle;
    (void)attr_handle;
    (void)arg;

    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    return os_mbuf_append(ctxt->om, &level, 1U) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int hid_dsc_access_cb(
    uint16_t conn_handle, uint16_t attr_handle,
    struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    const uint8_t *ref = (const uint8_t *)arg;
    (void)conn_handle;
    (void)attr_handle;

    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_DSC || ref == NULL) {
        return BLE_ATT_ERR_UNLIKELY;
    }
    return os_mbuf_append(ctxt->om, ref, 2U) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int hid_chr_access_cb(
    uint16_t conn_handle, uint16_t attr_handle,
    struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    uint16_t uuid16 = ble_uuid_u16(ctxt->chr->uuid);
    (void)conn_handle;

    switch (uuid16) {
    case 0x2A4A:
        if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        return os_mbuf_append(ctxt->om, s_hid_info, sizeof(s_hid_info)) == 0
            ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;

    case 0x2A4B:
        if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) {
            return BLE_ATT_ERR_UNLIKELY;
        }
        return os_mbuf_append(ctxt->om, s_hid_report_map, sizeof(s_hid_report_map)) == 0
            ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;

    case 0x2A4E:
        if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
            uint8_t mode;
            xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
            mode = s_protocol_mode;
            xSemaphoreGive(s_hid_state_mutex);
            return os_mbuf_append(ctxt->om, &mode, 1U) == 0
                ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
            uint8_t mode = 1U;
            int rc = mbuf_write_u8(ctxt->om, &mode);
            if (rc != 0) {
                return rc;
            }
            if (mode > 1U) {
                return BLE_ATT_ERR_UNLIKELY;
            }
            xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
            s_protocol_mode = mode;
            xSemaphoreGive(s_hid_state_mutex);
            return 0;
        }
        return BLE_ATT_ERR_UNLIKELY;

    case 0x2A4C:
        if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
            uint8_t ctrl = 0U;
            return mbuf_write_u8(ctxt->om, &ctrl);
        }
        return BLE_ATT_ERR_UNLIKELY;

    case 0x2A4D:
        if ((uintptr_t)arg == 2U) {
            if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
                uint8_t led;
                xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
                led = s_led_state;
                xSemaphoreGive(s_hid_state_mutex);
                return os_mbuf_append(ctxt->om, &led, 1U) == 0
                    ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
            }
            if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
                uint8_t led = 0U;
                int rc = mbuf_write_u8(ctxt->om, &led);
                if (rc == 0) {
                    xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
                    s_led_state = led;
                    xSemaphoreGive(s_hid_state_mutex);
                }
                return rc;
            }
            return BLE_ATT_ERR_UNLIKELY;
        }
        if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR && attr_handle == s_hid_input_handle) {
            tv_hid_kbd_report_t report_copy;
            xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
            report_copy = s_last_input_report;
            xSemaphoreGive(s_hid_state_mutex);
            return os_mbuf_append(ctxt->om, &report_copy, sizeof(report_copy)) == 0
                ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        return BLE_ATT_ERR_UNLIKELY;

    case 0x2A22:
        if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR && attr_handle == s_boot_input_handle) {
            tv_hid_kbd_report_t report_copy;
            xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
            report_copy = s_last_input_report;
            xSemaphoreGive(s_hid_state_mutex);
            return os_mbuf_append(ctxt->om, &report_copy, sizeof(report_copy)) == 0
                ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        return BLE_ATT_ERR_UNLIKELY;

    case 0x2A32:
        if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
            uint8_t led;
            xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
            led = s_led_state;
            xSemaphoreGive(s_hid_state_mutex);
            return os_mbuf_append(ctxt->om, &led, 1U) == 0
                ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
            uint8_t led = 0U;
            int rc = mbuf_write_u8(ctxt->om, &led);
            if (rc == 0) {
                xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
                s_led_state = led;
                xSemaphoreGive(s_hid_state_mutex);
            }
            return rc;
        }
        return BLE_ATT_ERR_UNLIKELY;

    default:
        return BLE_ATT_ERR_ATTR_NOT_FOUND;
    }
}

static struct ble_gatt_dsc_def s_hid_input_dscs[] = {
    {
        .uuid = BLE_UUID16_DECLARE(0x2908),
        .att_flags = BLE_ATT_F_READ,
        .access_cb = hid_dsc_access_cb,
        .arg = (void *)s_report_ref_input,
    },
    {0}
};

static struct ble_gatt_dsc_def s_hid_output_dscs[] = {
    {
        .uuid = BLE_UUID16_DECLARE(0x2908),
        .att_flags = BLE_ATT_F_READ,
        .access_cb = hid_dsc_access_cb,
        .arg = (void *)s_report_ref_output,
    },
    {0}
};

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x180A),
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = BLE_UUID16_DECLARE(0x2A29),
                .access_cb = dis_access_cb,
                .flags = BLE_GATT_CHR_F_READ,
            },
            {
                .uuid = BLE_UUID16_DECLARE(0x2A24),
                .access_cb = dis_access_cb,
                .flags = BLE_GATT_CHR_F_READ,
            },
            {
                .uuid = BLE_UUID16_DECLARE(0x2A50),
                .access_cb = dis_access_cb,
                .flags = BLE_GATT_CHR_F_READ,
            },
            {0}
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x180F),
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = BLE_UUID16_DECLARE(0x2A19),
                .access_cb = bas_access_cb,
                .val_handle = &s_bas_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY,
            },
            {0}
        },
    },
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = BLE_UUID16_DECLARE(0x1812),
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = BLE_UUID16_DECLARE(0x2A4A),
                .access_cb = hid_chr_access_cb,
                .flags = BLE_GATT_CHR_F_READ,
            },
            {
                .uuid = BLE_UUID16_DECLARE(0x2A4B),
                .access_cb = hid_chr_access_cb,
                .flags = BLE_GATT_CHR_F_READ,
            },
            {
                .uuid = BLE_UUID16_DECLARE(0x2A4E),
                .access_cb = hid_chr_access_cb,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid = BLE_UUID16_DECLARE(0x2A4C),
                .access_cb = hid_chr_access_cb,
                .flags = BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {
                .uuid = BLE_UUID16_DECLARE(0x2A4D),
                .access_cb = hid_chr_access_cb,
                .arg = (void *)(uintptr_t)1U,
                .val_handle = &s_hid_input_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_READ_ENC,
                .descriptors = s_hid_input_dscs,
            },
            {
                .uuid = BLE_UUID16_DECLARE(0x2A4D),
                .access_cb = hid_chr_access_cb,
                .arg = (void *)(uintptr_t)2U,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
                .descriptors = s_hid_output_dscs,
            },
            {
                .uuid = BLE_UUID16_DECLARE(0x2A22),
                .access_cb = hid_chr_access_cb,
                .val_handle = &s_boot_input_handle,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY | BLE_GATT_CHR_F_READ_ENC,
            },
            {
                .uuid = BLE_UUID16_DECLARE(0x2A32),
                .access_cb = hid_chr_access_cb,
                .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP,
            },
            {0}
        },
    },
    {0}
};

int ble_hid_service_init(void)
{
    int rc;

    if (s_hid_state_mutex == NULL) {
        s_hid_state_mutex = xSemaphoreCreateMutex();
        if (s_hid_state_mutex == NULL) {
            return BLE_HS_ENOMEM;
        }
    }
    if (s_hid_send_mutex == NULL) {
        s_hid_send_mutex = xSemaphoreCreateMutex();
        if (s_hid_send_mutex == NULL) {
            return BLE_HS_ENOMEM;
        }
    }

    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set("TouchVault");
    ble_svc_gap_device_appearance_set(0x03C1);

    rc = ble_gatts_count_cfg(s_gatt_svcs);
    if (rc != 0) {
        return rc;
    }
    rc = ble_gatts_add_svcs(s_gatt_svcs);
    if (rc != 0) {
        return rc;
    }
    return 0;
}

void ble_hid_set_conn_handle(uint16_t conn_handle)
{
    if (s_hid_state_mutex == NULL) {
        return;
    }

    xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
    s_hid_conn_handle = conn_handle;
    if (conn_handle == BLE_HS_CONN_HANDLE_NONE) {
        s_input_notify_enabled = false;
        s_boot_notify_enabled = false;
        s_encrypted = false;
        s_protocol_mode = 1U;
    }
    xSemaphoreGive(s_hid_state_mutex);
}

uint16_t ble_hid_get_conn_handle(void)
{
    uint16_t handle;

    if (s_hid_state_mutex == NULL) {
        return BLE_HS_CONN_HANDLE_NONE;
    }

    xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
    handle = s_hid_conn_handle;
    xSemaphoreGive(s_hid_state_mutex);
    return handle;
}

void ble_hid_on_gap_event(const struct ble_gap_event *event)
{
    if (event == NULL || s_hid_state_mutex == NULL) {
        return;
    }

    switch (event->type) {
    case BLE_GAP_EVENT_ENC_CHANGE: {
        uint16_t conn = ble_hid_get_conn_handle();
        if (event->enc_change.conn_handle == conn && conn != BLE_HS_CONN_HANDLE_NONE) {
            struct ble_gap_conn_desc desc;
            bool enc = (event->enc_change.status == 0 &&
                        ble_gap_conn_find(conn, &desc) == 0 &&
                        desc.sec_state.encrypted == 1U);
            xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
            if (s_hid_conn_handle == conn) {
                s_encrypted = enc;
            }
            xSemaphoreGive(s_hid_state_mutex);
        }
        break;
    }

    case BLE_GAP_EVENT_SUBSCRIBE:
        xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
        if (event->subscribe.conn_handle == s_hid_conn_handle) {
            if (event->subscribe.attr_handle == s_hid_input_handle) {
                s_input_notify_enabled = (event->subscribe.cur_notify != 0U);
            } else if (event->subscribe.attr_handle == s_boot_input_handle) {
                s_boot_notify_enabled = (event->subscribe.cur_notify != 0U);
            }
        }
        xSemaphoreGive(s_hid_state_mutex);
        break;

    case BLE_GAP_EVENT_DISCONNECT:
        xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
        if (event->disconnect.conn.conn_handle == s_hid_conn_handle) {
            s_hid_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            s_input_notify_enabled = false;
            s_boot_notify_enabled = false;
            s_encrypted = false;
            s_protocol_mode = 1U;
        }
        xSemaphoreGive(s_hid_state_mutex);
        break;

    default:
        break;
    }
}

bool ble_hid_is_connected(void)
{
    return ble_hid_get_conn_handle() != BLE_HS_CONN_HANDLE_NONE;
}

bool ble_hid_is_encrypted(void)
{
    struct ble_gap_conn_desc desc;
    uint16_t conn = ble_hid_get_conn_handle();
    bool enc;

    if (conn == BLE_HS_CONN_HANDLE_NONE) {
        return false;
    }
    if (ble_gap_conn_find(conn, &desc) != 0) {
        return false;
    }
    enc = (desc.sec_state.encrypted == 1U);

    xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
    if (s_hid_conn_handle == conn) {
        s_encrypted = enc;
    }
    xSemaphoreGive(s_hid_state_mutex);
    return enc;
}

bool ble_hid_is_ready(void)
{
    uint8_t proto;
    bool boot_en;
    bool in_en;

    if (!ble_hid_is_encrypted()) {
        return false;
    }

    xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
    proto = s_protocol_mode;
    boot_en = s_boot_notify_enabled;
    in_en = s_input_notify_enabled;
    xSemaphoreGive(s_hid_state_mutex);

    if (proto == 0U) {
        return boot_en || in_en;
    }
    return in_en;
}

static tv_err_t send_single_report_locked(const tv_hid_kbd_report_t *report)
{
    struct ble_gap_conn_desc desc;
    struct os_mbuf *om;
    uint16_t conn;
    uint8_t proto;
    bool boot_en;
    bool in_en;
    uint16_t attr_handle;
    int rc;

    xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
    conn = s_hid_conn_handle;
    proto = s_protocol_mode;
    boot_en = s_boot_notify_enabled;
    in_en = s_input_notify_enabled;
    xSemaphoreGive(s_hid_state_mutex);

    if (conn == BLE_HS_CONN_HANDLE_NONE) {
        return TV_ERR_LOCKED;
    }
    if (ble_gap_conn_find(conn, &desc) != 0 || desc.sec_state.encrypted == 0U) {
        return TV_ERR_LOCKED;
    }

    if (proto == 0U && boot_en) {
        attr_handle = s_boot_input_handle;
    } else if (in_en) {
        attr_handle = s_hid_input_handle;
    } else {
        return TV_ERR_LOCKED;
    }

    xSemaphoreTake(s_hid_state_mutex, portMAX_DELAY);
    if (s_hid_conn_handle == conn) {
        s_last_input_report = *report;
    }
    xSemaphoreGive(s_hid_state_mutex);

    /* HOGP Report ID 0x01 is declared via 0x2908 descriptor, so send 8 bytes directly. */
    om = ble_hs_mbuf_from_flat(report, sizeof(*report));
    if (om == NULL) {
        return TV_ERR_CRYPTO_FAIL;
    }

    rc = ble_gatts_notify_custom(conn, attr_handle, om);
    if (rc != 0) {
        ESP_LOGW(TAG, "HID notify failed: %d", rc);
        return TV_ERR_CRYPTO_FAIL;
    }
    return TV_OK;
}

tv_err_t ble_hid_send_report(const tv_hid_kbd_report_t *report)
{
    tv_err_t rc;

    if (report == NULL || s_hid_send_mutex == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_hid_send_mutex, portMAX_DELAY);
    rc = send_single_report_locked(report);
    xSemaphoreGive(s_hid_send_mutex);
    return rc;
}

tv_err_t ble_hid_send_lock_sequence(tv_os_t os)
{
    tv_hid_kbd_report_t reports[2];
    tv_err_t rc;

    rc = tv_hid_build_lock_sequence(os, reports);
    if (rc != TV_OK) {
        return rc;
    }
    if (s_hid_send_mutex == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_hid_send_mutex, portMAX_DELAY);
    rc = send_single_report_locked(&reports[0]);
    if (rc == TV_OK) {
        vTaskDelay(pdMS_TO_TICKS(TV_HID_INTER_REPORT_DELAY_MS));
        rc = send_single_report_locked(&reports[1]);
    }
    xSemaphoreGive(s_hid_send_mutex);
    return rc;
}

tv_err_t ble_hid_send_string(const uint8_t *text, size_t len, bool append_enter)
{
    size_t count = 0U;
    size_t i;
    tv_err_t rc;

    if (text == NULL || len == 0U || s_hid_send_mutex == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_hid_send_mutex, portMAX_DELAY);
    rc = tv_hid_build_string_reports(
        text, len, append_enter, s_report_buf, TV_HID_MAX_STRING_REPORTS, &count);
    if (rc == TV_OK) {
        for (i = 0U; i < count; i++) {
            rc = send_single_report_locked(&s_report_buf[i]);
            if (rc != TV_OK) {
                break;
            }
            if (i + 1U < count) {
                vTaskDelay(pdMS_TO_TICKS(TV_HID_INTER_REPORT_DELAY_MS));
            }
        }
    }
    tv_crypto_zeroize(s_report_buf, sizeof(s_report_buf));
    xSemaphoreGive(s_hid_send_mutex);
    return rc;
}

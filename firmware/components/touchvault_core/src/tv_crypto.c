#include "tv_crypto.h"

#include <string.h>

static size_t tv_strnlen_c11(const char *s, size_t max_len)
{
    size_t i = 0;
    while (i < max_len && s[i] != '\0') {
        i++;
    }
    return i;
}

static void put_le16(uint8_t *dst, uint16_t v)
{
    dst[0] = (uint8_t)(v & 0xFFU);
    dst[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void put_le32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xFFU);
    dst[1] = (uint8_t)((v >> 8) & 0xFFU);
    dst[2] = (uint8_t)((v >> 16) & 0xFFU);
    dst[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint16_t get_le16(const uint8_t *src)
{
    return (uint16_t)src[0] | ((uint16_t)src[1] << 8);
}

static uint32_t get_le32(const uint8_t *src)
{
    return (uint32_t)src[0] |
           ((uint32_t)src[1] << 8) |
           ((uint32_t)src[2] << 16) |
           ((uint32_t)src[3] << 24);
}

static bool devcfg_is_valid(const tv_device_config_t *cfg)
{
    if (cfg->target_os > TV_OS_LINUX) {
        return false;
    }
    if (cfg->prox.lock_rssi_dbm < -127 || cfg->prox.unlock_rssi_dbm > 20 ||
        cfg->prox.lock_rssi_dbm >= cfg->prox.unlock_rssi_dbm) {
        return false;
    }
    if (cfg->prox.away_grace_ms > 120000U ||
        cfg->prox.disconnect_grace_ms > 60000U ||
        cfg->prox.cooldown_ms < 1000U || cfg->prox.cooldown_ms > 300000U ||
        cfg->prox.poll_interval_ms < 100U || cfg->prox.poll_interval_ms > 5000U ||
        cfg->prox.ema_alpha_pct < 10U || cfg->prox.ema_alpha_pct > 100U ||
        cfg->prox.mode > TV_PROX_MODE_HYBRID ||
        cfg->prox.enabled > 1U || cfg->prox.lock_on_disconnect > 1U) {
        return false;
    }
    if (cfg->touch.touch_pad > 9U ||
        cfg->touch.threshold_pct < 5U || cfg->touch.threshold_pct > 60U ||
        cfg->touch.hysteresis_pct < 2U || cfg->touch.hysteresis_pct > 40U ||
        cfg->touch.hysteresis_pct >= cfg->touch.threshold_pct ||
        cfg->touch.debounce_ms < 10U || cfg->touch.debounce_ms > 500U ||
        cfg->touch.long_hold_ms < 400U || cfg->touch.long_hold_ms > 5000U ||
        cfg->touch.baseline_alpha_pm < 1U || cfg->touch.baseline_alpha_pm > 200U ||
        cfg->touch.presence_timeout_s < 1U || cfg->touch.presence_timeout_s > 60U ||
        cfg->touch.enabled > 1U) {
        return false;
    }
    if (cfg->prox_peer_set > 1U || cfg->prox_peer_addr_type > 1U ||
        cfg->prox_gate_unlock > 1U) {
        return false;
    }
    return true;
}

void tv_crypto_zeroize(void *ptr, size_t len)
{
    volatile uint8_t *p;

    if (ptr == NULL || len == 0U) {
        return;
    }
    /* Volatile write prevents compiler dead-store elimination on sensitive buffers. */
    p = (volatile uint8_t *)ptr;
    while (len-- > 0U) {
        *p++ = 0U;
    }
}

uint32_t tv_crypto_crc32(const uint8_t *data, size_t len)
{
    uint32_t crc = 0xFFFFFFFFUL;
    size_t i;

    if (data == NULL) {
        return 0U;
    }
    for (i = 0U; i < len; i++) {
        uint8_t bit;
        crc ^= (uint32_t)data[i];
        for (bit = 0U; bit < 8U; bit++) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1UL));
            crc = (crc >> 1) ^ (0xEDB88320UL & mask);
        }
    }
    return ~crc;
}

void tv_device_config_init_defaults(tv_device_config_t *out)
{
    if (out == NULL) {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->target_os = TV_OS_WINDOWS;
    out->prox.lock_rssi_dbm = -74;
    out->prox.unlock_rssi_dbm = -62;
    out->prox.away_grace_ms = 6000U;
    out->prox.disconnect_grace_ms = 3000U;
    out->prox.cooldown_ms = 15000U;
    out->prox.poll_interval_ms = 500U;
    out->prox.ema_alpha_pct = 35U;
    out->prox.mode = (uint8_t)TV_PROX_MODE_HYBRID;
    out->prox.enabled = 1U;
    out->prox.lock_on_disconnect = 1U;
    out->touch.touch_pad = 0U;
    out->touch.threshold_pct = 18U;
    out->touch.hysteresis_pct = 8U;
    out->touch.debounce_ms = 45U;
    out->touch.long_hold_ms = 1200U;
    out->touch.baseline_alpha_pm = 20U;
    out->touch.presence_timeout_s = 10U;
    out->touch.enabled = 1U;
}

void tv_macro_vault_init_empty(tv_macro_vault_t *out)
{
    if (out == NULL) {
        return;
    }
    tv_crypto_zeroize(out, sizeof(*out));
}

tv_err_t tv_device_config_pack(const tv_device_config_t *cfg, uint8_t *out_buf, size_t cap, size_t *out_len)
{
    uint32_t crc;

    if (cfg == NULL || out_buf == NULL || out_len == NULL) {
        return TV_ERR_INVALID_ARG;
    }
    if (!devcfg_is_valid(cfg)) {
        return TV_ERR_INVALID_ARG;
    }
    if (cap < TV_DEVCFG_PACKED_LEN) {
        return TV_ERR_BUF_TOO_SMALL;
    }

    put_le32(out_buf + 0, TV_DEVCFG_MAGIC);
    put_le16(out_buf + 4, (uint16_t)TV_DEVCFG_FORMAT_VER);
    out_buf[6] = cfg->prox_gate_unlock;
    out_buf[7] = 0U;
    out_buf[8] = (uint8_t)cfg->target_os;
    out_buf[9] = (uint8_t)cfg->prox.lock_rssi_dbm;
    out_buf[10] = (uint8_t)cfg->prox.unlock_rssi_dbm;
    put_le32(out_buf + 11, cfg->prox.away_grace_ms);
    put_le32(out_buf + 15, cfg->prox.disconnect_grace_ms);
    put_le32(out_buf + 19, cfg->prox.cooldown_ms);
    put_le16(out_buf + 23, cfg->prox.poll_interval_ms);
    out_buf[25] = cfg->prox.ema_alpha_pct;
    out_buf[26] = cfg->prox.mode;
    out_buf[27] = cfg->prox.enabled;
    out_buf[28] = cfg->prox.lock_on_disconnect;
    out_buf[29] = cfg->touch.touch_pad;
    put_le16(out_buf + 30, cfg->touch.threshold_pct);
    put_le16(out_buf + 32, cfg->touch.hysteresis_pct);
    put_le16(out_buf + 34, cfg->touch.debounce_ms);
    put_le16(out_buf + 36, cfg->touch.long_hold_ms);
    put_le16(out_buf + 38, cfg->touch.baseline_alpha_pm);
    out_buf[40] = cfg->touch.presence_timeout_s;
    out_buf[41] = cfg->touch.enabled;
    out_buf[42] = cfg->prox_peer_set;
    out_buf[43] = cfg->prox_peer_addr_type;
    memcpy(out_buf + 44, cfg->prox_peer_addr, 6U);

    crc = tv_crypto_crc32(out_buf, 50U);
    put_le32(out_buf + 50, crc);
    *out_len = TV_DEVCFG_PACKED_LEN;
    return TV_OK;
}

tv_err_t tv_device_config_unpack(const uint8_t *buf, size_t len, tv_device_config_t *out_cfg)
{
    tv_device_config_t tmp;
    uint32_t expected_crc;
    uint32_t actual_crc;

    if (out_cfg == NULL) {
        return TV_ERR_INVALID_ARG;
    }
    tv_crypto_zeroize(out_cfg, sizeof(*out_cfg));
    if (buf == NULL) {
        return TV_ERR_INVALID_ARG;
    }
    if (len != TV_DEVCFG_PACKED_LEN) {
        return TV_ERR_CORRUPT_DATA;
    }
    if (get_le32(buf + 0) != TV_DEVCFG_MAGIC ||
        get_le16(buf + 4) != (uint16_t)TV_DEVCFG_FORMAT_VER ||
        buf[6] > 1U || buf[7] != 0U) {
        return TV_ERR_CORRUPT_DATA;
    }

    expected_crc = get_le32(buf + 50);
    actual_crc = tv_crypto_crc32(buf, 50U);
    if (expected_crc != actual_crc) {
        return TV_ERR_CORRUPT_DATA;
    }

    memset(&tmp, 0, sizeof(tmp));
    tmp.target_os = (tv_os_t)buf[8];
    tmp.prox.lock_rssi_dbm = (int8_t)buf[9];
    tmp.prox.unlock_rssi_dbm = (int8_t)buf[10];
    tmp.prox.away_grace_ms = get_le32(buf + 11);
    tmp.prox.disconnect_grace_ms = get_le32(buf + 15);
    tmp.prox.cooldown_ms = get_le32(buf + 19);
    tmp.prox.poll_interval_ms = get_le16(buf + 23);
    tmp.prox.ema_alpha_pct = buf[25];
    tmp.prox.mode = buf[26];
    tmp.prox.enabled = buf[27];
    tmp.prox.lock_on_disconnect = buf[28];
    tmp.touch.touch_pad = buf[29];
    tmp.touch.threshold_pct = get_le16(buf + 30);
    tmp.touch.hysteresis_pct = get_le16(buf + 32);
    tmp.touch.debounce_ms = get_le16(buf + 34);
    tmp.touch.long_hold_ms = get_le16(buf + 36);
    tmp.touch.baseline_alpha_pm = get_le16(buf + 38);
    tmp.touch.presence_timeout_s = buf[40];
    tmp.touch.enabled = buf[41];
    tmp.prox_peer_set = buf[42];
    tmp.prox_peer_addr_type = buf[43];
    memcpy(tmp.prox_peer_addr, buf + 44, 6U);
    tmp.prox_gate_unlock = buf[6];

    if (!devcfg_is_valid(&tmp)) {
        return TV_ERR_CORRUPT_DATA;
    }
    *out_cfg = tmp;
    return TV_OK;
}

tv_err_t tv_crypto_vault_seal(
    const tv_crypto_ops_t *ops,
    const char *pin, size_t pin_len,
    uint32_t kdf_iters,
    const tv_macro_vault_t *vault,
    uint8_t *out_blob, size_t out_cap, size_t *out_len)
{
    uint8_t pt_buf[TV_VAULT_MAX_BLOB_LEN];
    uint8_t key[32];
    uint8_t salt[TV_SALT_LEN];
    uint8_t iv[TV_IV_LEN];
    size_t pos = 0U;
    size_t total_len;
    size_t i;
    tv_err_t rc = TV_OK;

    if (ops == NULL || ops->aes256_gcm_encrypt == NULL ||
        ops->pbkdf2_hmac_sha256 == NULL || ops->random_bytes == NULL ||
        pin == NULL || vault == NULL || out_blob == NULL || out_len == NULL) {
        return TV_ERR_INVALID_ARG;
    }
    if (pin_len < TV_PIN_MIN_LEN || pin_len > TV_PIN_MAX_LEN ||
        kdf_iters < TV_KDF_MIN_ITERS || kdf_iters > TV_KDF_MAX_ITERS) {
        return TV_ERR_INVALID_ARG;
    }

    memset(pt_buf, 0, sizeof(pt_buf));
    memset(key, 0, sizeof(key));

    pt_buf[pos++] = (uint8_t)TV_MAX_MACROS;
    for (i = 0U; i < TV_MAX_MACROS; i++) {
        const tv_macro_slot_t *s = &vault->slots[i];
        size_t label_len;

        if (s->active > 1U || s->trigger > (uint8_t)TV_TRIGGER_LONG_HOLD ||
            s->append_enter > 1U || s->secret_len > TV_MACRO_SECRET_MAX) {
            rc = TV_ERR_INVALID_ARG;
            goto cleanup;
        }
        label_len = tv_strnlen_c11(s->label, TV_MACRO_LABEL_MAX + 1U);
        if (label_len > TV_MACRO_LABEL_MAX) {
            rc = TV_ERR_INVALID_ARG;
            goto cleanup;
        }

        if (pos + 5U + label_len + s->secret_len >
            TV_VAULT_MAX_BLOB_LEN - TV_VAULT_HEADER_LEN - TV_TAG_LEN) {
            rc = TV_ERR_BUF_TOO_SMALL;
            goto cleanup;
        }

        pt_buf[pos++] = s->active;
        pt_buf[pos++] = s->trigger;
        pt_buf[pos++] = s->append_enter;
        pt_buf[pos++] = (uint8_t)label_len;
        if (label_len > 0U) {
            memcpy(pt_buf + pos, s->label, label_len);
            pos += label_len;
        }
        pt_buf[pos++] = s->secret_len;
        if (s->secret_len > 0U) {
            memcpy(pt_buf + pos, s->secret, s->secret_len);
            pos += s->secret_len;
        }
    }

    total_len = TV_VAULT_HEADER_LEN + pos + TV_TAG_LEN;
    if (total_len > out_cap || total_len > TV_VAULT_MAX_BLOB_LEN) {
        rc = TV_ERR_BUF_TOO_SMALL;
        goto cleanup;
    }

    if (ops->random_bytes(salt, sizeof(salt)) != 0 ||
        ops->random_bytes(iv, sizeof(iv)) != 0) {
        rc = TV_ERR_CRYPTO_FAIL;
        goto cleanup;
    }

    /* Header bytes [0..43] are passed verbatim as AES-GCM AAD to bind metadata. */
    put_le32(out_blob + 0, TV_VAULT_MAGIC);
    put_le16(out_blob + 4, (uint16_t)TV_VAULT_FORMAT_VER);
    put_le16(out_blob + 6, 0U);
    put_le32(out_blob + 8, kdf_iters);
    memcpy(out_blob + 12, salt, TV_SALT_LEN);
    memcpy(out_blob + 28, iv, TV_IV_LEN);
    put_le32(out_blob + 40, (uint32_t)pos);

    if (ops->pbkdf2_hmac_sha256((const uint8_t *)pin, pin_len,
                                salt, TV_SALT_LEN, kdf_iters, key) != 0) {
        tv_crypto_zeroize(out_blob, TV_VAULT_HEADER_LEN);
        rc = TV_ERR_CRYPTO_FAIL;
        goto cleanup;
    }

    if (ops->aes256_gcm_encrypt(key, iv,
                                out_blob, TV_VAULT_HEADER_LEN,
                                pt_buf, pos,
                                out_blob + TV_VAULT_HEADER_LEN,
                                out_blob + TV_VAULT_HEADER_LEN + pos) != 0) {
        tv_crypto_zeroize(out_blob, total_len);
        rc = TV_ERR_CRYPTO_FAIL;
        goto cleanup;
    }

    *out_len = total_len;

cleanup:
    tv_crypto_zeroize(key, sizeof(key));
    tv_crypto_zeroize(pt_buf, sizeof(pt_buf));
    tv_crypto_zeroize(salt, sizeof(salt));
    tv_crypto_zeroize(iv, sizeof(iv));
    return rc;
}

tv_err_t tv_crypto_vault_open(
    const tv_crypto_ops_t *ops,
    const char *pin, size_t pin_len,
    const uint8_t *blob, size_t blob_len,
    tv_macro_vault_t *out_vault)
{
    uint8_t pt_buf[TV_VAULT_MAX_BLOB_LEN];
    uint8_t key[32];
    tv_macro_vault_t tmp_vault;
    uint32_t magic;
    uint16_t ver;
    uint16_t flags;
    uint32_t kdf_iters;
    uint32_t ct_len;
    size_t pos = 0U;
    uint8_t slot_count;
    size_t i;
    tv_err_t rc = TV_OK;

    if (out_vault == NULL) {
        return TV_ERR_INVALID_ARG;
    }
    tv_crypto_zeroize(out_vault, sizeof(*out_vault));
    if (ops == NULL || ops->aes256_gcm_decrypt == NULL ||
        ops->pbkdf2_hmac_sha256 == NULL ||
        pin == NULL || blob == NULL) {
        return TV_ERR_INVALID_ARG;
    }
    if (pin_len < TV_PIN_MIN_LEN || pin_len > TV_PIN_MAX_LEN) {
        return TV_ERR_INVALID_ARG;
    }
    if (blob_len < TV_VAULT_HEADER_LEN + TV_TAG_LEN ||
        blob_len > TV_VAULT_MAX_BLOB_LEN) {
        return TV_ERR_CORRUPT_DATA;
    }

    magic = get_le32(blob + 0);
    ver = get_le16(blob + 4);
    flags = get_le16(blob + 6);
    kdf_iters = get_le32(blob + 8);
    ct_len = get_le32(blob + 40);

    if (magic != TV_VAULT_MAGIC ||
        ver != (uint16_t)TV_VAULT_FORMAT_VER ||
        flags != 0U ||
        kdf_iters < TV_KDF_MIN_ITERS || kdf_iters > TV_KDF_MAX_ITERS ||
        ct_len == 0U ||
        ct_len > TV_VAULT_MAX_BLOB_LEN - TV_VAULT_HEADER_LEN - TV_TAG_LEN ||
        TV_VAULT_HEADER_LEN + (size_t)ct_len + TV_TAG_LEN != blob_len) {
        return TV_ERR_CORRUPT_DATA;
    }

    memset(pt_buf, 0, sizeof(pt_buf));
    memset(key, 0, sizeof(key));
    memset(&tmp_vault, 0, sizeof(tmp_vault));

    if (ops->pbkdf2_hmac_sha256((const uint8_t *)pin, pin_len,
                                blob + 12, TV_SALT_LEN,
                                kdf_iters, key) != 0) {
        rc = TV_ERR_CRYPTO_FAIL;
        goto cleanup;
    }

    if (ops->aes256_gcm_decrypt(key, blob + 28,
                                blob, TV_VAULT_HEADER_LEN,
                                blob + TV_VAULT_HEADER_LEN, (size_t)ct_len,
                                blob + TV_VAULT_HEADER_LEN + (size_t)ct_len,
                                pt_buf) != 0) {
        rc = TV_ERR_AUTH_FAILED;
        goto cleanup;
    }

    if (pos >= (size_t)ct_len) {
        rc = TV_ERR_CORRUPT_DATA;
        goto cleanup;
    }
    slot_count = pt_buf[pos++];
    if (slot_count != (uint8_t)TV_MAX_MACROS) {
        rc = TV_ERR_CORRUPT_DATA;
        goto cleanup;
    }

    for (i = 0U; i < TV_MAX_MACROS; i++) {
        tv_macro_slot_t *s = &tmp_vault.slots[i];
        uint8_t label_len;
        uint8_t secret_len;

        if (pos + 4U > (size_t)ct_len) {
            rc = TV_ERR_CORRUPT_DATA;
            goto cleanup;
        }
        s->active = pt_buf[pos++];
        s->trigger = pt_buf[pos++];
        s->append_enter = pt_buf[pos++];
        label_len = pt_buf[pos++];

        if (s->active > 1U || s->trigger > (uint8_t)TV_TRIGGER_LONG_HOLD ||
            s->append_enter > 1U || label_len > TV_MACRO_LABEL_MAX ||
            pos + (size_t)label_len + 1U > (size_t)ct_len) {
            rc = TV_ERR_CORRUPT_DATA;
            goto cleanup;
        }
        if (label_len > 0U) {
            memcpy(s->label, pt_buf + pos, label_len);
            pos += label_len;
        }
        s->label[label_len] = '\0';

        secret_len = pt_buf[pos++];
        if (secret_len > TV_MACRO_SECRET_MAX ||
            pos + (size_t)secret_len > (size_t)ct_len) {
            rc = TV_ERR_CORRUPT_DATA;
            goto cleanup;
        }
        s->secret_len = secret_len;
        if (secret_len > 0U) {
            memcpy(s->secret, pt_buf + pos, secret_len);
            pos += secret_len;
        }
    }

    if (pos != (size_t)ct_len) {
        rc = TV_ERR_CORRUPT_DATA;
        goto cleanup;
    }

    *out_vault = tmp_vault;

cleanup:
    if (rc != TV_OK) {
        tv_crypto_zeroize(out_vault, sizeof(*out_vault));
    }
    tv_crypto_zeroize(key, sizeof(key));
    tv_crypto_zeroize(pt_buf, sizeof(pt_buf));
    tv_crypto_zeroize(&tmp_vault, sizeof(tmp_vault));
    return rc;
}

tv_err_t tv_crypto_verify_rpa(
    const tv_crypto_ops_t *ops,
    const uint8_t irk_be[16],
    const uint8_t rpa_addr_le[6],
    bool *out_match)
{
    uint8_t block[16];
    uint8_t out[16];
    uint8_t diff;

    if (ops == NULL || ops->aes128_ecb_encrypt == NULL ||
        irk_be == NULL || rpa_addr_le == NULL || out_match == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    *out_match = false;
    /* Bluetooth Core Spec RPA requires top two bits of prand MSB to equal 0b01. */
    if ((rpa_addr_le[5] & 0xC0U) != 0x40U) {
        return TV_OK;
    }

    memset(block, 0, sizeof(block));
    block[13] = rpa_addr_le[5];
    block[14] = rpa_addr_le[4];
    block[15] = rpa_addr_le[3];

    if (ops->aes128_ecb_encrypt(irk_be, block, out) != 0) {
        tv_crypto_zeroize(block, sizeof(block));
        tv_crypto_zeroize(out, sizeof(out));
        return TV_ERR_CRYPTO_FAIL;
    }

    diff = (uint8_t)((out[13] ^ rpa_addr_le[2]) |
                     (out[14] ^ rpa_addr_le[1]) |
                     (out[15] ^ rpa_addr_le[0]));
    *out_match = (diff == 0U);

    tv_crypto_zeroize(block, sizeof(block));
    tv_crypto_zeroize(out, sizeof(out));
    return TV_OK;
}

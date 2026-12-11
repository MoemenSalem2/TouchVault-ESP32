#include "tv_crypto.h"
#include "tv_types.h"

#include <stdio.h>
#include <string.h>

const tv_crypto_ops_t *tv_test_crypto_ops(void);

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (cond) {                                                          \
            (*passed)++;                                                     \
        } else {                                                             \
            (*failed)++;                                                     \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
        }                                                                    \
    } while (0)

static void write_le32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xFFU);
    dst[1] = (uint8_t)((v >> 8) & 0xFFU);
    dst[2] = (uint8_t)((v >> 16) & 0xFFU);
    dst[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint32_t read_le32(const uint8_t *src)
{
    return (uint32_t)src[0] |
           ((uint32_t)src[1] << 8) |
           ((uint32_t)src[2] << 16) |
           ((uint32_t)src[3] << 24);
}

static void populate_full_vault(tv_macro_vault_t *v)
{
    uint8_t i;

    tv_macro_vault_init_empty(v);
    for (i = 0; i < TV_MAX_MACROS; i++) {
        v->slots[i].active = (i == 6U) ? 0U : 1U;
        v->slots[i].trigger = (uint8_t)(i % 3U);
        v->slots[i].append_enter = (uint8_t)(i & 1U);
        if (v->slots[i].active) {
            int n = snprintf(v->slots[i].label, sizeof(v->slots[i].label), "Slot_%u_LabelMax24", (unsigned)i);
            (void)n;
            if (i == 7U) {
                memset(v->slots[i].secret, 'X', TV_MACRO_SECRET_MAX);
                v->slots[i].secret_len = (uint8_t)TV_MACRO_SECRET_MAX;
            } else if (i == 5U) {
                v->slots[i].secret_len = 0U;
            } else {
                const char *sample = "P@ssw0rd!\tline2\r\n";
                size_t slen = strlen(sample);
                memcpy(v->slots[i].secret, sample, slen);
                v->slots[i].secret[slen] = (uint8_t)('0' + i);
                v->slots[i].secret_len = (uint8_t)(slen + 1U);
            }
        }
    }
}

static void test_vault_seal_open_roundtrip(const tv_crypto_ops_t *ops, int *passed, int *failed)
{
    tv_macro_vault_t in_vault;
    tv_macro_vault_t out_vault;
    uint8_t blob1[TV_VAULT_MAX_BLOB_LEN];
    uint8_t blob2[TV_VAULT_MAX_BLOB_LEN];
    size_t len1 = 0;
    size_t len2 = 0;
    const char *pin = "1234-TouchVault!";
    uint8_t i;

    populate_full_vault(&in_vault);
    memset(&out_vault, 0xA5, sizeof(out_vault));

    CHECK(tv_crypto_vault_seal(ops, pin, strlen(pin), TV_KDF_MIN_ITERS,
                               &in_vault, blob1, sizeof(blob1), &len1) == TV_OK);
    CHECK(len1 > TV_VAULT_HEADER_LEN + TV_TAG_LEN);
    CHECK(len1 <= TV_VAULT_MAX_BLOB_LEN);
    CHECK(read_le32(blob1) == TV_VAULT_MAGIC);
    CHECK(read_le32(blob1 + 8) == TV_KDF_MIN_ITERS);
    CHECK(TV_VAULT_HEADER_LEN + read_le32(blob1 + 40) + TV_TAG_LEN == len1);

    /* Separate seals must sample fresh salt and IV to prevent nonce reuse. */
    CHECK(tv_crypto_vault_seal(ops, pin, strlen(pin), TV_KDF_MIN_ITERS,
                               &in_vault, blob2, sizeof(blob2), &len2) == TV_OK);
    CHECK(len1 == len2);
    CHECK(memcmp(blob1 + 12, blob2 + 12, TV_SALT_LEN) != 0);
    CHECK(memcmp(blob1 + 28, blob2 + 28, TV_IV_LEN) != 0);

    CHECK(tv_crypto_vault_open(ops, pin, strlen(pin), blob1, len1, &out_vault) == TV_OK);
    for (i = 0; i < TV_MAX_MACROS; i++) {
        CHECK(out_vault.slots[i].active == in_vault.slots[i].active);
        CHECK(out_vault.slots[i].trigger == in_vault.slots[i].trigger);
        CHECK(out_vault.slots[i].append_enter == in_vault.slots[i].append_enter);
        CHECK(out_vault.slots[i].secret_len == in_vault.slots[i].secret_len);
        CHECK(strcmp(out_vault.slots[i].label, in_vault.slots[i].label) == 0);
        if (in_vault.slots[i].secret_len > 0U) {
            CHECK(memcmp(out_vault.slots[i].secret, in_vault.slots[i].secret,
                         in_vault.slots[i].secret_len) == 0);
        }
    }
}

static void test_wrong_pin_and_zeroization(const tv_crypto_ops_t *ops, int *passed, int *failed)
{
    tv_macro_vault_t in_vault;
    tv_macro_vault_t out_vault;
    uint8_t zero_vault[sizeof(tv_macro_vault_t)];
    uint8_t blob[TV_VAULT_MAX_BLOB_LEN];
    size_t blob_len = 0;

    populate_full_vault(&in_vault);
    CHECK(tv_crypto_vault_seal(ops, "correct-pin", 11U, TV_KDF_MIN_ITERS,
                               &in_vault, blob, sizeof(blob), &blob_len) == TV_OK);

    memset(&out_vault, 0x5A, sizeof(out_vault));
    memset(zero_vault, 0, sizeof(zero_vault));

    CHECK(tv_crypto_vault_open(ops, "wrong-pin!!", 11U, blob, blob_len, &out_vault) == TV_ERR_AUTH_FAILED);
    CHECK(memcmp(&out_vault, zero_vault, sizeof(out_vault)) == 0);
}

static void test_tamper_detection(const tv_crypto_ops_t *ops, int *passed, int *failed)
{
    tv_macro_vault_t in_vault;
    tv_macro_vault_t out_vault;
    uint8_t zero_vault[sizeof(tv_macro_vault_t)];
    uint8_t orig[TV_VAULT_MAX_BLOB_LEN];
    uint8_t tampered[TV_VAULT_MAX_BLOB_LEN];
    size_t blob_len = 0;
    const size_t offsets[] = {
        0U,   /* magic */
        4U,   /* format_version */
        6U,   /* flags (AAD) */
        8U,   /* kdf_iters low bit, stays within valid KDF bounds */
        12U,  /* salt (AAD) */
        27U,  /* salt end */
        28U,  /* iv (AAD) */
        39U,  /* iv end */
        40U,  /* ct_len */
        44U,  /* ciphertext start */
        60U   /* ciphertext body */
    };
    size_t k;

    populate_full_vault(&in_vault);
    memset(zero_vault, 0, sizeof(zero_vault));
    CHECK(tv_crypto_vault_seal(ops, "9876", 4U, TV_KDF_MIN_ITERS,
                               &in_vault, orig, sizeof(orig), &blob_len) == TV_OK);

    for (k = 0; k < sizeof(offsets) / sizeof(offsets[0]); k++) {
        tv_err_t err;
        memcpy(tampered, orig, blob_len);
        tampered[offsets[k]] ^= 0x01U;
        memset(&out_vault, 0xCC, sizeof(out_vault));
        err = tv_crypto_vault_open(ops, "9876", 4U, tampered, blob_len, &out_vault);
        if (offsets[k] == 8U || offsets[k] == 12U ||
            offsets[k] == 27U || offsets[k] == 28U || offsets[k] == 39U ||
            offsets[k] >= 44U) {
            CHECK(err == TV_ERR_AUTH_FAILED);
        } else {
            CHECK(err == TV_ERR_CORRUPT_DATA || err == TV_ERR_AUTH_FAILED);
        }
        CHECK(memcmp(&out_vault, zero_vault, sizeof(out_vault)) == 0);
    }

    /* Tag bit flip across the 16-byte authentication tag. */
    for (k = blob_len - TV_TAG_LEN; k < blob_len; k += 5U) {
        memcpy(tampered, orig, blob_len);
        tampered[k] ^= 0x80U;
        memset(&out_vault, 0xCC, sizeof(out_vault));
        CHECK(tv_crypto_vault_open(ops, "9876", 4U, tampered, blob_len, &out_vault) == TV_ERR_AUTH_FAILED);
        CHECK(memcmp(&out_vault, zero_vault, sizeof(out_vault)) == 0);
    }

    /* Out-of-bounds kdf_iters in header must be rejected. */
    memcpy(tampered, orig, blob_len);
    write_le32(tampered + 8, TV_KDF_MIN_ITERS - 1U);
    CHECK(tv_crypto_vault_open(ops, "9876", 4U, tampered, blob_len, &out_vault) == TV_ERR_CORRUPT_DATA);

    memcpy(tampered, orig, blob_len);
    write_le32(tampered + 8, TV_KDF_MAX_ITERS + 1U);
    CHECK(tv_crypto_vault_open(ops, "9876", 4U, tampered, blob_len, &out_vault) == TV_ERR_CORRUPT_DATA);
}

static void test_blob_bounds_and_args(const tv_crypto_ops_t *ops, int *passed, int *failed)
{
    tv_macro_vault_t vault;
    uint8_t blob[TV_VAULT_MAX_BLOB_LEN + 8U];
    size_t blob_len = 0;

    tv_macro_vault_init_empty(&vault);
    CHECK(tv_crypto_vault_seal(NULL, "1234", 4U, TV_KDF_MIN_ITERS, &vault, blob, sizeof(blob), &blob_len) == TV_ERR_INVALID_ARG);
    CHECK(tv_crypto_vault_seal(ops, "123", 3U, TV_KDF_MIN_ITERS, &vault, blob, sizeof(blob), &blob_len) == TV_ERR_INVALID_ARG);
    CHECK(tv_crypto_vault_seal(ops, "1234", 4U, TV_KDF_MIN_ITERS - 1U, &vault, blob, sizeof(blob), &blob_len) == TV_ERR_INVALID_ARG);
    CHECK(tv_crypto_vault_seal(ops, "1234", 4U, TV_KDF_MAX_ITERS + 1U, &vault, blob, sizeof(blob), &blob_len) == TV_ERR_INVALID_ARG);
    CHECK(tv_crypto_vault_seal(ops, "1234", 4U, TV_KDF_MIN_ITERS, &vault, blob, 20U, &blob_len) == TV_ERR_BUF_TOO_SMALL);

    CHECK(tv_crypto_vault_seal(ops, "1234", 4U, TV_KDF_MIN_ITERS, &vault, blob, sizeof(blob), &blob_len) == TV_OK);

    CHECK(tv_crypto_vault_open(ops, "1234", 4U, blob, 0U, &vault) != TV_OK);
    CHECK(tv_crypto_vault_open(ops, "1234", 4U, blob, TV_VAULT_HEADER_LEN + TV_TAG_LEN - 1U, &vault) == TV_ERR_CORRUPT_DATA);
    CHECK(tv_crypto_vault_open(ops, "1234", 4U, blob, blob_len - 1U, &vault) == TV_ERR_CORRUPT_DATA);
    CHECK(tv_crypto_vault_open(ops, "1234", 4U, blob, TV_VAULT_MAX_BLOB_LEN + 1U, &vault) == TV_ERR_CORRUPT_DATA);
    CHECK(tv_crypto_vault_open(NULL, "1234", 4U, blob, blob_len, &vault) == TV_ERR_INVALID_ARG);
    CHECK(tv_crypto_vault_open(ops, "123", 3U, blob, blob_len, &vault) == TV_ERR_INVALID_ARG);
}

static void test_device_config_pack_unpack(int *passed, int *failed)
{
    tv_device_config_t cfg_in;
    tv_device_config_t cfg_out;
    uint8_t buf[TV_DEVCFG_PACKED_LEN + 8U];
    uint8_t bad[TV_DEVCFG_PACKED_LEN];
    size_t packed_len = 0;

    tv_device_config_init_defaults(&cfg_in);
    cfg_in.target_os = TV_OS_LINUX;
    cfg_in.prox.mode = TV_PROX_MODE_IRK_SCAN;
    cfg_in.prox.lock_rssi_dbm = -78;
    cfg_in.prox.unlock_rssi_dbm = -64;
    cfg_in.touch.touch_pad = 4U;
    cfg_in.prox_peer_set = 1U;
    cfg_in.prox_peer_addr_type = 1U;
    cfg_in.prox_peer_addr[0] = 0x11U;
    cfg_in.prox_peer_addr[1] = 0x22U;
    cfg_in.prox_peer_addr[2] = 0x33U;
    cfg_in.prox_peer_addr[3] = 0x44U;
    cfg_in.prox_peer_addr[4] = 0x55U;
    cfg_in.prox_peer_addr[5] = 0x66U;

    CHECK(tv_device_config_pack(&cfg_in, buf, TV_DEVCFG_PACKED_LEN - 1U, &packed_len) == TV_ERR_BUF_TOO_SMALL);
    CHECK(tv_device_config_pack(&cfg_in, buf, sizeof(buf), &packed_len) == TV_OK);
    CHECK(packed_len == TV_DEVCFG_PACKED_LEN);

    memset(&cfg_out, 0, sizeof(cfg_out));
    CHECK(tv_device_config_unpack(buf, packed_len, &cfg_out) == TV_OK);
    CHECK(cfg_out.target_os == TV_OS_LINUX);
    CHECK(cfg_out.prox.mode == TV_PROX_MODE_IRK_SCAN);
    CHECK(cfg_out.prox.lock_rssi_dbm == -78);
    CHECK(cfg_out.prox.unlock_rssi_dbm == -64);
    CHECK(cfg_out.touch.touch_pad == 4U);
    CHECK(cfg_out.prox_peer_set == 1U);
    CHECK(cfg_out.prox_peer_addr_type == 1U);
    CHECK(memcmp(cfg_out.prox_peer_addr, cfg_in.prox_peer_addr, 6U) == 0);

    /* CRC32 bit-flip across header, payload, and CRC trailer. */
    memcpy(bad, buf, TV_DEVCFG_PACKED_LEN);
    bad[0] ^= 0x01U;
    CHECK(tv_device_config_unpack(bad, TV_DEVCFG_PACKED_LEN, &cfg_out) == TV_ERR_CORRUPT_DATA);

    memcpy(bad, buf, TV_DEVCFG_PACKED_LEN);
    bad[20] ^= 0x04U;
    CHECK(tv_device_config_unpack(bad, TV_DEVCFG_PACKED_LEN, &cfg_out) == TV_ERR_CORRUPT_DATA);

    memcpy(bad, buf, TV_DEVCFG_PACKED_LEN);
    bad[TV_DEVCFG_PACKED_LEN - 1U] ^= 0x80U;
    CHECK(tv_device_config_unpack(bad, TV_DEVCFG_PACKED_LEN, &cfg_out) == TV_ERR_CORRUPT_DATA);

    CHECK(tv_device_config_unpack(buf, TV_DEVCFG_PACKED_LEN - 1U, &cfg_out) == TV_ERR_CORRUPT_DATA);

    /* Out-of-range fields with valid CRC32 must still be rejected. */
    memcpy(bad, buf, TV_DEVCFG_PACKED_LEN);
    bad[8] = 99U; /* target_os */
    write_le32(bad + TV_DEVCFG_PACKED_LEN - 4U, tv_crypto_crc32(bad, TV_DEVCFG_PACKED_LEN - 4U));
    CHECK(tv_device_config_unpack(bad, TV_DEVCFG_PACKED_LEN, &cfg_out) != TV_OK);

    {
        tv_device_config_t invalid_cfg;
        tv_device_config_init_defaults(&invalid_cfg);
        invalid_cfg.prox.lock_rssi_dbm = -60;
        invalid_cfg.prox.unlock_rssi_dbm = -60;
        CHECK(tv_device_config_pack(&invalid_cfg, buf, sizeof(buf), &packed_len) == TV_ERR_INVALID_ARG);
    }
}

static void test_crc32_and_zeroize(int *passed, int *failed)
{
    static const uint8_t vec[] = "123456789";
    uint8_t secret[32];
    size_t i;

    CHECK(tv_crypto_crc32(vec, 9U) == 0xCBF43926UL);

    memset(secret, 0xA7, sizeof(secret));
    tv_crypto_zeroize(secret, sizeof(secret));
    for (i = 0; i < sizeof(secret); i++) {
        CHECK(secret[i] == 0U);
    }
}

static void test_rpa_verification(const tv_crypto_ops_t *ops, int *passed, int *failed)
{
    /* Bluetooth Core Spec Vol 3 Part H Appendix D.7 ah(k, r) vector:
     * IRK (BE) = ec0234a357c8ad05341010a60a397d9b, prand = 0x708194 -> hash = 0x0dfbaa */
    static const uint8_t irk_be[16] = {
        0xec, 0x02, 0x34, 0xa3, 0x57, 0xc8, 0xad, 0x05,
        0x34, 0x10, 0x10, 0xa6, 0x0a, 0x39, 0x7d, 0x9b
    };
    const uint8_t valid_rpa_le[6] = {0xaa, 0xfb, 0x0d, 0x94, 0x81, 0x70};
    uint8_t addr[6];
    uint8_t bad_irk[16];
    bool match = false;

    CHECK(tv_crypto_verify_rpa(ops, irk_be, valid_rpa_le, &match) == TV_OK);
    CHECK(match == true);

    /* Non-RPA top-bit prefixes (0b00, 0b10, 0b11) must never match. */
    memcpy(addr, valid_rpa_le, 6U);
    addr[5] = (uint8_t)((valid_rpa_le[5] & 0x3FU) | 0xC0U);
    match = true;
    CHECK(tv_crypto_verify_rpa(ops, irk_be, addr, &match) == TV_OK);
    CHECK(match == false);

    addr[5] = (uint8_t)((valid_rpa_le[5] & 0x3FU) | 0x00U);
    match = true;
    CHECK(tv_crypto_verify_rpa(ops, irk_be, addr, &match) == TV_OK);
    CHECK(match == false);

    /* Hash mismatch and wrong IRK must return TV_OK with match == false. */
    memcpy(addr, valid_rpa_le, 6U);
    addr[0] ^= 0x01U;
    match = true;
    CHECK(tv_crypto_verify_rpa(ops, irk_be, addr, &match) == TV_OK);
    CHECK(match == false);

    memcpy(bad_irk, irk_be, sizeof(bad_irk));
    bad_irk[15] ^= 0x01U;
    match = true;
    CHECK(tv_crypto_verify_rpa(ops, bad_irk, valid_rpa_le, &match) == TV_OK);
    CHECK(match == false);

    CHECK(tv_crypto_verify_rpa(NULL, irk_be, valid_rpa_le, &match) == TV_ERR_INVALID_ARG);
    CHECK(tv_crypto_verify_rpa(ops, irk_be, valid_rpa_le, NULL) == TV_ERR_INVALID_ARG);
}

int run_crypto_tests(int *passed, int *failed)
{
    const tv_crypto_ops_t *ops = tv_test_crypto_ops();

    test_vault_seal_open_roundtrip(ops, passed, failed);
    test_wrong_pin_and_zeroization(ops, passed, failed);
    test_tamper_detection(ops, passed, failed);
    test_blob_bounds_and_args(ops, passed, failed);
    test_device_config_pack_unpack(passed, failed);
    test_crc32_and_zeroize(passed, failed);
    test_rpa_verification(ops, passed, failed);
    return (*failed == 0) ? 0 : 1;
}

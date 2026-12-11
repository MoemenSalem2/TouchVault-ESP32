#include "nvs_vault.h"

#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "mbedtls/aes.h"
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <string.h>

#define TV_NVS_NAMESPACE "touchvault"
#define TV_NVS_KEY_CFG   "device_cfg"
#define TV_NVS_KEY_VAULT "vault_blob"

static const char *TAG = "tv_nvs";
static SemaphoreHandle_t s_nvs_mutex = NULL;
static uint8_t s_vault_blob_buf[TV_VAULT_MAX_BLOB_LEN];

static int hal_aes256_gcm_encrypt(
    const uint8_t key[32], const uint8_t iv[12],
    const uint8_t *aad, size_t aad_len,
    const uint8_t *pt, size_t pt_len,
    uint8_t *ct, uint8_t tag[16])
{
    mbedtls_gcm_context ctx;
    int rc;

    mbedtls_gcm_init(&ctx);
    rc = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_crypt_and_tag(
            &ctx, MBEDTLS_GCM_ENCRYPT, pt_len,
            iv, TV_IV_LEN, aad, aad_len,
            pt, ct, TV_TAG_LEN, tag);
    }
    mbedtls_gcm_free(&ctx);
    return rc;
}

static int hal_aes256_gcm_decrypt(
    const uint8_t key[32], const uint8_t iv[12],
    const uint8_t *aad, size_t aad_len,
    const uint8_t *ct, size_t ct_len,
    const uint8_t tag[16], uint8_t *pt)
{
    mbedtls_gcm_context ctx;
    int rc;

    mbedtls_gcm_init(&ctx);
    rc = mbedtls_gcm_setkey(&ctx, MBEDTLS_CIPHER_ID_AES, key, 256);
    if (rc == 0) {
        rc = mbedtls_gcm_auth_decrypt(
            &ctx, ct_len, iv, TV_IV_LEN,
            aad, aad_len, tag, TV_TAG_LEN, ct, pt);
    }
    mbedtls_gcm_free(&ctx);
    return rc;
}

static int hal_pbkdf2_hmac_sha256(
    const uint8_t *pass, size_t pass_len,
    const uint8_t *salt, size_t salt_len,
    uint32_t iterations, uint8_t out_key[32])
{
    return mbedtls_pkcs5_pbkdf2_hmac_ext(
        MBEDTLS_MD_SHA256, pass, pass_len, salt, salt_len, iterations, 32, out_key);
}

static int hal_aes128_ecb_encrypt(
    const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    mbedtls_aes_context aes;
    int rc;

    mbedtls_aes_init(&aes);
    rc = mbedtls_aes_setkey_enc(&aes, key, 128);
    if (rc == 0) {
        rc = mbedtls_aes_crypt_ecb(&aes, MBEDTLS_AES_ENCRYPT, in, out);
    }
    mbedtls_aes_free(&aes);
    return rc;
}

static int hal_random_bytes(uint8_t *out, size_t len)
{
    if (out == NULL && len > 0U) {
        return -1;
    }
    if (len > 0U) {
        esp_fill_random(out, len);
    }
    return 0;
}

static const tv_crypto_ops_t s_crypto_ops = {
    .aes256_gcm_encrypt = hal_aes256_gcm_encrypt,
    .aes256_gcm_decrypt = hal_aes256_gcm_decrypt,
    .pbkdf2_hmac_sha256 = hal_pbkdf2_hmac_sha256,
    .aes128_ecb_encrypt = hal_aes128_ecb_encrypt,
    .random_bytes = hal_random_bytes
};

const tv_crypto_ops_t *nvs_vault_crypto_ops(void)
{
    return &s_crypto_ops;
}

esp_err_t nvs_vault_init(void)
{
    esp_err_t err;

    if (s_nvs_mutex == NULL) {
        s_nvs_mutex = xSemaphoreCreateMutex();
        if (s_nvs_mutex == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "Erasing NVS partition after init status 0x%x", err);
        err = nvs_flash_erase();
        if (err != ESP_OK) {
            return err;
        }
        err = nvs_flash_init();
    }
    return err;
}

tv_err_t nvs_vault_load_config(tv_device_config_t *out_cfg)
{
    nvs_handle_t handle;
    esp_err_t err;
    uint8_t buf[TV_DEVCFG_PACKED_LEN];
    size_t len = sizeof(buf);
    tv_err_t tv_rc;

    if (out_cfg == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    tv_device_config_init_defaults(out_cfg);

    err = nvs_open(TV_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return TV_OK;
    }
    if (err != ESP_OK) {
        return TV_ERR_CORRUPT_DATA;
    }

    err = nvs_get_blob(handle, TV_NVS_KEY_CFG, buf, &len);
    nvs_close(handle);

    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return TV_OK;
    }
    if (err != ESP_OK) {
        return TV_ERR_CORRUPT_DATA;
    }

    tv_rc = tv_device_config_unpack(buf, len, out_cfg);
    if (tv_rc != TV_OK) {
        tv_device_config_init_defaults(out_cfg);
        return tv_rc;
    }
    return TV_OK;
}

tv_err_t nvs_vault_save_config(const tv_device_config_t *cfg)
{
    nvs_handle_t handle;
    esp_err_t err;
    uint8_t buf[TV_DEVCFG_PACKED_LEN];
    size_t len = 0U;
    tv_err_t tv_rc;

    if (cfg == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    tv_rc = tv_device_config_pack(cfg, buf, sizeof(buf), &len);
    if (tv_rc != TV_OK) {
        return tv_rc;
    }

    err = nvs_open(TV_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return TV_ERR_CRYPTO_FAIL;
    }

    err = nvs_set_blob(handle, TV_NVS_KEY_CFG, buf, len);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);

    return (err == ESP_OK) ? TV_OK : TV_ERR_CRYPTO_FAIL;
}

bool nvs_vault_has_vault(void)
{
    nvs_handle_t handle;
    esp_err_t err;
    size_t len = 0U;

    err = nvs_open(TV_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        return false;
    }

    err = nvs_get_blob(handle, TV_NVS_KEY_VAULT, NULL, &len);
    nvs_close(handle);
    return (err == ESP_OK && len >= (TV_VAULT_HEADER_LEN + TV_TAG_LEN));
}

tv_err_t nvs_vault_load_vault(const char *pin, size_t pin_len, tv_macro_vault_t *out_vault)
{
    nvs_handle_t handle;
    esp_err_t err;
    size_t blob_len = sizeof(s_vault_blob_buf);
    tv_err_t tv_rc;

    if (pin == NULL || out_vault == NULL || s_nvs_mutex == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_nvs_mutex, portMAX_DELAY);

    err = nvs_open(TV_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        xSemaphoreGive(s_nvs_mutex);
        return TV_ERR_NOT_FOUND;
    }
    if (err != ESP_OK) {
        xSemaphoreGive(s_nvs_mutex);
        return TV_ERR_CORRUPT_DATA;
    }

    err = nvs_get_blob(handle, TV_NVS_KEY_VAULT, s_vault_blob_buf, &blob_len);
    nvs_close(handle);

    if (err == ESP_ERR_NVS_NOT_FOUND) {
        tv_crypto_zeroize(s_vault_blob_buf, sizeof(s_vault_blob_buf));
        xSemaphoreGive(s_nvs_mutex);
        return TV_ERR_NOT_FOUND;
    }
    if (err != ESP_OK) {
        tv_crypto_zeroize(s_vault_blob_buf, sizeof(s_vault_blob_buf));
        xSemaphoreGive(s_nvs_mutex);
        return TV_ERR_CORRUPT_DATA;
    }

    tv_rc = tv_crypto_vault_open(&s_crypto_ops, pin, pin_len, s_vault_blob_buf, blob_len, out_vault);
    tv_crypto_zeroize(s_vault_blob_buf, sizeof(s_vault_blob_buf));
    xSemaphoreGive(s_nvs_mutex);
    return tv_rc;
}

tv_err_t nvs_vault_save_vault(
    const char *pin, size_t pin_len, uint32_t kdf_iters, const tv_macro_vault_t *vault)
{
    nvs_handle_t handle;
    esp_err_t err;
    size_t blob_len = 0U;
    tv_err_t tv_rc;

    if (pin == NULL || vault == NULL || s_nvs_mutex == NULL) {
        return TV_ERR_INVALID_ARG;
    }

    xSemaphoreTake(s_nvs_mutex, portMAX_DELAY);

    tv_rc = tv_crypto_vault_seal(
        &s_crypto_ops, pin, pin_len, kdf_iters, vault,
        s_vault_blob_buf, sizeof(s_vault_blob_buf), &blob_len);
    if (tv_rc != TV_OK) {
        tv_crypto_zeroize(s_vault_blob_buf, sizeof(s_vault_blob_buf));
        xSemaphoreGive(s_nvs_mutex);
        return tv_rc;
    }

    err = nvs_open(TV_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        tv_crypto_zeroize(s_vault_blob_buf, sizeof(s_vault_blob_buf));
        xSemaphoreGive(s_nvs_mutex);
        return TV_ERR_CRYPTO_FAIL;
    }

    err = nvs_set_blob(handle, TV_NVS_KEY_VAULT, s_vault_blob_buf, blob_len);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    tv_crypto_zeroize(s_vault_blob_buf, sizeof(s_vault_blob_buf));
    xSemaphoreGive(s_nvs_mutex);

    return (err == ESP_OK) ? TV_OK : TV_ERR_CRYPTO_FAIL;
}

tv_err_t nvs_vault_factory_reset(void)
{
    nvs_handle_t handle;
    esp_err_t err;

    err = nvs_open(TV_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return TV_OK;
    }
    if (err != ESP_OK) {
        return TV_ERR_CRYPTO_FAIL;
    }

    err = nvs_erase_all(handle);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    return (err == ESP_OK) ? TV_OK : TV_ERR_CRYPTO_FAIL;
}

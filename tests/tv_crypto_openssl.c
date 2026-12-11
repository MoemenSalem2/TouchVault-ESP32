#include "tv_crypto.h"

#include <limits.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <string.h>

static int ossl_aes256_gcm_encrypt(
    const uint8_t key[32], const uint8_t iv[12],
    const uint8_t *aad, size_t aad_len,
    const uint8_t *pt, size_t pt_len,
    uint8_t *ct, uint8_t tag[16])
{
    EVP_CIPHER_CTX *ctx;
    int outl = 0;
    int finl = 0;

    if (!key || !iv || !tag || (aad_len > 0U && !aad) || (pt_len > 0U && (!pt || !ct))) {
        return -1;
    }
    if (aad_len > (size_t)INT_MAX || pt_len > (size_t)INT_MAX) {
        return -1;
    }

    ctx = EVP_CIPHER_CTX_new();
    if (!ctx) {
        return -1;
    }

    if (EVP_EncryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) != 1 ||
        EVP_EncryptInit_ex(ctx, NULL, NULL, key, iv) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    if (aad_len > 0U && EVP_EncryptUpdate(ctx, NULL, &outl, aad, (int)aad_len) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    outl = 0;
    if (pt_len > 0U && EVP_EncryptUpdate(ctx, ct, &outl, pt, (int)pt_len) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    if (EVP_EncryptFinal_ex(ctx, ct + outl, &finl) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    EVP_CIPHER_CTX_free(ctx);
    return 0;
}

static int ossl_aes256_gcm_decrypt(
    const uint8_t key[32], const uint8_t iv[12],
    const uint8_t *aad, size_t aad_len,
    const uint8_t *ct, size_t ct_len,
    const uint8_t tag[16], uint8_t *pt)
{
    EVP_CIPHER_CTX *ctx;
    uint8_t tag_buf[16];
    int outl = 0;
    int finl = 0;
    int ok;

    if (!key || !iv || !tag || (aad_len > 0U && !aad) || (ct_len > 0U && (!ct || !pt))) {
        return -1;
    }
    if (aad_len > (size_t)INT_MAX || ct_len > (size_t)INT_MAX) {
        return -1;
    }

    memcpy(tag_buf, tag, sizeof(tag_buf));

    ctx = EVP_CIPHER_CTX_new();
    if (!ctx) {
        return -1;
    }

    if (EVP_DecryptInit_ex(ctx, EVP_aes_256_gcm(), NULL, NULL, NULL) != 1 ||
        EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, NULL) != 1 ||
        EVP_DecryptInit_ex(ctx, NULL, NULL, key, iv) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    if (aad_len > 0U && EVP_DecryptUpdate(ctx, NULL, &outl, aad, (int)aad_len) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    outl = 0;
    if (ct_len > 0U && EVP_DecryptUpdate(ctx, pt, &outl, ct, (int)ct_len) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    if (EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, tag_buf) != 1) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    ok = EVP_DecryptFinal_ex(ctx, pt + outl, &finl);
    EVP_CIPHER_CTX_free(ctx);

    if (ok != 1) {
        if (pt && ct_len > 0U) {
            OPENSSL_cleanse(pt, ct_len);
        }
        return -1;
    }
    return 0;
}

static int ossl_pbkdf2_hmac_sha256(
    const uint8_t *pass, size_t pass_len,
    const uint8_t *salt, size_t salt_len,
    uint32_t iterations, uint8_t out_key[32])
{
    const char *pw = pass ? (const char *)pass : "";

    if (!salt || !out_key || iterations == 0U || iterations > (uint32_t)INT_MAX) {
        return -1;
    }
    if (pass_len > (size_t)INT_MAX || salt_len > (size_t)INT_MAX) {
        return -1;
    }

    if (PKCS5_PBKDF2_HMAC(pw, (int)pass_len, salt, (int)salt_len,
                          (int)iterations, EVP_sha256(), 32, out_key) != 1) {
        return -1;
    }
    return 0;
}

static int ossl_aes128_ecb_encrypt(
    const uint8_t key[16], const uint8_t in[16], uint8_t out[16])
{
    EVP_CIPHER_CTX *ctx;
    int outl = 0;
    int finl = 0;

    if (!key || !in || !out) {
        return -1;
    }

    ctx = EVP_CIPHER_CTX_new();
    if (!ctx) {
        return -1;
    }

    /* Disable PKCS7 padding so output stays strictly 16 bytes. */
    if (EVP_EncryptInit_ex(ctx, EVP_aes_128_ecb(), NULL, key, NULL) != 1 ||
        EVP_CIPHER_CTX_set_padding(ctx, 0) != 1 ||
        EVP_EncryptUpdate(ctx, out, &outl, in, 16) != 1 ||
        EVP_EncryptFinal_ex(ctx, out + outl, &finl) != 1 ||
        (outl + finl) != 16) {
        EVP_CIPHER_CTX_free(ctx);
        return -1;
    }

    EVP_CIPHER_CTX_free(ctx);
    return 0;
}

static int ossl_random_bytes(uint8_t *out, size_t len)
{
    if (len == 0U) {
        return 0;
    }
    if (!out || len > (size_t)INT_MAX) {
        return -1;
    }
    return (RAND_bytes(out, (int)len) == 1) ? 0 : -1;
}

static const tv_crypto_ops_t g_ossl_ops = {
    .aes256_gcm_encrypt = ossl_aes256_gcm_encrypt,
    .aes256_gcm_decrypt = ossl_aes256_gcm_decrypt,
    .pbkdf2_hmac_sha256 = ossl_pbkdf2_hmac_sha256,
    .aes128_ecb_encrypt = ossl_aes128_ecb_encrypt,
    .random_bytes = ossl_random_bytes
};

const tv_crypto_ops_t *tv_test_crypto_ops(void)
{
    return &g_ossl_ops;
}

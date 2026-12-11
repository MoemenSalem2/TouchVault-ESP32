#ifndef TV_CRYPTO_H
#define TV_CRYPTO_H

#include "tv_types.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TV_VAULT_HEADER_LEN   44U
#define TV_VAULT_MAX_BLOB_LEN 2048U

typedef struct {
    int (*aes256_gcm_encrypt)(
        const uint8_t key[32], const uint8_t iv[12],
        const uint8_t *aad, size_t aad_len,
        const uint8_t *pt, size_t pt_len,
        uint8_t *ct, uint8_t tag[16]);

    int (*aes256_gcm_decrypt)(
        const uint8_t key[32], const uint8_t iv[12],
        const uint8_t *aad, size_t aad_len,
        const uint8_t *ct, size_t ct_len,
        const uint8_t tag[16], uint8_t *pt);

    int (*pbkdf2_hmac_sha256)(
        const uint8_t *pass, size_t pass_len,
        const uint8_t *salt, size_t salt_len,
        uint32_t iterations, uint8_t out_key[32]);

    int (*aes128_ecb_encrypt)(
        const uint8_t key[16], const uint8_t in[16], uint8_t out[16]);

    int (*random_bytes)(uint8_t *out, size_t len);
} tv_crypto_ops_t;

tv_err_t tv_crypto_vault_seal(
    const tv_crypto_ops_t *ops,
    const char *pin, size_t pin_len,
    uint32_t kdf_iters,
    const tv_macro_vault_t *vault,
    uint8_t *out_blob, size_t out_cap, size_t *out_len);

tv_err_t tv_crypto_vault_open(
    const tv_crypto_ops_t *ops,
    const char *pin, size_t pin_len,
    const uint8_t *blob, size_t blob_len,
    tv_macro_vault_t *out_vault);

uint32_t tv_crypto_crc32(const uint8_t *data, size_t len);

tv_err_t tv_crypto_verify_rpa(
    const tv_crypto_ops_t *ops,
    const uint8_t irk_be[16],
    const uint8_t rpa_addr_le[6],
    bool *out_match);

void tv_crypto_zeroize(void *ptr, size_t len);

#ifdef __cplusplus
}
#endif

#endif

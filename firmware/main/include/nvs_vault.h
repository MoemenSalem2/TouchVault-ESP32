#ifndef NVS_VAULT_H
#define NVS_VAULT_H

#include "esp_err.h"
#include "tv_crypto.h"
#include "tv_types.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t nvs_vault_init(void);
const tv_crypto_ops_t *nvs_vault_crypto_ops(void);

tv_err_t nvs_vault_load_config(tv_device_config_t *out_cfg);
tv_err_t nvs_vault_save_config(const tv_device_config_t *cfg);

bool nvs_vault_has_vault(void);
tv_err_t nvs_vault_load_vault(const char *pin, size_t pin_len, tv_macro_vault_t *out_vault);
tv_err_t nvs_vault_save_vault(const char *pin, size_t pin_len, uint32_t kdf_iters, const tv_macro_vault_t *vault);

tv_err_t nvs_vault_factory_reset(void);

#ifdef __cplusplus
}
#endif

#endif

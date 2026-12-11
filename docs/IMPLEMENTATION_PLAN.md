# TouchVault Implementation Plan & Architecture Record

This document records the architecture and implementation plan for TouchVault prior to and across all deliverables in the repository.

## 1. Design Goals & Constraints

- **Bare Hardware Target:** Standard ESP32-U (ESP32-D0WDQ6, 4 MB Flash, U.FL connector) powered solely over USB, with zero external buttons, displays, LEDs, or sensors.
- **Standalone Operation:** Zero Wi-Fi initialization (`esp_wifi` excluded from `firmware/main/CMakeLists.txt`), zero cloud/internet calls, zero mandatory host daemon.
- **Clean-Room Portability:** Separate hardware-independent protocol, cryptography framing, HID keymapping, proximity state machine, and touch debounce logic into a strict C11 component (`touchvault_core`) that runs identically on ESP32 and a POSIX host test harness.
- **Deterministic Memory:** Zero `malloc`/`free` inside `touchvault_core`. All state structs, report buffers, and JSON formatting buffers are fixed-size and caller-allocated.

## 2. Repository Architecture

```text
├── DESIGN.md                                  Web console design system ("Bench Vault Console")
├── README.md                                  User showcase, quickstart, and CLI reference
├── docs/
│   ├── IMPLEMENTATION_PLAN.md                 Architecture and implementation plan record
│   ├── UFL_DESK_RANGE_GUIDE.md                U.FL desk-range RF and RSSI tuning guide
│   └── SECURITY_MODEL.md                      Threat model, AES-GCM vault, BLE and touch security
├── firmware/
│   ├── CMakeLists.txt                         ESP-IDF project entry point (project(touchvault))
│   ├── partitions.csv                         4 MB custom flash partition table
│   ├── sdkconfig.defaults                     ESP32 NimBLE dual-role, mbedtls GCM/PKCS5, UART 115200
│   ├── components/touchvault_core/            Pure C11 shared logic (zero ESP-IDF headers)
│   │   ├── include/
│   │   │   ├── tv_types.h                     Constants, error codes, config and vault structs
│   │   │   ├── tv_crypto.h                    Crypto HAL (tv_crypto_ops_t), TVLT seal/open, CRC32, RPA ah()
│   │   │   ├── tv_hid_keymap.h                8-byte HID reports, OS lock shortcuts, US-QWERTY ASCII map
│   │   │   ├── tv_proximity.h                 5-state RSSI hysteresis & stale-RSSI state machine
│   │   │   ├── tv_touch.h                     Calibration, drift IIR, debounce, short-tap/long-hold FSM
│   │   │   └── tv_cli_protocol.h              20-command line parser and JSON response formatter
│   │   └── src/                               Corresponding pure C11 implementations
│   ├── main/                                  ESP-IDF v5.3.6 platform integration
│   │   ├── app_main.c                         FreeRTOS coordination loop (20 ms touch, 100 ms prox tick)
│   │   ├── ble_hid_service.c                  NimBLE HOGP (0x1812), DIS (0x180A), BAS (0x180F)
│   │   ├── ble_proximity.c                    Dual-role GAP central/observer + peripheral advertising
│   │   ├── touch_driver.c                     driver/touch_pad.h timer FSM + IIR filter wrapper
│   │   ├── nvs_vault.c                        NVS "touchvault" persistence + mbedtls tv_crypto_ops_t
│   │   └── serial_cli.c                       UART_NUM_0 (115200 8N1) CLI task + mutex state dispatch
│   └── prebuilt/                              Packaged binaries, manifest.json, SHA256SUMS.txt
├── tests/                                     Host black-box C11 unit test suite (gcc + OpenSSL 3.0)
├── web/
│   ├── configurator/                          100% offline WebSerial bench configurator
│   └── flasher/                               100% offline WebSerial ESP32 ROM-only SLIP flasher
└── tools/
    ├── flash.ps1                              Windows PowerShell esptool flash wrapper
    └── flash.sh                               POSIX bash esptool flash wrapper
```

## 3. Component Breakdown

### 3.1 `touchvault_core` (Pure C11 Shared Library)

1. **`tv_types` (`tv_types.h`, `tv_crypto.c`):**
   - Defines `tv_device_config_t` (54-byte packed `TVCF` v1 binary record with CRC32) and `tv_macro_vault_t` (8 slots, 24-byte labels, 128-byte secrets).
   - Splits non-secret operational settings (`device_cfg`) from encrypted secrets (`vault_blob`) so proximity locking and touch gating work immediately on cold boot without requiring `VAULT_UNLOCK`.
2. **`tv_crypto` (`tv_crypto.h`, `tv_crypto.c`):**
   - Abstracts primitives behind `tv_crypto_ops_t` (`aes256_gcm_encrypt`, `aes256_gcm_decrypt`, `pbkdf2_hmac_sha256`, `aes128_ecb_encrypt`, `random_bytes`).
   - Packs `TVLT` v1 vault blobs with a 44-byte AAD header (`magic`, `version`, `flags`, `kdf_iters`, `salt[16]`, `iv[12]`, `ct_len`), length-prefixed payload, and 16-byte authentication tag.
   - Implements Bluetooth Core Spec Vol 3 Part H 2.2.2 `ah(k, r)` (`tv_crypto_verify_rpa`) and volatile-pointer memory zeroization (`tv_crypto_zeroize`).
3. **`tv_hid_keymap` (`tv_hid_keymap.h`, `tv_hid_keymap.c`):**
   - Builds 8-byte boot-compatible keyboard reports (`modifiers`, `reserved`, `keys[6]`).
   - Maps OS lock shortcuts: Windows (`LGUI` + `'l'`), macOS (`LCTRL | LGUI` + `'q'`), Linux (`LGUI` + `'l'`).
   - Translates printable US-QWERTY ASCII (`0x20..0x7E`, `\n`, `\r`, `\t`) into `[press, release]` pairs so repeated characters are never coalesced.
4. **`tv_proximity` (`tv_proximity.h`, `tv_proximity.c`):**
   - Implements a 5-state FSM (`DISCONNECTED`, `NEAR`, `GRACE_WAIT`, `LOCKED`, `COOLDOWN`) with Q8 fixed-point EMA smoothing, separate `lock_rssi_dbm` / `unlock_rssi_dbm` hysteresis, `away_grace_ms`, `disconnect_grace_ms`, stale-RSSI/scan-loss timeouts, and `cooldown_ms` suppression to avoid repeated lock triggers.
5. **`tv_touch` (`tv_touch.h`, `tv_touch.c`):**
   - Averages the first 8 valid non-zero samples into `baseline_q8`, freezes baseline during press or press-debounce, tracks slow environmental drift via `baseline_alpha_pm` while idle, applies `threshold_pct` and `hysteresis_pct`, and distinguishes `SHORT_TAP` from `LONG_HOLD`.
   - Maintains an explicit `presence_active` flag plus `presence_confirmed_until_ms` so `now_ms == 0` never produces false-positive presence.
6. **`tv_cli_protocol` (`tv_cli_protocol.h`, `tv_cli_protocol.c`):**
   - Tokenizes line commands up to 512 bytes, scrubs stack line buffers after parsing, validates ranges eagerly, decodes `hex:` macro payloads, and writes bounded single-line JSON responses.

### 3.2 ESP-IDF Firmware (`firmware/main/`)

- **4 MB Flash Partitions (`firmware/partitions.csv`):**
  - `nvs` at `0x9000` (`0x6000` / 24 KB) for NimBLE bond records, `device_cfg`, and `vault_blob`.
  - `phy_init` at `0xf000` (`0x1000` / 4 KB).
  - `factory` at `0x10000` (`0x180000` / 1.5 MB) for the application image.
  - `coredump` at `0x190000` (`0x10000` / 64 KB).
- **NimBLE Dual-Role Configuration (`firmware/sdkconfig.defaults`):**
  - Enables Central + Peripheral + Observer + Broadcaster with `CONFIG_BT_NIMBLE_MAX_CONNECTIONS=2`, `CONFIG_BT_NIMBLE_MAX_BONDS=4`, Legacy + Secure Connections (`sm_sc=1`), and NVS bond persistence (`CONFIG_BT_NIMBLE_NVS_PERSIST=y`).
  - `ble_hid_service.c` exposes standard HOGP (`0x1812`) with `0x2908` Report Reference descriptors (`{0x01, 0x01}` input, `{0x01, 0x02}` output), sending raw 8-byte reports on `0x2A4D` / `0x2A22` only when encrypted and subscribed.
  - `ble_proximity.c` disambiguates the Host PC peripheral handle from the proximity central handle, limits scanning/connecting strictly to `prox_peer`, and in `IRK_SCAN` / `HYBRID` modes resolves RPAs solely using the configured `prox_peer` IRK from `ble_store_read_peer_sec()`.
- **Main Coordination (`app_main.c`):**
  - Polls `touch_driver_poll()` every 20 ms and `ble_proximity_tick()` every 100 ms.
  - On `SHORT_TAP` or `LONG_HOLD`, copies the lowest-index matching active macro secret into a stack buffer, sends it if `vault_unlocked && ble_hid_is_ready()`, and zeroizes the temporary buffer.
  - On proximity lock trigger, locks and zeroizes the RAM vault before dispatching the OS lock sequence over BLE HID.

### 3.3 Offline Web Tooling & Flashing Scripts (`web/`, `tools/`)

- **`web/configurator/`:** Vanilla HTML/CSS/ES2022 WebSerial console (`115200 8N1`) that redacts PINs and macro secrets in the serial log drawer, encodes secrets as `hex:` before sending `MACRO_SET`, and exposes all 20 CLI capabilities without external network dependencies.
- **`web/flasher/`:** Clean-room ESP32 ROM-only SLIP (`0xC0`/`0xDB`) flasher supporting `SYNC (0x08)`, `SPI_ATTACH (0x0D)`, `FLASH_BEGIN (0x02)`, `FLASH_DATA (0x03)`, `FLASH_END (0x04)`, and `SPI_FLASH_MD5 (0x13)` verification, usable over both local HTTP (`manifest.json`) and `file://` (local `.bin` file picker).
- **`tools/flash.ps1` and `tools/flash.sh`:** CLI wrappers invoking `esptool` with `--flash_mode dio --flash_freq 40m --flash_size 4MB` at `0x1000`, `0x8000`, and `0x10000`.

### 3.4 Host Unit Test Suite (`tests/`)

Independent black-box C11 test runner compiled with `-std=c11 -Wall -Wextra -Werror -pedantic -O2` linking OpenSSL 3.0 EVP (`tests/tv_crypto_openssl.c`) across five test files:
- `test_crypto.c`: `TVLT` seal/open roundtrips, wrong-PIN rejection, header/IV/ciphertext/tag tampering, `TVCF` CRC32 checks, Bluetooth `ah()` RPA test vectors.
- `test_hid_keymap.c`: OS lock report layouts, printable US-QWERTY mapping, repeated character non-coalescing, unsupported-byte rejection.
- `test_proximity.c`: Hysteresis, grace timers, stale-RSSI timeout, cooldown suppression/expiry, disconnect handling across all states.
- `test_touch.c`: 8-sample calibration, idle drift tracking, press freeze, debounce filtering, short-tap vs long-hold classification, `now_ms == 0` presence gating, timeout expiry.
- `test_cli_protocol.c`: Parsing and bounds validation for all 20 CLI commands, `hex:` secret decoding, and JSON formatting.

## 4. Verification Gates

1. **Core C11 Strict Compilation:** `touchvault_core` compiles with zero warnings under `-std=c11 -Wall -Wextra -Werror -pedantic`.
2. **Host Unit Tests:** `make clean && make test` in `tests/` passes all five suites with zero failures.
3. **ESP-IDF Build:** `idf.py set-target esp32 && idf.py build` in `firmware/` succeeds cleanly and `esp_wifi_init` is absent from the ELF symbol table.
4. **Offline & Accessibility Web Audit:** Zero external `http://` or `https://` requests in `web/`, WCAG AA contrast verified in light and dark themes, and full keyboard/dialog operation.

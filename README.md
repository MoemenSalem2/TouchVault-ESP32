# TouchVault

TouchVault is a standalone BLE HID keyboard unlocker, proximity auto-locker, and capacitive-touch macro vault built in C11 on ESP-IDF for a bare **ESP32-U** board connected by a single USB data/power cable. It requires no external buttons, screens, LEDs, or sensors.

## What It Does

1. **BLE HID Keyboard (`0x1812`):** Pairs with a Windows, macOS, or Linux host PC over encrypted Bluetooth Low Energy (HOGP) and types lock shortcuts or stored secrets as standard 8-byte US-QWERTY HID reports.
2. **Proximity Auto-Locker:** Tracks a paired phone or watch using persistent secondary BLE connection RSSI polling, bonded IRK Resolvable Private Address (RPA) scanning, or a hybrid of both. When the smoothed RSSI drops below the configured threshold (or the peer disconnects) past the grace window, TouchVault sends the target OS lock shortcut and immediately zeroizes any unlocked vault secrets in RAM (or, if proximity-gated unlock is enabled, keeps the vault ready while blocking touch macros unless the phone is near).
3. **Capacitive-Touch Macro Vault:** Uses a bare ESP32 capacitive touch pin (`TOUCH_PAD_NUM0` / GPIO4 by default) as physical-presence confirmation before injecting any of up to 8 secrets stored encrypted in NVS flash (`AES-256-GCM` + `PBKDF2-HMAC-SHA256`).

## Standalone and Zero-Cost Guarantees

- **Zero Wi-Fi, internet, or cloud:** The firmware omits `esp_wifi` from `firmware/main/CMakeLists.txt` and never initializes Wi-Fi or IP networking.
- **Zero paid apps or mandatory PC daemon:** Works natively with built-in OS Bluetooth stacks on Windows, macOS, and Linux. Configuration runs over standard USB UART (`115200 8N1`) via a plain serial terminal or the local offline browser tools in `web/`.
- **No irreversible hardware locks by default:** Secrets are protected in NVS with software AES-256-GCM rather than burning ESP32 flash-encryption or Secure Boot eFuses.
- **Out of scope:** Cold-boot BIOS, UEFI, or BitLocker pre-boot password entry is out of scope because BLE HID requires the host OS Bluetooth stack to be running.

## Hardware Setup (Bare ESP32-U)

You only need an **ESP32-U** (ESP32-D0WDQ6, 4 MB flash, U.FL connector) and a USB cable plugged into a powered USB port on your desk or PC.

### Capacitive Touch Pin

TouchVault reads the ESP32 internal capacitive touch peripheral (`driver/touch_pad.h`). You can touch the bare header pin directly or attach a short wire/metal pad if desired.

| Touch Pad | GPIO | Recommendation |
|---|---|---|
| `0` (default) | `GPIO4` | Recommended default |
| `3` | `GPIO15` | Safe general-purpose pad |
| `4` | `GPIO13` | Safe general-purpose pad |
| `6` | `GPIO14` | Safe general-purpose pad |
| `7` | `GPIO27` | Safe general-purpose pad |
| `8` | `GPIO33` | Safe general-purpose pad |
| `9` | `GPIO32` | Safe general-purpose pad |
| `1`, `2`, `5` | `GPIO0`, `GPIO2`, `GPIO12` | Caution: ESP32 boot strapping pins; avoid leaving floating hardware loads attached at reset |

### U.FL Desk-Range Behavior

An ESP32-U with nothing plugged into its U.FL connector radiates weakly from the connector/board trace, which naturally limits 2.4 GHz BLE range to roughly desk distance (commonly around 0.3 to 1.5 m, depending on enclosure, desk material, and phone orientation) without extra RF components. See [`docs/UFL_DESK_RANGE_GUIDE.md`](docs/UFL_DESK_RANGE_GUIDE.md) for attenuation options and threshold calibration.

## Quickstart

### 1. Flash the Firmware

Prebuilt binaries and checksums live under `firmware/prebuilt/` (when packaged from `idf.py build`) with flash offsets:

- `0x1000`: `bootloader.bin`
- `0x8000`: `partition-table.bin`
- `0x10000`: `touchvault.bin`

Verify integrity against `firmware/prebuilt/SHA256SUMS.txt` and `firmware/prebuilt/manifest.json`, then flash using either option below.

**Option A: Browser ROM Flasher (`web/flasher/index.html`)**

1. Open [TouchVault Web Flasher](https://moemensalem2.github.io/TouchVault-ESP32/web/flasher/) (or local `web/flasher/index.html`) in a Chromium-based browser (Chrome, Edge, or Brave, which expose `navigator.serial`).
2. On the hosted page or a local HTTP server (for example `python3 -m http.server`), click **Load Prebuilt Manifest** to fetch `firmware/prebuilt/manifest.json`. If opening directly via `file://`, select `bootloader.bin`, `partition-table.bin`, and `touchvault.bin` with the file inputs.
3. Click **Flash Firmware** and select the ESP32-U USB serial port. If automatic DTR/RTS bootloader entry fails on your board, hold `IO0 (BOOT)`, tap `EN (RST)`, release `IO0 (BOOT)`, enable **Skip DTR/RTS auto-reset**, and retry. The flasher writes 1024-byte SLIP blocks and verifies each region with ROM command `SPI_FLASH_MD5 (0x13)`.

**Option B: Command-Line Flash Scripts (`tools/`)**

Windows PowerShell (requires `esptool.py`, `esptool`, or `python -m esptool` on `PATH`):

```powershell
.\tools\flash.ps1 -Port COM3
```

Linux / macOS / WSL:

```bash
./tools/flash.sh /dev/ttyUSB0
```

### 2. Configure via Offline WebSerial Console or Serial CLI

Open the [TouchVault Web Configurator](https://moemensalem2.github.io/TouchVault-ESP32/web/configurator/) (or local `web/configurator/index.html` directly from `file://` with zero network requests) in Chrome, Edge, or Brave and click **Connect USB (115200)**, or connect any serial terminal at `115200 8N1`.

Recommended initial setup sequence:

```text
PING
SET_OS windows
VAULT_INIT my_vault_pin
BLE_SCAN
PROX_SET_PEER 1 aa:bb:cc:dd:ee:ff
MACRO_SET 0 1 1 work_sudo MySecretValue
```

### 3. Pair Host PC and Phone/Watch

1. **Host PC (BLE HID Keyboard):** On your computer's Bluetooth settings, scan and pair with **TouchVault** (appearance `0x03C1`). BLE Secure Connections bonding is enabled (`NO_IO` / JustWorks) and persisted in NVS.
2. **Phone or Watch (Proximity Peer):**
   - For devices broadcasting a stable BLE MAC, run `BLE_SCAN` (3-second active scan) and click **Use as Peer** (`PROX_SET_PEER <addr_type> <aa:bb:cc:dd:ee:ff>`).
   - For modern **Android / iOS** phones that rotate Resolvable Private Addresses (RPAs), click **Bond Phone (60s)** (`BLE_PAIR_PHONE`) while your PC stays connected over BLE HID, pair **TouchVault** once on your phone to exchange its Identity MAC + 16-byte IRK, then click **Bonded Peers** (`BLE_BONDS`) and **Use as Peer**.
   - In `HYBRID` (`mode = 2`, default) or `IRK_SCAN` (`mode = 1`), TouchVault keeps a persistent secondary RSSI link when connected and resolves rotating RPAs strictly against the configured `prox_peer` IRK so the Host PC never triggers proximity events.
3. **OS Lock Shortcuts:**
   - `windows`: `Win + L` (`LGUI` + `0x0F`)
   - `macos`: `Ctrl + Cmd + Q` (`LCTRL | LGUI` + `0x14`)
   - `linux`: `Super + L` (`LGUI` + `0x0F`)

### 4. Daily-Driver Touch Usage

- **Short Tap** (`trigger = 1`): Touch and release the capacitive pin for at least `debounce_ms` (default `45 ms`) and less than `long_hold_ms` (default `1200 ms`). Dispatches the lowest-index active slot configured for `trigger = 1`, provided the vault is unlocked and BLE HID is connected, encrypted, and subscribed.
- **Long Hold** (`trigger = 2`): Hold the capacitive pin for at least `long_hold_ms` (default `1200 ms`). Dispatches the lowest-index active slot configured for `trigger = 2`.
- **CLI Inject (`MACRO_INJECT <slot>`):** Any tap or hold also refreshes a `presence_timeout_s` physical-presence window (default `10 s`), allowing `MACRO_INJECT <slot>` over USB Serial without storing trigger-only pins in firmware.
- **Proximity-Gated Unlock (`SET_PROX_GATE 1`):** Optional daily-driver mode (**Keep vault unlocked across auto-lock**) that preserves the unlocked RAM vault after an away auto-lock while blocking all touch macros and `MACRO_INJECT` unless the configured proximity peer is currently near (`near` or `cooldown` above `unlock_rssi`).

## Serial CLI Reference (`115200 8N1`)

All commands are newline-terminated (`\n` or `\r\n`, maximum 512 bytes) and return a single-line JSON response ending with `\n`.

On failure, every command returns:

```json
{"ok":false,"cmd":"<CMD|UNKNOWN>","err":"<err_code>","msg":"<detail>"}
```

Common error codes: `parse_error`, `invalid_arg`, `vault_locked`, `auth_failed`, `rate_limited`, `not_found`, `unsupported_char`, `touch_presence_required`, `hid_not_ready`, `crypto_fail`, `nvs_error`, `config_error`, `ble_error`.

| # | Command | Arguments & Bounds | Response / Behavior |
|---|---|---|---|
| 1 | `PING` | none | `{"ok":true,"cmd":"PING","version":"1.0.0"}` |
| 2 | `STATUS` | none | Live snapshot: `vault_init`, `vault_unlocked`, `os`, `ble_hid_conn`, `ble_hid_enc`, `ble_prox_conn`, `prox_state`, `rssi`, `touch_raw`, `touch_baseline`, `touch_pressed`, `presence_active`, `macro_count`, `lock_count`. |
| 3 | `GET_CONFIG` | none | Persisted `os`, `prox`, `touch`, and `prox_peer` configuration JSON plus `vault_init` / `vault_unlocked`. |
| 4 | `SET_OS` | `<windows\|macos\|linux>` | Sets OS lock shortcut and saves `device_cfg` to NVS. |
| 5 | `SET_PROX` | `<enabled:0\|1> <mode:0\|1\|2> <lock_rssi> <unlock_rssi> <away_grace_ms> <disc_grace_ms> <cooldown_ms> <poll_ms> <alpha_pct> <lock_on_disc:0\|1>` | Bounds: `lock_rssi` `-127..19` and `< unlock_rssi` (`<= 20`); `away_grace_ms` `0..120000`; `disc_grace_ms` `0..60000`; `cooldown_ms` `1000..300000`; `poll_ms` `100..5000`; `alpha_pct` `10..100`. |
| 6 | `SET_TOUCH` | `<enabled:0\|1> <pad:0..9> <threshold_pct> <hysteresis_pct> <debounce_ms> <long_hold_ms> <baseline_alpha_pm> <presence_s>` | Bounds: `threshold_pct` `5..60`; `hysteresis_pct` `2..40` and `< threshold_pct`; `debounce_ms` `10..500`; `long_hold_ms` `400..5000`; `baseline_alpha_pm` `1..200`; `presence_s` `1..60`. |
| 7 | `VAULT_INIT` | `<pin> [FORCE]` | Creates empty AES-256-GCM vault (`pin` 4..64 chars, no spaces). Rejects overwrite unless `FORCE` is passed. Unlocks vault in RAM. |
| 8 | `VAULT_UNLOCK` | `<pin>` | Decrypts `vault_blob` from NVS into RAM. Enforces 5 consecutive failures lockout for 30,000 ms (`rate_limited`). |
| 9 | `VAULT_LOCK` | none | Immediately zeroizes RAM vault, active PIN, and touch presence state. |
| 10 | `MACRO_LIST` | none | Requires unlocked vault. Returns slot metadata (`slot`, `active`, `trigger`, `enter`, `label`, `len`). Never prints secrets. |
| 11 | `MACRO_SET` | `<slot:0..7> <trigger:0\|1\|2> <enter:0\|1> <label> <secret_or_hex>` | Requires unlocked vault. `label` 1..24 non-space chars. Secret accepts non-space ASCII or `hex:<even-hex>` (1..128 bytes of printable US-QWERTY ASCII `0x20..0x7E`, `\n`, `\r`, `\t`). Re-seals `vault_blob` with a fresh IV. |
| 12 | `MACRO_DEL` | `<slot:0..7>` | Zeroizes slot and re-seals `vault_blob` in NVS. |
| 13 | `MACRO_INJECT` | `<slot:0..7>` | Requires `vault_unlocked`, `ble_hid_is_ready()` (connected, encrypted, subscribed), and `touch_driver_has_presence()`. Consumes presence window on send. |
| 14 | `BLE_STATUS` | none | Returns `hid_conn`, `hid_enc`, `prox_conn`, `prox_state`, `rssi`, `lock_count`, and `prox_peer`. |
| 15 | `BLE_SCAN` | none | Runs a bounded ~3000 ms active BLE scan (up to 16 peers) and returns `peers` with `addr`, `addr_type`, `rssi`, and `name`. |
| 16 | `PROX_SET_PEER` | `<addr_type:0\|1> <aa:bb:cc:dd:ee:ff>` | Sets tracked proximity peer MAC and saves `device_cfg` to NVS. |
| 17 | `PROX_CLEAR_PEER` | none | Clears `prox_peer` and resets proximity state machine. |
| 18 | `BLE_CLEAR_BONDS` | none | Clears NimBLE NVS bond store (`ble_store_clear()`). |
| 19 | `FACTORY_RESET` | `CONFIRM` | Erases NVS `"touchvault"` namespace, clears BLE bonds, zeroizes RAM vault, and restores defaults. |
| 20 | `REBOOT` | none | Sends `{"ok":true,"cmd":"REBOOT"}`, flushes UART, and restarts the ESP32. |
| 21 | `BLE_BONDS` | none | Lists bonded BLE peers (`addr`, `addr_type`, `irk`, `hid_host`) from NimBLE NVS storage. |
| 22 | `BLE_PAIR_PHONE` | none | Opens a 60-second BLE advertising window so a phone can bond/connect without disconnecting the PC HID host. |
| 23 | `SET_PROX_GATE` | `<0\|1>` | `0`: zeroize RAM vault on away auto-lock (default). `1`: keep vault active across auto-lock and require `prox_peer` near for touch macros. |

## Building From Source

### ESP-IDF Firmware

Requires ESP-IDF v5.3.6 (or compatible ESP-IDF v5.x toolchain targeting `esp32`):

```powershell
& "$env:IDF_PATH\export.ps1"   # or path to your ESP-IDF export.ps1
Set-Location "firmware"
idf.py set-target esp32
idf.py build
```

Build outputs are generated at:

- `firmware/build/bootloader/bootloader.bin`
- `firmware/build/partition_table/partition-table.bin`
- `firmware/build/touchvault.bin`

### Host Unit Tests

The shared pure-C11 core library (`firmware/components/touchvault_core/`) compiles and runs on a POSIX/WSL host using `gcc` and OpenSSL 3.0 (`libssl-dev`):

```bash
cd tests
make clean && make test
```

The test binary compiles with `-std=c11 -Wall -Wextra -Werror -pedantic -O2` and runs five suites (`crypto`, `hid_keymap`, `proximity`, `touch`, `cli_protocol`) using `tests/tv_crypto_openssl.c` as the OpenSSL EVP adapter for `tv_crypto_ops_t`.

## Documentation

- [`docs/IMPLEMENTATION_PLAN.md`](docs/IMPLEMENTATION_PLAN.md): Architecture, component boundaries, memory/partition layout, and verification gates.
- [`docs/UFL_DESK_RANGE_GUIDE.md`](docs/UFL_DESK_RANGE_GUIDE.md): Practical RF notes for tuning bare ESP32-U U.FL range and calibrating RSSI hysteresis.
- [`docs/SECURITY_MODEL.md`](docs/SECURITY_MODEL.md): Threat model, `TVLT` v1 vault format, BLE bonding/IRK scoping, touch presence gating, and out-of-scope boundaries.
- [`DESIGN.md`](DESIGN.md): Visual specification and WCAG AA contrast design tokens for the offline WebSerial tools.

## License

Released under the [MIT License](LICENSE).

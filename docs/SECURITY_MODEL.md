# TouchVault Security Model & Threat Boundaries

This document describes the cryptographic design, BLE security controls, physical-presence gating, and explicit out-of-scope boundaries for TouchVault.

## 1. Security Goals

TouchVault is designed to:
1. Lock an unattended workstation promptly when a paired personal BLE device leaves desk range.
2. Store up to 8 keyboard macros (such as login/sudo/token strings) encrypted at rest in ESP32 NVS flash without burning irreversible eFuses by default.
3. Require both an unlocked vault (PIN in RAM) and a physical capacitive-touch confirmation before typing any stored macro over BLE HID.
4. Operate with zero Wi-Fi, cloud services, or host-side software agents.

## 2. Encrypted Macro Vault (`TVLT` v1)

Macro secrets are stored in NVS namespace `"touchvault"` under key `"vault_blob"` and encrypted using software **AES-256-GCM** with keys derived via **PBKDF2-HMAC-SHA256**.

### Binary Layout (`tv_crypto_vault_seal` / `tv_crypto_vault_open`)

All header integers are little-endian:

| Offset | Length | Field | Notes |
|---|---|---|---|
| `0..3` | 4 B | `magic` | `0x54564C54` (`'TVLT'`) |
| `4..5` | 2 B | `format_version` | `1` |
| `6..7` | 2 B | `flags` | `0` (reserved) |
| `8..11` | 4 B | `kdf_iters` | PBKDF2-HMAC-SHA256 iterations (`20000` default; validated `10000..200000`) |
| `12..27` | 16 B | `salt` | Random salt from `esp_fill_random()` on every `seal` |
| `28..39` | 12 B | `iv` | Fresh random nonce from `esp_fill_random()` on every `seal` |
| `40..43` | 4 B | `ct_len` | Ciphertext length in bytes |
| `44..44+ct_len-1` | `ct_len` | `ciphertext` | AES-256-GCM encrypted `tv_macro_vault_t` packed payload |
| `44+ct_len..+15` | 16 B | `tag` | AES-256-GCM authentication tag |

- **Authenticated Additional Data (AAD):** Bytes `0..43` (the entire 44-byte header) are passed verbatim as GCM AAD, binding the magic, version, flags, KDF iteration count, salt, IV, and ciphertext length to the authentication tag. Any single-bit modification anywhere in the header, ciphertext, or tag fails authentication with `TV_ERR_AUTH_FAILED`.
- **Fresh Nonces:** Every `VAULT_INIT`, `MACRO_SET`, and `MACRO_DEL` generates a fresh 16-byte salt and 12-byte IV before encrypting, avoiding IV reuse under the same PIN.
- **Brute-Force Rate Limiting:** `VAULT_UNLOCK` enforces `TV_UNLOCK_MAX_FAILS = 5` consecutive failed attempts before locking out unlock commands for `TV_UNLOCK_LOCKOUT_MS = 30000 ms` (`rate_limited`).
- **RAM Zeroization:** `tv_crypto_zeroize()` uses a `volatile uint8_t *` loop immune to dead-store elimination. Decrypted `tv_macro_vault_t` structs, the cached `active_pin`, touch presence state, stack secret copies, and UART line buffers are scrubbed:
  - Immediately on `VAULT_LOCK`
  - Automatically when proximity auto-lock triggers (`on_proximity_lock_triggered`) while `prox_gate_unlock == 0` (default)
  - Immediately after macro dispatch (`dispatch_touch_macro`, `MACRO_INJECT`)
  - On failed vault open or parse error
  - On `FACTORY_RESET CONFIRM`
- **Optional Proximity-Gated Unlock (`prox_gate_unlock == 1`):** When enabled via `SET_PROX_GATE 1`, `on_proximity_lock_triggered()` clears touch presence and sends the OS lock shortcut while keeping the RAM vault active across away-locks, and both `dispatch_touch_macro()` and `MACRO_INJECT` strictly require `ble_proximity_is_peer_near()` before typing.
- **Secret Redaction:** `MACRO_LIST` returns only slot index, active state, trigger type, `append_enter` flag, label, and byte length. Plaintext secrets are never read back over UART.

## 3. Plaintext `device_cfg` vs. Encrypted `vault_blob` Split

Non-secret operational configuration (`target_os`, proximity thresholds/timers, touch calibration, and `prox_peer` MAC/type) is packed into a 54-byte record (`TVCF` v1 + IEEE CRC32) and stored under NVS key `"device_cfg"`.

- **Rationale:** Proximity auto-lock and the OS lock shortcut must operate immediately on cold boot or power loss recovery without waiting for a user to connect over USB Serial and type `VAULT_UNLOCK`.
- **Integrity:** `tv_device_config_unpack()` verifies magic (`0x54564346`), version (`1`), CRC32, and all field bounds before accepting config bytes; corrupt records fall back cleanly to safe defaults.

## 4. BLE Security & Proximity Peer Scoping

### Host PC HID Link (`ble_hid_service.c`)

- **Bonding & Secure Connections:** NimBLE is configured with `sm_bonding = 1`, `sm_sc = 1` (LE Secure Connections), `sm_io_cap = BLE_SM_IO_CAP_NO_IO`, and NVS bond persistence (`CONFIG_BT_NIMBLE_NVS_PERSIST=y`, max 4 bonds).
- **Encrypted Notification Gate:** `ble_hid_is_ready()` and `send_single_report_locked()` verify both CCCD notification subscription and `ble_gap_conn_find()` reporting `desc.sec_state.encrypted == 1` before transmitting any HID keystroke or lock report. Unencrypted links cannot inject or receive keystrokes.

### Proximity Peer Tracking & RPA Resolution (`ble_proximity.c`)

- **Strict Peer Scoping:** Proximity RSSI tracking never evaluates arbitrary nearby BLE devices. `ble_gap_connect()` and `match_prox_peer_disc()` operate exclusively against the configured `prox_peer` (`PROX_SET_PEER`).
- **IRK RPA Verification:** Modern phones and watches rotate Resolvable Private Addresses (RPAs). When `IRK_SCAN` or `HYBRID` fallback inspects an advertisement whose MSB top two bits match `0b01`, `match_prox_peer_disc()` looks up **only** the `prox_peer` bond record via `ble_store_read_peer_sec()`, reverses NimBLE's little-endian `sec.irk[16]` to big-endian `irk_be[16]`, and calls `tv_crypto_verify_rpa()` implementing Bluetooth Core Spec Vol 3 Part H 2.2.2 `ah(k, r)` with constant-time hash comparison.
- **Self-Match Prevention:** Because IRK lookup is scoped solely to `prox_peer_addr`, the bonded Host PC's own RPAs cannot match or keep the workstation unlocked when the user walks away with their phone.

## 5. Capacitive Touch Physical-Presence Gate

- **No Unattended Macro Typing:** Touch-triggered macros (`SHORT_TAP`, `LONG_HOLD`) fire only on confirmed physical pad transitions after 8-sample baseline calibration and `debounce_ms` filtering.
- **CLI Inject Gating:** `MACRO_INJECT <slot>` requires `tv_touch_has_presence(now_ms)`, which is true only while the pad is actively pressed or within `presence_timeout_s` (default `10 s`) of a confirmed tap/hold, and is cleared immediately after injection (`touch_driver_clear_presence()`).
- **Unconfirmed Boot State:** `tv_touch_init()` initializes `presence_active = false` and `presence_confirmed_until_ms = 0`, preventing `now_ms == 0` timestamp edge cases from granting initial presence.

## 6. Explicit Threat Model & Out-of-Scope Boundaries

| Threat | Mitigation | Residual Risk / Boundary |
|---|---|---|
| **Walk-away workstation exposure** | Proximity RSSI/disconnect triggers OS lock shortcut and zeroizes RAM vault | RF multipath or an overly permissive `lock_rssi_dbm` can delay locking; calibrate with `docs/UFL_DESK_RANGE_GUIDE.md`. |
| **Offline NVS flash extraction (vault locked)** | Secrets encrypted with AES-256-GCM + PBKDF2-HMAC-SHA256 (`20000` iterations) | Security depends on PIN entropy; short 4-digit PINs are vulnerable to offline brute-force if flash is dumped. Use a strong PIN (`>= 10` characters). |
| **Unattended USB serial command injection** | Vault starts locked on boot and auto-locks on proximity away-lock; `MACRO_INJECT` requires touch presence | If an attacker has physical USB access *while* the vault is unlocked and touches the pad (or injects commands within `presence_timeout_s`), they can trigger unlocked macros. Run `VAULT_LOCK` or rely on proximity auto-lock when stepping away. |
| **Physical JTAG / glitching while unlocked** | Software zeroization on lock limits exposure window | By design (`R1`), ESP32 flash encryption and JTAG-disable eFuses are not burned by default. An attacker with physical board access while the vault is actively unlocked in RAM could attempt memory extraction. |
| **Pre-boot BIOS / BitLocker unlocking** | Explicitly out of scope (`R2`) | BLE HID operates only after the host OS Bluetooth stack initializes. |
| **BLE proximity spoofing** | Bonded `prox_peer` connection or IRK `ah()` verification | A passive relay/amplifier forwarding the phone's BLE link or advertisements from afar could keep `NEAR` state alive (standard BLE proximity limitation). |

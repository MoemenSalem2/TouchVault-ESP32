![alt text](image.png)# U.FL Desk-Range RF & Proximity Calibration Guide

TouchVault targets a **bare ESP32-U** board rather than a PCB-antenna ESP32-WROOM-32. The ESP32-U routes the 2.4 GHz RF pin directly to a miniature U.FL (IPEX) coaxial receptacle with no onboard PCB trace antenna.

## 1. Why Bare U.FL Works Naturally at Desk Range

With no external antenna attached to the U.FL jack, the impedance mismatch and tiny radiating aperture attenuate 2.4 GHz Bluetooth Low Energy signals significantly compared to a matched PCB meander antenna or an external dipole.

- **Typical behavior with an open U.FL jack:** On a typical desk, an unpopulated U.FL connector commonly yields usable BLE reception at roughly **0.3 to 1.5 m** before RSSI drops steeply or links drop.
- **Why this helps auto-lock:** A standard PCB antenna or full 2.4 GHz whip antenna often maintains usable RSSI across rooms and through interior walls, making it difficult to separate "seated at the desk" from "walked 5 meters away" using RSSI alone. Starting with a heavily attenuated radiator creates a steeper RSSI drop-off right around the workstation.

**Important caveat:** RSSI (measured in dBm) is not a calibrated meter stick. Actual signal strength at a given physical distance varies significantly based on:
- Phone or smartwatch TX power and antenna placement
- Pocket fabric, desk surface (wood vs. metal frame), and monitor obstructions
- Human body absorption (walking away with the phone in a front pocket facing away from the ESP32-U drops RSSI much faster than facing the board)
- USB cable orientation and nearby 2.4 GHz Wi-Fi traffic

Always calibrate thresholds empirically at your own desk using live `STATUS` telemetry rather than relying on fixed distance assumptions.

## 2. RF Hardware Options

Choose the physical U.FL configuration that matches how far away you want your workstation to lock:

| Configuration | Expected Behavior | When to Use |
|---|---|---|
| **Bare U.FL jack (nothing connected)** | Shortest range (desk-only proximity, typically sub-1.5 m). Steep drop-off once you stand up or step behind your chair. | Default zero-parts setup for tight single-desk locking. |
| **Short detuned coax stub** | Slightly stronger and more consistent radiation than an open jack while staying shorter-range than a tuned antenna. | If bare U.FL drops out even when your phone sits on the far edge of your desk or in a pocket under a thick desk. |
| **50-ohm U.FL attenuator + 2.4 GHz antenna** | Predictable controlled attenuation (for example, 10 dB or 20 dB inline attenuator between U.FL pigtail and antenna). | When you want repeatable radiation pattern control without full room coverage. |
| **Full external 2.4 GHz dipole/PCB antenna** | Full BLE range (entire room or adjacent rooms). | Only if you intentionally want a large-room unlock zone or need reliable connection RSSI across a big studio. |

## 3. Proximity Modes Explained

TouchVault supports three tracking modes (`SET_PROX` parameter `mode`):

- **`2` (`HYBRID`, default):** Maintains a persistent secondary BLE connection (`CONN_RSSI`) to `prox_peer` and polls `ble_gap_conn_rssi()` every `poll_interval_ms` (default `500 ms`). If the peer is not currently connected, TouchVault falls back to passive BLE scanning (`IRK_SCAN`) and resolves matching advertisements or RPAs.
- **`0` (`CONN_RSSI`):** Uses only the active secondary BLE connection RSSI and disconnect events. Best for devices that accept a persistent BLE connection and do not need passive advertisement tracking.
- **`1` (`IRK_SCAN`):** Never initiates a secondary BLE connection; listens passively for matching advertisements or bonded RPAs from `prox_peer`. Useful for wearables or phones that reject or throttle persistent secondary GATT connections, at the cost of depending on the peer's advertising interval.

## 4. Step-by-Step Desk Calibration Workflow

1. **Bind your phone or watch:**
   - Run `BLE_SCAN` via the WebSerial Configurator or serial terminal while your phone/watch is advertising nearby.
   - Set the peer with `PROX_SET_PEER <addr_type> <aa:bb:cc:dd:ee:ff>`.
   - If your device uses Resolvable Private Addresses (modern iOS, Android, watchOS, Wear OS), pair/bond it once with TouchVault so NimBLE stores its IRK in NVS.

2. **Measure your "at desk" baseline:**
   - Place the ESP32-U in its permanent spot on your desk (avoid burying it behind a metal PC case).
   - Put your phone or watch where you normally keep it while working (desk mat, front pocket, wrist).
   - Enable **Auto-poll (2s)** in the WebSerial Configurator (or run `STATUS` repeatedly) and note the smoothed `rssi` over 20 to 30 seconds.

3. **Measure your "stepped away" point:**
   - Stand up and walk to the exact boundary where you want the PC to lock (for example, 1 to 2 steps behind your chair).
   - Check the live `rssi` or observe whether `prox_state` transitions to `grace_wait` or disconnects.

4. **Set `lock_rssi_dbm` and `unlock_rssi_dbm` with hysteresis:**
   - Choose `lock_rssi_dbm` (default `-74 dBm`) roughly halfway between your seated RSSI and your step-away RSSI.
   - Choose `unlock_rssi_dbm` (default `-62 dBm`) at least **6 to 12 dB higher** than `lock_rssi_dbm`. TouchVault requires `lock_rssi_dbm < unlock_rssi_dbm`; once in `grace_wait`, only a reading `>= unlock_rssi_dbm` cancels the pending lock. This prevents rapid oscillation when sitting near the threshold.

5. **Tune timing and smoothing parameters:**
   - `ema_alpha_pct` (default `35`, range `10..100`): Controls Q8 exponential moving average weight (`100` = raw unsmoothed samples). Lower values (`20..35`) filter single-packet multipath dips; higher values (`50..70`) react faster when walking away quickly.
   - `away_grace_ms` (default `6000 ms`, range `0..120000`): How long smoothed RSSI must stay below `lock_rssi_dbm` before locking. Increase if brief body turns cause false locks; decrease for faster lock response.
   - `disconnect_grace_ms` (default `3000 ms`, range `0..60000`): Grace period after link loss (`lock_on_disconnect = 1`) or stale scan silence before locking. In `NEAR`, if no fresh RSSI arrives for `stale_ms` (`disconnect_grace_ms` when `> 0`, otherwise `away_grace_ms`), the state machine enters `GRACE_WAIT`.
   - `cooldown_ms` (default `15000 ms`, range `1000..300000`): Suppresses re-triggering a lock immediately after you return to the desk (`LOCKED` -> `COOLDOWN` -> `NEAR`).

### Example Tuning Presets

Default balanced desk preset (`SET_PROX`):

```text
SET_PROX 1 2 -74 -62 6000 3000 15000 500 35 1
```

Tighter bare-U.FL desk preset (faster lock when walking away, slightly stricter threshold):

```text
SET_PROX 1 2 -70 -60 4000 2000 15000 400 45 1
```

More tolerant preset (reduces false locks in noisy RF environments or pocket occlusion):

```text
SET_PROX 1 2 -80 -66 9000 5000 20000 500 25 1
```

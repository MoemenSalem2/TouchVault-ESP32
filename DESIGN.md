# TouchVault Web Console Design System ("Bench Vault Console")

**Design Read:** Reading this as a hardware security and bench-instrument console for ESP32-U owners and security-conscious developers, in a matte Bench Vault Console style, dial `ENERGY 2 / RHYTHM 2 / MOTION 1`.

**Dial Settings:**
- `ENERGY 2` (Balanced): Direct, high-clarity technical hierarchy without theatrical hero banners or marketing bloat.
- `RHYTHM 2` (Consistent with deliberate breaks): Persistent instrument telemetry bar at top, asymmetric two-column operational workspace on desktop (scoped security/radio controls on left, structured macro table and serial log on right), collapsing to a single stacked flow on narrow viewports.
- `MOTION 1` (Calm): Tactile hover and active button feedback plus progress bar width transitions only; zero looping animations, zero decorative pulses, zero motion under `prefers-reduced-motion: reduce`.

---

## 1. Visual Identity & Motif

TouchVault runs on a bare ESP32-U with no screen and no physical buttons. Its browser configurator and ROM flasher act as the external bench panel for that hardware. The interface avoids generic SaaS card grids and dark neon "hacker" aesthetics in favor of a matte laboratory instrument console: crisp 1px hairlines, recessed log/input wells, tabular monospace telemetry readouts, and one deliberate amber hardware-key accent.

**Identity Motif:** A 3px vertical state rail on active connection/security readouts paired with tabular monospace telemetry (`font-variant-numeric: tabular-nums`) and matte surface stepping (`--bg` -> `--surface` -> `--surface-alt`).

---

## 2. Color Palette & Verified WCAG AA Contrast (R-25, R-29, R-34)

The palette is strictly capped at neutral paper/slate surfaces plus one restrained amber accent, with semantic green/red reserved exclusively for live hardware verification and error states (never decorative). Both themes are first-class and verified via `contrast-check.py`.

### Light Theme (Matte Bench Paper)
- `--bg`: `#F6F5F1` (warm bench paper canvas)
- `--surface`: `#FFFFFF` (primary instrument module)
- `--surface-alt`: `#ECEAE3` (recessed input well, table header, serial log surface)
- `--border-subtle`: `#C7C4BC` (non-interactive hairline divider)
- `--border-control`: `#737069` (interactive input/button boundary: `4.94:1` on `#FFFFFF`, `4.53:1` on `#F6F5F1`)
- `--ink`: `#18181B` (primary text: `16.24:1` on `#F6F5F1`, `17.72:1` on `#FFFFFF`)
- `--ink-muted`: `#52525B` (secondary labels: `7.09:1` on `#F6F5F1`, `7.73:1` on `#FFFFFF`, `6.42:1` on `#ECEAE3`)
- `--accent`: `#B45309` (primary action fill with `#FFFFFF` ink: `5.02:1`)
- `--accent-hover`: `#92400E` (hover fill with `#FFFFFF` ink: `7.09:1`)
- `--accent-text`: `#92400E` (amber text/focus ring on light surfaces: `7.09:1` on `#FFFFFF`, `6.50:1` on `#F6F5F1`)
- `--danger`: `#B91C1C` (`6.47:1` on `#FFFFFF`, `5.93:1` on `#F6F5F1`; button fill with `#FFFFFF` ink: `6.47:1`)
- `--ok`: `#166534` (`7.13:1` on `#FFFFFF`, `6.54:1` on `#F6F5F1`, `5.92:1` on `#ECEAE3`)

### Dark Theme (Matte Obsidian Bench)
- `--bg`: `#121316` (deep matte anodized aluminum)
- `--surface`: `#1B1D22` (elevated instrument module)
- `--surface-alt`: `#24272E` (recessed input well, table header, serial log surface)
- `--border-subtle`: `#343842` (non-interactive hairline divider)
- `--border-control`: `#8B909B` (interactive input/button boundary: `5.27:1` on `#1B1D22`, `5.80:1` on `#121316`)
- `--ink`: `#F3F4F6` (primary text: `16.88:1` on `#121316`, `15.32:1` on `#1B1D22`)
- `--ink-muted`: `#A8ADB8` (secondary labels: `8.26:1` on `#121316`, `7.49:1` on `#1B1D22`, `6.65:1` on `#24272E`)
- `--accent`: `#F59E0B` (primary action fill with `#111317` dark ink: `8.66:1`)
- `--accent-hover`: `#D97706` (hover fill with `#111317` dark ink: `5.84:1`)
- `--accent-text`: `#FBBF24` (amber text/focus ring on dark surfaces: `10.10:1` on `#1B1D22`, `11.13:1` on `#121316`)
- `--danger`: `#F87171` (error text on dark: `6.10:1` on `#1B1D22`, `6.72:1` on `#121316`; danger button fill `#B91C1C` with `#FFFFFF` ink: `6.47:1`)
- `--ok`: `#4ADE80` (verified/connected status text on dark: `9.68:1` on `#1B1D22`, `10.66:1` on `#121316`)

---

## 3. Typography & Hierarchy (R-06, Zero External Imports)

All browser tooling is 100% offline (works under `file://` and air-gapped hosts). External font CDNs (`fonts.googleapis.com`) are strictly prohibited.

- **UI Sans (`--font-sans`):** `system-ui, -apple-system, "Segoe UI", Roboto, Helvetica, Arial, sans-serif` for headings, labels, body guidance, and action controls.
- **Technical Mono (`--font-mono`):** `ui-monospace, "Cascadia Mono", "SFMono-Regular", Menlo, Consolas, monospace` used exclusively for values where character alignment and hex disambiguation (`0`/`O`, `1`/`l`) prevent operator error: BLE MAC addresses, RSSI dBm readouts, flash hex offsets (`0x1000`), MD5/SHA-256 digests, and serial JSON frames. Headings never use monospace styling.
- **Type Scale:** Fluid `<h1>` (`clamp(1.25rem, 1.1rem + 0.6vw, 1.5rem)`), `1rem` section headings (`<h2>`), `0.9375rem` body (`15px`), `0.8125rem` (`13px`) dense telemetry labels.

---

## 4. Layout Structure & Breakpoints (R-03, R-05)

1. **Top Instrument Header & Connection Bar:** Product wordmark, cross-link between Configurator and ROM Flasher, Light/Dark theme toggle, and primary USB Serial Connect/Disconnect controls.
2. **Live Telemetry Strip (Configurator) / Firmware Source Selector (Flasher):** Compact horizontal readout strip showing real hardware state (`vault_init`, `vault_unlocked`, `os`, `ble_hid`, `prox_state`, `rssi`, `touch_raw`/`touch_baseline`, `macro_count`, `lock_count`) with honest `"Not connected"` empty state when offline.
3. **Asymmetric Two-Column Workspace (`>= 960px`):**
   - Left Rail (`minmax(320px, 420px)`): Vault Security (`VAULT_INIT`, `VAULT_UNLOCK`, `VAULT_LOCK`, `FACTORY_RESET`), Target OS & Proximity Tuning, Capacitive Touch Calibration.
   - Main Column (`1fr`): BLE Peer Discovery (`BLE_SCAN` table + `PROX_SET_PEER`), Encrypted Macro Vault CRUD (`MACRO_LIST`, `MACRO_SET`, `MACRO_DEL`, `MACRO_INJECT`), and collapsible/live Serial JSON Log drawer.
4. **Tablet (`640px..959px`) & Mobile (`360px..639px`):** Workspace collapses cleanly to a single column; macro table switches to stacked card rows or horizontally contained blocks with zero page-level horizontal overflow; all interactive buttons, checkboxes, and inputs meet `>= 44px` minimum touch target height (`R-03`).

---

## 5. One-Line Design Decisions (`R-31`)

- **Palette (`#F6F5F1` / `#121316` + `#B45309`/`#F59E0B`):** Neutral matte surfaces eliminate visual fatigue on a technical bench tool while a single amber accent highlights the primary USB action (`Connect` / `Flash`) without shouting.
- **Light + Dark Theme Toggle:** Users run WebSerial tools in bright workshops and dark terminals alike, so both modes are first-class and stored in `localStorage`.
- **Zero External Fonts/Icons:** Offline `file://` operation forbids CDN requests; system typography and crisp inline text/minimal geometric SVG icons (only where needed, with explicit `aria-hidden`) guarantee air-gapped reliability.
- **Asymmetric Two-Column Layout:** Separating device-level security/calibration controls (left) from the high-density macro vault and serial log (right) matches how operators configure the hardware once and manage macros daily.
- **Tabular Monospace Readouts Only on Data:** Restricting monospace to MACs, hex offsets, hashes, and JSON keeps headings readable while preventing `0/O` confusion in cryptographic/flash fields.
- **4px & 6px Sharp Radii:** Slightly squared corners (`6px` panels, `4px` buttons/inputs) communicate physical hardware instrumentation rather than generic consumer pill aesthetics (`R-11`).
- **Native `<dialog>` Confirmation Modals:** Destructive actions (`FACTORY_RESET CONFIRM`, `VAULT_INIT FORCE`, `BLE_CLEAR_BONDS`, `REBOOT`) use native `<dialog>` for built-in Escape handling, backdrop isolation, and focus return (`R-26`, `R-32`).
- **Zero Decorative Shadows/Glows:** A 1px structural border (`--border-subtle`) defines panel boundaries cleanly without floating-card blur or glow clutter (`R-10`, `R-12`, `R-13`).

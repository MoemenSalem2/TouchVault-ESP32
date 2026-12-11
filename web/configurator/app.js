"use strict";

(() => {
  const THEME_KEY = "touchvault-theme";
  const POLL_INTERVAL_MS = 2000;
  const DEFAULT_CMD_TIMEOUT_MS = 4000;
  const SCAN_CMD_TIMEOUT_MS = 9000;
  const MAX_LOG_LINES = 200;

  const $ = (id) => document.getElementById(id);

  const state = {
    port: null,
    reader: null,
    writer: null,
    readLoopActive: false,
    connected: false,
    busy: false,
    scanning: false,
    pollTimer: null,
    cmdChain: Promise.resolve(),
    pendingResolver: null,
    pendingRejecter: null,
    pendingTimeout: null,
    pendingCmdName: null,
    vaultInit: false,
    vaultUnlocked: false,
    logEntries: [],
    lastFocusBeforeDialog: null,
  };

  function safeGetStorage(key) {
    try {
      return window.localStorage.getItem(key);
    } catch {
      return null;
    }
  }

  function safeSetStorage(key, value) {
    try {
      window.localStorage.setItem(key, value);
    } catch {
      // Ignore storage failures under strict file:// origin policies.
    }
  }

  function applyTheme(theme) {
    const isDark = theme === "dark";
    if (isDark) {
      document.documentElement.setAttribute("data-theme", "dark");
    } else {
      document.documentElement.removeAttribute("data-theme");
    }
    const toggleBtn = $("theme-toggle");
    toggleBtn.setAttribute("aria-pressed", String(isDark));
    toggleBtn.textContent = isDark ? "Light theme" : "Dark theme";
    safeSetStorage(THEME_KEY, isDark ? "dark" : "light");
  }

  function initTheme() {
    const saved = safeGetStorage(THEME_KEY);
    if (saved === "dark" || saved === "light") {
      applyTheme(saved);
    } else {
      const prefersDark = window.matchMedia && window.matchMedia("(prefers-color-scheme: dark)").matches;
      applyTheme(prefersDark ? "dark" : "light");
    }
  }

  function formatTime() {
    const now = new Date();
    return now.toTimeString().slice(0, 8);
  }

  function redactCommandForLog(cmd) {
    if (cmd.startsWith("VAULT_INIT ")) {
      const hasForce = cmd.endsWith(" FORCE");
      return hasForce ? "VAULT_INIT [REDACTED] FORCE" : "VAULT_INIT [REDACTED]";
    }
    if (cmd.startsWith("VAULT_UNLOCK ")) {
      return "VAULT_UNLOCK [REDACTED]";
    }
    if (cmd.startsWith("MACRO_SET ")) {
      const parts = cmd.split(" ");
      if (parts.length >= 6) {
        return `${parts.slice(0, 5).join(" ")} [REDACTED]`;
      }
    }
    return cmd;
  }

  function appendLog(direction, text, isError = false) {
    const entry = {
      time: formatTime(),
      direction,
      text,
      isError,
    };
    state.logEntries.push(entry);
    if (state.logEntries.length > MAX_LOG_LINES) {
      state.logEntries.shift();
    }
    renderLog();
  }

  function renderLog() {
    const container = $("serial-log-output");
    if (state.logEntries.length === 0) {
      container.textContent = "No serial traffic recorded yet.";
      return;
    }
    container.textContent = "";
    const frag = document.createDocumentFragment();
    for (const entry of state.logEntries) {
      const line = document.createElement("div");
      if (entry.isError) {
        line.className = "log-entry-err";
      } else if (entry.direction === "TX") {
        line.className = "log-entry-tx";
      }
      line.textContent = `[${entry.time}] ${entry.direction}: ${entry.text}`;
      frag.appendChild(line);
    }
    container.appendChild(frag);
    container.scrollTop = container.scrollHeight;
  }

  function setFeedback(elId, tone, message) {
    const el = $(elId);
    if (!el) return;
    el.hidden = false;
    el.setAttribute("data-tone", tone);
    el.textContent = message;
  }

  function hideFeedback(elId) {
    const el = $(elId);
    if (el) el.hidden = true;
  }

  function setConnectionBanner(visualState, message) {
    $("conn-status-rail").setAttribute("data-state", visualState);
    $("conn-state-text").textContent = message;
  }

  function setControlsEnabled(enabled) {
    const ids = [
      "btn-refresh",
      "chk-autopoll",
      "btn-reboot",
      "vault-pin",
      "btn-toggle-pin",
      "chk-vault-force",
      "btn-vault-unlock",
      "btn-vault-lock",
      "btn-vault-init",
      "btn-factory-reset",
      "cfg-os",
      "btn-save-os",
      "prox-enabled",
      "prox-lock-disc",
      "prox-gate-unlock",
      "prox-mode",
      "prox-lock-rssi",
      "prox-unlock-rssi",
      "prox-away-grace",
      "prox-disc-grace",
      "prox-cooldown",
      "prox-poll",
      "prox-alpha",
      "btn-save-prox",
      "touch-enabled",
      "touch-pad",
      "touch-thresh",
      "touch-hyst",
      "touch-debounce",
      "touch-hold",
      "touch-alpha",
      "touch-presence",
      "btn-save-touch",
      "btn-ble-status",
      "btn-ble-bonds",
      "btn-ble-pair-phone",
      "btn-ble-scan",
      "peer-addr-type",
      "peer-mac",
      "btn-set-peer",
      "btn-clear-peer",
      "btn-clear-bonds",
      "btn-macro-list",
      "macro-slot",
      "macro-trigger",
      "macro-label",
      "macro-enter",
      "macro-secret",
      "btn-toggle-secret",
      "btn-macro-save",
      "btn-macro-reset-form",
    ];
    for (const id of ids) {
      const el = $(id);
      if (el) el.disabled = !enabled;
    }
  }

  function resetTelemetryToDisconnected() {
    const resetMap = {
      "stat-version": "Not connected",
      "stat-vault": "Not connected",
      "stat-os": "Not connected",
      "stat-ble-hid": "Not connected",
      "stat-prox": "Not connected",
      "stat-rssi": "--",
      "stat-touch": "--",
      "stat-presence": "--",
      "stat-macros": "--",
      "stat-locks": "--",
    };
    for (const [id, text] of Object.entries(resetMap)) {
      const el = $(id);
      el.textContent = text;
      el.className = "";
    }
    $("ble-peer-summary").textContent = "Configured proximity peer: Not connected.";
    $("ble-scan-state").textContent = "No BLE scan run yet. Connect via USB and click \"Scan BLE Peers (~3s)\" to discover nearby advertising devices.";
    $("ble-scan-state").removeAttribute("data-tone");
    $("ble-scan-table-wrap").hidden = true;
    $("ble-scan-tbody").textContent = "";
    $("ble-bonds-table-wrap").hidden = true;
    $("ble-bonds-tbody").textContent = "";
    setFeedback("vault-feedback", "idle", "Connect a TouchVault device to initialize, unlock, or lock the encrypted macro vault.");
    setFeedback("macros-state-box", "idle", "Connect via USB and unlock the vault to inspect and edit macro slots.");
    $("macro-table-wrap").hidden = true;
    $("macro-tbody").textContent = "";
    state.vaultInit = false;
    state.vaultUnlocked = false;
  }

  function pickField(obj, keys, fallback) {
    if (!obj || typeof obj !== "object") return fallback;
    for (const key of keys) {
      if (obj[key] !== undefined && obj[key] !== null) {
        return obj[key];
      }
    }
    return fallback;
  }

  function formatOsLabel(os) {
    if (os === "windows") return "Windows (Win+L)";
    if (os === "macos") return "macOS (Ctrl+Cmd+Q)";
    if (os === "linux") return "Linux (Super+L)";
    return String(os || "unknown");
  }

  function updateStatusDisplay(st) {
    state.vaultInit = Boolean(st.vault_init);
    state.vaultUnlocked = Boolean(st.vault_unlocked);

    const vaultEl = $("stat-vault");
    if (!st.vault_init) {
      vaultEl.textContent = "Uninitialized";
      vaultEl.className = "status-warn";
    } else if (st.vault_unlocked) {
      vaultEl.textContent = "Unlocked";
      vaultEl.className = "status-ok";
    } else {
      vaultEl.textContent = "Locked";
      vaultEl.className = "status-warn";
    }

    $("stat-os").textContent = formatOsLabel(st.os);

    const hidEl = $("stat-ble-hid");
    if (st.ble_hid_conn && st.ble_hid_enc) {
      hidEl.textContent = "Connected + Encrypted";
      hidEl.className = "status-ok";
    } else if (st.ble_hid_conn) {
      hidEl.textContent = "Connected (Unencrypted)";
      hidEl.className = "status-warn";
    } else {
      hidEl.textContent = "Disconnected";
      hidEl.className = "";
    }

    const proxEl = $("stat-prox");
    const proxStateText = String(st.prox_state || "unknown");
    const proxConnLabel = st.ble_prox_conn ? "link up" : "link down";
    proxEl.textContent = `${proxStateText} (${proxConnLabel})`;
    proxEl.className = proxStateText === "near" ? "status-ok" : (proxStateText === "locked" ? "status-warn" : "");

    $("stat-rssi").textContent = typeof st.rssi === "number" ? `${st.rssi} dBm` : "--";
    $("stat-touch").textContent = `${st.touch_raw ?? "--"} / ${st.touch_baseline ?? "--"}`;

    const presEl = $("stat-presence");
    const touchText = st.touch_pressed ? "Pressed" : "Idle";
    const presText = st.presence_active ? "Presence active" : "No presence";
    presEl.textContent = `${touchText} / ${presText}`;
    presEl.className = st.presence_active ? "status-ok" : "";

    $("stat-macros").textContent = `${st.macro_count ?? 0} / 8`;
    $("stat-locks").textContent = String(st.lock_count ?? 0);
  }

  function updatePeerSummary(peer) {
    if (!peer || !peer.set) {
      $("ble-peer-summary").textContent = "Configured proximity peer: None configured.";
      return;
    }
    const typeLabel = Number(peer.addr_type) === 1 ? "Random/Identity (1)" : "Public (0)";
    $("ble-peer-summary").textContent = `Configured proximity peer: ${peer.addr} (${typeLabel})`;
    $("peer-addr-type").value = String(Number(peer.addr_type) === 1 ? 1 : 0);
    $("peer-mac").value = String(peer.addr || "");
  }

  function applyConfigToForms(cfg) {
    if (cfg.os) {
      $("cfg-os").value = cfg.os;
    }
    $("prox-gate-unlock").checked = Boolean(cfg.prox_gate_unlock);
    if (cfg.prox) {
      const p = cfg.prox;
      $("prox-enabled").checked = Boolean(pickField(p, ["enabled"], 1));
      $("prox-lock-disc").checked = Boolean(pickField(p, ["lock_on_disc", "lock_on_disconnect"], 1));
      $("prox-mode").value = String(pickField(p, ["mode"], 2));
      $("prox-lock-rssi").value = String(pickField(p, ["lock_rssi", "lock_rssi_dbm"], -74));
      $("prox-unlock-rssi").value = String(pickField(p, ["unlock_rssi", "unlock_rssi_dbm"], -62));
      $("prox-away-grace").value = String(pickField(p, ["away_grace_ms"], 6000));
      $("prox-disc-grace").value = String(pickField(p, ["disc_grace_ms", "disconnect_grace_ms"], 3000));
      $("prox-cooldown").value = String(pickField(p, ["cooldown_ms"], 15000));
      $("prox-poll").value = String(pickField(p, ["poll_ms", "poll_interval_ms"], 500));
      $("prox-alpha").value = String(pickField(p, ["alpha_pct", "ema_alpha_pct"], 35));
    }
    if (cfg.touch) {
      const t = cfg.touch;
      $("touch-enabled").checked = Boolean(pickField(t, ["enabled"], 1));
      $("touch-pad").value = String(pickField(t, ["pad", "touch_pad"], 0));
      $("touch-thresh").value = String(pickField(t, ["threshold_pct"], 18));
      $("touch-hyst").value = String(pickField(t, ["hysteresis_pct"], 8));
      $("touch-debounce").value = String(pickField(t, ["debounce_ms"], 45));
      $("touch-hold").value = String(pickField(t, ["long_hold_ms"], 1200));
      $("touch-alpha").value = String(pickField(t, ["baseline_alpha_pm"], 20));
      $("touch-presence").value = String(pickField(t, ["presence_s", "presence_timeout_s"], 10));
    }
    if (cfg.prox_peer) {
      updatePeerSummary(cfg.prox_peer);
    }
  }

  function triggerLabel(trig) {
    if (Number(trig) === 1) return "1: Short Tap";
    if (Number(trig) === 2) return "2: Long Hold";
    return "0: CLI Only";
  }

  function renderMacroSlots(slots) {
    const tbody = $("macro-tbody");
    tbody.textContent = "";

    const activeCount = Array.isArray(slots) ? slots.filter((s) => s.active).length : 0;
    if (!Array.isArray(slots) || slots.length === 0) {
      $("macro-table-wrap").hidden = true;
      setFeedback("macros-state-box", "idle", "Vault is unlocked, but no macro slots were returned.");
      return;
    }

    setFeedback("macros-state-box", "ok", `Vault unlocked: ${activeCount} of 8 slots populated. Select a slot to edit, test-inject, or delete.`);
    $("macro-table-wrap").hidden = false;

    for (const item of slots) {
      const tr = document.createElement("tr");

      const tdSlot = document.createElement("td");
      tdSlot.className = "mono-cell";
      tdSlot.textContent = String(item.slot);
      tr.appendChild(tdSlot);

      const tdLabel = document.createElement("td");
      tdLabel.textContent = item.active ? item.label : "(empty)";
      tr.appendChild(tdLabel);

      const tdTrig = document.createElement("td");
      tdTrig.textContent = item.active ? triggerLabel(item.trigger) : "--";
      tr.appendChild(tdTrig);

      const tdEnter = document.createElement("td");
      tdEnter.textContent = item.active ? (item.enter ? "Yes" : "No") : "--";
      tr.appendChild(tdEnter);

      const tdLen = document.createElement("td");
      tdLen.className = "mono-cell";
      tdLen.textContent = item.active ? `${item.len} B` : "0 B";
      tr.appendChild(tdLen);

      const tdActions = document.createElement("td");
      const wrap = document.createElement("div");
      wrap.className = "table-actions";

      const btnEdit = document.createElement("button");
      btnEdit.type = "button";
      btnEdit.className = "btn btn-sm";
      btnEdit.textContent = item.active ? "Load Slot" : "Populate";
      btnEdit.addEventListener("click", () => {
        $("macro-slot").value = String(item.slot);
        $("macro-trigger").value = String(item.active ? item.trigger : 0);
        $("macro-enter").checked = Boolean(item.active && item.enter);
        $("macro-label").value = item.active ? item.label : "";
        $("macro-secret").value = "";
        updateSecretHint();
        $("macro-label").focus();
      });
      wrap.appendChild(btnEdit);

      if (item.active) {
        const btnInject = document.createElement("button");
        btnInject.type = "button";
        btnInject.className = "btn btn-sm btn-primary";
        btnInject.textContent = "Inject";
        btnInject.addEventListener("click", () => handleMacroInject(item.slot));
        wrap.appendChild(btnInject);

        const btnDel = document.createElement("button");
        btnDel.type = "button";
        btnDel.className = "btn btn-sm btn-danger";
        btnDel.textContent = "Delete";
        btnDel.addEventListener("click", () => handleMacroDelete(item.slot, item.label));
        wrap.appendChild(btnDel);
      }

      tdActions.appendChild(wrap);
      tr.appendChild(tdActions);
      tbody.appendChild(tr);
    }
  }

  function renderBleBonds(bonds) {
    const tbody = $("ble-bonds-tbody");
    tbody.textContent = "";

    if (!Array.isArray(bonds) || bonds.length === 0) {
      $("ble-bonds-table-wrap").hidden = true;
      setFeedback("ble-scan-state", "idle", "No bonded BLE devices stored yet. Pair your PC or click \"Bond Phone (60s)\" to exchange an IRK.");
      return;
    }

    setFeedback("ble-scan-state", "ok", `Loaded ${bonds.length} bonded BLE peer(s). Select your phone's identity MAC to track rotating RPAs.`);
    $("ble-bonds-table-wrap").hidden = false;

    for (const bond of bonds) {
      const tr = document.createElement("tr");

      const tdAddr = document.createElement("td");
      tdAddr.className = "mono-cell";
      tdAddr.textContent = String(bond.addr || "");
      tr.appendChild(tdAddr);

      const tdType = document.createElement("td");
      tdType.className = "mono-cell";
      tdType.textContent = Number(bond.addr_type) === 1 ? "Random (1)" : "Public (0)";
      tr.appendChild(tdType);

      const tdIrk = document.createElement("td");
      tdIrk.textContent = bond.irk ? "IRK saved" : "No IRK";
      tr.appendChild(tdIrk);

      const tdRole = document.createElement("td");
      tdRole.textContent = bond.hid_host ? "HID Host (PC)" : "Phone / Other";
      tr.appendChild(tdRole);

      const tdAct = document.createElement("td");
      if (!bond.hid_host) {
        const btnUse = document.createElement("button");
        btnUse.type = "button";
        btnUse.className = "btn btn-sm btn-primary";
        btnUse.textContent = "Use as Peer";
        btnUse.addEventListener("click", async () => {
          $("peer-addr-type").value = String(Number(bond.addr_type) === 1 ? 1 : 0);
          $("peer-mac").value = String(bond.addr || "");
          await handleSetPeer();
        });
        tdAct.appendChild(btnUse);
      } else {
        tdAct.textContent = "Active PC";
      }
      tr.appendChild(tdAct);

      tbody.appendChild(tr);
    }
  }

  function renderBleScanResults(peers) {
    const tbody = $("ble-scan-tbody");
    tbody.textContent = "";

    if (!Array.isArray(peers) || peers.length === 0) {
      $("ble-scan-table-wrap").hidden = true;
      setFeedback("ble-scan-state", "idle", "BLE scan completed: 0 advertising peers discovered nearby.");
      return;
    }

    setFeedback("ble-scan-state", "ok", `BLE scan completed: ${peers.length} peer(s) discovered.`);
    $("ble-scan-table-wrap").hidden = false;

    for (const peer of peers) {
      const tr = document.createElement("tr");

      const tdAddr = document.createElement("td");
      tdAddr.className = "mono-cell";
      tdAddr.textContent = String(peer.addr || "");
      tr.appendChild(tdAddr);

      const tdType = document.createElement("td");
      tdType.className = "mono-cell";
      tdType.textContent = Number(peer.addr_type) === 1 ? "Random (1)" : "Public (0)";
      tr.appendChild(tdType);

      const tdRssi = document.createElement("td");
      tdRssi.className = "mono-cell";
      tdRssi.textContent = `${peer.rssi} dBm`;
      tr.appendChild(tdRssi);

      const tdName = document.createElement("td");
      tdName.textContent = peer.name ? String(peer.name) : "(unnamed)";
      tr.appendChild(tdName);

      const tdAct = document.createElement("td");
      const btnUse = document.createElement("button");
      btnUse.type = "button";
      btnUse.className = "btn btn-sm btn-primary";
      btnUse.textContent = "Use as Peer";
      btnUse.addEventListener("click", async () => {
        $("peer-addr-type").value = String(Number(peer.addr_type) === 1 ? 1 : 0);
        $("peer-mac").value = String(peer.addr || "");
        await handleSetPeer();
      });
      tdAct.appendChild(btnUse);
      tr.appendChild(tdAct);

      tbody.appendChild(tr);
    }
  }

  function renderBleBonds(bonds) {
    const tbody = $("ble-bonds-tbody");
    tbody.textContent = "";

    if (!Array.isArray(bonds) || bonds.length === 0) {
      $("ble-bonds-table-wrap").hidden = true;
      setFeedback("ble-scan-state", "idle", "No bonded BLE devices stored yet. Pair your PC or click \"Bond Phone (60s)\" to exchange an IRK.");
      return;
    }

    setFeedback("ble-scan-state", "ok", `Loaded ${bonds.length} bonded BLE peer(s). Select your phone's identity MAC to track rotating RPAs.`);
    $("ble-bonds-table-wrap").hidden = false;

    for (const bond of bonds) {
      const tr = document.createElement("tr");

      const tdAddr = document.createElement("td");
      tdAddr.className = "mono-cell";
      tdAddr.textContent = String(bond.addr || "");
      tr.appendChild(tdAddr);

      const tdType = document.createElement("td");
      tdType.className = "mono-cell";
      tdType.textContent = Number(bond.addr_type) === 1 ? "Random (1)" : "Public (0)";
      tr.appendChild(tdType);

      const tdIrk = document.createElement("td");
      tdIrk.textContent = bond.irk ? "IRK saved" : "No IRK";
      tr.appendChild(tdIrk);

      const tdRole = document.createElement("td");
      tdRole.textContent = bond.hid_host ? "HID Host (PC)" : "Phone / Other";
      tr.appendChild(tdRole);

      const tdAct = document.createElement("td");
      if (!bond.hid_host) {
        const btnUse = document.createElement("button");
        btnUse.type = "button";
        btnUse.className = "btn btn-sm btn-primary";
        btnUse.textContent = "Use as Peer";
        btnUse.addEventListener("click", async () => {
          $("peer-addr-type").value = String(Number(bond.addr_type) === 1 ? 1 : 0);
          $("peer-mac").value = String(bond.addr || "");
          await handleSetPeer();
        });
        tdAct.appendChild(btnUse);
      } else {
        tdAct.textContent = "Active PC";
      }
      tr.appendChild(tdAct);

      tbody.appendChild(tr);
    }
  }

  function rejectPendingCommand(err) {
    if (state.pendingTimeout) {
      clearTimeout(state.pendingTimeout);
      state.pendingTimeout = null;
    }
    const rejecter = state.pendingRejecter;
    state.pendingResolver = null;
    state.pendingRejecter = null;
    state.pendingCmdName = null;
    if (rejecter) rejecter(err);
  }

  function handleIncomingLine(line) {
    const trimmed = line.trim();
    if (!trimmed) return;

    let parsed = null;
    try {
      parsed = JSON.parse(trimmed);
    } catch {
      // Ignore non-JSON ESP-IDF diagnostic log lines while recording them.
      appendLog("INFO", trimmed, false);
      return;
    }

    appendLog("RX", trimmed, parsed.ok === false);

    if (state.pendingResolver) {
      if (state.pendingTimeout) {
        clearTimeout(state.pendingTimeout);
        state.pendingTimeout = null;
      }
      const resolver = state.pendingResolver;
      state.pendingResolver = null;
      state.pendingRejecter = null;
      state.pendingCmdName = null;
      resolver(parsed);
    }
  }

  async function startReadLoop() {
    const decoder = new TextDecoder();
    let buffer = "";
    state.readLoopActive = true;

    try {
      while (state.readLoopActive && state.port && state.port.readable) {
        state.reader = state.port.readable.getReader();
        try {
          while (state.readLoopActive) {
            const { value, done } = await state.reader.read();
            if (done) break;
            if (value) {
              buffer += decoder.decode(value, { stream: true });
              let nlIdx = buffer.indexOf("\n");
              while (nlIdx !== -1) {
                const line = buffer.slice(0, nlIdx);
                buffer = buffer.slice(nlIdx + 1);
                handleIncomingLine(line);
                nlIdx = buffer.indexOf("\n");
              }
            }
          }
        } finally {
          try {
            state.reader.releaseLock();
          } catch {
            // Reader lock already released on cancel.
          }
          state.reader = null;
        }
        if (!state.readLoopActive) break;
      }
    } catch (err) {
      if (state.readLoopActive) {
        appendLog("ERR", `Serial read error: ${err.message}`, true);
        setConnectionBanner("error", `Serial link lost: ${err.message}`);
        await disconnectSerial(true);
      }
    }
  }

  function sendCommand(rawLine, timeoutMs = DEFAULT_CMD_TIMEOUT_MS) {
    const cmdName = rawLine.split(" ")[0];
    const run = async () => {
      if (!state.connected || !state.writer) {
        throw new Error("Device is not connected.");
      }
      const encoder = new TextEncoder();
      const logLine = redactCommandForLog(rawLine);
      appendLog("TX", logLine, false);

      const responsePromise = new Promise((resolve, reject) => {
        state.pendingResolver = resolve;
        state.pendingRejecter = reject;
        state.pendingCmdName = cmdName;
        state.pendingTimeout = setTimeout(() => {
          rejectPendingCommand(new Error(`${cmdName} timed out after ${timeoutMs} ms.`));
        }, timeoutMs);
      });

      const payload = encoder.encode(`${rawLine}\n`);
      await state.writer.write(payload);
      const resp = await responsePromise;
      if (resp && resp.ok === false) {
        const err = new Error(resp.msg || resp.err || `${cmdName} failed`);
        err.code = resp.err || "device_error";
        err.response = resp;
        throw err;
      }
      return resp;
    };

    const next = state.cmdChain.then(run, run);
    state.cmdChain = next.catch(() => {});
    return next;
  }

  async function refreshAll(includeConfig = true) {
    if (!state.connected) return false;
    try {
      const ping = await sendCommand("PING");
      if (ping && ping.version) {
        $("stat-version").textContent = `v${ping.version}`;
      }
      const st = await sendCommand("STATUS");
      updateStatusDisplay(st);

      if (includeConfig) {
        const cfg = await sendCommand("GET_CONFIG");
        applyConfigToForms(cfg);
      }

      if (st.vault_unlocked) {
        const macros = await sendCommand("MACRO_LIST");
        renderMacroSlots(macros.slots);
      } else {
        $("macro-table-wrap").hidden = true;
        $("macro-tbody").textContent = "";
        if (!st.vault_init) {
          setFeedback("macros-state-box", "idle", "Vault is not initialized yet. Set a PIN under Vault Security to create the encrypted vault.");
        } else {
          setFeedback("macros-state-box", "idle", "Vault is locked. Unlock with your PIN under Vault Security to view or modify macro slots.");
        }
      }
      setConnectionBanner("connected", "Connected to TouchVault over USB WebSerial (115200 baud).");
      if (includeConfig) {
        setFeedback("vault-feedback", "idle", state.vaultInit ? (state.vaultUnlocked ? "Vault is currently unlocked." : "Vault is initialized and locked.") : "Vault is not initialized yet. Choose a PIN and click Initialize Vault.");
      }
      return true;
    } catch (err) {
      setConnectionBanner("error", `Refresh error: ${err.message}`);
      return false;
    }
  }

  async function pollStatusOnly() {
    if (!state.connected || state.scanning) return;
    try {
      const st = await sendCommand("STATUS");
      const wasUnlocked = state.vaultUnlocked;
      updateStatusDisplay(st);
      if (wasUnlocked !== Boolean(st.vault_unlocked)) {
        if (st.vault_unlocked) {
          const macros = await sendCommand("MACRO_LIST");
          renderMacroSlots(macros.slots);
        } else {
          $("macro-table-wrap").hidden = true;
          $("macro-tbody").textContent = "";
          setFeedback("macros-state-box", "idle", "Vault locked (auto-lock or manual lock). Unlock with your PIN to manage slots.");
        }
      }
    } catch (err) {
      appendLog("ERR", `Poll error: ${err.message}`, true);
    }
  }

  function startAutoPoll() {
    stopAutoPoll();
    if (!$("chk-autopoll").checked || !state.connected) return;
    state.pollTimer = setInterval(pollStatusOnly, POLL_INTERVAL_MS);
  }

  function stopAutoPoll() {
    if (state.pollTimer) {
      clearInterval(state.pollTimer);
      state.pollTimer = null;
    }
  }

  async function connectSerial() {
    if (!("serial" in navigator)) return;
    setConnectionBanner("loading", "Waiting for USB serial port selection...");
    $("btn-connect").disabled = true;

    try {
      const port = await navigator.serial.requestPort();
      setConnectionBanner("loading", "Opening port at 115200 baud...");
      await port.open({ baudRate: 115200 });
      if (typeof port.setSignals === "function") {
        // Deassert DTR/RTS so CP2102/CH340 auto-reset circuits release EN and finish booting before PING.
        try {
          await port.setSignals({ dataTerminalReady: false, requestToSend: false });
        } catch {
          // Ignore bridges that do not expose modem control lines.
        }
        await new Promise((resolve) => setTimeout(resolve, 350));
      }

      state.port = port;
      state.writer = port.writable.getWriter();
      state.connected = true;

      startReadLoop();

      $("btn-connect").textContent = "Disconnect";
      $("btn-connect").classList.remove("btn-primary");
      $("btn-connect").disabled = false;
      setControlsEnabled(true);
      setConnectionBanner("connected", "Connected at 115200 baud. Querying device state...");

      const refreshed = await refreshAll(true);
      if (!refreshed) {
        setFeedback("vault-feedback", "error", "Device did not answer TouchVault PING. Flash TouchVault firmware first via ROM Flasher (or tools/flash.ps1), or inspect Serial Log.");
      }
    } catch (err) {
      $("btn-connect").disabled = false;
      if (err && err.name === "NotFoundError") {
        setConnectionBanner("disconnected", "Disconnected. Port selection cancelled.");
      } else {
        setConnectionBanner("error", `Connection failed: ${err.message}`);
        await disconnectSerial(true);
      }
    }
  }

  async function disconnectSerial(keepBanner = false) {
    stopAutoPoll();
    state.readLoopActive = false;
    rejectPendingCommand(new Error("Serial port disconnected."));

    if (state.reader) {
      try {
        await state.reader.cancel();
      } catch {
        // Ignore cancellation errors during teardown.
      }
      state.reader = null;
    }

    if (state.writer) {
      try {
        state.writer.releaseLock();
      } catch {
        // Ignore lock release errors during teardown.
      }
      state.writer = null;
    }

    if (state.port) {
      try {
        await state.port.close();
      } catch {
        // Ignore close errors if USB cable was already pulled.
      }
      state.port = null;
    }

    state.connected = false;
    $("chk-autopoll").checked = false;
    $("btn-connect").textContent = "Connect USB (115200)";
    $("btn-connect").classList.add("btn-primary");
    $("btn-connect").disabled = false;
    setControlsEnabled(false);
    resetTelemetryToDisconnected();
    if (!keepBanner) {
      setConnectionBanner("disconnected", "Disconnected. Connect ESP32-U over USB to inspect or edit device state.");
    }
  }

  function confirmDialog({ title, desc, confirmLabel = "Confirm", danger = true }) {
    const dialog = $("confirm-dialog");
    state.lastFocusBeforeDialog = document.activeElement;
    $("confirm-title").textContent = title;
    $("confirm-desc").textContent = desc;
    const proceedBtn = $("confirm-proceed");
    proceedBtn.textContent = confirmLabel;
    proceedBtn.className = danger ? "btn btn-danger" : "btn btn-primary";

    return new Promise((resolve) => {
      const cleanup = (result) => {
        dialog.removeEventListener("cancel", onCancel);
        $("confirm-cancel").removeEventListener("click", onCancel);
        proceedBtn.removeEventListener("click", onProceed);
        if (dialog.open) dialog.close();
        if (state.lastFocusBeforeDialog && typeof state.lastFocusBeforeDialog.focus === "function") {
          state.lastFocusBeforeDialog.focus();
        }
        resolve(result);
      };

      const onCancel = (e) => {
        if (e) e.preventDefault();
        cleanup(false);
      };

      const onProceed = () => cleanup(true);

      dialog.addEventListener("cancel", onCancel);
      $("confirm-cancel").addEventListener("click", onCancel);
      proceedBtn.addEventListener("click", onProceed);
      dialog.showModal();
    });
  }

  function validatePin(pin) {
    if (!pin || pin.length < 4 || pin.length > 64) {
      return "PIN must be between 4 and 64 characters.";
    }
    if (/\s/.test(pin)) {
      return "PIN cannot contain spaces or whitespace because CLI commands are space-delimited.";
    }
    for (let i = 0; i < pin.length; i += 1) {
      const code = pin.charCodeAt(i);
      if (code < 0x20 || code > 0x7e) {
        return "PIN must contain printable ASCII characters only.";
      }
    }
    return null;
  }

  function encodeSecretHex(text) {
    const bytes = [];
    for (let i = 0; i < text.length; i += 1) {
      const code = text.charCodeAt(i);
      const allowed = (code >= 0x20 && code <= 0x7e) || code === 0x0a || code === 0x0d || code === 0x09;
      if (!allowed) {
        throw new Error(`Unsupported character at index ${i + 1} (U+${code.toString(16).toUpperCase()}). Only US-QWERTY ASCII, Tab, and Newline are supported.`);
      }
      bytes.push(code);
    }
    if (bytes.length === 0 || bytes.length > 128) {
      throw new Error("Secret length must be between 1 and 128 bytes.");
    }
    const hex = bytes.map((b) => b.toString(16).padStart(2, "0")).join("");
    return `hex:${hex}`;
  }

  function updateSecretHint() {
    const val = $("macro-secret").value;
    const hint = $("macro-secret-hint");
    let invalidChar = false;
    for (let i = 0; i < val.length; i += 1) {
      const c = val.charCodeAt(i);
      if (!((c >= 0x20 && c <= 0x7e) || c === 0x0a || c === 0x0d || c === 0x09)) {
        invalidChar = true;
        break;
      }
    }
    if (invalidChar) {
      hint.textContent = `${val.length} / 128 bytes. Contains non-US-QWERTY character (unsupported by HID keymap).`;
      hint.className = "field-hint status-err";
    } else {
      hint.textContent = `${val.length} / 128 bytes. Supports ASCII 0x20 to 0x7E, Tab, and Newline (sent encoded as hex:...).`;
      hint.className = "field-hint";
    }
  }

  async function handleVaultUnlock() {
    const pin = $("vault-pin").value;
    const err = validatePin(pin);
    if (err) {
      setFeedback("vault-feedback", "error", err);
      $("vault-pin").focus();
      return;
    }
    setFeedback("vault-feedback", "loading", "Deriving key via PBKDF2 and verifying AES-GCM tag...");
    try {
      await sendCommand(`VAULT_UNLOCK ${pin}`, 8000);
      $("vault-pin").value = "";
      setFeedback("vault-feedback", "ok", "Vault unlocked.");
      await refreshAll(false);
    } catch (e) {
      setFeedback("vault-feedback", "error", `Unlock failed: ${e.message}`);
    }
  }

  async function handleVaultLock() {
    setFeedback("vault-feedback", "loading", "Locking vault and zeroizing device RAM...");
    try {
      await sendCommand("VAULT_LOCK");
      setFeedback("vault-feedback", "ok", "Vault locked and RAM zeroized.");
      await refreshAll(false);
    } catch (e) {
      setFeedback("vault-feedback", "error", `Lock failed: ${e.message}`);
    }
  }

  async function handleVaultInit() {
    const pin = $("vault-pin").value;
    const err = validatePin(pin);
    if (err) {
      setFeedback("vault-feedback", "error", err);
      $("vault-pin").focus();
      return;
    }
    const force = $("chk-vault-force").checked;
    if (force) {
      const ok = await confirmDialog({
        title: "Overwrite Existing Macro Vault?",
        desc: "FORCE is enabled. Initializing with FORCE permanently replaces any existing encrypted macros in NVS flash.",
        confirmLabel: "Overwrite Vault",
        danger: true,
      });
      if (!ok) return;
    }

    setFeedback("vault-feedback", "loading", "Initializing encrypted NVS vault...");
    try {
      await sendCommand(force ? `VAULT_INIT ${pin} FORCE` : `VAULT_INIT ${pin}`, 8000);
      $("vault-pin").value = "";
      $("chk-vault-force").checked = false;
      setFeedback("vault-feedback", "ok", "Encrypted vault initialized and unlocked.");
      await refreshAll(false);
    } catch (e) {
      setFeedback("vault-feedback", "error", `Initialize failed: ${e.message}`);
    }
  }

  async function handleFactoryReset() {
    const ok = await confirmDialog({
      title: "Factory Reset TouchVault?",
      desc: "This runs FACTORY_RESET CONFIRM on the ESP32-U, erasing the NVS touchvault namespace, all encrypted macros, device configuration, and BLE bonds.",
      confirmLabel: "Erase Everything",
      danger: true,
    });
    if (!ok) return;

    setFeedback("vault-feedback", "loading", "Erasing NVS namespace and BLE bonds...");
    try {
      await sendCommand("FACTORY_RESET CONFIRM", 6000);
      setFeedback("vault-feedback", "ok", "Factory reset complete. Device restored to defaults.");
      await refreshAll(true);
    } catch (e) {
      setFeedback("vault-feedback", "error", `Factory reset failed: ${e.message}`);
    }
  }

  async function handleSaveOs(e) {
    e.preventDefault();
    const os = $("cfg-os").value;
    setFeedback("prox-feedback", "loading", `Setting target OS to ${os}...`);
    try {
      await sendCommand(`SET_OS ${os}`);
      setFeedback("prox-feedback", "ok", `Target OS saved: ${formatOsLabel(os)}.`);
      await refreshAll(false);
    } catch (err) {
      setFeedback("prox-feedback", "error", `SET_OS failed: ${err.message}`);
    }
  }

  async function handleSaveProx(e) {
    e.preventDefault();
    const enabled = $("prox-enabled").checked ? 1 : 0;
    const mode = Number($("prox-mode").value);
    const lockRssi = Number($("prox-lock-rssi").value);
    const unlockRssi = Number($("prox-unlock-rssi").value);
    const awayGrace = Number($("prox-away-grace").value);
    const discGrace = Number($("prox-disc-grace").value);
    const cooldown = Number($("prox-cooldown").value);
    const poll = Number($("prox-poll").value);
    const alpha = Number($("prox-alpha").value);
    const lockOnDisc = $("prox-lock-disc").checked ? 1 : 0;

    if (!Number.isInteger(lockRssi) || !Number.isInteger(unlockRssi) || lockRssi >= unlockRssi) {
      setFeedback("prox-feedback", "error", "Lock RSSI must be strictly less than Unlock RSSI (for example, -74 < -62).");
      $("prox-lock-rssi").focus();
      return;
    }

    const cmd = `SET_PROX ${enabled} ${mode} ${lockRssi} ${unlockRssi} ${awayGrace} ${discGrace} ${cooldown} ${poll} ${alpha} ${lockOnDisc}`;
    const gateVal = $("prox-gate-unlock").checked ? 1 : 0;
    setFeedback("prox-feedback", "loading", "Saving proximity thresholds...");
    try {
      await sendCommand(cmd);
      await sendCommand(`SET_PROX_GATE ${gateVal}`);
      setFeedback("prox-feedback", "ok", "Proximity configuration saved to NVS.");
      await refreshAll(true);
    } catch (err) {
      setFeedback("prox-feedback", "error", `SET_PROX failed: ${err.message}`);
    }
  }

  async function handleSaveTouch(e) {
    e.preventDefault();
    const enabled = $("touch-enabled").checked ? 1 : 0;
    const pad = Number($("touch-pad").value);
    const thresh = Number($("touch-thresh").value);
    const hyst = Number($("touch-hyst").value);
    const debounce = Number($("touch-debounce").value);
    const hold = Number($("touch-hold").value);
    const alpha = Number($("touch-alpha").value);
    const presence = Number($("touch-presence").value);

    if (hyst >= thresh) {
      setFeedback("touch-feedback", "error", "Release hysteresis (%) must be strictly less than Press Threshold (%).");
      $("touch-hyst").focus();
      return;
    }

    const cmd = `SET_TOUCH ${enabled} ${pad} ${thresh} ${hyst} ${debounce} ${hold} ${alpha} ${presence}`;
    setFeedback("touch-feedback", "loading", "Saving capacitive touch calibration...");
    try {
      await sendCommand(cmd);
      setFeedback("touch-feedback", "ok", "Touch calibration saved to NVS.");
      await refreshAll(true);
    } catch (err) {
      setFeedback("touch-feedback", "error", `SET_TOUCH failed: ${err.message}`);
    }
  }

  async function handleBleStatus() {
    try {
      const ble = await sendCommand("BLE_STATUS");
      if (ble.prox_peer) {
        updatePeerSummary(ble.prox_peer);
      }
      setFeedback("ble-scan-state", "ok", `BLE status refreshed: HID=${ble.hid_conn ? "connected" : "idle"}, encrypted=${Boolean(ble.hid_enc)}, prox=${ble.prox_state}, RSSI=${ble.rssi} dBm.`);
    } catch (err) {
      setFeedback("ble-scan-state", "error", `BLE_STATUS failed: ${err.message}`);
    }
  }

  async function handleBleScan() {
    state.scanning = true;
    $("btn-ble-scan").disabled = true;
    setFeedback("ble-scan-state", "loading", "Scanning nearby BLE peripherals (~3 seconds)...");
    try {
      const res = await sendCommand("BLE_SCAN", SCAN_CMD_TIMEOUT_MS);
      renderBleScanResults(res.peers || []);
    } catch (err) {
      setFeedback("ble-scan-state", "error", `BLE scan failed: ${err.message}`);
    } finally {
      state.scanning = false;
      if (state.connected) $("btn-ble-scan").disabled = false;
    }
  }

  async function handleBleBonds() {
    try {
      const res = await sendCommand("BLE_BONDS");
      renderBleBonds(res.bonds || []);
    } catch (err) {
      setFeedback("ble-scan-state", "error", `BLE_BONDS failed: ${err.message}`);
    }
  }

  async function handleBlePairPhone() {
    try {
      await sendCommand("BLE_PAIR_PHONE");
      setFeedback("ble-scan-state", "ok", "Phone bond window open for 60s (PC HID stays connected). Pair TouchVault on Android now, then click Bonded Peers.");
    } catch (err) {
      setFeedback("ble-scan-state", "error", `BLE_PAIR_PHONE failed: ${err.message}`);
    }
  }

  async function handleSetPeer(e) {
    if (e) e.preventDefault();
    const addrType = Number($("peer-addr-type").value);
    const mac = $("peer-mac").value.trim().toLowerCase();
    if (!/^([0-9a-f]{2}:){5}[0-9a-f]{2}$/.test(mac)) {
      setFeedback("ble-scan-state", "error", "Enter a valid MAC address in aa:bb:cc:dd:ee:ff format.");
      $("peer-mac").focus();
      return;
    }
    try {
      await sendCommand(`PROX_SET_PEER ${addrType} ${mac}`);
      setFeedback("ble-scan-state", "ok", `Proximity peer set to ${mac} (type ${addrType}).`);
      await refreshAll(true);
    } catch (err) {
      setFeedback("ble-scan-state", "error", `PROX_SET_PEER failed: ${err.message}`);
    }
  }

  async function handleClearPeer() {
    try {
      await sendCommand("PROX_CLEAR_PEER");
      $("peer-mac").value = "";
      setFeedback("ble-scan-state", "ok", "Proximity peer cleared.");
      await refreshAll(true);
    } catch (err) {
      setFeedback("ble-scan-state", "error", `PROX_CLEAR_PEER failed: ${err.message}`);
    }
  }

  async function handleClearBonds() {
    const ok = await confirmDialog({
      title: "Clear All BLE Bonds?",
      desc: "This removes all paired host PC and phone BLE bond records from NimBLE NVS storage. You will need to re-pair TouchVault.",
      confirmLabel: "Clear Bonds",
      danger: true,
    });
    if (!ok) return;
    try {
      await sendCommand("BLE_CLEAR_BONDS");
      setFeedback("ble-scan-state", "ok", "All BLE bonds cleared.");
      await refreshAll(true);
    } catch (err) {
      setFeedback("ble-scan-state", "error", `BLE_CLEAR_BONDS failed: ${err.message}`);
    }
  }

  async function handleMacroSave(e) {
    e.preventDefault();
    const slot = Number($("macro-slot").value);
    const trigger = Number($("macro-trigger").value);
    const enter = $("macro-enter").checked ? 1 : 0;
    const label = $("macro-label").value.trim();
    const secret = $("macro-secret").value;

    if (!label || label.length > 24 || /\s/.test(label)) {
      setFeedback("macro-feedback", "error", "Label must be 1 to 24 characters with no spaces.");
      $("macro-label").focus();
      return;
    }

    let hexPayload;
    try {
      hexPayload = encodeSecretHex(secret);
    } catch (err) {
      setFeedback("macro-feedback", "error", err.message);
      $("macro-secret").focus();
      return;
    }

    setFeedback("macro-feedback", "loading", `Encrypting and saving slot ${slot}...`);
    try {
      await sendCommand(`MACRO_SET ${slot} ${trigger} ${enter} ${label} ${hexPayload}`, 6000);
      $("macro-secret").value = "";
      updateSecretHint();
      setFeedback("macro-feedback", "ok", `Slot ${slot} ("${label}") encrypted and saved to NVS.`);
      await refreshAll(false);
    } catch (err) {
      setFeedback("macro-feedback", "error", `MACRO_SET failed: ${err.message}`);
    }
  }

  async function handleMacroInject(slot) {
    setFeedback("macro-feedback", "loading", `Requesting touch-gated HID injection for slot ${slot}...`);
    try {
      await sendCommand(`MACRO_INJECT ${slot}`);
      setFeedback("macro-feedback", "ok", `Slot ${slot} typed over BLE HID.`);
    } catch (err) {
      setFeedback("macro-feedback", "error", `Inject blocked or failed: ${err.message}`);
    }
  }

  async function handleMacroDelete(slot, label) {
    const ok = await confirmDialog({
      title: `Delete Macro Slot ${slot}?`,
      desc: `Permanently remove macro "${label}" from slot ${slot} and re-seal the NVS vault.`,
      confirmLabel: "Delete Slot",
      danger: true,
    });
    if (!ok) return;

    setFeedback("macro-feedback", "loading", `Deleting slot ${slot}...`);
    try {
      await sendCommand(`MACRO_DEL ${slot}`, 6000);
      setFeedback("macro-feedback", "ok", `Slot ${slot} deleted.`);
      await refreshAll(false);
    } catch (err) {
      setFeedback("macro-feedback", "error", `MACRO_DEL failed: ${err.message}`);
    }
  }

  async function handleReboot() {
    const ok = await confirmDialog({
      title: "Reboot TouchVault?",
      desc: "Sends REBOOT to the ESP32-U. Active USB serial and BLE links will drop temporarily while the device restarts.",
      confirmLabel: "Reboot Device",
      danger: false,
    });
    if (!ok) return;

    try {
      await sendCommand("REBOOT");
      appendLog("INFO", "Reboot command accepted by device.", false);
    } catch (err) {
      appendLog("ERR", `Reboot notice: ${err.message}`, true);
    }
    await disconnectSerial(false);
  }

  function bindEvents() {
    $("theme-toggle").addEventListener("click", () => {
      const current = document.documentElement.getAttribute("data-theme") === "dark" ? "dark" : "light";
      applyTheme(current === "dark" ? "light" : "dark");
    });

    $("btn-connect").addEventListener("click", async () => {
      if (state.connected) {
        await disconnectSerial(false);
      } else {
        await connectSerial();
      }
    });

    $("btn-refresh").addEventListener("click", () => refreshAll(true));

    $("chk-autopoll").addEventListener("change", () => {
      if ($("chk-autopoll").checked) {
        startAutoPoll();
      } else {
        stopAutoPoll();
      }
    });

    $("btn-reboot").addEventListener("click", handleReboot);

    $("btn-toggle-pin").addEventListener("click", () => {
      const input = $("vault-pin");
      const show = input.type === "password";
      input.type = show ? "text" : "password";
      $("btn-toggle-pin").textContent = show ? "Hide" : "Show";
      $("btn-toggle-pin").setAttribute("aria-pressed", String(show));
      $("btn-toggle-pin").setAttribute("aria-label", show ? "Hide Vault PIN" : "Show Vault PIN");
    });

    $("btn-vault-unlock").addEventListener("click", handleVaultUnlock);
    $("btn-vault-lock").addEventListener("click", handleVaultLock);
    $("btn-vault-init").addEventListener("click", handleVaultInit);
    $("btn-factory-reset").addEventListener("click", handleFactoryReset);
    $("form-vault").addEventListener("submit", (e) => {
      e.preventDefault();
      handleVaultUnlock();
    });

    $("form-os").addEventListener("submit", handleSaveOs);
    $("form-prox").addEventListener("submit", handleSaveProx);
    $("form-touch").addEventListener("submit", handleSaveTouch);

    $("btn-ble-status").addEventListener("click", handleBleStatus);
    $("btn-ble-bonds").addEventListener("click", handleBleBonds);
    $("btn-ble-pair-phone").addEventListener("click", handleBlePairPhone);
    $("btn-ble-scan").addEventListener("click", handleBleScan);
    $("form-peer").addEventListener("submit", handleSetPeer);
    $("btn-clear-peer").addEventListener("click", handleClearPeer);
    $("btn-clear-bonds").addEventListener("click", handleClearBonds);

    $("btn-macro-list").addEventListener("click", () => refreshAll(false));
    $("form-macro").addEventListener("submit", handleMacroSave);
    $("macro-secret").addEventListener("input", updateSecretHint);
    $("btn-toggle-secret").addEventListener("click", () => {
      const input = $("macro-secret");
      const show = input.type === "password";
      input.type = show ? "text" : "password";
      $("btn-toggle-secret").textContent = show ? "Hide" : "Show";
      $("btn-toggle-secret").setAttribute("aria-pressed", String(show));
      $("btn-toggle-secret").setAttribute("aria-label", show ? "Hide secret payload" : "Show secret payload");
    });
    $("btn-macro-reset-form").addEventListener("click", () => {
      $("macro-slot").value = "0";
      $("macro-trigger").value = "0";
      $("macro-enter").checked = false;
      $("macro-label").value = "";
      $("macro-secret").value = "";
      updateSecretHint();
      hideFeedback("macro-feedback");
    });

    $("btn-toggle-log").addEventListener("click", () => {
      const drawer = $("serial-log-drawer");
      const expanded = !drawer.hidden;
      drawer.hidden = expanded;
      $("btn-toggle-log").setAttribute("aria-expanded", String(!expanded));
      $("btn-toggle-log").textContent = expanded ? "Expand" : "Collapse";
    });

    $("btn-clear-log").addEventListener("click", () => {
      state.logEntries = [];
      renderLog();
    });

    if ("serial" in navigator) {
      navigator.serial.addEventListener("disconnect", (event) => {
        if (state.port && event.target === state.port) {
          appendLog("ERR", "USB serial device disconnected.", true);
          disconnectSerial(false);
        }
      });
    }
  }

  function init() {
    initTheme();
    bindEvents();
    resetTelemetryToDisconnected();

    if (!("serial" in navigator)) {
      $("serial-compat-banner").hidden = false;
      $("btn-connect").disabled = true;
      setConnectionBanner("error", "Web Serial API unavailable in this browser.");
    }
  }

  init();
})();

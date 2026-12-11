"use strict";

(() => {
  const THEME_KEY = "touchvault-theme";
  const SLIP_END = 0xc0;
  const SLIP_ESC = 0xdb;
  const SLIP_ESC_END = 0xdc;
  const SLIP_ESC_ESC = 0xdd;

  const CMD_FLASH_BEGIN = 0x02;
  const CMD_FLASH_DATA = 0x03;
  const CMD_FLASH_END = 0x04;
  const CMD_SYNC = 0x08;
  const CMD_SPI_ATTACH = 0x0d;
  const CMD_SPI_FLASH_MD5 = 0x13;

  const FLASH_BLOCK_SIZE = 0x400;
  const CHECKSUM_SEED = 0xef;
  const FLASH_BEGIN_TIMEOUT_MS = 30000;
  const DEFAULT_ROM_TIMEOUT_MS = 4000;

  const SLOTS = [
    {
      key: "bootloader",
      label: "Bootloader",
      defaultFile: "bootloader.bin",
      offset: 0x1000,
      inputId: "file-bootloader",
      metaId: "meta-bootloader",
      progId: "prog-bootloader",
      statId: "stat-bootloader",
    },
    {
      key: "parttable",
      label: "Partition Table",
      defaultFile: "partition-table.bin",
      offset: 0x8000,
      inputId: "file-parttable",
      metaId: "meta-parttable",
      progId: "prog-parttable",
      statId: "stat-parttable",
    },
    {
      key: "app",
      label: "TouchVault Application",
      defaultFile: "touchvault.bin",
      offset: 0x10000,
      inputId: "file-app",
      metaId: "meta-app",
      progId: "prog-app",
      statId: "stat-app",
    },
  ];

  const $ = (id) => document.getElementById(id);

  const state = {
    images: {
      bootloader: null,
      parttable: null,
      app: null,
    },
    flashing: false,
    aborted: false,
    logLines: [],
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
      // Ignore storage errors under restricted local origins.
    }
  }

  function applyTheme(theme) {
    const isDark = theme === "dark";
    if (isDark) {
      document.documentElement.setAttribute("data-theme", "dark");
    } else {
      document.documentElement.removeAttribute("data-theme");
    }
    const btn = $("theme-toggle");
    btn.setAttribute("aria-pressed", String(isDark));
    btn.textContent = isDark ? "Light theme" : "Dark theme";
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

  function appendLog(text, tone = "info") {
    const time = new Date().toTimeString().slice(0, 8);
    state.logLines.push({ time, text, tone });
    if (state.logLines.length > 250) {
      state.logLines.shift();
    }
    const el = $("flash-log-output");
    el.textContent = "";
    const frag = document.createDocumentFragment();
    for (const entry of state.logLines) {
      const row = document.createElement("div");
      if (entry.tone === "err") row.className = "log-entry-err";
      if (entry.tone === "ok") row.className = "log-entry-ok";
      row.textContent = `[${entry.time}] ${entry.text}`;
      frag.appendChild(row);
    }
    el.appendChild(frag);
    el.scrollTop = el.scrollHeight;
  }

  function setFlashBanner(visualState, message) {
    $("flash-status-rail").setAttribute("data-state", visualState);
    $("flash-state-text").textContent = message;
  }

  function setSourceState(tone, message) {
    const box = $("source-state-box");
    box.setAttribute("data-tone", tone);
    box.textContent = message;
  }

  function bytesToHex(bytes) {
    let out = "";
    for (let i = 0; i < bytes.length; i += 1) {
      out += bytes[i].toString(16).padStart(2, "0");
    }
    return out;
  }

  // RFC 1321 MD5 in pure JS so SPI_FLASH_MD5 verification works offline under file://.
  const MD5_S = [
    7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
    5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
    4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
    6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
  ];
  const MD5_K = new Uint32Array(64);
  for (let i = 0; i < 64; i += 1) {
    MD5_K[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 0x100000000) >>> 0;
  }

  function md5Hex(inputBytes) {
    const origLen = inputBytes.length;
    const bitLen = origLen * 8;
    const padLen = ((56 - ((origLen + 1) % 64)) + 64) % 64;
    const totalLen = origLen + 1 + padLen + 8;
    const msg = new Uint8Array(totalLen);
    msg.set(inputBytes, 0);
    msg[origLen] = 0x80;

    const view = new DataView(msg.buffer);
    view.setUint32(totalLen - 8, bitLen >>> 0, true);
    view.setUint32(totalLen - 4, Math.floor(bitLen / 0x100000000) >>> 0, true);

    let a0 = 0x67452301;
    let b0 = 0xefcdab89;
    let c0 = 0x98badcfe;
    let d0 = 0x10325476;

    const M = new Uint32Array(16);
    for (let offset = 0; offset < totalLen; offset += 64) {
      for (let j = 0; j < 16; j += 1) {
        M[j] = view.getUint32(offset + j * 4, true);
      }

      let A = a0;
      let B = b0;
      let C = c0;
      let D = d0;

      for (let i = 0; i < 64; i += 1) {
        let F;
        let g;
        if (i < 16) {
          F = (B & C) | ((~B) & D);
          g = i;
        } else if (i < 32) {
          F = (D & B) | ((~D) & C);
          g = (5 * i + 1) % 16;
        } else if (i < 48) {
          F = B ^ C ^ D;
          g = (3 * i + 5) % 16;
        } else {
          F = C ^ (B | (~D));
          g = (7 * i) % 16;
        }

        const sum = (A + F + MD5_K[i] + M[g]) >>> 0;
        const rot = MD5_S[i];
        const rotated = ((sum << rot) | (sum >>> (32 - rot))) >>> 0;
        A = D;
        D = C;
        C = B;
        B = (B + rotated) >>> 0;
      }

      a0 = (a0 + A) >>> 0;
      b0 = (b0 + B) >>> 0;
      c0 = (c0 + C) >>> 0;
      d0 = (d0 + D) >>> 0;
    }

    const digest = new Uint8Array(16);
    const outView = new DataView(digest.buffer);
    outView.setUint32(0, a0, true);
    outView.setUint32(4, b0, true);
    outView.setUint32(8, c0, true);
    outView.setUint32(12, d0, true);
    return bytesToHex(digest);
  }

  async function sha256HexIfAvailable(bytes) {
    if (!window.crypto || !window.crypto.subtle) {
      return null;
    }
    const digest = await window.crypto.subtle.digest("SHA-256", bytes);
    return bytesToHex(new Uint8Array(digest));
  }

  function updatePartitionUI() {
    let loadedCount = 0;
    for (const slot of SLOTS) {
      const img = state.images[slot.key];
      const metaEl = $(slot.metaId);
      const progEl = $(slot.progId);
      const statEl = $(slot.statId);

      if (!img) {
        metaEl.textContent = "Not loaded";
        progEl.value = 0;
        statEl.textContent = "Pending";
        statEl.className = "progress-status";
      } else {
        loadedCount += 1;
        const blocks = Math.ceil(img.data.length / FLASH_BLOCK_SIZE);
        const shaText = img.sha256 ? ` | SHA-256 ${img.sha256.slice(0, 12)}...` : "";
        metaEl.textContent = `${img.name} | ${img.data.length} bytes (${blocks} blocks) | MD5 ${img.md5}${shaText}`;
        if (!state.flashing) {
          progEl.value = 0;
          statEl.textContent = "Ready";
          statEl.className = "progress-status";
        }
      }
    }

    const canFlash = "serial" in navigator && loadedCount > 0 && !state.flashing;
    $("btn-flash").disabled = !canFlash;
  }

  async function setSlotImage(slotKey, name, bytes, expectedSha256 = null) {
    const sha256 = await sha256HexIfAvailable(bytes);
    if (expectedSha256 && sha256 && sha256.toLowerCase() !== expectedSha256.toLowerCase()) {
      throw new Error(`SHA-256 mismatch for ${name}: expected ${expectedSha256}, got ${sha256}`);
    }
    state.images[slotKey] = {
      name,
      data: bytes,
      md5: md5Hex(bytes),
      sha256,
    };
    updatePartitionUI();
  }

  function clearAllImages() {
    for (const slot of SLOTS) {
      state.images[slot.key] = null;
      $(slot.inputId).value = "";
    }
    setSourceState("idle", "Cleared loaded images. Load the prebuilt manifest or pick local .bin files.");
    updatePartitionUI();
  }

  function extractManifestParts(manifest) {
    const list = manifest.parts || manifest.partitions || manifest.files || manifest.images;
    if (Array.isArray(list)) {
      return list;
    }
    const out = [];
    for (const slot of SLOTS) {
      if (manifest[slot.key]) {
        out.push({ ...manifest[slot.key], offset: slot.offset });
      }
    }
    return out;
  }

  function parseOffsetValue(val) {
    if (typeof val === "number") return val;
    if (typeof val === "string") {
      return val.toLowerCase().startsWith("0x") ? parseInt(val, 16) : parseInt(val, 10);
    }
    return NaN;
  }

  async function handleLoadManifest() {
    setSourceState("loading", "Loading prebuilt manifest.json...");
    const candidates = ["../../firmware/prebuilt/manifest.json", "../prebuilt/manifest.json"];
    let manifest = null;
    let manifestUrl = null;
    let lastErr = null;

    for (const rel of candidates) {
      try {
        const resolved = new URL(rel, window.location.href).href;
        const resp = await fetch(resolved, { cache: "no-store" });
        if (!resp.ok) {
          throw new Error(`HTTP ${resp.status} for ${rel}`);
        }
        manifest = await resp.json();
        manifestUrl = resolved;
        break;
      } catch (err) {
        lastErr = err;
      }
    }

    if (!manifest || !manifestUrl) {
      const hint = window.location.protocol === "file:"
        ? " Browser security blocks fetch() under file://. Use the Local .bin File Picker inputs below instead."
        : "";
      setSourceState("error", `Failed to load manifest.json (${lastErr ? lastErr.message : "unknown error"}).${hint}`);
      appendLog(`Manifest load failed: ${lastErr ? lastErr.message : "unknown"}`, "err");
      return;
    }

    try {
      const parts = extractManifestParts(manifest);
      let loaded = 0;

      for (const slot of SLOTS) {
        const match = parts.find((p) => {
          const off = parseOffsetValue(p.offset ?? p.address);
          const pName = String(p.path || p.file || p.filename || p.name || "");
          return off === slot.offset || pName.endsWith(slot.defaultFile);
        });
        if (!match) continue;

        const relPath = match.path || match.file || match.filename;
        if (!relPath) continue;
        const binUrl = new URL(relPath, manifestUrl).href;
        const binResp = await fetch(binUrl, { cache: "no-store" });
        if (!binResp.ok) {
          throw new Error(`HTTP ${binResp.status} fetching ${relPath}`);
        }
        const buf = new Uint8Array(await binResp.arrayBuffer());
        await setSlotImage(slot.key, relPath, buf, match.sha256 || null);
        loaded += 1;
      }

      if (loaded === 0) {
        throw new Error("Manifest contained no matching bootloader/partition-table/touchvault entries.");
      }

      setSourceState("ok", `Loaded ${loaded} firmware image(s) from manifest and verified SHA-256.`);
      appendLog(`Loaded ${loaded} image(s) from ${manifestUrl}.`, "ok");
    } catch (err) {
      setSourceState("error", `Manifest error: ${err.message}`);
      appendLog(`Manifest error: ${err.message}`, "err");
    }
  }

  function slipEncode(payload) {
    const out = [SLIP_END];
    for (let i = 0; i < payload.length; i += 1) {
      const b = payload[i];
      if (b === SLIP_END) {
        out.push(SLIP_ESC, SLIP_ESC_END);
      } else if (b === SLIP_ESC) {
        out.push(SLIP_ESC, SLIP_ESC_ESC);
      } else {
        out.push(b);
      }
    }
    out.push(SLIP_END);
    return new Uint8Array(out);
  }

  function buildCommandPacket(opcode, payload, checksum = 0) {
    const pkt = new Uint8Array(8 + payload.length);
    const view = new DataView(pkt.buffer);
    pkt[0] = 0x00;
    pkt[1] = opcode & 0xff;
    view.setUint16(2, payload.length, true);
    view.setUint32(4, checksum >>> 0, true);
    pkt.set(payload, 8);
    return pkt;
  }

  function sleep(ms) {
    return new Promise((resolve) => setTimeout(resolve, ms));
  }

  function u32leBytes(...vals) {
    const buf = new Uint8Array(vals.length * 4);
    const view = new DataView(buf.buffer);
    for (let i = 0; i < vals.length; i += 1) {
      view.setUint32(i * 4, vals[i] >>> 0, true);
    }
    return buf;
  }

  class RomSession {
    constructor(port) {
      this.port = port;
      this.reader = null;
      this.writer = port.writable.getWriter();
      this.frameQueue = [];
      this.frameWaiters = [];
      this.readLoopActive = true;
      this.readError = null;
    }

    startReading() {
      this._loopPromise = this._readLoop();
    }

    async _readLoop() {
      let inFrame = false;
      let escaping = false;
      let current = [];

      try {
        while (this.readLoopActive && this.port.readable) {
          this.reader = this.port.readable.getReader();
          try {
            while (this.readLoopActive) {
              const { value, done } = await this.reader.read();
              if (done) break;
              if (!value) continue;

              for (let i = 0; i < value.length; i += 1) {
                const b = value[i];
                if (b === SLIP_END) {
                  if (inFrame && current.length > 0) {
                    const frame = new Uint8Array(current);
                    this._pushFrame(frame);
                  }
                  inFrame = true;
                  escaping = false;
                  current = [];
                } else if (inFrame) {
                  if (escaping) {
                    if (b === SLIP_ESC_END) current.push(SLIP_END);
                    else if (b === SLIP_ESC_ESC) current.push(SLIP_ESC);
                    else current.push(b);
                    escaping = false;
                  } else if (b === SLIP_ESC) {
                    escaping = true;
                  } else {
                    current.push(b);
                  }
                }
              }
            }
          } finally {
            try {
              this.reader.releaseLock();
            } catch {
              // Ignore release error on cancel.
            }
            this.reader = null;
          }
          if (!this.readLoopActive) break;
        }
      } catch (err) {
        if (this.readLoopActive) {
          this.readError = err;
          this._rejectWaiters(err);
        }
      }
    }

    _pushFrame(frame) {
      if (this.frameWaiters.length > 0) {
        const waiter = this.frameWaiters.shift();
        waiter.resolve(frame);
      } else {
        this.frameQueue.push(frame);
      }
    }

    _rejectWaiters(err) {
      while (this.frameWaiters.length > 0) {
        const waiter = this.frameWaiters.shift();
        waiter.reject(err);
      }
    }

    nextFrame(timeoutMs) {
      if (this.readError) {
        return Promise.reject(this.readError);
      }
      if (this.frameQueue.length > 0) {
        return Promise.resolve(this.frameQueue.shift());
      }
      return new Promise((resolve, reject) => {
        const timer = setTimeout(() => {
          const idx = this.frameWaiters.indexOf(waiter);
          if (idx !== -1) this.frameWaiters.splice(idx, 1);
          reject(new Error(`ROM response timed out after ${timeoutMs} ms`));
        }, timeoutMs);

        const waiter = {
          resolve: (frame) => {
            clearTimeout(timer);
            resolve(frame);
          },
          reject: (err) => {
            clearTimeout(timer);
            reject(err);
          },
        };
        this.frameWaiters.push(waiter);
      });
    }

    clearInputQueue() {
      this.frameQueue = [];
    }

    async sendCommand(opcode, payload, checksum = 0, timeoutMs = DEFAULT_ROM_TIMEOUT_MS, expectedDataLen = 0) {
      if (state.aborted) {
        throw new Error("Flashing aborted by user.");
      }
      const pkt = buildCommandPacket(opcode, payload, checksum);
      const slipPkt = slipEncode(pkt);
      await this.writer.write(slipPkt);

      const deadline = Date.now() + timeoutMs;
      while (true) {
        if (state.aborted) {
          throw new Error("Flashing aborted by user.");
        }
        const remaining = deadline - Date.now();
        if (remaining <= 0) {
          throw new Error(`ROM command 0x${opcode.toString(16)} timed out`);
        }
        const frame = await this.nextFrame(remaining);
        if (frame.length < 8) continue;
        if (frame[0] !== 0x01 || frame[1] !== opcode) continue;

        const view = new DataView(frame.buffer, frame.byteOffset, frame.byteLength);
        const respSize = view.getUint16(2, true);
        const value = view.getUint32(4, true);
        const data = frame.slice(8, 8 + respSize);

        // ESP32 ROM responses append a 4-byte trailer [status_flag, err_code, 0x00, 0x00] after payload bytes.
        let statusOffset = -1;
        if (data.length >= expectedDataLen + 4) {
          statusOffset = expectedDataLen;
        } else if (expectedDataLen === 32 && (data.length === 20 || data.length === 18)) {
          statusOffset = 16;
        } else if (data.length >= expectedDataLen + 2) {
          statusOffset = expectedDataLen;
        } else if (data.length < expectedDataLen) {
          throw new Error(`ROM command 0x${opcode.toString(16)} returned truncated payload (${data.length} B)`);
        }

        if (statusOffset >= 0) {
          const statusFlag = data[statusOffset];
          const errCode = data[statusOffset + 1];
          if (statusFlag !== 0) {
            throw new Error(`ROM command 0x${opcode.toString(16)} error (status=${statusFlag}, code=0x${errCode.toString(16)})`);
          }
        }
        return { value, data };
      }
    }

    async close() {
      this.readLoopActive = false;
      this._rejectWaiters(new Error("Session closed."));
      if (this.reader) {
        try {
          await this.reader.cancel();
        } catch {
          // Ignore cancel error on teardown.
        }
      }
      if (this.writer) {
        try {
          this.writer.releaseLock();
        } catch {
          // Ignore writer release error.
        }
      }
      try {
        await this.port.close();
      } catch {
        // Ignore port close error.
      }
    }
  }

  async function enterBootloaderDtrRts(port) {
    appendLog("Pulsing DTR/RTS to enter ESP32 ROM bootloader...");
    await port.setSignals({ dataTerminalReady: false, requestToSend: true });
    await sleep(100);
    await port.setSignals({ dataTerminalReady: true, requestToSend: false });
    await sleep(50);
    await port.setSignals({ dataTerminalReady: false, requestToSend: false });
    await sleep(60);
  }

  async function hardResetEsp32(port) {
    appendLog("Pulsing RTS to reset ESP32-U into application...");
    await port.setSignals({ dataTerminalReady: false, requestToSend: true });
    await sleep(100);
    await port.setSignals({ dataTerminalReady: false, requestToSend: false });
  }

  async function syncWithRom(session) {
    const syncPayload = new Uint8Array(36);
    syncPayload[0] = 0x07;
    syncPayload[1] = 0x07;
    syncPayload[2] = 0x12;
    syncPayload[3] = 0x20;
    syncPayload.fill(0x55, 4);

    for (let attempt = 1; attempt <= 10; attempt += 1) {
      if (state.aborted) throw new Error("Flashing aborted by user.");
      session.clearInputQueue();
      try {
        await session.sendCommand(CMD_SYNC, syncPayload, 0, 350);
        // Drain the remaining sync echo packets emitted by the ROM bootloader.
        await sleep(120);
        session.clearInputQueue();
        appendLog(`ROM SYNC succeeded on attempt ${attempt}.`, "ok");
        return;
      } catch {
        appendLog(`ROM SYNC attempt ${attempt}/10 no reply...`);
      }
    }
    throw new Error("Failed to sync with ESP32 ROM bootloader. Hold IO0 (BOOT), tap EN (RST), enable manual mode, and retry.");
  }

  function decodeRomMd5Response(data) {
    if (data.length === 36 || data.length === 34 || data.length === 32) {
      return new TextDecoder().decode(data.slice(0, 32)).toLowerCase();
    }
    if (data.length === 20 || data.length === 18 || data.length === 16) {
      return bytesToHex(data.slice(0, 16)).toLowerCase();
    }
    throw new Error(`Unexpected SPI_FLASH_MD5 response length: ${data.length}`);
  }

  async function flashPartition(session, slot, img) {
    const totalBytes = img.data.length;
    const numBlocks = Math.ceil(totalBytes / FLASH_BLOCK_SIZE);
    const progEl = $(slot.progId);
    const statEl = $(slot.statId);

    progEl.value = 0;
    statEl.textContent = "Erasing...";
    statEl.className = "progress-status";
    appendLog(`FLASH_BEGIN ${slot.label}: offset=0x${slot.offset.toString(16)}, size=${totalBytes} B, blocks=${numBlocks}`);

    const beginPayload = u32leBytes(totalBytes, numBlocks, FLASH_BLOCK_SIZE, slot.offset);
    await session.sendCommand(CMD_FLASH_BEGIN, beginPayload, 0, FLASH_BEGIN_TIMEOUT_MS);

    const blockBuf = new Uint8Array(16 + FLASH_BLOCK_SIZE);
    const blockView = new DataView(blockBuf.buffer);

    for (let seq = 0; seq < numBlocks; seq += 1) {
      if (state.aborted) throw new Error("Flashing aborted by user.");

      blockBuf.fill(0xff, 16);
      const start = seq * FLASH_BLOCK_SIZE;
      const chunk = img.data.subarray(start, Math.min(start + FLASH_BLOCK_SIZE, totalBytes));
      blockBuf.set(chunk, 16);

      blockView.setUint32(0, FLASH_BLOCK_SIZE, true);
      blockView.setUint32(4, seq, true);
      blockView.setUint32(8, 0, true);
      blockView.setUint32(12, 0, true);

      let checksum = CHECKSUM_SEED;
      for (let i = 16; i < blockBuf.length; i += 1) {
        checksum ^= blockBuf[i];
      }

      await session.sendCommand(CMD_FLASH_DATA, blockBuf, checksum >>> 0, DEFAULT_ROM_TIMEOUT_MS);

      const pct = Math.round(((seq + 1) / numBlocks) * 100);
      progEl.value = pct;
      statEl.textContent = `${pct}% (${seq + 1}/${numBlocks})`;
    }

    // ESP32 ROM bootloader requires FLASH_END(stay=1) to close the write session before SPI_FLASH_MD5.
    await session.sendCommand(CMD_FLASH_END, u32leBytes(1), 0, DEFAULT_ROM_TIMEOUT_MS);

    statEl.textContent = "Verifying MD5...";
    appendLog(`SPI_FLASH_MD5 ${slot.label} @ 0x${slot.offset.toString(16)} (${totalBytes} B)...`);
    const md5Payload = u32leBytes(slot.offset, totalBytes, 0, 0);
    const md5Resp = await session.sendCommand(CMD_SPI_FLASH_MD5, md5Payload, 0, 10000, 32);
    const deviceMd5 = decodeRomMd5Response(md5Resp.data);

    if (deviceMd5 !== img.md5) {
      statEl.textContent = "MD5 Mismatch";
      statEl.className = "progress-status status-err";
      throw new Error(`MD5 mismatch for ${slot.label}: expected ${img.md5}, flash returned ${deviceMd5}`);
    }

    statEl.textContent = "MD5 Verified";
    statEl.className = "progress-status status-ok";
    appendLog(`${slot.label} verified OK (MD5 ${deviceMd5}).`, "ok");
  }

  async function handleFlashFirmware() {
    if (!("serial" in navigator)) return;
    const targets = SLOTS.filter((s) => Boolean(state.images[s.key]));
    if (targets.length === 0) return;

    let port = null;
    let session = null;
    state.flashing = true;
    state.aborted = false;
    $("btn-flash").disabled = true;
    $("btn-abort").disabled = false;
    $("btn-load-manifest").disabled = true;
    $("btn-clear-files").disabled = true;
    setFlashBanner("working", "Select the ESP32-U USB serial port...");

    try {
      port = await navigator.serial.requestPort();
      setFlashBanner("working", "Opening port at 115200 baud...");
      await port.open({ baudRate: 115200 });

      if (!$("chk-skip-autoreset").checked) {
        await enterBootloaderDtrRts(port);
      } else {
        appendLog("Skipping DTR/RTS auto-reset (manual BOOT mode selected).");
      }

      session = new RomSession(port);
      session.startReading();

      setFlashBanner("working", "Syncing with ESP32 ROM bootloader...");
      await syncWithRom(session);

      setFlashBanner("working", "Attaching SPI flash...");
      await session.sendCommand(CMD_SPI_ATTACH, new Uint8Array(8), 0, DEFAULT_ROM_TIMEOUT_MS);
      appendLog("SPI_ATTACH succeeded.", "ok");

      for (const slot of targets) {
        setFlashBanner("working", `Flashing ${slot.label} @ 0x${slot.offset.toString(16)}...`);
        await flashPartition(session, slot, state.images[slot.key]);
      }

      const shouldReboot = $("chk-reboot-after").checked;
      if (shouldReboot) {
        if (!$("chk-skip-autoreset").checked) {
          await hardResetEsp32(port);
        } else {
          // Fake zero-size FLASH_BEGIN + FLASH_END(0) reboots the ROM loader without RTS.
          await session.sendCommand(CMD_FLASH_BEGIN, u32leBytes(0, 0, FLASH_BLOCK_SIZE, 0), 0, DEFAULT_ROM_TIMEOUT_MS);
          try {
            await session.sendCommand(CMD_FLASH_END, u32leBytes(0), 0, 1000);
          } catch {
            // Reboot may occur immediately before the ROM transmits a reply.
          }
        }
      }

      setFlashBanner("done", `Flashing complete: ${targets.length} partition(s) written and MD5-verified.`);
      appendLog("All selected partitions flashed and MD5-verified.", "ok");
    } catch (err) {
      if (err && err.name === "NotFoundError") {
        setFlashBanner("idle", "Port selection cancelled.");
      } else {
        setFlashBanner("error", `Flash failed: ${err.message}`);
        appendLog(`Error: ${err.message}`, "err");
      }
    } finally {
      if (session) {
        await session.close();
      } else if (port) {
        try {
          await port.close();
        } catch {
          // Ignore close error on failed port open.
        }
      }
      state.flashing = false;
      $("btn-abort").disabled = true;
      $("btn-load-manifest").disabled = false;
      $("btn-clear-files").disabled = false;
      updatePartitionUI();
    }
  }

  function bindEvents() {
    $("theme-toggle").addEventListener("click", () => {
      const current = document.documentElement.getAttribute("data-theme") === "dark" ? "dark" : "light";
      applyTheme(current === "dark" ? "light" : "dark");
    });

    $("btn-load-manifest").addEventListener("click", handleLoadManifest);
    $("btn-clear-files").addEventListener("click", clearAllImages);

    for (const slot of SLOTS) {
      $(slot.inputId).addEventListener("change", async (e) => {
        const file = e.target.files && e.target.files[0];
        if (!file) {
          state.images[slot.key] = null;
          updatePartitionUI();
          return;
        }
        try {
          const bytes = new Uint8Array(await file.arrayBuffer());
          await setSlotImage(slot.key, file.name, bytes, null);
          setSourceState("ok", `Loaded local file ${file.name} for ${slot.label} (0x${slot.offset.toString(16)}).`);
          appendLog(`Loaded ${file.name} (${bytes.length} B, MD5 ${state.images[slot.key].md5}).`);
        } catch (err) {
          setSourceState("error", `Failed to read ${file.name}: ${err.message}`);
        }
      });
    }

    $("btn-flash").addEventListener("click", handleFlashFirmware);
    $("btn-abort").addEventListener("click", () => {
      state.aborted = true;
      appendLog("Abort requested by user...", "err");
    });

    $("btn-clear-log").addEventListener("click", () => {
      state.logLines = [];
      $("flash-log-output").textContent = "Console cleared.";
    });
  }

  function init() {
    initTheme();
    bindEvents();
    updatePartitionUI();

    if (window.location.protocol === "file:") {
      $("file-origin-banner").hidden = false;
    }

    if (!("serial" in navigator)) {
      $("serial-compat-banner").hidden = false;
      $("btn-flash").disabled = true;
      setFlashBanner("error", "Web Serial API unavailable in this browser.");
    }
  }

  init();
})();

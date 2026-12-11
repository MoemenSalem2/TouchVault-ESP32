import assert from "node:assert/strict";
import { createHash } from "node:crypto";
import fs from "node:fs";
import path from "node:path";
import { fileURLToPath } from "node:url";
import vm from "node:vm";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT = path.resolve(__dirname, "..");

function createMockDom() {
  const elements = new Map();

  function makeElement(id) {
    const attrs = new Map();
    const listeners = new Map();
    const classes = new Set();
    const children = [];
    return {
      id,
      value: "",
      checked: false,
      disabled: false,
      hidden: false,
      type: "text",
      textContent: "",
      scrollTop: 0,
      scrollHeight: 0,
      open: false,
      children,
      get className() {
        return [...classes].join(" ");
      },
      set className(val) {
        classes.clear();
        for (const c of String(val).split(/\s+/).filter(Boolean)) {
          classes.add(c);
        }
      },
      classList: {
        add(...names) {
          for (const n of names) classes.add(n);
        },
        remove(...names) {
          for (const n of names) classes.delete(n);
        },
      },
      setAttribute(k, v) {
        attrs.set(k, String(v));
      },
      getAttribute(k) {
        return attrs.has(k) ? attrs.get(k) : null;
      },
      removeAttribute(k) {
        attrs.delete(k);
      },
      addEventListener(type, fn) {
        if (!listeners.has(type)) listeners.set(type, []);
        listeners.get(type).push(fn);
      },
      removeEventListener(type, fn) {
        const list = listeners.get(type);
        if (!list) return;
        const idx = list.indexOf(fn);
        if (idx !== -1) list.splice(idx, 1);
      },
      async dispatch(type, event = {}) {
        const list = listeners.get(type) || [];
        for (const fn of [...list]) {
          await fn({ target: this, preventDefault() {}, ...event });
        }
      },
      appendChild(child) {
        if (child && Array.isArray(child.children)) {
          children.push(...child.children);
        } else if (child) {
          children.push(child);
        }
      },
      focus() {},
      showModal() {
        this.open = true;
      },
      close() {
        this.open = false;
      },
    };
  }

  const doc = {
    documentElement: makeElement("html"),
    activeElement: null,
    getElementById(id) {
      if (!elements.has(id)) {
        elements.set(id, makeElement(id));
      }
      return elements.get(id);
    },
    createElement(tag) {
      return makeElement(tag);
    },
    createDocumentFragment() {
      const fragChildren = [];
      return {
        children: fragChildren,
        appendChild(child) {
          fragChildren.push(child);
        },
      };
    },
  };

  return { doc, getEl: (id) => doc.getElementById(id) };
}

function slipDecode(frameWithDelims) {
  const out = [];
  let esc = false;
  for (let i = 0; i < frameWithDelims.length; i += 1) {
    const b = frameWithDelims[i];
    if (b === 0xc0) continue;
    if (esc) {
      if (b === 0xdc) out.push(0xc0);
      else if (b === 0xdd) out.push(0xdb);
      else out.push(b);
      esc = false;
    } else if (b === 0xdb) {
      esc = true;
    } else {
      out.push(b);
    }
  }
  return new Uint8Array(out);
}

function slipEncode(payload) {
  const out = [0xc0];
  for (let i = 0; i < payload.length; i += 1) {
    const b = payload[i];
    if (b === 0xc0) out.push(0xdb, 0xdc);
    else if (b === 0xdb) out.push(0xdb, 0xdd);
    else out.push(b);
  }
  out.push(0xc0);
  return new Uint8Array(out);
}

function buildRomReply(opcode, dataBytes) {
  const frame = new Uint8Array(8 + dataBytes.length);
  const view = new DataView(frame.buffer);
  frame[0] = 0x01;
  frame[1] = opcode & 0xff;
  view.setUint16(2, dataBytes.length, true);
  view.setUint32(4, 0, true);
  frame.set(dataBytes, 8);
  return slipEncode(frame);
}

function createMockStreamPort(onWrite) {
  const rxChunks = [];
  const rxWaiters = [];
  let closed = false;

  function pushRx(bytes) {
    if (closed) return;
    if (rxWaiters.length > 0) {
      rxWaiters.shift()({ value: bytes, done: false });
    } else {
      rxChunks.push(bytes);
    }
  }

  function closeRx() {
    closed = true;
    while (rxWaiters.length > 0) {
      rxWaiters.shift()({ value: undefined, done: true });
    }
  }

  const port = {
    async open() {
      closed = false;
    },
    async close() {
      closeRx();
    },
    async setSignals() {},
    readable: {
      getReader() {
        return {
          async read() {
            if (rxChunks.length > 0) {
              return { value: rxChunks.shift(), done: false };
            }
            if (closed) {
              return { value: undefined, done: true };
            }
            return new Promise((resolve) => rxWaiters.push(resolve));
          },
          async cancel() {
            closeRx();
          },
          releaseLock() {},
        };
      },
    },
    writable: {
      getWriter() {
        return {
          async write(chunk) {
            await onWrite(chunk, pushRx);
          },
          releaseLock() {},
        };
      },
    },
  };

  return port;
}

async function runFlasherCase(md5TrailerBytes) {
  const { doc, getEl } = createMockDom();
  const payload = Uint8Array.from({ length: 128 }, (_, i) => (i * 13 + 7) & 0xff);
  const expectedMd5Ascii = createHash("md5").update(payload).digest("hex");
  const md5Bytes = new TextEncoder().encode(expectedMd5Ascii);

  const opcodes = [];
  const port = createMockStreamPort((chunk, pushRx) => {
    const pkt = slipDecode(chunk);
    const opcode = pkt[1];
    opcodes.push(opcode);
    if (opcode === 0x13) {
      const replyData = new Uint8Array(36);
      replyData.set(md5Bytes, 0);
      replyData.set(md5TrailerBytes, 32);
      queueMicrotask(() => pushRx(buildRomReply(opcode, replyData)));
    } else {
      queueMicrotask(() => pushRx(buildRomReply(opcode, new Uint8Array([0, 0, 0, 0]))));
    }
  });

  const sandbox = {
    window: {
      location: { protocol: "http:", href: "http://localhost/web/flasher/index.html" },
      localStorage: { getItem: () => null, setItem() {} },
      matchMedia: () => ({ matches: false }),
      crypto: {
        subtle: {
          digest: async (alg, data) => {
            assert.equal(alg, "SHA-256");
            return createHash("sha256").update(Buffer.from(data)).digest().buffer;
          },
        },
      },
    },
    document: doc,
    navigator: {
      serial: {
        requestPort: async () => port,
        addEventListener() {},
      },
    },
    fetch: async () => {
      throw new Error("unexpected fetch");
    },
    URL,
    TextEncoder,
    TextDecoder,
    Uint8Array,
    Uint32Array,
    DataView,
    Date,
    Math,
    Promise,
    Error,
    setTimeout,
    clearTimeout,
  };

  const code = fs.readFileSync(path.join(ROOT, "web", "flasher", "flasher.js"), "utf8");
  vm.runInNewContext(code, sandbox, { filename: "flasher.js" });

  await getEl("file-bootloader").dispatch("change", {
    target: {
      files: [
        {
          name: "bootloader.bin",
          arrayBuffer: async () => payload.buffer.slice(0),
        },
      ],
    },
  });
  await getEl("btn-flash").dispatch("click");

  return {
    bannerState: getEl("flash-status-rail").getAttribute("data-state"),
    bannerText: getEl("flash-state-text").textContent,
    flashLog: getEl("flash-log-output").children.map((c) => c.textContent).join("\n"),
    expectedMd5: expectedMd5Ascii,
    opcodes,
  };
}

async function runConfiguratorConnectCase(responsesByCmd) {
  const { doc, getEl } = createMockDom();
  const encoder = new TextEncoder();
  const decoder = new TextDecoder();
  let rxLineBuf = "";

  const port = createMockStreamPort((chunk, pushRx) => {
    rxLineBuf += decoder.decode(chunk, { stream: true });
    let nl = rxLineBuf.indexOf("\n");
    while (nl !== -1) {
      const line = rxLineBuf.slice(0, nl).trim();
      rxLineBuf = rxLineBuf.slice(nl + 1);
      const cmd = line.split(" ")[0];
      const reply = responsesByCmd[cmd];
      if (reply) {
        queueMicrotask(() => pushRx(encoder.encode(`${JSON.stringify(reply)}\n`)));
      }
      nl = rxLineBuf.indexOf("\n");
    }
  });

  const sandbox = {
    window: {
      location: { protocol: "http:", href: "http://localhost/web/configurator/index.html" },
      localStorage: { getItem: () => null, setItem() {} },
      matchMedia: () => ({ matches: false }),
    },
    document: doc,
    navigator: {
      serial: {
        requestPort: async () => port,
        addEventListener() {},
      },
    },
    TextEncoder,
    TextDecoder,
    Uint8Array,
    Date,
    Promise,
    Error,
    setTimeout,
    clearTimeout,
    setInterval,
    clearInterval,
  };

  const code = fs.readFileSync(path.join(ROOT, "web", "configurator", "app.js"), "utf8");
  vm.runInNewContext(code, sandbox, { filename: "app.js" });

  await getEl("btn-connect").dispatch("click");
  const result = {
    bannerState: getEl("conn-status-rail").getAttribute("data-state"),
    bannerText: getEl("conn-state-text").textContent,
    vaultFeedbackTone: getEl("vault-feedback").getAttribute("data-tone"),
    vaultFeedbackText: getEl("vault-feedback").textContent,
  };
  if (getEl("btn-connect").textContent === "Disconnect") {
    await getEl("btn-connect").dispatch("click");
  }
  await port.close();
  return result;
}

async function main() {
  // Regression 1a: valid 36-byte SPI_FLASH_MD5 reply (32 ASCII hex + [0,0,0,0] trailer) passes.
  const okFlash = await runFlasherCase([0x00, 0x00, 0x00, 0x00]);
  assert.equal(okFlash.bannerState, "done", `expected done, got ${okFlash.bannerState}: ${okFlash.bannerText}`);
  assert.match(okFlash.bannerText, /MD5-verified/);
  assert.ok(okFlash.flashLog.includes(`verified OK (MD5 ${okFlash.expectedMd5})`));
  const endIdx = okFlash.opcodes.indexOf(0x04);
  const md5Idx = okFlash.opcodes.indexOf(0x13);
  assert.ok(endIdx !== -1 && md5Idx !== -1 && endIdx < md5Idx, "FLASH_END (0x04) must precede SPI_FLASH_MD5 (0x13)");

  // Regression 1b: non-zero status byte in 4-byte trailer must reject rather than be masked by trailing 0x00 bytes.
  const badFlash = await runFlasherCase([0x01, 0x05, 0x00, 0x00]);
  assert.equal(badFlash.bannerState, "error");
  assert.match(badFlash.bannerText, /ROM command 0x13 error \(status=1, code=0x5\)/);
  assert.ok(!badFlash.flashLog.includes("verified OK"));

  // Regression 2a: PING/STATUS/GET_CONFIG failure on connectSerial preserves error banner.
  const failedStatus = await runConfiguratorConnectCase({
    PING: { ok: true, cmd: "PING", version: "1.0.0" },
    STATUS: { ok: false, cmd: "STATUS", err: "state_err", msg: "Simulated status failure" },
  });
  assert.equal(failedStatus.bannerState, "error");
  assert.match(failedStatus.bannerText, /^Refresh error: Simulated status failure/);
  assert.doesNotMatch(failedStatus.bannerText, /Connected to TouchVault/);

  const failedPing = await runConfiguratorConnectCase({
    PING: { ok: false, cmd: "PING", err: "not_ready", msg: "Device booting" },
  });
  assert.equal(failedPing.bannerState, "error");
  assert.match(failedPing.bannerText, /^Refresh error: Device booting/);
  assert.doesNotMatch(failedPing.bannerText, /Connected to TouchVault/);
  assert.equal(failedPing.vaultFeedbackTone, "error");
  assert.match(failedPing.vaultFeedbackText, /ROM Flasher/);

  const failedCfg = await runConfiguratorConnectCase({
    PING: { ok: true, cmd: "PING", version: "1.0.0" },
    STATUS: {
      ok: true,
      cmd: "STATUS",
      vault_init: false,
      vault_unlocked: false,
      os: "windows",
      ble_hid_conn: false,
      ble_hid_enc: false,
      ble_prox_conn: false,
      prox_state: "disconnected",
      rssi: -127,
      touch_raw: 1000,
      touch_baseline: 1000,
      touch_pressed: false,
      presence_active: false,
      macro_count: 0,
      lock_count: 0,
    },
    GET_CONFIG: { ok: false, cmd: "GET_CONFIG", err: "corrupt_cfg", msg: "CRC mismatch" },
  });
  assert.equal(failedCfg.bannerState, "error");
  assert.match(failedCfg.bannerText, /^Refresh error: CRC mismatch/);
  assert.doesNotMatch(failedCfg.bannerText, /Connected to TouchVault/);

  // Control check: healthy PING + STATUS + GET_CONFIG sets connected banner.
  const okConn = await runConfiguratorConnectCase({
    PING: { ok: true, cmd: "PING", version: "1.0.0" },
    STATUS: {
      ok: true,
      cmd: "STATUS",
      vault_init: false,
      vault_unlocked: false,
      os: "windows",
      ble_hid_conn: false,
      ble_hid_enc: false,
      ble_prox_conn: false,
      prox_state: "disconnected",
      rssi: -127,
      touch_raw: 1000,
      touch_baseline: 1000,
      touch_pressed: false,
      presence_active: false,
      macro_count: 0,
      lock_count: 0,
    },
    GET_CONFIG: {
      ok: true,
      cmd: "GET_CONFIG",
      vault_init: false,
      vault_unlocked: false,
      os: "windows",
      prox: {},
      touch: {},
      prox_peer: { set: false, addr_type: 0, addr: "00:00:00:00:00:00" },
    },
  });
  assert.equal(okConn.bannerState, "connected");
  assert.match(okConn.bannerText, /^Connected to TouchVault/);

  console.log("web_flasher_and_configurator_regression: passed=6 failed=0");
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});

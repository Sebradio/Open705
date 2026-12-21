/* Open705 by F4JGF — Web Serial USB Flasher, SD Manager & Live TETRA Monitor
 * Speaks Open705's native USB CDC protocol (VID 1209 / PID 0001):
 *   echo, log off, info, ls, rm, put NAME SIZE CRC DATE TIME, shot, restart, run, fm, voc tetra.
 */
(() => {
  "use strict";

  const GH_REPO = "Sebradio/Open705";
  const USB_VID = 0x1209;
  const USB_PID = 0x0001;
  const PROMPT = "ic705> ";
  const PROMPT_BYTES = new TextEncoder().encode(PROMPT);
  const READY_BYTES = new TextEncoder().encode("ready\r\n");
  const CRLF_BYTES = new TextEncoder().encode("\r\n");

  const PROTECTED_FILES = new Set(["APP.BIN", "BOOT.BIN", "DSPPROG.BIN", "FPGA.BIN"]);

  const FILE_ROLES = {
    "APP.BIN": "Firmware ARM Open705",
    "DSPPROG.BIN": "Programme DSP SHARC",
    "BOOT.BIN": "Chargeur SD (boot)",
    "FPGA.BIN": "Bitstream FPGA Icom",
    "FPGATEST.BIN": "Bitstream FPGA Open705",
    "MEMORY.BIN": "Mémoires & Zones",
    "CALLLOG.BIN": "Historique appels DV",
    "IDS.BIN": "Base d'identifiants DMR/Ham",
    "WIFI.TXT": "Configuration Wi-Fi",
    "DVGW.TXT": "Passerelles MMDVM / Pi-Star",
    "MAP.BIN": "Carte hors-ligne APRS/MeshCore (OSM)",
    "MESHCORE.CFG": "Configuration MeshCore Wi-Fi (Heltec V3)",
    "MCLOG.TXT": "Journal des 20 derniers messages MeshCore",
    "SETTINGS.BIN": "Réglages sauvegardés",
    "SETTINGS.BAK": "Sauvegarde réglages",
    "TETRAIDS.BIN": "Base d'IDs TETRA",
    "LAYOUT.JSN": "Mise en page écran",
  };

  /* ---- CRC-32 (IEEE 802.3, identical to zlib.crc32 & Open705 lib.c) ---- */
  const CRC_TABLE = (() => {
    const t = new Uint32Array(256);
    for (let i = 0; i < 256; i++) {
      let c = i;
      for (let k = 0; k < 8; k++) c = (c & 1) ? (0xedb88320 ^ (c >>> 1)) : (c >>> 1);
      t[i] = c >>> 0;
    }
    return t;
  })();

  function crc32(bytes) {
    let c = 0xffffffff;
    for (let i = 0; i < bytes.length; i++) {
      c = CRC_TABLE[(c ^ bytes[i]) & 0xff] ^ (c >>> 8);
    }
    return (c ^ 0xffffffff) >>> 0;
  }

  function hex8(n) {
    return (n >>> 0).toString(16).padStart(8, "0");
  }

  /* FAT 8.3 validator matching src/remote/transfer.c good_name() */
  function isValid83(name) {
    if (!name || name.length > 12) return false;
    let base = 0;
    let ext = -1;
    for (let i = 0; i < name.length; i++) {
      const ch = name[i];
      if (ch === "." && ext < 0) {
        ext = 0;
        continue;
      }
      if (!/^[A-Za-z0-9_-]$/.test(ch)) return false;
      if (ext < 0) base++;
      else ext++;
    }
    return base >= 1 && base <= 8 && ext <= 3 && ext !== 0;
  }

  function sanitize83(filename) {
    const clean = filename.toUpperCase().replace(/[^A-Z0-9._-]/g, "");
    const dot = clean.lastIndexOf(".");
    if (dot > 0) {
      const b = clean.slice(0, dot).replace(/\./g, "").slice(0, 8);
      const e = clean.slice(dot + 1).replace(/\./g, "").slice(0, 3);
      return e ? `${b}.${e}` : b;
    }
    return clean.replace(/\./g, "").slice(0, 8);
  }

  function dosDateTime(mtimeMs) {
    const d = new Date(mtimeMs || Date.now());
    const yr = Math.max(0, d.getFullYear() - 1980);
    const date = (yr << 9) | ((d.getMonth() + 1) << 5) | d.getDate();
    const time = (d.getHours() << 11) | (d.getMinutes() << 5) | (d.getSeconds() >> 1);
    return { date: date.toString(16), time: time.toString(16) };
  }

  function fmtSize(n) {
    if (n >= 1048576) return `${(n / 1048576).toFixed(2)} Mo`;
    if (n >= 1024) return `${(n / 1024).toFixed(1)} Ko`;
    return `${n} o`;
  }

  function roleOf(name) {
    return FILE_ROLES[name.toUpperCase()] || "Fichier SD";
  }

  function indexOfBytes(hay, needle, from = 0) {
    const end = hay.length - needle.length;
    outer: for (let i = from; i <= end; i++) {
      for (let j = 0; j < needle.length; j++) {
        if (hay[i + j] !== needle[j]) continue outer;
      }
      return i;
    }
    return -1;
  }

  function concatBytes(a, b) {
    const out = new Uint8Array(a.length + b.length);
    out.set(a, 0);
    out.set(b, a.length);
    return out;
  }

  /* ---- Web Serial transport for Open705 ---- */
  class Open705Serial {
    constructor(onDisconnect, onLog) {
      this.onDisconnect = onDisconnect;
      this.onLog = onLog;
      this.port = null;
      this.reader = null;
      this.writer = null;
      this.buf = new Uint8Array(0);
      this.waiter = null;
      this.connected = false;
      this.closing = false;
      this.queue = Promise.resolve();
      this.enc = new TextEncoder();
      this.dec = new TextDecoder("utf-8", { fatal: false });
    }

    async connect(showAllPorts = false) {
      const opts = showAllPorts ? {} : { filters: [{ usbVendorId: USB_VID, usbProductId: USB_PID }] };
      this.port = await navigator.serial.requestPort(opts);
      await this.port.open({ baudRate: 115200, bufferSize: 65536 });
      try {
        await this.port.setSignals({ dataTerminalReady: true, requestToSend: true });
      } catch (_) { /* optional on some hosts */ }

      this.buf = new Uint8Array(0);
      this.closing = false;
      this.writer = this.port.writable.getWriter();
      this.reader = this.port.readable.getReader();
      this._readLoop();
      await this.sync();
      this.connected = true;
    }

    async disconnect() {
      this.closing = true;
      this.connected = false;
      this._wakeWaiter(new Error("Déconnecté"));
      try { if (this.reader) await this.reader.cancel(); } catch (_) {}
      try { if (this.reader) this.reader.releaseLock(); } catch (_) {}
      try { if (this.writer) this.writer.releaseLock(); } catch (_) {}
      try { if (this.port) await this.port.close(); } catch (_) {}
      this.reader = null;
      this.writer = null;
      this.port = null;
    }

    async _readLoop() {
      try {
        while (!this.closing && this.reader) {
          const { value, done } = await this.reader.read();
          if (done) break;
          if (value && value.length) {
            this.buf = concatBytes(this.buf, value);
            this._wakeWaiter();
          }
        }
      } catch (err) {
        if (!this.closing) this.onLog(`[USB] Liaison interrompue : ${err.message}`);
      } finally {
        const wasConnected = this.connected;
        this.connected = false;
        this._wakeWaiter(new Error("Port USB fermé"));
        if (!this.closing && wasConnected) {
          this.onDisconnect();
        }
      }
    }

    _wakeWaiter(err = null) {
      if (!this.waiter) return;
      const w = this.waiter;
      this.waiter = null;
      if (err) w.reject(err);
      else w.resolve();
    }

    _waitChunk(deadlineMs) {
      const left = deadlineMs - Date.now();
      if (left <= 0) return Promise.reject(new Error("Délai d'attente dépassé"));
      return new Promise((resolve, reject) => {
        const timer = setTimeout(() => {
          if (this.waiter && this.waiter.reject === reject) this.waiter = null;
          reject(new Error("Délai d'attente dépassé"));
        }, left);
        this.waiter = {
          resolve: () => { clearTimeout(timer); resolve(); },
          reject: (e) => { clearTimeout(timer); reject(e); },
        };
      });
    }

    async writeBytes(bytes) {
      if (!this.writer) throw new Error("Non connecté");
      await this.writer.write(bytes);
    }

    async writeText(str) {
      await this.writeBytes(this.enc.encode(str));
    }

    async readUntil(marks, timeoutMs = 8000) {
      const deadline = Date.now() + timeoutMs;
      while (true) {
        for (const m of marks) {
          const idx = indexOfBytes(this.buf, m);
          if (idx >= 0) {
            const cut = idx + m.length;
            const out = this.buf.slice(0, cut);
            this.buf = this.buf.slice(cut);
            return { data: out, mark: m };
          }
        }
        await this._waitChunk(deadline);
      }
    }

    async readExact(count, timeoutMs = 25000, onProgress = null) {
      const deadline = Date.now() + timeoutMs;
      while (this.buf.length < count) {
        if (onProgress) onProgress(this.buf.length, count);
        await this._waitChunk(deadline);
      }
      if (onProgress) onProgress(count, count);
      const out = this.buf.slice(0, count);
      this.buf = this.buf.slice(count);
      return out;
    }

    async drainQuiet(quietMs = 450, maxMs = 4000) {
      const maxEnd = Date.now() + maxMs;
      while (Date.now() < maxEnd) {
        const before = this.buf.length;
        try {
          await this._waitChunk(Math.min(maxEnd, Date.now() + quietMs));
        } catch (_) {
          break;
        }
        if (this.buf.length === before) break;
      }
      this.buf = new Uint8Array(0);
    }

    async sync() {
      await this.drainQuiet(350, 2500);
      const mk1 = `SYNC${Math.floor(Math.random() * 0xffffffff).toString(16).padStart(8, "0").toUpperCase()}`;
      await this.writeText(`\x15echo ${mk1}\r`);
      await this.readUntil([this.enc.encode(`\n${mk1}\r\n`)], 15000);
      await this.readUntil([PROMPT_BYTES], 5000);

      await this.writeText("log off\r");
      const mk2 = `SYNC${Math.floor(Math.random() * 0xffffffff).toString(16).padStart(8, "0").toUpperCase()}`;
      await this.writeText(`echo ${mk2}\r`);
      await this.readUntil([this.enc.encode(`\n${mk2}\r\n`)], 5000);
      await this.readUntil([PROMPT_BYTES], 5000);
    }

    enqueue(fn) {
      const run = this.queue.then(fn, fn);
      this.queue = run.catch(() => {});
      return run;
    }

    command(line, timeoutMs = 6000) {
      return this.enqueue(async () => {
        if (!this.connected) throw new Error("IC-705 non connecté");
        this.buf = new Uint8Array(0);
        await this.writeText(`${line}\r`);
        const { data } = await this.readUntil([PROMPT_BYTES], timeoutMs);
        const text = this.dec.decode(data).replace(/\r/g, "");
        const noPrompt = text.endsWith(PROMPT) ? text.slice(0, -PROMPT.length) : text;
        const nl = noPrompt.indexOf("\n");
        return nl >= 0 ? noPrompt.slice(nl + 1) : noPrompt;
      });
    }

    putFile(name, bytes, mtimeMs, onProgress) {
      return this.enqueue(async () => {
        if (!this.connected) throw new Error("IC-705 non connecté");
        const upName = name.toUpperCase();
        if (!isValid83(upName)) throw new Error(`Nom 8.3 invalide : ${upName}`);
        const sum = hex8(crc32(bytes));
        const { date, time } = dosDateTime(mtimeMs);

        this.buf = new Uint8Array(0);
        await this.writeText(`put ${upName} ${bytes.length} ${sum} ${date} ${time}\r`);
        const ready = await this.readUntil([READY_BYTES, PROMPT_BYTES], 8000);
        if (ready.mark !== READY_BYTES) {
          const msg = this.dec.decode(ready.data).replace(/\r/g, "").replace(PROMPT, "").trim();
          throw new Error(msg.split("\n").pop() || "Transfert refusé par la radio");
        }

        const t0 = performance.now();
        const CHUNK = 4096;
        for (let off = 0; off < bytes.length; off += CHUNK) {
          const slice = bytes.subarray(off, Math.min(off + CHUNK, bytes.length));
          await this.writeBytes(slice);
          if (onProgress) onProgress(Math.min(off + slice.length, bytes.length), bytes.length, t0);
        }

        const timeoutMs = 30000 + Math.ceil((bytes.length / 20000) * 1000);
        const resp = await this.readUntil([PROMPT_BYTES], timeoutMs);
        const out = this.dec.decode(resp.data).replace(/\r/g, "").replace(PROMPT, "").trim();
        if (!out.startsWith("ok ")) {
          throw new Error(out || "Échec d'écriture sur la carte SD");
        }
        const elapsed = ((performance.now() - t0) / 1000).toFixed(1);
        return { message: out, elapsed };
      });
    }

    getFile(name, onProgress) {
      return this.enqueue(async () => {
        if (!this.connected) throw new Error("IC-705 non connecté");
        const upName = name.toUpperCase();
        if (!isValid83(upName)) throw new Error(`Nom 8.3 invalide : ${upName}`);
        this.buf = new Uint8Array(0);
        await this.writeText(`get ${upName}\r`);
        await this.readUntil([CRLF_BYTES], 4000); // echo
        const hdr = await this.readUntil([CRLF_BYTES, PROMPT_BYTES], 6000);
        const line = this.dec.decode(hdr.data).replace(/\r/g, "").replace(PROMPT, "").trim();
        const parts = line.split(/\s+/);
        if (parts.length !== 4 || parts[0] !== "get") {
          if (hdr.mark !== PROMPT_BYTES) {
            try { await this.readUntil([PROMPT_BYTES], 2000); } catch (_) {}
          }
          throw new Error(line || `Impossible de lire ${upName}`);
        }
        const size = parseInt(parts[2], 10);
        const wantCrc = parts[3].toLowerCase().padStart(8, "0");
        const raw = size > 0 ? await this.readExact(size, 30000, onProgress) : new Uint8Array(0);
        await this.readUntil([PROMPT_BYTES], 5000);
        const gotCrc = hex8(crc32(raw));
        if (gotCrc !== wantCrc) {
          throw new Error(`CRC-32 invalide pour ${upName} (${gotCrc} != ${wantCrc})`);
        }
        return raw;
      });
    }

    captureShot(onProgress) {
      return this.enqueue(async () => {
        if (!this.connected) throw new Error("IC-705 non connecté");
        this.buf = new Uint8Array(0);
        await this.writeText("shot\r");
        await this.readUntil([CRLF_BYTES], 4000); // echo
        const hdr = await this.readUntil([CRLF_BYTES, PROMPT_BYTES], 5000);
        const line = this.dec.decode(hdr.data).trim();
        const parts = line.split(/\s+/);
        if (parts.length !== 5 || parts[0] !== "shot" || parts[3] !== "RGB565") {
          throw new Error(`Réponse shot inattendue : ${line}`);
        }
        const w = parseInt(parts[1], 10);
        const h = parseInt(parts[2], 10);
        const n = parseInt(parts[4], 10);
        const raw = await this.readExact(n, 30000, onProgress);
        await this.readUntil([PROMPT_BYTES], 5000);
        return { w, h, raw };
      });
    }

    sendRestart(cmd = "restart") {
      return this.enqueue(async () => {
        if (!this.connected) throw new Error("IC-705 non connecté");
        this.buf = new Uint8Array(0);
        await this.writeText(`${cmd}\r`);
        try {
          const { data } = await this.readUntil([PROMPT_BYTES], 1800);
          const text = this.dec.decode(data).replace(/\r/g, "").replace(PROMPT, "").trim();
          const lines = text.split("\n").slice(1).join(" ").trim();
          if (lines.includes("error:")) throw new Error(lines);
        } catch (err) {
          if (err.message && err.message.includes("error:")) throw err;
          /* Expected: USB port disconnects on reboot */
        }
      });
    }
  }

  /* ---- DOM elements ---- */
  const $ = (id) => document.getElementById(id);
  const elConnect = $("btn-connect");
  const elConnectAny = $("btn-connect-any");
  const elDisconnect = $("btn-disconnect");
  const elConnBadge = $("conn-badge");
  const elConnMeta = $("conn-meta");
  const elRestart = $("btn-restart");
  const elRun = $("btn-run");
  const elRelSelect = $("rel-select");
  const elRelNotes = $("rel-notes");
  const elRelAssets = $("rel-assets");
  const elFlashRel = $("btn-flash-release");
  const elRelRefresh = $("btn-rel-refresh");
  const elDropzone = $("dropzone");
  const elFileInput = $("file-input");
  const elLocalQueue = $("local-queue");
  const elFlashLocal = $("btn-flash-local");
  const elLocalClear = $("btn-local-clear");
  const elProgressCard = $("progress-card");
  const elProgressTitle = $("progress-title");
  const elProgressStats = $("progress-stats");
  const elProgressBar = $("progress-bar");
  const elProgressLog = $("progress-log");
  const elSdTbody = $("sd-tbody");
  const elBtnLs = $("btn-ls");
  const elTermOut = $("terminal-out");
  const elTermIn = $("terminal-in");
  const elTermSend = $("btn-term-send");
  const elTermForm = $("terminal-form");
  const elTuneMhz = $("tune-mhz");
  const elTuneMode = $("tune-mode");
  const elBtnTune = $("btn-tune");
  const elBtnTetraPoll = $("btn-tetra-poll");
  const elChkTetraPoll = $("chk-tetra-poll");
  const elBtnFollow = $("btn-tetra-follow");
  const elBtnDmo = $("btn-tetra-dmo");
  const elBtnTetraReset = $("btn-tetra-reset");
  const elBtnShot = $("btn-shot");
  const elBtnShotSave = $("btn-shot-save");
  const elCanvas = $("lcd-canvas");
  const elLcdPlaceholder = $("lcd-placeholder");

  let releases = [];
  let localFiles = []; // { file, name, bytes, crc }
  let termHistory = [];
  let termHistIdx = -1;
  let pollTimer = null;
  let lastTetraState = { followEn: 1, dmoOnly: 0 };

  function appendTerm(text) {
    elTermOut.textContent += text;
    if (elTermOut.textContent.length > 60000) {
      elTermOut.textContent = elTermOut.textContent.slice(-45000);
    }
    elTermOut.scrollTop = elTermOut.scrollHeight;
  }

  const radio = new Open705Serial(
    () => {
      setUiConnected(false, "Déconnecté (port USB fermé)");
      stopTetraPoll();
    },
    (line) => appendTerm(`${line}\n`)
  );

  if (!("serial" in navigator)) {
    $("webserial-warn").hidden = false;
    elConnect.disabled = true;
    elConnectAny.disabled = true;
  }

  /* ---- Tabs ---- */
  document.querySelectorAll(".tab-btn").forEach((btn) => {
    btn.addEventListener("click", () => {
      const target = btn.dataset.tab;
      document.querySelectorAll(".tab-btn").forEach((b) => {
        b.classList.toggle("active", b === btn);
        b.setAttribute("aria-selected", String(b === btn));
      });
      document.querySelectorAll(".tab-panel").forEach((p) => {
        p.classList.toggle("active", p.id === `panel-${target}`);
      });
    });
  });

  function setUiConnected(on, meta = "") {
    elConnect.hidden = on;
    elConnectAny.hidden = on;
    elDisconnect.hidden = !on;
    elConnBadge.textContent = on ? "Connecté" : "Déconnecté";
    elConnBadge.className = `status-pill ${on ? "status-ok" : "status-off"}`;
    if (meta) elConnMeta.textContent = meta;

    const controls = [
      elRestart, elRun, elBtnLs, elTermIn, elTermSend, elBtnTune,
      elBtnTetraPoll, elBtnFollow, elBtnDmo, elBtnTetraReset, elBtnShot,
      $("btn-mem-write"), $("btn-mem-write-list"),
    ];
    controls.forEach((c) => { if (c) c.disabled = !on; });
    document.querySelectorAll(".quick-cmd, .gw-usb").forEach((b) => { b.disabled = !on; });
    updateFlashButtons();
  }

  function updateFlashButtons() {
    const anyRel = !!elRelAssets.querySelector("input[type='checkbox']:checked");
    elFlashRel.disabled = !radio.connected || !anyRel;
    const allLocalValid = localFiles.length > 0 && localFiles.every((f) => isValid83(f.name));
    elFlashLocal.disabled = !radio.connected || !allLocalValid;
  }

  async function doConnect(showAll) {
    elConnBadge.textContent = "Connexion…";
    elConnBadge.className = "status-pill status-warn";
    elConnMeta.textContent = "Synchronisation avec la console ic705>…";
    try {
      await radio.connect(showAll);
      let banner = "Open705";
      let card = "";
      try {
        const info = await radio.command("info", 5000);
        const lines = info.trim().split("\n");
        if (lines[0]) banner = lines[0].trim();
        const cardLine = lines.find((l) => l.startsWith("card:"));
        if (cardLine) card = ` • ${cardLine.trim()}`;
        appendTerm(`[USB] Connecté : ${banner}${card}\n`);
      } catch (_) {}
      setUiConnected(true, `${banner}${card}`);
      await refreshSdList();
      await readMemoriesFromRadio(true);
      await pollTetraOnce();
    } catch (err) {
      await radio.disconnect();
      setUiConnected(false, `Échec connexion : ${err.message}`);
      appendTerm(`[ERREUR] ${err.message}\n`);
    }
  }

  elConnect.addEventListener("click", () => doConnect(false));
  elConnectAny.addEventListener("click", () => doConnect(true));
  elDisconnect.addEventListener("click", async () => {
    stopTetraPoll();
    await radio.disconnect();
    setUiConnected(false, "Déconnecté par l'utilisateur");
    appendTerm("[USB] Déconnecté.\n");
  });

  async function triggerRestart(cmd) {
    try {
      appendTerm(`[USB] Envoi de '${cmd}'…\n`);
      await radio.sendRestart(cmd);
      setUiConnected(false, "Redémarrage en cours — reconnectez dans ~4 s");
    } catch (err) {
      appendTerm(`[ERREUR] ${err.message}\n`);
      alert(`Redémarrage refusé : ${err.message}`);
    }
  }
  elRestart.addEventListener("click", () => triggerRestart("restart"));
  elRun.addEventListener("click", () => triggerRestart("run"));

  /* ---- Progress helper ---- */
  function showProgress(title, pct, stats, logLine) {
    elProgressCard.hidden = false;
    elProgressTitle.textContent = title;
    elProgressBar.style.width = `${Math.max(0, Math.min(100, pct))}%`;
    if (stats !== undefined) elProgressStats.textContent = stats;
    if (logLine !== undefined) elProgressLog.textContent = logLine;
  }

  /* ---- Same-Origin Firmware Manifest Loader (zero CORS!) ---- */
  async function loadReleases() {
    elRelSelect.innerHTML = `<option value="">Chargement des firmwares…</option>`;
    elRelAssets.innerHTML = `<p class="muted">Lecture du manifeste…</p>`;
    releases = [];

    // Same-origin manifest hosted on GitHub Pages (./firmware/manifest.json): zero CORS, instant 1-click USB flash!
    try {
      const mr = await fetch(`./firmware/manifest.json?t=${Date.now()}`, { cache: "no-store" });
      if (mr.ok) {
        const m = await mr.json();
        if (m && Array.isArray(m.files) && m.files.length) {
          releases.push({
            name: `${m.title || m.version} — Flash 1 clic`,
            tag_name: m.version || "latest",
            body: m.notes || "",
            sameOrigin: true,
            assets: m.files.map((f) => ({
              name: f.name,
              size: f.size || 0,
              browser_download_url: f.url,
              updated_at: m.updated || new Date().toISOString(),
              defaultChecked: f.default,
            })),
          });
        }
      }
    } catch (_) { /* ignore when opened via file:// */ }

    if (releases.length === 0) {
      elRelSelect.innerHTML = `<option value="">Aucun firmware en ligne</option>`;
      elRelAssets.innerHTML = `<p class="muted">Utilisez la zone de fichiers locaux à droite pour glisser-déposer vos fichiers.</p>`;
      elRelNotes.hidden = true;
      updateFlashButtons();
      return;
    }

    elRelSelect.innerHTML = releases
      .map((rel, i) => `<option value="${i}">${rel.name || rel.tag_name} (${rel.tag_name})</option>`)
      .join("");
    renderRelease(0);
  }

  function renderRelease(idx) {
    const rel = releases[idx];
    if (!rel) return;
    if (rel.body && rel.body.trim()) {
      elRelNotes.textContent = rel.body.trim();
      elRelNotes.hidden = false;
    } else {
      elRelNotes.hidden = true;
    }
    const assets = (rel.assets || []).filter((a) => isValid83(a.name));
    if (!assets.length) {
      elRelAssets.innerHTML = `<p class="muted">Aucun fichier 8.3 compatible trouvé dans cette release.</p>`;
      updateFlashButtons();
      return;
    }
    elRelAssets.innerHTML = "";
    assets.forEach((a, i) => {
      const up = a.name.toUpperCase();
      const defaultChecked = typeof a.defaultChecked === "boolean"
        ? a.defaultChecked
        : (up === "APP.BIN" || up === "DSPPROG.BIN");
      const row = document.createElement("div");
      row.className = "asset-item";
      row.innerHTML = `
        <label class="asset-left">
          <input type="checkbox" data-asset-idx="${i}" ${defaultChecked ? "checked" : ""}>
          <span class="mono"><strong>${up}</strong></span>
          <span class="role-tag">${roleOf(up)}</span>
        </label>
        <div class="row-inline">
          <span class="mono small muted">${fmtSize(a.size)}</span>
          <a class="link-btn btn-sm" href="${a.browser_download_url}" download="${up}" target="_blank" rel="noopener noreferrer" title="Télécharger ce fichier">DL</a>
        </div>
      `;
      row.querySelector("input").addEventListener("change", updateFlashButtons);
      elRelAssets.appendChild(row);
    });
    updateFlashButtons();
  }

  elRelSelect.addEventListener("change", () => renderRelease(parseInt(elRelSelect.value, 10) || 0));
  elRelRefresh.addEventListener("click", loadReleases);

  elFlashRel.addEventListener("click", async () => {
    const rel = releases[parseInt(elRelSelect.value, 10) || 0];
    if (!rel) return;
    const assets = (rel.assets || []).filter((a) => isValid83(a.name));
    const chosen = [...elRelAssets.querySelectorAll("input:checked")].map((cb) => assets[parseInt(cb.dataset.assetIdx, 10)]);
    if (!chosen.length) return;

    elFlashRel.disabled = true;
    elFlashLocal.disabled = true;
    try {
      for (let i = 0; i < chosen.length; i++) {
        const a = chosen[i];
        const up = a.name.toUpperCase();
        showProgress(`Téléchargement ${up} (${i + 1}/${chosen.length})…`, 0, fmtSize(a.size), a.browser_download_url);
        let resp;
        try {
          resp = await fetch(a.browser_download_url);
          if (!resp.ok) throw new Error(`HTTP ${resp.status}`);
        } catch (fetchErr) {
          throw new Error(
            `Téléchargement bloqué par CORS (${fetchErr.message}). Cliquez sur "DL" à côté de ${up} puis glissez le fichier dans la zone "Fichiers locaux".`
          );
        }
        const bytes = new Uint8Array(await resp.arrayBuffer());
        await sendOneFile(up, bytes, Date.parse(a.updated_at || Date.now()), i + 1, chosen.length);
      }
      showProgress("Transfert terminé avec succès !", 100, "OK", `${chosen.length} fichier(s) vérifié(s) par CRC-32 sur \\IC-705\\.`);
      await refreshSdList();
      if ($("chk-rel-restart").checked) {
        await triggerRestart("restart");
      }
    } catch (err) {
      showProgress("Erreur de transfert", 0, "ERREUR", err.message);
      appendTerm(`[ERREUR] ${err.message}\n`);
    } finally {
      updateFlashButtons();
    }
  });

  /* ---- Local Files Queue ---- */
  async function addLocalFiles(fileList) {
    for (const file of fileList) {
      const bytes = new Uint8Array(await file.arrayBuffer());
      const name = isValid83(file.name) ? file.name.toUpperCase() : sanitize83(file.name);
      localFiles.push({ file, name, bytes, crc: hex8(crc32(bytes)) });
    }
    renderLocalQueue();
  }

  function renderLocalQueue() {
    elLocalQueue.innerHTML = "";
    localFiles.forEach((item, idx) => {
      const valid = isValid83(item.name);
      const row = document.createElement("div");
      row.className = "asset-item";
      row.innerHTML = `
        <div class="asset-left">
          <input type="text" class="asset-name-edit ${valid ? "" : "invalid"}" value="${item.name}" maxlength="12" title="Nom 8.3 dans \\IC-705\\">
          <span class="role-tag">${roleOf(item.name)}</span>
          <span class="mono small muted">${fmtSize(item.bytes.length)} &bull; CRC ${item.crc}</span>
        </div>
        <button type="button" class="btn btn-ghost btn-sm" title="Retirer">&times;</button>
      `;
      const input = row.querySelector("input");
      input.addEventListener("input", () => {
        item.name = input.value.trim().toUpperCase();
        const ok = isValid83(item.name);
        input.classList.toggle("invalid", !ok);
        row.querySelector(".role-tag").textContent = ok ? roleOf(item.name) : "Nom 8.3 invalide";
        updateFlashButtons();
      });
      row.querySelector("button").addEventListener("click", () => {
        localFiles.splice(idx, 1);
        renderLocalQueue();
      });
      elLocalQueue.appendChild(row);
    });
    updateFlashButtons();
  }

  elDropzone.addEventListener("click", () => elFileInput.click());
  elDropzone.addEventListener("keydown", (e) => { if (e.key === "Enter" || e.key === " ") elFileInput.click(); });
  elDropzone.addEventListener("dragover", (e) => { e.preventDefault(); elDropzone.classList.add("dragover"); });
  elDropzone.addEventListener("dragleave", () => elDropzone.classList.remove("dragover"));
  elDropzone.addEventListener("drop", (e) => {
    e.preventDefault();
    elDropzone.classList.remove("dragover");
    if (e.dataTransfer.files.length) addLocalFiles(e.dataTransfer.files);
  });
  elFileInput.addEventListener("change", () => {
    if (elFileInput.files.length) addLocalFiles(elFileInput.files);
    elFileInput.value = "";
  });
  elLocalClear.addEventListener("click", () => {
    localFiles = [];
    renderLocalQueue();
  });

  async function sendOneFile(name, bytes, mtimeMs, idx, total) {
    appendTerm(`[PUT] Envoi de ${name} (${bytes.length} o, CRC ${hex8(crc32(bytes))})…\n`);
    const res = await radio.putFile(name, bytes, mtimeMs, (done, size, t0) => {
      const pct = Math.round((done / size) * 100);
      const sec = Math.max(0.05, (performance.now() - t0) / 1000);
      const kbps = ((done / 1024) / sec).toFixed(0);
      showProgress(
        `Envoi ${name} (${idx}/${total})`,
        pct,
        `${pct} % • ${fmtSize(done)} / ${fmtSize(size)} • ${kbps} Ko/s`,
        `Écriture sécurisée avec CRC-32 dans \\IC-705\\${name}`
      );
    });
    appendTerm(`[PUT] ${res.message} (${res.elapsed} s)\n`);
  }

  elFlashLocal.addEventListener("click", async () => {
    if (!localFiles.length) return;
    elFlashLocal.disabled = true;
    elFlashRel.disabled = true;
    try {
      for (let i = 0; i < localFiles.length; i++) {
        const it = localFiles[i];
        await sendOneFile(it.name, it.bytes, it.file.lastModified, i + 1, localFiles.length);
      }
      showProgress("Transfert terminé avec succès !", 100, "OK", `${localFiles.length} fichier(s) vérifié(s) par CRC-32 sur \\IC-705\\.`);
      await refreshSdList();
      if ($("chk-local-restart").checked) {
        await triggerRestart("restart");
      }
    } catch (err) {
      showProgress("Erreur de transfert", 0, "ERREUR", err.message);
      appendTerm(`[ERREUR] ${err.message}\n`);
    } finally {
      updateFlashButtons();
    }
  });

  /* ---- SD File Manager (ls / rm) ---- */
  async function refreshSdList() {
    if (!radio.connected) return;
    try {
      const out = await radio.command("ls", 5000);
      const rows = [];
      for (const line of out.split("\n")) {
        const m = line.match(/^\s+(\S+)\s+(\d+|<dir>)\s*$/);
        if (m) rows.push({ name: m[1], size: m[2] === "<dir>" ? null : parseInt(m[2], 10) });
      }
      if (!rows.length) {
        elSdTbody.innerHTML = `<tr><td colspan="4" class="muted">Dossier \\IC-705\\ vide ou illisible.</td></tr>`;
        return;
      }
      elSdTbody.innerHTML = "";
      rows.forEach((r) => {
        const tr = document.createElement("tr");
        const isDir = r.size === null;
        tr.innerHTML = `
          <td class="mono"><strong>${r.name}</strong></td>
          <td><span class="role-tag">${isDir ? "Dossier" : roleOf(r.name)}</span></td>
          <td class="num">${isDir ? "&lt;dir&gt;" : fmtSize(r.size)}</td>
          <td class="act">${isDir ? "" : `<button type="button" class="btn btn-ghost btn-sm btn-sd-get" title="Télécharger depuis la carte SD">DL</button> <button type="button" class="btn btn-danger btn-sm btn-sd-del">Suppr.</button>`}</td>
        `;
        const getBtn = tr.querySelector(".btn-sd-get");
        if (getBtn) {
          getBtn.addEventListener("click", async () => {
            getBtn.disabled = true;
            try {
              appendTerm(`[GET] Lecture de ${r.name}…\n`);
              const data = await radio.getFile(r.name);
              downloadBlob(new Blob([data], { type: "application/octet-stream" }), r.name);
              appendTerm(`[GET] ${r.name} téléchargé (${data.length} o)\n`);
            } catch (err) {
              appendTerm(`[ERREUR GET] ${err.message}\n`);
              alert(`Lecture impossible : ${err.message}`);
            } finally {
              getBtn.disabled = false;
            }
          });
        }
        const delBtn = tr.querySelector(".btn-sd-del");
        if (delBtn) {
          delBtn.addEventListener("click", async () => {
            const warn = PROTECTED_FILES.has(r.name.toUpperCase())
              ? `ATTENTION : ${r.name} est un fichier système critique d'Open705 !\nVoulez-vous vraiment le supprimer de \\IC-705\\ ?`
              : `Supprimer ${r.name} de \\IC-705\\ sur la carte SD ?`;
            if (!confirm(warn)) return;
            try {
              const res = await radio.command(`rm ${r.name}`, 5000);
              appendTerm(`[RM] ${res.trim()}\n`);
              await refreshSdList();
            } catch (err) {
              appendTerm(`[ERREUR RM] ${err.message}\n`);
            }
          });
        }
        elSdTbody.appendChild(tr);
      });
    } catch (err) {
      elSdTbody.innerHTML = `<tr><td colspan="4" class="muted">Erreur ls : ${err.message}</td></tr>`;
    }
  }
  elBtnLs.addEventListener("click", refreshSdList);

  /* ---- TETRA Live Monitor & Quick Tune ---- */
  elBtnTune.addEventListener("click", async () => {
    const f = elTuneMhz.value.trim().replace(",", ".");
    const m = elTuneMode.value;
    if (!f) return;
    try {
      const out = await radio.command(`fm ${f} ${m}`, 5000);
      appendTerm(`ic705> fm ${f} ${m}\n${out}`);
      if (m === "tetra") await pollTetraOnce();
    } catch (err) {
      appendTerm(`[ERREUR] ${err.message}\n`);
    }
  });

  function parseAndRenderTetra(out) {
    const lines = out.split("\n").map((l) => l.trim()).filter(Boolean);
    const l1 = lines.find((l) => l.startsWith("tetra:"));
    if (!l1) return;

    const m1 = l1.match(/tetra:\s+(\S+)\s+sync\s+(\d+)\s+fol\s+(\d+)\/(\d+)\s+dmo_only\s+(\d+)\s+err\s+(\d+)%\s+off\s+(-?\d+)\s+Hz\s+clk\s+(-?\d+)\s+ppm/);
    if (m1) {
      const [, mode, sync, folNow, folEn, dmoOnly, errPct, offHz, clkPpm] = m1;
      lastTetraState.followEn = parseInt(folEn, 10);
      lastTetraState.dmoOnly = parseInt(dmoOnly, 10);

      $("t-mode-badge").textContent = mode;
      $("t-mode-badge").className = `status-pill ${mode === "DMO" ? "status-warn" : "status-ok"}`;
      $("t-sync-badge").textContent = sync === "1" ? "SYNCHRO" : "Recherche…";
      $("t-sync-badge").className = `status-pill ${sync === "1" ? "status-ok" : "status-off"}`;
      $("t-err").textContent = `${errPct}% • ${offHz} Hz (${clkPpm} ppm)`;
      elBtnFollow.textContent = `Suivi TCH : ${folEn === "1" ? "ON" : "OFF"}`;
      elBtnDmo.textContent = `DMO seul : ${dmoOnly === "1" ? "ON" : "OFF"}`;
      $("t-fol").textContent = `${folNow === "1" ? "Actif (TCH)" : "Veille"} • Auto ${folEn === "1" ? "ON" : "OFF"}`;
    }

    const lCell = lines.find((l) => l.startsWith("cell:"));
    if (lCell) {
      const mc = lCell.match(/cell:\s+(.+?)\s+CC(\d+)\s+LA(\d+)\s+car\s+(\d+)\s+dl\s+([\d.]+)\s+ul\s+([\d.]+)\s+aie\s+(\d+)\s+load\s+(\d+)\s+nb\s+(\d+)/);
      if (mc) {
        const [, net, cc, la, car, dl, ul, aie, load, nb] = mc;
        $("t-net").textContent = net;
        $("t-lacc").textContent = `LA ${la} • CC ${cc} (C${car})`;
        $("t-freq").textContent = `${dl} / ${ul} MHz`;
        $("t-nb").textContent = `Charge ${load} • ${nb} voisine(s) • AIE ${aie === "1" ? "OUI" : "NON"}`;
        $("t-enc-badge").hidden = aie !== "1";
      }
    } else {
      $("t-net").textContent = "—";
      $("t-lacc").textContent = "—";
      $("t-freq").textContent = "—";
      $("t-nb").textContent = "—";
      $("t-enc-badge").hidden = true;
    }

    const lNb = lines.find((l) => l.startsWith("nb:"));
    $("t-nb-list").textContent = lNb ? `Cellules voisines : ${lNb.slice(3).trim()}` : "";

    const lCall = lines.find((l) => l.startsWith("call "));
    if (lCall) {
      const mk = lCall.match(/call\s+(\d+)\s+voice\s+(\d+)\s+id\s+(\d+)\s+(\S+)\s+(\d+)\s+src\s+(\d+)\s+ts\s+(\d+)\s+enc\s+(\d+)\s+crc\s+(\d+)\s+dmo_crc\s+(\d+)\s+bursts\s+(\d+)/);
      if (mk) {
        const [, inCall, voice, cid, kind, dst, src, ts, enc, crc, dmoCrc, bursts] = mk;
        $("t-dst").textContent = inCall === "1" ? `${kind} ${dst} (ID ${cid})${voice === "1" ? " • VOIX" : ""}` : "Aucun appel";
        $("t-src").textContent = inCall === "1" ? `${src !== "0" ? `SSI ${src}` : "—"} • TS${ts}` : "—";
        $("t-crc").textContent = `TMO ${crc} • DMO ${dmoCrc} (${bursts} bursts)`;
        if (enc === "1") $("t-enc-badge").hidden = false;
      }
    }

    const lSp = lines.find((l) => l.startsWith("speech "));
    if (lSp) {
      const ms = lSp.match(/speech\s+ok\s+(\d+)\s+bad\s+(\d+)\s+reacq\s+(\d+)\s+realign\s+(\d+)\s+retunes\s+(\d+)\s+smp\s+(\d+)/);
      if (ms) {
        const [, ok, bad, , , retunes] = ms;
        $("t-speech").textContent = `${ok} OK / ${bad} Bad`;
        $("t-fol").textContent += ` • ${retunes} retune(s)`;
      }
    }

    const lSds = lines.find((l) => l.startsWith("sds "));
    if (lSds) {
      $("t-sds").textContent = lSds;
    }
  }

  async function pollTetraOnce() {
    if (!radio.connected) return;
    try {
      const out = await radio.command("voc tetra", 4000);
      parseAndRenderTetra(out);
    } catch (_) {}
  }

  function stopTetraPoll() {
    if (pollTimer) { clearInterval(pollTimer); pollTimer = null; }
    elChkTetraPoll.checked = false;
  }

  elBtnTetraPoll.addEventListener("click", pollTetraOnce);
  elChkTetraPoll.addEventListener("change", () => {
    if (elChkTetraPoll.checked) {
      pollTetraOnce();
      pollTimer = setInterval(pollTetraOnce, 1500);
    } else {
      stopTetraPoll();
    }
  });

  elBtnFollow.addEventListener("click", async () => {
    const next = lastTetraState.followEn ? "off" : "on";
    const out = await radio.command(`voc tetra follow ${next}`, 4000);
    parseAndRenderTetra(out);
  });
  elBtnDmo.addEventListener("click", async () => {
    const next = lastTetraState.dmoOnly ? "off" : "on";
    const out = await radio.command(`voc tetra dmo ${next}`, 4000);
    parseAndRenderTetra(out);
  });
  elBtnTetraReset.addEventListener("click", async () => {
    const out = await radio.command("voc tetra reset", 4000);
    parseAndRenderTetra(out);
  });

  /* ---- LCD Screenshot (RGB565 -> Canvas -> PNG) ---- */
  elBtnShot.addEventListener("click", async () => {
    elBtnShot.disabled = true;
    elLcdPlaceholder.hidden = false;
    elLcdPlaceholder.textContent = "Capture en cours…";
    try {
      const { w, h, raw } = await radio.captureShot((done, total) => {
        elLcdPlaceholder.textContent = `Capture LCD… ${Math.round((done / total) * 100)} %`;
      });
      elCanvas.width = w;
      elCanvas.height = h;
      const ctx = elCanvas.getContext("2d");
      const img = ctx.createImageData(w, h);
      const dv = new DataView(raw.buffer, raw.byteOffset, raw.byteLength);
      for (let i = 0, p = 0; i < w * h; i++, p += 4) {
        const v = dv.getUint16(i * 2, true);
        const r = (v >> 11) & 31;
        const g = (v >> 5) & 63;
        const b = v & 31;
        img.data[p] = (r << 3) | (r >> 2);
        img.data[p + 1] = (g << 2) | (g >> 4);
        img.data[p + 2] = (b << 3) | (b >> 2);
        img.data[p + 3] = 255;
      }
      ctx.putImageData(img, 0, 0);
      elLcdPlaceholder.hidden = true;
      elBtnShotSave.disabled = false;
    } catch (err) {
      elLcdPlaceholder.textContent = `Erreur capture : ${err.message}`;
      appendTerm(`[ERREUR SHOT] ${err.message}\n`);
    } finally {
      elBtnShot.disabled = !radio.connected;
    }
  });

  elBtnShotSave.addEventListener("click", () => {
    const a = document.createElement("a");
    a.href = elCanvas.toDataURL("image/png");
    a.download = `ic705-${new Date().toISOString().replace(/[:.]/g, "-")}.png`;
    a.click();
  });

  /* ---- Console ---- */
  async function sendTermCmd(cmd) {
    if (!cmd || !radio.connected) return;
    appendTerm(`ic705> ${cmd}\n`);
    try {
      const out = await radio.command(cmd, 8000);
      appendTerm(out.endsWith("\n") ? out : `${out}\n`);
    } catch (err) {
      appendTerm(`[ERREUR] ${err.message}\n`);
    }
  }

  elTermForm.addEventListener("submit", (e) => {
    e.preventDefault();
    const cmd = elTermIn.value.trim();
    if (!cmd) return;
    termHistory.unshift(cmd);
    if (termHistory.length > 50) termHistory.pop();
    termHistIdx = -1;
    elTermIn.value = "";
    sendTermCmd(cmd);
  });

  elTermIn.addEventListener("keydown", (e) => {
    if (e.key === "ArrowUp" && termHistory.length) {
      e.preventDefault();
      termHistIdx = Math.min(termHistIdx + 1, termHistory.length - 1);
      elTermIn.value = termHistory[termHistIdx];
    } else if (e.key === "ArrowDown") {
      e.preventDefault();
      termHistIdx = Math.max(termHistIdx - 1, -1);
      elTermIn.value = termHistIdx >= 0 ? termHistory[termHistIdx] : "";
    }
  });

  document.querySelectorAll(".quick-cmd").forEach((b) => {
    b.addEventListener("click", () => sendTermCmd(b.dataset.cmd));
  });
  $("btn-term-clear").addEventListener("click", () => { elTermOut.textContent = ""; });

  /* =====================================================================
   * MEMORY & ZONE EDITOR (\IC-705\MEMORY.BIN)
   * ===================================================================== */
  const MEM_MAX_ZONES = 20;
  const MEM_MAX_CHANS = 250;
  const MEM_HDR_SIZE = 16;
  const MEM_ZONE_SIZE = 16;
  const MEM_CHAN_SIZE = 88;

  const MEM_F_SKIP = 0x01;
  const MEM_F_RX_ONLY = 0x02;
  const MEM_F_GROUP = 0x04;
  const MEM_F_TETRA_DMO = 0x08;
  const MEM_F_TETRA_NOFOLLOW = 0x10;
  const MEM_F_FILT_SOFT = 0x20;

  const MODE_NAMES = [
    "LSB", "USB", "CW", "CW-R", "RTTY", "AM", "FM", "WFM",
    "DV", "DMR", "YSF", "P25", "M17", "NXDN-N", "NXDN", "TETRA",
  ];
  const CTCSS_TONES = [
    0, 67.0, 69.3, 71.9, 74.4, 77.0, 79.7, 82.5, 85.4, 88.5, 91.5, 94.8, 97.4,
    100.0, 103.5, 107.2, 110.9, 114.8, 118.8, 123.0, 127.3, 131.8, 136.5, 141.3,
    146.2, 151.4, 156.7, 162.2, 167.9, 173.8, 179.9, 186.2, 192.8, 203.5, 206.5,
    210.7, 218.1, 225.7, 229.1, 233.6, 241.8, 250.3, 254.1,
  ];

  let memZones = ["General"];
  let memChans = [];
  let memSelectedZone = -1; // -1 = all
  let memEditingIdx = -1;   // -1 = new, >=0 = edit index
  let memDirty = false;
  let memChecked = new Set();

  function downloadBlob(blob, filename) {
    const url = URL.createObjectURL(blob);
    const a = document.createElement("a");
    a.href = url;
    a.download = filename;
    a.click();
    setTimeout(() => URL.revokeObjectURL(url), 1000);
  }

  function writeFixedStr(buf, off, len, str) {
    const enc = new TextEncoder().encode((str || "").slice(0, len - 1));
    buf.fill(0, off, off + len);
    buf.set(enc.subarray(0, len - 1), off);
  }

  function readFixedStr(buf, off, len) {
    let end = off;
    while (end < off + len && buf[end] !== 0) end++;
    return new TextDecoder("utf-8", { fatal: false }).decode(buf.subarray(off, end));
  }

  function encodeMemoryBin(zones, chans) {
    const nz = Math.max(1, Math.min(MEM_MAX_ZONES, zones.length));
    const nc = Math.min(MEM_MAX_CHANS, chans.length);
    const total = MEM_HDR_SIZE + nz * MEM_ZONE_SIZE + nc * MEM_CHAN_SIZE;
    const out = new Uint8Array(total);
    const dv = new DataView(out.buffer);

    for (let i = 0; i < 8; i++) out[i] = "IC705MEM".charCodeAt(i);
    out[8] = 1; // version
    out[9] = nz;
    dv.setUint16(10, nc, true);

    let off = MEM_HDR_SIZE;
    for (let z = 0; z < nz; z++) {
      writeFixedStr(out, off, MEM_ZONE_SIZE, zones[z] || `Zone ${z + 1}`);
      off += MEM_ZONE_SIZE;
    }

    for (let i = 0; i < nc; i++) {
      const c = chans[i];
      writeFixedStr(out, off, 16, c.name || "");
      dv.setUint32(off + 16, (c.rx_hz >>> 0), true);
      dv.setUint32(off + 20, (c.tx_hz >>> 0), true);
      out[off + 24] = c.mode & 0xff;
      out[off + 25] = Math.min(nz - 1, c.zone || 0);
      out[off + 26] = c.flags & 0xff;
      out[off + 27] = c.dup & 0xff;
      dv.setUint16(off + 28, c.filter_hz || 0, true);
      out[off + 30] = c.step_idx || 0;
      out[off + 31] = c.preamp || 0;
      out[off + 32] = Math.min(100, c.tx_power || 0);
      out[off + 33] = c.dm_cc || 0;
      out[off + 34] = c.dm_ts || 0;
      out[off + 35] = (c.mode === 9 ? (c.dmr_bp_key || 0) : 0) & 0xff;
      dv.setUint16(off + 36, c.ctcss_tx || 0, true);
      dv.setUint16(off + 38, c.ctcss_rx || 0, true);
      dv.setUint16(off + 40, c.p25_nac || 0, true);
      dv.setUint16(off + 42, 0, true);
      dv.setUint32(off + 44, (c.tg >>> 0), true);
      writeFixedStr(out, off + 48, 9, c.dstar_ur || "");
      writeFixedStr(out, off + 57, 9, c.dstar_rpt1 || "");
      writeFixedStr(out, off + 66, 9, c.dstar_rpt2 || "");
      off += MEM_CHAN_SIZE;
    }

    const sum = crc32(out.subarray(MEM_HDR_SIZE));
    dv.setUint32(12, sum, true);
    return out;
  }

  function decodeMemoryBin(bytes) {
    if (bytes.length < MEM_HDR_SIZE) throw new Error("Fichier MEMORY.BIN trop court");
    const magic = new TextDecoder().decode(bytes.subarray(0, 8));
    if (magic !== "IC705MEM") throw new Error(`En-tête invalide (${magic})`);
    const ver = bytes[8];
    if (ver !== 1) throw new Error(`Version MEMORY.BIN non supportée (${ver})`);
    const dv = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
    const nz = bytes[9];
    const nc = dv.getUint16(10, true);
    const wantCrc = dv.getUint32(12, true);
    const expectedLen = MEM_HDR_SIZE + nz * MEM_ZONE_SIZE + nc * MEM_CHAN_SIZE;
    if (nz < 1 || nz > MEM_MAX_ZONES || nc > MEM_MAX_CHANS || bytes.length !== expectedLen) {
      throw new Error(`Structure MEMORY.BIN invalide (${nz} zones, ${nc} canaux, ${bytes.length} o)`);
    }
    const gotCrc = crc32(bytes.subarray(MEM_HDR_SIZE));
    if (gotCrc !== wantCrc) throw new Error(`CRC-32 invalide (${hex8(gotCrc)} != ${hex8(wantCrc)})`);

    const zones = [];
    let off = MEM_HDR_SIZE;
    for (let z = 0; z < nz; z++) {
      zones.push(readFixedStr(bytes, off, MEM_ZONE_SIZE) || `Zone ${z + 1}`);
      off += MEM_ZONE_SIZE;
    }
    const chans = [];
    for (let i = 0; i < nc; i++) {
      chans.push({
        name: readFixedStr(bytes, off, 16),
        rx_hz: dv.getUint32(off + 16, true),
        tx_hz: dv.getUint32(off + 20, true),
        mode: bytes[off + 24],
        zone: bytes[off + 25],
        flags: bytes[off + 26],
        dup: bytes[off + 27],
        filter_hz: dv.getUint16(off + 28, true),
        step_idx: bytes[off + 30],
        preamp: bytes[off + 31],
        tx_power: bytes[off + 32],
        dm_cc: bytes[off + 33],
        dm_ts: bytes[off + 34],
        dmr_bp_key: bytes[off + 35],
        ctcss_tx: dv.getUint16(off + 36, true),
        ctcss_rx: dv.getUint16(off + 38, true),
        p25_nac: dv.getUint16(off + 40, true),
        tg: dv.getUint32(off + 44, true),
        dstar_ur: readFixedStr(bytes, off + 48, 9),
        dstar_rpt1: readFixedStr(bytes, off + 57, 9),
        dstar_rpt2: readFixedStr(bytes, off + 66, 9),
      });
      off += MEM_CHAN_SIZE;
    }
    return { zones, chans };
  }

  function populateCtcssSelect(sel) {
    sel.innerHTML = CTCSS_TONES.map((t) =>
      `<option value="${Math.round(t * 10)}">${t === 0 ? "Aucun" : `${t.toFixed(1)} Hz`}</option>`
    ).join("");
  }
  populateCtcssSelect($("ed-ctcss-tx"));
  populateCtcssSelect($("ed-ctcss-rx"));

  function fmtMhz(hz) {
    return (hz / 1e6).toFixed(5);
  }

  function parseMhz(str) {
    const v = parseFloat(String(str || "").trim().replace(",", "."));
    return Number.isFinite(v) && v > 0 ? Math.round(v * 1e6) : 0;
  }

  function summarizeChanParams(c) {
    const parts = [];
    if (c.dup === 1 && c.tx_hz) parts.push(`DUP- (${((c.rx_hz - c.tx_hz) / 1e6).toFixed(3)})`);
    else if (c.dup === 2 && c.tx_hz) parts.push(`DUP+ (${((c.tx_hz - c.rx_hz) / 1e6).toFixed(3)})`);
    else if (c.dup === 3 && c.tx_hz) parts.push(`TX ${fmtMhz(c.tx_hz)}`);

    if (c.mode === 6) {
      if (c.ctcss_tx) parts.push(`T ${(c.ctcss_tx / 10).toFixed(1)}`);
      if (c.ctcss_rx) parts.push(`TSQL ${(c.ctcss_rx / 10).toFixed(1)}`);
    } else if (c.mode === 8) {
      if (c.dstar_ur) parts.push(`UR:${c.dstar_ur}`);
      if (c.dstar_rpt1) parts.push(`R1:${c.dstar_rpt1}`);
    } else if (c.mode === 9) {
      parts.push(`CC${c.dm_cc}`);
      if (c.dm_ts) parts.push(`TS${c.dm_ts}`);
      if (c.tg) parts.push(`${(c.flags & MEM_F_GROUP) ? "TG" : "PC"} ${c.tg}`);
      if (c.dmr_bp_key) parts.push(`BP#${c.dmr_bp_key}`);
    } else if (c.mode === 10) {
      if (c.dm_cc) parts.push(`DG-ID ${c.dm_cc}`);
    } else if (c.mode === 11) {
      if (c.p25_nac) parts.push(`NAC ${c.p25_nac.toString(16).toUpperCase()}`);
      if (c.tg) parts.push(`TG ${c.tg}`);
    } else if (c.mode === 12) {
      parts.push(`CAN ${c.dm_cc}`);
      if (c.dstar_ur) parts.push(`DST:${c.dstar_ur}`);
    } else if (c.mode === 13 || c.mode === 14) {
      if (c.dm_cc) parts.push(`RAN ${c.dm_cc}`);
      if (c.tg) parts.push(`TG ${c.tg}`);
    } else if (c.mode === 15) {
      parts.push((c.flags & MEM_F_TETRA_DMO) ? "DMO seul" : "TMO+DMO");
      parts.push((c.flags & MEM_F_TETRA_NOFOLLOW) ? "Follow OFF" : "Follow ON");
      if (c.tg) parts.push(`SSI ${c.tg}`);
    }
    if (c.filter_hz) parts.push(`BW ${(c.filter_hz / 1000).toFixed(1)}k`);
    if (c.tx_power) parts.push(`${c.tx_power}%`);
    return parts.join(" • ") || "—";
  }

  function updateMemStatus(note) {
    const el = $("mem-status");
    const base = `${memChans.length}/${MEM_MAX_CHANS} canaux • ${memZones.length} zone${memZones.length > 1 ? "s" : ""}`;
    el.textContent = note ? `${base} • ${note}` : (memDirty ? `${base} • Non envoyé` : base);
    el.className = `status-pill ${memDirty ? "status-warn" : "status-ok"}`;
    const elCnt = $("mem-list-count");
    if (elCnt) elCnt.textContent = `(${memChans.length} ${memChans.length > 1 ? "canaux" : "canal"})`;
  }

  function renderZones() {
    const bar = $("zone-bar");
    bar.innerHTML = "";
    const allBtn = document.createElement("button");
    allBtn.type = "button";
    allBtn.className = `zone-pill ${memSelectedZone === -1 ? "active" : ""}`;
    allBtn.innerHTML = `Toutes <span class="z-cnt">(${memChans.length})</span>`;
    allBtn.addEventListener("click", () => { memSelectedZone = -1; renderMemAll(); });
    bar.appendChild(allBtn);

    memZones.forEach((zn, zi) => {
      const cnt = memChans.filter((c) => c.zone === zi).length;
      const b = document.createElement("button");
      b.type = "button";
      b.className = `zone-pill ${memSelectedZone === zi ? "active" : ""}`;
      b.innerHTML = `Z${zi + 1} ${escapeHtml(zn)} <span class="z-cnt">(${cnt})</span>`;
      b.addEventListener("click", () => { memSelectedZone = zi; renderMemAll(); });
      bar.appendChild(b);
    });

    $("btn-zone-rename").disabled = memSelectedZone < 0;
    $("btn-zone-del").disabled = memSelectedZone < 0 || memZones.length <= 1;

    const opts = memZones.map((zn, zi) => `<option value="${zi}">Z${zi + 1}: ${escapeHtml(zn)}</option>`).join("");
    $("ed-zone").innerHTML = opts;
    $("bulk-zone-select").innerHTML = opts;
  }

  function escapeHtml(s) {
    return String(s).replace(/[&<>"']/g, (ch) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", "\"": "&quot;", "'": "&#39;" }[ch]));
  }

  function renderMemTable() {
    const tb = $("mem-tbody");
    const q = $("mem-search").value.trim().toLowerCase();
    const fMode = parseInt($("mem-filter-mode").value, 10);

    const visible = [];
    memChans.forEach((c, idx) => {
      if (memSelectedZone >= 0 && c.zone !== memSelectedZone) return;
      if (fMode >= 0 && c.mode !== fMode) return;
      if (q) {
        const hay = `${c.name} ${fmtMhz(c.rx_hz)} ${MODE_NAMES[c.mode] || ""} ${memZones[c.zone] || ""} ${summarizeChanParams(c)}`.toLowerCase();
        if (!hay.includes(q)) return;
      }
      visible.push({ c, idx });
    });

    if (!visible.length) {
      tb.innerHTML = `<tr><td colspan="9" class="muted">Aucun canal affiché. Cliquez sur <strong>+ Nouveau canal</strong>, <strong>+ Exemples FR</strong> ou <strong>Lire depuis IC-705</strong>.</td></tr>`;
      updateBulkButtons();
      return;
    }

    tb.innerHTML = "";
    visible.forEach(({ c, idx }) => {
      const tr = document.createElement("tr");
      const flagsHtml =
        ((c.flags & MEM_F_SKIP) ? `<span class="flag-badge flag-skip">SKIP</span>` : "") +
        ((c.flags & MEM_F_RX_ONLY) ? `<span class="flag-badge flag-rx">RX</span>` : "");
      tr.innerHTML = `
        <td><input type="checkbox" class="chk-mem-row" data-idx="${idx}" ${memChecked.has(idx) ? "checked" : ""}></td>
        <td class="mono muted">${idx + 1}</td>
        <td><strong>${escapeHtml(c.name || "(sans nom)")}</strong></td>
        <td><span class="role-tag">Z${c.zone + 1} ${escapeHtml(memZones[c.zone] || "")}</span></td>
        <td class="num">${fmtMhz(c.rx_hz)}</td>
        <td class="mono"><strong>${MODE_NAMES[c.mode] || c.mode}</strong></td>
        <td class="small muted">${escapeHtml(summarizeChanParams(c))}</td>
        <td>${flagsHtml || "<span class=\"muted\">—</span>"}</td>
        <td class="act">
          <button type="button" class="btn btn-ghost btn-sm btn-ed" title="Éditer">Édit</button>
          <button type="button" class="btn btn-ghost btn-sm btn-up" title="Monter">&uarr;</button>
          <button type="button" class="btn btn-ghost btn-sm btn-dn" title="Descendre">&darr;</button>
          <button type="button" class="btn btn-ghost btn-sm btn-dup" title="Dupliquer">&#x2398;</button>
          <button type="button" class="btn btn-danger btn-sm btn-del" title="Supprimer">&times;</button>
        </td>
      `;
      tr.querySelector(".chk-mem-row").addEventListener("change", (e) => {
        if (e.target.checked) memChecked.add(idx);
        else memChecked.delete(idx);
        updateBulkButtons();
      });
      tr.querySelector(".btn-ed").addEventListener("click", () => openEditor(idx));
      tr.querySelector(".btn-up").addEventListener("click", () => {
        if (idx > 0) {
          [memChans[idx - 1], memChans[idx]] = [memChans[idx], memChans[idx - 1]];
          memDirty = true;
          memChecked.clear();
          renderMemAll();
        }
      });
      tr.querySelector(".btn-dn").addEventListener("click", () => {
        if (idx < memChans.length - 1) {
          [memChans[idx + 1], memChans[idx]] = [memChans[idx], memChans[idx + 1]];
          memDirty = true;
          memChecked.clear();
          renderMemAll();
        }
      });
      tr.querySelector(".btn-dup").addEventListener("click", () => {
        if (memChans.length >= MEM_MAX_CHANS) return alert("Limite de 250 canaux atteinte.");
        memChans.splice(idx + 1, 0, { ...c });
        memDirty = true;
        renderMemAll();
      });
      tr.querySelector(".btn-del").addEventListener("click", () => {
        memChans.splice(idx, 1);
        memDirty = true;
        memChecked.clear();
        renderMemAll();
      });
      tb.appendChild(tr);
    });
    updateBulkButtons();
  }

  function updateBulkButtons() {
    const any = memChecked.size > 0;
    $("btn-bulk-zone").disabled = !any;
    $("btn-bulk-del").disabled = !any;
  }

  function renderMemAll(note) {
    renderZones();
    renderMemTable();
    updateMemStatus(note);
  }

  function syncEditorFieldVisibility() {
    const m = parseInt($("ed-mode").value, 10);
    const dup = parseInt($("ed-dup").value, 10);
    const show = (cls, on) => document.querySelectorAll(`.${cls}`).forEach((el) => { el.hidden = !on; });
    show("ed-grp-tx", m !== 7 && m !== 15);
    show("ed-grp-fm", m === 6);
    show("ed-grp-dmr", m === 9);
    show("ed-grp-dstar", m === 8);
    show("ed-grp-p25", m === 11);
    show("ed-grp-nxdn", m === 13 || m === 14);
    show("ed-grp-m17", m === 12);
    show("ed-grp-ysf", m === 10);
    show("ed-grp-tetra", m === 15);
    show("ed-grp-analog", m < 8);
    $("ed-tx").disabled = dup === 0;
    $("ed-tx-label").textContent = dup === 3 ? "Fréquence TX (MHz)" : "Décalage relais (MHz)";
    if (m === 15) $("ed-rxonly").checked = true;
  }

  function openEditor(idx) {
    memEditingIdx = idx;
    const isNew = idx < 0;
    const c = isNew ? {
      name: "", rx_hz: 145500000, tx_hz: 0, mode: 6, zone: memSelectedZone >= 0 ? memSelectedZone : 0,
      flags: MEM_F_GROUP, dup: 0, filter_hz: 0, step_idx: 0, preamp: 0, tx_power: 0,
      dm_cc: 1, dm_ts: 1, dmr_bp_key: 0, ctcss_tx: 0, ctcss_rx: 0, p25_nac: 0x293, tg: 0,
      dstar_ur: "CQCQCQ", dstar_rpt1: "", dstar_rpt2: "",
    } : memChans[idx];

    $("mem-editor-title").textContent = isNew ? "Nouveau canal mémoire" : `Éditer le canal #${idx + 1}`;
    $("ed-name").value = c.name || "";
    $("ed-zone").value = String(c.zone || 0);
    $("ed-rx").value = fmtMhz(c.rx_hz);
    $("ed-mode").value = String(c.mode);
    $("ed-dup").value = String(c.dup || 0);
    if (c.dup === 1 && c.tx_hz) $("ed-tx").value = ((c.rx_hz - c.tx_hz) / 1e6).toFixed(4);
    else if (c.dup === 2 && c.tx_hz) $("ed-tx").value = ((c.tx_hz - c.rx_hz) / 1e6).toFixed(4);
    else if (c.dup === 3 && c.tx_hz) $("ed-tx").value = fmtMhz(c.tx_hz);
    else $("ed-tx").value = "";

    $("ed-ctcss-tx").value = String(c.ctcss_tx || 0);
    $("ed-ctcss-rx").value = String(c.ctcss_rx || 0);
    $("ed-dmr-cc").value = String(c.dm_cc || 0);
    $("ed-dmr-ts").value = String(c.dm_ts || 0);
    $("ed-dmr-tg").value = String(c.tg || 0);
    $("ed-dmr-bp").value = String(c.dmr_bp_key || 0);
    $("ed-dmr-group").checked = (c.flags & MEM_F_GROUP) !== 0;

    $("ed-dstar-ur").value = c.dstar_ur || "CQCQCQ";
    $("ed-dstar-r1").value = c.dstar_rpt1 || "";
    $("ed-dstar-r2").value = c.dstar_rpt2 || "";

    $("ed-p25-nac").value = (c.p25_nac || 0x293).toString(16).toUpperCase();
    $("ed-p25-tg").value = String(c.tg || 0);
    $("ed-nxdn-ran").value = String(c.dm_cc || 0);
    $("ed-nxdn-tg").value = String(c.tg || 0);
    $("ed-m17-can").value = String(c.dm_cc || 0);
    $("ed-m17-dst").value = c.dstar_ur || "ALL";
    $("ed-ysf-dgid").value = String(c.dm_cc || 0);

    $("ed-tetra-mode").value = (c.flags & MEM_F_TETRA_DMO) ? "1" : "0";
    $("ed-tetra-tg").value = String(c.tg || 0);
    $("ed-tetra-follow").checked = (c.flags & MEM_F_TETRA_NOFOLLOW) === 0;

    $("ed-filt").value = String(c.filter_hz || 0);
    $("ed-preamp").value = String(c.preamp || 0);
    $("ed-pwr").value = String(c.tx_power || 0);
    $("ed-skip").checked = (c.flags & MEM_F_SKIP) !== 0;
    $("ed-rxonly").checked = (c.flags & MEM_F_RX_ONLY) !== 0;
    $("ed-soft").checked = (c.flags & MEM_F_FILT_SOFT) !== 0;

    syncEditorFieldVisibility();
    $("mem-editor-card").hidden = false;
    $("ed-name").focus();
  }

  $("ed-mode").addEventListener("change", syncEditorFieldVisibility);
  $("ed-dup").addEventListener("change", syncEditorFieldVisibility);
  $("btn-mem-new").addEventListener("click", () => openEditor(-1));
  $("btn-ed-close").addEventListener("click", () => { $("mem-editor-card").hidden = true; });
  $("btn-ed-cancel").addEventListener("click", () => { $("mem-editor-card").hidden = true; });

  $("mem-editor-form").addEventListener("submit", (e) => {
    e.preventDefault();
    const rx_hz = parseMhz($("ed-rx").value);
    if (!rx_hz) return alert("Fréquence RX invalide (en MHz, ex: 145.600).");
    const mode = parseInt($("ed-mode").value, 10);
    const dup = (mode === 7 || mode === 15) ? 0 : parseInt($("ed-dup").value, 10);
    const txVal = parseMhz($("ed-tx").value);
    let tx_hz = 0;
    if (dup === 1) tx_hz = Math.max(0, rx_hz - txVal);
    else if (dup === 2) tx_hz = rx_hz + txVal;
    else if (dup === 3) tx_hz = txVal;

    let flags = 0;
    if ($("ed-skip").checked) flags |= MEM_F_SKIP;
    if ($("ed-rxonly").checked || mode === 15) flags |= MEM_F_RX_ONLY;
    if (mode === 9 && $("ed-dmr-group").checked) flags |= MEM_F_GROUP;
    if (mode === 15 && $("ed-tetra-mode").value === "1") flags |= MEM_F_TETRA_DMO;
    if (mode === 15 && !$("ed-tetra-follow").checked) flags |= MEM_F_TETRA_NOFOLLOW;
    if (mode < 8 && $("ed-soft").checked) flags |= MEM_F_FILT_SOFT;

    let dm_cc = 0, dm_ts = 0, dmr_bp_key = 0, tg = 0, p25_nac = 0;
    let dstar_ur = "", dstar_rpt1 = "", dstar_rpt2 = "";
    if (mode === 9) {
      dm_cc = parseInt($("ed-dmr-cc").value, 10) || 0;
      dm_ts = parseInt($("ed-dmr-ts").value, 10) || 0;
      tg = parseInt($("ed-dmr-tg").value, 10) || 0;
      dmr_bp_key = Math.max(0, Math.min(255, parseInt($("ed-dmr-bp").value, 10) || 0));
    } else if (mode === 8) {
      dstar_ur = $("ed-dstar-ur").value.trim().toUpperCase().slice(0, 8);
      dstar_rpt1 = $("ed-dstar-r1").value.trim().toUpperCase().slice(0, 8);
      dstar_rpt2 = $("ed-dstar-r2").value.trim().toUpperCase().slice(0, 8);
    } else if (mode === 11) {
      p25_nac = parseInt($("ed-p25-nac").value.trim(), 16) || 0;
      tg = parseInt($("ed-p25-tg").value, 10) || 0;
    } else if (mode === 13 || mode === 14) {
      dm_cc = parseInt($("ed-nxdn-ran").value, 10) || 0;
      tg = parseInt($("ed-nxdn-tg").value, 10) || 0;
    } else if (mode === 12) {
      dm_cc = parseInt($("ed-m17-can").value, 10) || 0;
      dstar_ur = $("ed-m17-dst").value.trim().toUpperCase().slice(0, 8);
    } else if (mode === 10) {
      dm_cc = parseInt($("ed-ysf-dgid").value, 10) || 0;
    } else if (mode === 15) {
      tg = parseInt($("ed-tetra-tg").value, 10) || 0;
    }

    const ch = {
      name: $("ed-name").value.trim().slice(0, 15),
      rx_hz,
      tx_hz,
      mode,
      zone: parseInt($("ed-zone").value, 10) || 0,
      flags,
      dup,
      filter_hz: parseInt($("ed-filt").value, 10) || 0,
      step_idx: 0,
      preamp: parseInt($("ed-preamp").value, 10) || 0,
      tx_power: parseInt($("ed-pwr").value, 10) || 0,
      dm_cc,
      dm_ts,
      dmr_bp_key,
      ctcss_tx: mode === 6 ? (parseInt($("ed-ctcss-tx").value, 10) || 0) : 0,
      ctcss_rx: mode === 6 ? (parseInt($("ed-ctcss-rx").value, 10) || 0) : 0,
      p25_nac,
      tg,
      dstar_ur,
      dstar_rpt1,
      dstar_rpt2,
    };

    if (memEditingIdx < 0) {
      if (memChans.length >= MEM_MAX_CHANS) return alert("Limite de 250 canaux atteinte.");
      memChans.push(ch);
    } else {
      memChans[memEditingIdx] = ch;
    }
    memDirty = true;
    $("mem-editor-card").hidden = true;
    renderMemAll();
  });

  /* Zone CRUD */
  $("btn-zone-add").addEventListener("click", () => {
    if (memZones.length >= MEM_MAX_ZONES) return alert("Maximum 20 zones atteint.");
    const name = prompt("Nom de la nouvelle zone (15 car. max) :", `Zone ${memZones.length + 1}`);
    if (!name || !name.trim()) return;
    memZones.push(name.trim().slice(0, 15));
    memSelectedZone = memZones.length - 1;
    memDirty = true;
    renderMemAll();
  });

  $("btn-zone-rename").addEventListener("click", () => {
    if (memSelectedZone < 0) return;
    const name = prompt("Nouveau nom de la zone :", memZones[memSelectedZone]);
    if (!name || !name.trim()) return;
    memZones[memSelectedZone] = name.trim().slice(0, 15);
    memDirty = true;
    renderMemAll();
  });

  $("btn-zone-del").addEventListener("click", () => {
    if (memSelectedZone < 0 || memZones.length <= 1) return;
    const zi = memSelectedZone;
    if (!confirm(`Supprimer la zone "${memZones[zi]}" ? Ses canaux seront déplacés vers Z1.`)) return;
    memZones.splice(zi, 1);
    memChans.forEach((c) => {
      if (c.zone === zi) c.zone = 0;
      else if (c.zone > zi) c.zone--;
    });
    memSelectedZone = -1;
    memDirty = true;
    renderMemAll();
  });

  /* Search / Filter / Bulk actions */
  $("mem-search").addEventListener("input", renderMemTable);
  $("mem-filter-mode").addEventListener("change", renderMemTable);
  $("chk-mem-all").addEventListener("change", (e) => {
    memChecked.clear();
    if (e.target.checked) {
      document.querySelectorAll(".chk-mem-row").forEach((cb) => {
        cb.checked = true;
        memChecked.add(parseInt(cb.dataset.idx, 10));
      });
    } else {
      document.querySelectorAll(".chk-mem-row").forEach((cb) => { cb.checked = false; });
    }
    updateBulkButtons();
  });
  $("btn-bulk-zone").addEventListener("click", () => {
    const targetZ = parseInt($("bulk-zone-select").value, 10) || 0;
    memChecked.forEach((idx) => { if (memChans[idx]) memChans[idx].zone = targetZ; });
    memChecked.clear();
    $("chk-mem-all").checked = false;
    memDirty = true;
    renderMemAll();
  });
  $("btn-bulk-del").addEventListener("click", () => {
    if (!memChecked.size) return;
    if (!confirm(`Supprimer ${memChecked.size} canal(aux) sélectionné(s) ?`)) return;
    memChans = memChans.filter((_, idx) => !memChecked.has(idx));
    memChecked.clear();
    $("chk-mem-all").checked = false;
    memDirty = true;
    renderMemAll();
  });

  /* USB Read / Write MEMORY.BIN */
  async function readMemoriesFromRadio(silent = false) {
    const b1 = $("btn-mem-read");
    const b2 = $("btn-mem-read-list");
    if (!radio.connected) {
      if (silent) return;
      await doConnect(false);
      if (!radio.connected) return;
    }
    if (b1) b1.disabled = true;
    if (b2) b2.disabled = true;
    updateMemStatus("Lecture USB…");
    try {
      const raw = await radio.getFile("MEMORY.BIN");
      const parsed = decodeMemoryBin(raw);
      memZones = parsed.zones;
      memChans = parsed.chans;
      memSelectedZone = -1;
      memChecked.clear();
      memDirty = false;
      renderMemAll("Lu depuis IC-705");
      appendTerm(`[MEM] MEMORY.BIN lu (${raw.length} o : ${memZones.length} zones, ${memChans.length} canaux)\n`);
      if (!silent) {
        const card = $("mem-list-card");
        if (card) card.scrollIntoView({ behavior: "smooth", block: "nearest" });
      }
    } catch (err) {
      appendTerm(`[ERREUR MEM] ${err.message}\n`);
      if (/no file|E_NOFILE/i.test(err.message)) {
        updateMemStatus("Aucun MEMORY.BIN sur la SD");
        if (!silent) {
          alert("Aucun fichier MEMORY.BIN sur la carte SD pour l'instant.\nCréez vos canaux ici (ou cliquez « + Exemples FR ») puis cliquez sur « Envoyer vers IC-705 ».");
        }
      } else {
        updateMemStatus("Erreur lecture");
        if (!silent) alert(`Erreur lecture MEMORY.BIN : ${err.message}`);
      }
    } finally {
      if (b1) b1.disabled = false;
      if (b2) b2.disabled = false;
    }
  }

  async function writeMemoriesToRadio() {
    const b1 = $("btn-mem-write");
    const b2 = $("btn-mem-write-list");
    if (b1) b1.disabled = true;
    if (b2) b2.disabled = true;
    updateMemStatus("Envoi USB…");
    try {
      const bin = encodeMemoryBin(memZones, memChans);
      const res = await radio.putFile("MEMORY.BIN", bin, Date.now());
      appendTerm(`[MEM] ${res.message} (${res.elapsed} s)\n`);
      const rel = await radio.command("mem reload", 5000);
      appendTerm(`[MEM] ${rel.trim()}\n`);
      memDirty = false;
      renderMemAll("Synchronisé !");
      await refreshSdList();
    } catch (err) {
      appendTerm(`[ERREUR MEM] ${err.message}\n`);
      updateMemStatus("Erreur envoi");
      alert(`Erreur envoi MEMORY.BIN : ${err.message}`);
    } finally {
      if (b1) b1.disabled = !radio.connected;
      if (b2) b2.disabled = !radio.connected;
    }
  }

  $("btn-mem-read").addEventListener("click", () => readMemoriesFromRadio(false));
  if ($("btn-mem-read-list")) $("btn-mem-read-list").addEventListener("click", () => readMemoriesFromRadio(false));
  $("btn-mem-write").addEventListener("click", () => writeMemoriesToRadio());
  if ($("btn-mem-write-list")) $("btn-mem-write-list").addEventListener("click", () => writeMemoriesToRadio());

  /* Import / Export (JSON, CSV, BIN) & Starter Presets */
  $("btn-mem-exp-json").addEventListener("click", () => {
    const data = JSON.stringify({ version: 1, zones: memZones, channels: memChans }, null, 2);
    downloadBlob(new Blob([data], { type: "application/json" }), "ic705-memories.json");
  });

  $("btn-mem-exp-csv").addEventListener("click", () => {
    const hdr = "name,zone,rx_mhz,tx_mhz,mode,dup,ctcss_tx,ctcss_rx,dm_cc,dm_ts,tg,p25_nac,dstar_ur,dstar_rpt1,dstar_rpt2,filter_hz,preamp,tx_power,flags,dmr_bp_key";
    const lines = memChans.map((c) => [
      `"${(c.name || "").replace(/"/g, "\"\"")}"`,
      `"${(memZones[c.zone] || "General").replace(/"/g, "\"\"")}"`,
      fmtMhz(c.rx_hz),
      c.tx_hz ? fmtMhz(c.tx_hz) : "",
      MODE_NAMES[c.mode] || "FM",
      c.dup || 0,
      c.ctcss_tx ? (c.ctcss_tx / 10).toFixed(1) : "",
      c.ctcss_rx ? (c.ctcss_rx / 10).toFixed(1) : "",
      c.dm_cc || 0,
      c.dm_ts || 0,
      c.tg || 0,
      c.p25_nac ? c.p25_nac.toString(16).toUpperCase() : "",
      c.dstar_ur || "",
      c.dstar_rpt1 || "",
      c.dstar_rpt2 || "",
      c.filter_hz || 0,
      c.preamp || 0,
      c.tx_power || 0,
      c.flags || 0,
      c.dmr_bp_key || 0,
    ].join(","));
    downloadBlob(new Blob([[hdr, ...lines].join("\r\n")], { type: "text/csv;charset=utf-8" }), "ic705-memories.csv");
  });

  $("btn-mem-exp-bin").addEventListener("click", () => {
    const bin = encodeMemoryBin(memZones, memChans);
    downloadBlob(new Blob([bin], { type: "application/octet-stream" }), "MEMORY.BIN");
  });

  $("btn-mem-import").addEventListener("click", () => $("mem-import-input").click());
  $("mem-import-input").addEventListener("change", async () => {
    const file = $("mem-import-input").files[0];
    $("mem-import-input").value = "";
    if (!file) return;
    try {
      const lname = file.name.toLowerCase();
      if (lname.endsWith(".bin")) {
        const parsed = decodeMemoryBin(new Uint8Array(await file.arrayBuffer()));
        memZones = parsed.zones;
        memChans = parsed.chans;
      } else if (lname.endsWith(".json")) {
        const obj = JSON.parse(await file.text());
        if (!Array.isArray(obj.zones) || !Array.isArray(obj.channels)) throw new Error("Format JSON invalide");
        memZones = obj.zones.slice(0, MEM_MAX_ZONES).map((z) => String(z).slice(0, 15));
        if (!memZones.length) memZones = ["General"];
        memChans = obj.channels.slice(0, MEM_MAX_CHANS);
      } else {
        const text = await file.text();
        const rows = text.split(/\r?\n/).filter((l) => l.trim());
        if (rows.length < 2) throw new Error("CSV vide");
        const zones = [];
        const zoneOf = (zn) => {
          const clean = (zn || "General").replace(/^"|"$/g, "").trim().slice(0, 15) || "General";
          let idx = zones.indexOf(clean);
          if (idx < 0 && zones.length < MEM_MAX_ZONES) { idx = zones.length; zones.push(clean); }
          return idx >= 0 ? idx : 0;
        };
        const hdrLower = rows[0].toLowerCase();
        const isChirp = hdrLower.includes("location") && hdrLower.includes("frequency");
        const chans = [];
        for (let r = 1; r < rows.length && chans.length < MEM_MAX_CHANS; r++) {
          const cols = rows[r].split(",").map((s) => s.replace(/^"|"$/g, "").trim());
          if (isChirp) {
            const rx_hz = parseMhz(cols[2]);
            if (!rx_hz) continue;
            const dStr = (cols[3] || "").trim();
            const offHz = parseMhz(cols[4]);
            let dup = 0, tx_hz = 0;
            if (dStr === "-") { dup = 1; tx_hz = Math.max(0, rx_hz - offHz); }
            else if (dStr === "+") { dup = 2; tx_hz = rx_hz + offHz; }
            else if (dStr === "split" && offHz) { dup = 3; tx_hz = offHz; }
            const modeStr = (cols[10] || "FM").toUpperCase().replace("NFM", "FM");
            const mIdx = MODE_NAMES.indexOf(modeStr);
            const toneMode = (cols[5] || "").toLowerCase();
            const rTone = cols[6] ? Math.round(parseFloat(cols[6]) * 10) : 0;
            const cTone = cols[7] ? Math.round(parseFloat(cols[7]) * 10) : 0;
            chans.push({
              name: (cols[1] || `CH${cols[0] || r}`).slice(0, 15),
              zone: zoneOf("CHIRP"),
              rx_hz, tx_hz, mode: mIdx >= 0 ? mIdx : 6, dup,
              ctcss_tx: (toneMode === "tone" || toneMode === "tsql") ? rTone : 0,
              ctcss_rx: toneMode === "tsql" ? (cTone || rTone) : 0,
              dm_cc: 1, dm_ts: 1, dmr_bp_key: 0, tg: 0, p25_nac: 0,
              dstar_ur: "", dstar_rpt1: "", dstar_rpt2: "",
              filter_hz: 0, step_idx: 0, preamp: 0, tx_power: 0,
              flags: (cols[13] === "S" ? MEM_F_SKIP : 0) | (dStr === "off" ? MEM_F_RX_ONLY : 0),
            });
            continue;
          }
          const rx_hz = parseMhz(cols[2]);
          if (!rx_hz) continue;
          const mIdx = MODE_NAMES.indexOf((cols[4] || "FM").toUpperCase());
          chans.push({
            name: (cols[0] || "").slice(0, 15),
            zone: zoneOf(cols[1]),
            rx_hz,
            tx_hz: parseMhz(cols[3]),
            mode: mIdx >= 0 ? mIdx : 6,
            dup: parseInt(cols[5], 10) || 0,
            ctcss_tx: cols[6] ? Math.round(parseFloat(cols[6]) * 10) : 0,
            ctcss_rx: cols[7] ? Math.round(parseFloat(cols[7]) * 10) : 0,
            dm_cc: parseInt(cols[8], 10) || 0,
            dm_ts: parseInt(cols[9], 10) || 0,
            dmr_bp_key: Math.max(0, Math.min(255, parseInt(cols[19], 10) || 0)),
            tg: parseInt(cols[10], 10) || 0,
            p25_nac: cols[11] ? parseInt(cols[11], 16) || 0 : 0,
            dstar_ur: (cols[12] || "").slice(0, 8),
            dstar_rpt1: (cols[13] || "").slice(0, 8),
            dstar_rpt2: (cols[14] || "").slice(0, 8),
            filter_hz: parseInt(cols[15], 10) || 0,
            step_idx: 0,
            preamp: parseInt(cols[16], 10) || 0,
            tx_power: parseInt(cols[17], 10) || 0,
            flags: parseInt(cols[18], 10) || 0,
          });
        }
        memZones = zones.length ? zones : ["General"];
        memChans = chans;
      }
      memSelectedZone = -1;
      memDirty = true;
      renderMemAll("Importé");
    } catch (err) {
      alert(`Erreur import : ${err.message}`);
    }
  });

  $("btn-mem-preset").addEventListener("click", () => {
    const ensureZone = (name) => {
      let i = memZones.indexOf(name);
      if (i < 0 && memZones.length < MEM_MAX_ZONES) { i = memZones.length; memZones.push(name); }
      return i >= 0 ? i : 0;
    };
    const zVhf = ensureZone("VHF-UHF FR");
    const zPmr = ensureZone("PMR446");
    const zDv = ensureZone("Numerique DV");
    const zTet = ensureZone("TETRA");
    const samples = [
      { name: "VHF Appel FM", rx_hz: 145500000, tx_hz: 0, mode: 6, zone: zVhf, flags: 0, dup: 0, filter_hz: 15000, step_idx: 0, preamp: 0, tx_power: 50, dm_cc: 0, dm_ts: 0, ctcss_tx: 0, ctcss_rx: 0, p25_nac: 0, tg: 0, dstar_ur: "", dstar_rpt1: "", dstar_rpt2: "" },
      { name: "UHF Appel FM", rx_hz: 433500000, tx_hz: 0, mode: 6, zone: zVhf, flags: 0, dup: 0, filter_hz: 15000, step_idx: 0, preamp: 0, tx_power: 50, dm_cc: 0, dm_ts: 0, ctcss_tx: 0, ctcss_rx: 0, p25_nac: 0, tg: 0, dstar_ur: "", dstar_rpt1: "", dstar_rpt2: "" },
      { name: "PMR446 Ch1", rx_hz: 446006250, tx_hz: 0, mode: 6, zone: zPmr, flags: MEM_F_RX_ONLY, dup: 0, filter_hz: 10000, step_idx: 0, preamp: 0, tx_power: 0, dm_cc: 0, dm_ts: 0, ctcss_tx: 0, ctcss_rx: 0, p25_nac: 0, tg: 0, dstar_ur: "", dstar_rpt1: "", dstar_rpt2: "" },
      { name: "PMR446 Ch8", rx_hz: 446093750, tx_hz: 0, mode: 6, zone: zPmr, flags: MEM_F_RX_ONLY, dup: 0, filter_hz: 10000, step_idx: 0, preamp: 0, tx_power: 0, dm_cc: 0, dm_ts: 0, ctcss_tx: 0, ctcss_rx: 0, p25_nac: 0, tg: 0, dstar_ur: "", dstar_rpt1: "", dstar_rpt2: "" },
      { name: "DMR Direct FR", rx_hz: 433450000, tx_hz: 0, mode: 9, zone: zDv, flags: MEM_F_GROUP, dup: 0, filter_hz: 0, step_idx: 0, preamp: 0, tx_power: 50, dm_cc: 1, dm_ts: 1, ctcss_tx: 0, ctcss_rx: 0, p25_nac: 0, tg: 208, dstar_ur: "", dstar_rpt1: "", dstar_rpt2: "" },
      { name: "D-STAR Simplex", rx_hz: 433400000, tx_hz: 0, mode: 8, zone: zDv, flags: 0, dup: 0, filter_hz: 0, step_idx: 0, preamp: 0, tx_power: 50, dm_cc: 0, dm_ts: 0, ctcss_tx: 0, ctcss_rx: 0, p25_nac: 0, tg: 0, dstar_ur: "CQCQCQ", dstar_rpt1: "", dstar_rpt2: "" },
      { name: "TETRA 427.9625", rx_hz: 427962500, tx_hz: 0, mode: 15, zone: zTet, flags: MEM_F_RX_ONLY, dup: 0, filter_hz: 0, step_idx: 0, preamp: 0, tx_power: 0, dm_cc: 0, dm_ts: 0, ctcss_tx: 0, ctcss_rx: 0, p25_nac: 0, tg: 0, dstar_ur: "", dstar_rpt1: "", dstar_rpt2: "" },
    ];
    samples.forEach((s) => { if (memChans.length < MEM_MAX_CHANS) memChans.push(s); });
    memDirty = true;
    renderMemAll("Exemples ajoutés");
  });

  /* ============================================================================
   * MMDVM / Pi-Star USB Admin Panel (DVGW.TXT + Station + Wi-Fi + Live Control)
   * ============================================================================ */
  const GW_PROTOS = ["DMR", "YSF", "DCS", "REF", "M17", "P25", "NXDN"];
  const PISTAR_FR_PACK = [
    { proto: "DMR",  name: "BM 2081 France",   host: "2081.master.brandmeister.network", port: 62031, arg: "208",   pass: "passw0rd" },
    { proto: "DMR",  name: "BM 2081 RI49",     host: "2081.master.brandmeister.network", port: 62031, arg: "20899", pass: "passw0rd" },
    { proto: "DMR",  name: "BM 2081 Monde 91", host: "2081.master.brandmeister.network", port: 62031, arg: "91",    pass: "passw0rd" },
    { proto: "DMR",  name: "BM 2082 France",   host: "2082.master.brandmeister.network", port: 62031, arg: "208",   pass: "passw0rd" },
    { proto: "DMR",  name: "FreeDMR France",   host: "alpes-grenoble.ovh",               port: 62031, arg: "208",   pass: "passw0rd" },
    { proto: "DMR",  name: "ADN 2081 Franco",  host: "2081.adn.systems",                 port: 62031, arg: "208",   pass: "passw0rd" },
    { proto: "DMR",  name: "TGIF Network",     host: "tgif.network",                     port: 62031, arg: "31665", pass: "passw0rd" },
    { proto: "YSF",  name: "FR-YSF-France",    host: "5.196.88.239",                     port: 42000, arg: "",      pass: "" },
    { proto: "YSF",  name: "FR-YSF-LinuxFr",   host: "82.65.127.86",                     port: 42000, arg: "",      pass: "" },
    { proto: "YSF",  name: "US-North America", host: "44.15.64.11",                      port: 42000, arg: "",      pass: "" },
    { proto: "DCS",  name: "DCS033 C (FR)",    host: "164.132.230.151",                  port: 30051, arg: "C",     pass: "" },
    { proto: "DCS",  name: "XLX208 C (FR)",    host: "51.68.235.95",                     port: 30051, arg: "C",     pass: "" },
    { proto: "DCS",  name: "XLX933 C (FR)",    host: "51.254.33.194",                    port: 30051, arg: "C",     pass: "" },
    { proto: "REF",  name: "REF014 C (FR)",    host: "192.155.87.220",                   port: 20001, arg: "C",     pass: "" },
    { proto: "REF",  name: "REF001 C (World)", host: "104.237.157.7",                    port: 20001, arg: "C",     pass: "" },
    { proto: "M17",  name: "M17-FRA C",        host: "m17-fra.f5dan.fr",                 port: 17100, arg: "C",     pass: "" },
    { proto: "M17",  name: "M17-M17 C World",  host: "107.191.121.105",                  port: 17000, arg: "C",     pass: "" },
    { proto: "P25",  name: "P25 10200 World",  host: "44.15.64.11",                      port: 41000, arg: "10200", pass: "" },
    { proto: "NXDN", name: "NXDN 65000 World", host: "176.9.1.168",                      port: 41400, arg: "65000", pass: "" },
  ];

  let gwEntries = PISTAR_FR_PACK.map((x) => ({ ...x }));
  let gwFilter = "ALL";

  function gwGroupOf(p) {
    if (p === "DCS" || p === "REF" || p === "XLX") return "DSTAR";
    return p;
  }

  function renderGwTable() {
    const tb = $("gw-tbody");
    if (!tb) return;
    tb.innerHTML = "";
    const countEl = $("gw-count");
    if (countEl) countEl.textContent = `${gwEntries.length} / 128`;
    gwEntries.forEach((e, idx) => {
      if (gwFilter !== "ALL" && gwGroupOf(e.proto) !== gwFilter) return;
      const tr = document.createElement("tr");
      const opts = GW_PROTOS.map((p) => `<option value="${p}"${p === e.proto ? " selected" : ""}>${p}</option>`).join("");
      tr.innerHTML = `
        <td class="mono muted">${idx + 1}</td>
        <td><select class="input-select gw-e-proto" style="padding:3px 6px">${opts}</select></td>
        <td><input type="text" class="input-text gw-e-name" maxlength="19" style="width:140px" value="${e.name.replace(/"/g, "&quot;")}"></td>
        <td><input type="text" class="input-text mono gw-e-host" maxlength="43" style="width:220px" value="${e.host.replace(/"/g, "&quot;")}"></td>
        <td><input type="number" class="input-text mono gw-e-port" style="width:74px" value="${e.port}"></td>
        <td><input type="text" class="input-text mono gw-e-arg" maxlength="8" style="width:76px" value="${String(e.arg || "").replace(/"/g, "&quot;")}"></td>
        <td><input type="text" class="input-text mono gw-e-pass" maxlength="23" style="width:120px" value="${String(e.pass || "").replace(/"/g, "&quot;")}"></td>
        <td>
          <button type="button" class="btn btn-ghost btn-sm gw-e-go gw-usb" ${radio.connected ? "" : "disabled"} title="Connecter ce serveur">Go</button>
          <button type="button" class="btn btn-danger btn-sm gw-e-del" title="Supprimer">✕</button>
        </td>`;
      tr.querySelector(".gw-e-proto").addEventListener("change", (ev) => { e.proto = ev.target.value; });
      tr.querySelector(".gw-e-name").addEventListener("input", (ev) => { e.name = ev.target.value; });
      tr.querySelector(".gw-e-host").addEventListener("input", (ev) => { e.host = ev.target.value; });
      tr.querySelector(".gw-e-port").addEventListener("input", (ev) => { e.port = parseInt(ev.target.value, 10) || 0; });
      tr.querySelector(".gw-e-arg").addEventListener("input", (ev) => { e.arg = ev.target.value; });
      tr.querySelector(".gw-e-pass").addEventListener("input", (ev) => { e.pass = ev.target.value; });
      tr.querySelector(".gw-e-del").addEventListener("click", () => { gwEntries.splice(idx, 1); renderGwTable(); });
      tr.querySelector(".gw-e-go").addEventListener("click", async () => {
        try {
          const out = await radio.command(`dvgw connect ${idx + 1}`, 4000);
          $("gw-live-out").textContent = out.trim();
        } catch (err) { $("gw-live-out").textContent = err.message; }
      });
      tb.appendChild(tr);
    });
  }

  function parseDvgwTxt(text) {
    const out = [];
    for (const rawLine of text.split(/\r?\n/)) {
      const line = rawLine.trim();
      if (!line || line.startsWith("#")) continue;
      const c = line.split(",").map((s) => s.trim());
      if (c.length < 4) continue;
      let p = c[0].toUpperCase();
      if (p === "XLX" || p === "DSTAR" || p === "D-STAR") p = "DCS";
      if (p === "DPLUS") p = "REF";
      if (!GW_PROTOS.includes(p)) continue;
      out.push({ proto: p, name: c[1].slice(0, 19), host: c[2].slice(0, 43), port: parseInt(c[3], 10) || 0, arg: c[4] || "", pass: c[5] || "" });
      if (out.length >= 128) break;
    }
    return out;
  }

  function buildDvgwTxt() {
    const lines = ["# Open705 MMDVM/Pi-Star presets: PROTO,NAME,HOST,PORT,MOD_OR_TG,PASS"];
    for (const e of gwEntries.slice(0, 128)) {
      if (!e.name || !e.host || !e.port) continue;
      const clean = (s) => String(s || "").replace(/[,;\r\n]/g, " ").trim();
      lines.push(`${e.proto},${clean(e.name)},${clean(e.host)},${e.port},${clean(e.arg)},${e.proto === "DMR" ? clean(e.pass) : ""}`);
    }
    return lines.join("\r\n") + "\r\n";
  }

  document.querySelectorAll(".gw-filter").forEach((b) => {
    b.addEventListener("click", () => {
      gwFilter = b.dataset.grp;
      document.querySelectorAll(".gw-filter").forEach((x) => {
        x.classList.toggle("btn-primary", x === b);
        x.classList.toggle("btn-ghost", x !== b);
      });
      renderGwTable();
    });
  });

  if ($("btn-gw-add")) {
    $("btn-gw-add").addEventListener("click", () => {
      if (gwEntries.length >= 128) return;
      const p = gwFilter === "ALL" ? "DMR" : (gwFilter === "DSTAR" ? "DCS" : gwFilter);
      const port = p === "DMR" ? 62031 : p === "YSF" ? 42000 : p === "DCS" ? 30051 : p === "REF" ? 20001 : p === "M17" ? 17000 : p === "P25" ? 41000 : 41400;
      gwEntries.push({ proto: p, name: "Nouveau " + p, host: "", port, arg: p === "DMR" ? "208" : (p === "DCS" || p === "REF" || p === "M17" ? "C" : ""), pass: p === "DMR" ? "passw0rd" : "" });
      renderGwTable();
    });

    $("btn-gw-pistar").addEventListener("click", () => {
      const bmPass = gwEntries.find((e) => e.proto === "DMR" && e.pass && e.pass !== "passw0rd")?.pass || "passw0rd";
      gwEntries = PISTAR_FR_PACK.map((x) => ({
        ...x,
        pass: (x.proto === "DMR" && x.host.includes("brandmeister")) ? bmPass : x.pass,
      }));
      renderGwTable();
    });

    $("btn-gw-load").addEventListener("click", async () => {
      try {
        const raw = await radio.getFile("DVGW.TXT");
        const txt = new TextDecoder().decode(raw);
        const list = parseDvgwTxt(txt);
        if (list.length) gwEntries = list;
        renderGwTable();
        $("gw-live-out").textContent = `DVGW.TXT lu (${list.length} passerelles)`;
      } catch (err) { $("gw-live-out").textContent = `Erreur lecture DVGW.TXT : ${err.message}`; }
    });

    $("btn-gw-push").addEventListener("click", async () => {
      try {
        const bytes = new TextEncoder().encode(buildDvgwTxt());
        const res = await radio.putFile("DVGW.TXT", bytes, Date.now());
        const rel = await radio.command("dvgw reload", 4000);
        $("gw-live-out").textContent = `${res.message}\n${rel.trim()}`;
        await refreshSdList();
      } catch (err) { $("gw-live-out").textContent = `Erreur envoi : ${err.message}`; }
    });

    $("btn-gw-read-st").addEventListener("click", async () => {
      try {
        const out = await radio.command("station", 3000);
        const mCall = out.match(/call=(\S+)/), mDmr = out.match(/dmr=(\d+)/), mP25 = out.match(/p25=(\d+)/), mNxdn = out.match(/nxdn=(\d+)/);
        if (mCall && mCall[1] !== "-") $("gw-call").value = mCall[1];
        if (mDmr) $("gw-dmr-id").value = mDmr[1];
        if (mP25) $("gw-p25-id").value = mP25[1];
        if (mNxdn) $("gw-nxdn-id").value = mNxdn[1];
        const w = await radio.command("wifi", 3000);
        const mSsid = w.match(/network "([^"]+)"/);
        if (mSsid) $("gw-ssid").value = mSsid[1];
        $("gw-st-msg").textContent = out.trim();
      } catch (err) { $("gw-st-msg").textContent = err.message; }
    });

    $("btn-gw-save-st").addEventListener("click", async () => {
      try {
        const call = ($("gw-call").value || "").trim().toUpperCase().replace(/[^A-Z0-9-]/g, "").slice(0, 8);
        const dmr = parseInt($("gw-dmr-id").value, 10) || 0;
        const p25 = parseInt($("gw-p25-id").value, 10) || 0;
        const nxdn = parseInt($("gw-nxdn-id").value, 10) || 0;
        const cmd = `station${call ? " call " + call : ""} dmr ${dmr} p25 ${p25} nxdn ${nxdn}`;
        const out = await radio.command(cmd, 3000);
        $("gw-st-msg").textContent = out.trim();
      } catch (err) { $("gw-st-msg").textContent = err.message; }
    });

    $("btn-gw-wifi").addEventListener("click", async () => {
      const ssid = ($("gw-ssid").value || "").trim();
      const pw = ($("gw-wpass").value || "").trim();
      if (!ssid) return;
      try {
        const out = await radio.command(`wifi join ${ssid} ${pw}`.trim(), 5000);
        $("gw-st-msg").textContent = out.trim().split("\n")[0];
      } catch (err) { $("gw-st-msg").textContent = err.message; }
    });

    $("btn-gw-status").addEventListener("click", async () => {
      try { $("gw-live-out").textContent = (await radio.command("dvgw status", 3000)).trim(); }
      catch (err) { $("gw-live-out").textContent = err.message; }
    });

    $("btn-gw-tg").addEventListener("click", async () => {
      const tg = parseInt($("gw-quick-tg").value, 10);
      if (isNaN(tg)) return;
      try { $("gw-live-out").textContent = (await radio.command(`dvgw tg ${tg}`, 4000)).trim(); }
      catch (err) { $("gw-live-out").textContent = err.message; }
    });

    $("btn-gw-parrot").addEventListener("click", async () => {
      $("gw-quick-tg").value = "9990";
      try { $("gw-live-out").textContent = (await radio.command("dvgw tg 9990", 4000)).trim(); }
      catch (err) { $("gw-live-out").textContent = err.message; }
    });

    $("btn-gw-stop").addEventListener("click", async () => {
      try { $("gw-live-out").textContent = (await radio.command("dvgw stop", 3000)).trim(); }
      catch (err) { $("gw-live-out").textContent = err.message; }
    });

    $("btn-gw-ids").addEventListener("click", () => $("gw-ids-file").click());
    $("gw-ids-file").addEventListener("change", async () => {
      const f = $("gw-ids-file").files[0];
      $("gw-ids-file").value = "";
      if (!f) return;
      try {
        const bytes = new Uint8Array(await f.arrayBuffer());
        await sendOneFile("IDS.BIN", bytes, f.lastModified, 1, 1);
        $("gw-live-out").textContent = `IDS.BIN injecté (${fmtSize(bytes.length)})`;
        await refreshSdList();
      } catch (err) { $("gw-live-out").textContent = `Erreur IDS.BIN : ${err.message}`; }
    });
  }

  /* ---- Offline OpenStreetMap MAP.BIN Generator & APRS Control ---- */
  const MAP_TILE_SZ = 128;
  const MAP_MAX_TILES = 1500;
  let generatedMapBin = null;

  function previewZoomFor(radKm) {
    if (radKm >= 1200) return 5;
    if (radKm >= 700) return 6;
    if (radKm >= 350) return 7;
    if (radKm >= 150) return 8;
    if (radKm >= 80) return 9;
    return 10;
  }

  function latLonToTile(lat, lon, z) {
    const n = Math.pow(2, z);
    const x = Math.floor(((lon + 180) / 360) * n);
    const rad = (lat * Math.PI) / 180;
    const y = Math.floor(((1 - Math.log(Math.tan(rad) + 1 / Math.cos(rad)) / Math.PI) / 2) * n);
    return { x: Math.max(0, Math.min(n - 1, x)), y: Math.max(0, Math.min(n - 1, y)) };
  }

  function styleNeedsKey(style) {
    return style.startsWith("tf_") || style.startsWith("mt_");
  }

  function tileUrl(style, z, x, y) {
    const sub = ["a", "b", "c"][(x + y) % 3];
    const key = ($("map-apikey")?.value || "").trim();
    if (style === "dark") return `https://${sub}.basemaps.cartocdn.com/dark_all/${z}/${x}/${y}.png`;
    if (style === "ign") return `https://data.geopf.fr/wmts?SERVICE=WMTS&REQUEST=GetTile&VERSION=1.0.0&LAYER=GEOGRAPHICALGRIDSYSTEMS.PLANIGNV2&STYLE=normal&TILEMATRIXSET=PM&FORMAT=image/png&TILEMATRIX=${z}&TILEROW=${y}&TILECOL=${x}`;
    if (style === "topo") return `https://${sub}.tile.opentopomap.org/${z}/${x}/${y}.png`;
    if (style === "osm") return `https://tile.openstreetmap.org/${z}/${x}/${y}.png`;
    if (style === "tf_outdoors") return `https://tile.thunderforest.com/outdoors/${z}/${x}/${y}.png?apikey=${encodeURIComponent(key)}`;
    if (style === "tf_landscape") return `https://tile.thunderforest.com/landscape/${z}/${x}/${y}.png?apikey=${encodeURIComponent(key)}`;
    if (style === "mt_outdoor") return `https://api.maptiler.com/maps/outdoor-v2/256/${z}/${x}/${y}.png?key=${encodeURIComponent(key)}`;
    if (style === "mt_sat") return `https://api.maptiler.com/maps/hybrid/256/${z}/${x}/${y}.jpg?key=${encodeURIComponent(key)}`;
    return `https://${sub}.basemaps.cartocdn.com/rastertiles/voyager/${z}/${x}/${y}.png`;
  }

  function computeTileList() {
    const lat = parseFloat($("map-lat")?.value) || 47.4736;
    const lon = parseFloat($("map-lon")?.value) || -0.5542;
    const radKm = parseFloat($("map-radius")?.value) || 50;
    const zooms = Array.from(document.querySelectorAll(".map-z:checked")).map((c) => parseInt(c.value, 10)).sort((a, b) => a - b);
    const list = [];
    for (const z of zooms) {
      // Smart radius cap per zoom so 1000-1500 km maps cover whole Europe at Z6/Z7
      // while keeping Z8 (<=600 km), Z10 (<=100 km) and Z12 (<=25 km) crisp and fast.
      const effRad = z <= 7 ? radKm : z === 8 ? Math.min(radKm, 600) : z <= 10 ? Math.min(radKm, 100) : Math.min(radKm, 25);
      const effDLat = effRad / 111.0;
      const effDLon = effRad / (111.0 * Math.max(0.2, Math.cos((lat * Math.PI) / 180)));
      const t0 = latLonToTile(Math.min(84, lat + effDLat), Math.max(-179.9, lon - effDLon), z);
      const t1 = latLonToTile(Math.max(-84, lat - effDLat), Math.min(179.9, lon + effDLon), z);
      const x0 = Math.min(t0.x, t1.x), x1 = Math.max(t0.x, t1.x);
      const y0 = Math.min(t0.y, t1.y), y1 = Math.max(t0.y, t1.y);
      for (let x = x0; x <= x1; x++) {
        for (let y = y0; y <= y1; y++) {
          list.push({ z, x, y });
        }
      }
    }
    return { lat, lon, zooms, list };
  }

  function updateMapEstimate() {
    if (!$("map-est")) return;
    const { zooms, list } = computeTileList();
    const capped = Math.min(list.length, MAP_MAX_TILES);
    const bytes = 512 + capped * (MAP_TILE_SZ * MAP_TILE_SZ * 2);
    const warn = list.length > MAP_MAX_TILES ? ` (limité à ${MAP_MAX_TILES} tuiles)` : "";
    $("map-est").textContent = zooms.length
      ? `Estimation : ${capped} tuiles (${zooms.map((z) => "Z" + z).join(", ")}) ≈ ${fmtSize(bytes)}${warn}`
      : "Sélectionnez au moins un niveau de zoom.";
  }

  async function loadImageTile(url) {
    const res = await fetch(url, { mode: "cors" });
    if (!res.ok) throw new Error(`HTTP ${res.status}`);
    const blob = await res.blob();
    return createImageBitmap(blob);
  }

  function drawPreviewCenter() {
    const cvs = $("map-preview");
    if (!cvs) return;
    const ctx = cvs.getContext("2d");
    const lat = parseFloat($("map-lat").value) || 47.4736;
    const lon = parseFloat($("map-lon").value) || -0.5542;
    const radKm = parseFloat($("map-radius")?.value) || 50;
    const style = $("map-style").value;
    const z = previewZoomFor(radKm);
    const n = Math.pow(2, z);
    const fx = ((lon + 180) / 360) * n * MAP_TILE_SZ;
    const rad = (lat * Math.PI) / 180;
    const fy = ((1 - Math.log(Math.tan(rad) + 1 / Math.cos(rad)) / Math.PI) / 2) * n * MAP_TILE_SZ;
    const wx0 = Math.round(fx - cvs.width / 2);
    const wy0 = Math.round(fy - cvs.height / 2);
    ctx.fillStyle = "#0a0f18";
    ctx.fillRect(0, 0, cvs.width, cvs.height);
    const tx0 = Math.floor(wx0 / MAP_TILE_SZ), tx1 = Math.floor((wx0 + cvs.width - 1) / MAP_TILE_SZ);
    const ty0 = Math.floor(wy0 / MAP_TILE_SZ), ty1 = Math.floor((wy0 + cvs.height - 1) / MAP_TILE_SZ);
    for (let ty = ty0; ty <= ty1; ty++) {
      for (let tx = tx0; tx <= tx1; tx++) {
        const wtx = ((tx % n) + n) % n;
        if (ty < 0 || ty >= n) continue;
        loadImageTile(tileUrl(style, z, wtx, ty)).then((bmp) => {
          ctx.drawImage(bmp, tx * MAP_TILE_SZ - wx0, ty * MAP_TILE_SZ - wy0, MAP_TILE_SZ, MAP_TILE_SZ);
          bmp.close();
          ctx.strokeStyle = "#40ceec";
          ctx.lineWidth = 1.5;
          ctx.beginPath();
          ctx.arc(cvs.width / 2, cvs.height / 2, 6, 0, Math.PI * 2);
          ctx.stroke();
        }).catch(() => {});
      }
    }
  }

  if ($("btn-map-build")) {
    try {
      const savedKey = localStorage.getItem("open705_map_apikey");
      if (savedKey && $("map-apikey")) $("map-apikey").value = savedKey;
    } catch (_) {}

    const syncApiKeyUi = () => {
      const st = $("map-style").value;
      const key = ($("map-apikey")?.value || "").trim();
      if (styleNeedsKey(st) && !key) {
        $("map-status").textContent = "Ce style nécessite une clé API gratuite (Thunderforest ou MapTiler) dans le champ ci-dessus — ou choisissez Voyager / IGN France / OpenTopoMap (sans clé).";
      }
    };

    if ($("map-apikey")) {
      $("map-apikey").addEventListener("input", () => {
        try { localStorage.setItem("open705_map_apikey", $("map-apikey").value.trim()); } catch (_) {}
      });
      $("map-apikey").addEventListener("change", () => { syncApiKeyUi(); drawPreviewCenter(); });
    }
    if ($("btn-map-key-toggle")) {
      $("btn-map-key-toggle").addEventListener("click", () => {
        const inp = $("map-apikey");
        if (inp) inp.type = inp.type === "password" ? "text" : "password";
      });
    }

    ["map-lat", "map-lon", "map-radius", "map-style"].forEach((id) => {
      $(id).addEventListener("change", () => { updateMapEstimate(); syncApiKeyUi(); drawPreviewCenter(); });
    });
    document.querySelectorAll(".map-z").forEach((c) => c.addEventListener("change", updateMapEstimate));

    $("map-preview").addEventListener("click", (ev) => {
      const rect = ev.target.getBoundingClientRect();
      const dx = ((ev.clientX - rect.left) / rect.width) * 320 - 160;
      const dy = ((ev.clientY - rect.top) / rect.height) * 180 - 90;
      const lat = parseFloat($("map-lat").value) || 47.4736;
      const lon = parseFloat($("map-lon").value) || -0.5542;
      const radKm = parseFloat($("map-radius")?.value) || 50;
      const pz = previewZoomFor(radKm);
      const degPerPx = 360 / (Math.pow(2, pz) * MAP_TILE_SZ);
      $("map-lon").value = (lon + dx * degPerPx).toFixed(4);
      $("map-lat").value = Math.max(-80, Math.min(80, lat - dy * degPerPx * Math.cos((lat * Math.PI) / 180))).toFixed(4);
      updateMapEstimate();
      drawPreviewCenter();
    });

    $("btn-map-search").addEventListener("click", async () => {
      const q = ($("map-search").value || "").trim();
      if (!q) return;
      $("map-status").textContent = `Recherche "${q}" sur Nominatim…`;
      try {
        const r = await fetch(`https://nominatim.openstreetmap.org/search?format=json&limit=1&q=${encodeURIComponent(q)}`);
        const arr = await r.json();
        if (!arr || !arr.length) { $("map-status").textContent = "Lieu introuvable."; return; }
        $("map-lat").value = parseFloat(arr[0].lat).toFixed(4);
        $("map-lon").value = parseFloat(arr[0].lon).toFixed(4);
        $("map-status").textContent = `Centré sur : ${arr[0].display_name}`;
        updateMapEstimate();
        drawPreviewCenter();
      } catch (err) { $("map-status").textContent = `Erreur Nominatim : ${err.message}`; }
    });

    $("btn-map-build").addEventListener("click", async () => {
      const { lat, lon, zooms, list } = computeTileList();
      if (!list.length) { $("map-status").textContent = "Sélectionnez au moins un niveau de zoom."; return; }
      const style = $("map-style").value;
      if (styleNeedsKey(style) && !($("map-apikey")?.value || "").trim()) {
        $("map-status").textContent = "Clé API requise pour ce style (collez votre clé Thunderforest/MapTiler ou choisissez un style sans clé : Voyager, IGN France, OpenTopoMap).";
        return;
      }
      const picked = list.slice(0, MAP_MAX_TILES);
      picked.sort((a, b) => (a.z - b.z) || (a.x - b.x) || (a.y - b.y));

      const off = document.createElement("canvas");
      off.width = MAP_TILE_SZ;
      off.height = MAP_TILE_SZ;
      const octx = off.getContext("2d", { willReadFrequently: true });

      const tilesOk = [];
      $("btn-map-build").disabled = true;
      for (let i = 0; i < picked.length; i += 4) {
        const batch = picked.slice(i, i + 4);
        await Promise.all(batch.map(async (t) => {
          try {
            const bmp = await loadImageTile(tileUrl(style, t.z, t.x, t.y));
            octx.drawImage(bmp, 0, 0, MAP_TILE_SZ, MAP_TILE_SZ);
            bmp.close();
            const rgba = octx.getImageData(0, 0, MAP_TILE_SZ, MAP_TILE_SZ).data;
            const rgb565 = new Uint8Array(MAP_TILE_SZ * MAP_TILE_SZ * 2);
            for (let p = 0, q = 0; p < rgba.length; p += 4, q += 2) {
              const v = ((rgba[p] & 0xf8) << 8) | ((rgba[p + 1] & 0xfc) << 3) | (rgba[p + 2] >> 3);
              rgb565[q] = v & 0xff;
              rgb565[q + 1] = (v >> 8) & 0xff;
            }
            tilesOk.push({ z: t.z, x: t.x, y: t.y, data: rgb565 });
          } catch (_) { /* skip failed tile */ }
        }));
        $("map-status").textContent = `Téléchargement tuiles OSM : ${Math.min(i + 4, picked.length)} / ${picked.length} (${tilesOk.length} OK)…`;
      }
      $("btn-map-build").disabled = false;
      if (!tilesOk.length) { $("map-status").textContent = "Aucune tuile téléchargée (vérifiez la connexion Internet)."; return; }

      tilesOk.sort((a, b) => (a.z - b.z) || (a.x - b.x) || (a.y - b.y));
      const indexOff = 32;
      const dataOff = Math.ceil((indexOff + tilesOk.length * 16) / 512) * 512;
      const tileBytes = MAP_TILE_SZ * MAP_TILE_SZ * 2;
      const totalSize = dataOff + tilesOk.length * tileBytes;
      const out = new Uint8Array(totalSize);
      const dv = new DataView(out.buffer);
      const magic = "O705MAP1";
      for (let i = 0; i < 8; i++) out[i] = magic.charCodeAt(i);
      dv.setUint16(8, MAP_TILE_SZ, true);
      dv.setUint16(10, tilesOk.length, true);
      dv.setInt32(12, Math.round(lat * 1e6), true);
      dv.setInt32(16, Math.round(lon * 1e6), true);
      const radKm = parseFloat($("map-radius")?.value) || 50;
      out[20] = zooms[0];
      out[21] = zooms[zooms.length - 1];
      out[22] = (radKm >= 500 && zooms.includes(7)) ? 7 : zooms.includes(8) && radKm >= 250 ? 8 : zooms.includes(10) ? 10 : zooms[0];
      out[23] = 0;
      dv.setUint32(24, indexOff, true);
      dv.setUint32(28, dataOff, true);

      for (let i = 0; i < tilesOk.length; i++) {
        const t = tilesOk[i];
        const eOff = indexOff + i * 16;
        const dOff = dataOff + i * tileBytes;
        out[eOff] = t.z;
        dv.setUint32(eOff + 4, t.x, true);
        dv.setUint32(eOff + 8, t.y, true);
        dv.setUint32(eOff + 12, dOff, true);
        out.set(t.data, dOff);
      }

      generatedMapBin = out;
      $("btn-map-dl").disabled = false;
      $("btn-map-push").disabled = !radio.connected;
      $("map-status").textContent = `MAP.BIN prêt : ${tilesOk.length} tuiles (${fmtSize(out.length)}), Z${zooms[0]}..Z${zooms[zooms.length - 1]} © OpenStreetMap contributors.`;
      drawPreviewCenter();
    });

    $("btn-map-dl").addEventListener("click", () => {
      if (!generatedMapBin) return;
      const a = document.createElement("a");
      a.href = URL.createObjectURL(new Blob([generatedMapBin], { type: "application/octet-stream" }));
      a.download = "MAP.BIN";
      a.click();
    });

    $("btn-map-push").addEventListener("click", async () => {
      if (!generatedMapBin) { $("map-status").textContent = "Cliquez d'abord sur Générer MAP.BIN."; return; }
      try {
        $("map-status").textContent = `Envoi MAP.BIN (${fmtSize(generatedMapBin.length)}) vers IC-705…`;
        const res = await radio.putFile("MAP.BIN", generatedMapBin, Date.now(), (sent, tot) => {
          $("map-status").textContent = `Envoi MAP.BIN : ${Math.round((sent * 100) / tot)}% (${fmtSize(sent)} / ${fmtSize(tot)})`;
        });
        const rel = await radio.command("aprs reload", 4000);
        $("map-status").textContent = `${res.message} (${res.elapsed} s) • ${rel.trim()}`;
        $("aprs-out").textContent = (await radio.command("aprs", 4000)).trim();
        await refreshSdList();
      } catch (err) { $("map-status").textContent = `Erreur envoi MAP.BIN : ${err.message}`; }
    });

    $("btn-aprs-status").addEventListener("click", async () => {
      try { $("aprs-out").textContent = (await radio.command("aprs", 3000)).trim(); }
      catch (err) { $("aprs-out").textContent = err.message; }
    });
    $("btn-aprs-open").addEventListener("click", async () => {
      try { $("aprs-out").textContent = (await radio.command("aprs map", 3000)).trim(); }
      catch (err) { $("aprs-out").textContent = err.message; }
    });
    $("btn-aprs-tx").addEventListener("click", async () => {
      try { $("aprs-out").textContent = (await radio.command("aprs tx", 3000)).trim(); }
      catch (err) { $("aprs-out").textContent = err.message; }
    });
    $("btn-aprs-test").addEventListener("click", async () => {
      try { $("aprs-out").textContent = (await radio.command("aprs test", 4000)).trim(); }
      catch (err) { $("aprs-out").textContent = err.message; }
    });

    updateMapEstimate();
    drawPreviewCenter();
  }

  /* =====================================================================
   * TAB: MESHCORE HELTEC V3 (Flasher + Full USB Admin + IC-705 Channels & Discovery)
   * ===================================================================== */
  if ($("panel-meshcore")) {
    let mcPort = null;
    let mcReader = null;
    let mcWriter = null;
    let mcReadBuf = "";
    let mcClosing = false;
    const mcEnc = new TextEncoder();
    const mcDec = new TextDecoder("utf-8", { fatal: false });

    const MC_RADIO_PRESETS = {
      eu_narrow: { freq: "869.618", bw: "62.5", sf: "8",  cr: "8" },
      eu_long:   { freq: "869.525", bw: "250",  sf: "11", cr: "5" },
      eu_med:    { freq: "869.525", bw: "125",  sf: "9",  cr: "5" },
    };

    function mcSetHeltecUi(connected) {
      document.querySelectorAll(".mc-heltec").forEach((b) => { b.disabled = !connected; });
      $("btn-mc-usb-disconnect").hidden = !connected;
      $("btn-mc-usb-connect").disabled = connected;
    }

    function mcLog(line) {
      const el = $("mc-usb-log");
      if (!el) return;
      el.textContent += (el.textContent && !el.textContent.endsWith("\n") ? "\n" : "") + line;
      el.scrollTop = el.scrollHeight;
    }

    function mcCleanReply(raw, sentCmd) {
      const lines = raw.split(/\r?\n/).map((s) => s.trim()).filter(Boolean);
      const filtered = lines.filter((l) => l !== sentCmd);
      const line = filtered.find((l) => l.startsWith(">")) || filtered[filtered.length - 1] || "";
      return line.replace(/^>\s*/, "").trim();
    }

    function bytesToBinStr(u8) {
      const parts = [];
      const chunk = 0x8000;
      for (let i = 0; i < u8.length; i += chunk) {
        parts.push(String.fromCharCode.apply(null, u8.subarray(i, i + chunk)));
      }
      return parts.join("");
    }

    async function mcUsbDisconnect() {
      mcClosing = true;
      try { if (mcReader) { await mcReader.cancel(); mcReader.releaseLock(); } } catch (_) {}
      try { if (mcWriter) { mcWriter.releaseLock(); } } catch (_) {}
      try { if (mcPort) { await mcPort.close(); } } catch (_) {}
      mcPort = null; mcReader = null; mcWriter = null;
      mcSetHeltecUi(false);
    }

    async function mcUsbReadLoop() {
      try {
        while (!mcClosing && mcReader) {
          const { value, done } = await mcReader.read();
          if (done) break;
          if (value && value.length) {
            mcReadBuf += mcDec.decode(value, { stream: true });
            if (mcReadBuf.length > 8192) mcReadBuf = mcReadBuf.slice(-4096);
          }
        }
      } catch (_) {}
    }

    async function mcUsbCmd(cmd, waitMs = 450) {
      if (!mcWriter) throw new Error("Heltec V3 non connecté en USB");
      mcReadBuf = "";
      await mcWriter.write(mcEnc.encode(cmd + "\r"));
      await new Promise((r) => setTimeout(r, waitMs));
      return mcReadBuf.trim();
    }

    async function mcQueryAllHeltec() {
      const out = await mcUsbCmd("get wifi.info", 550);
      const m = out.match(/\{[^\r\n]+\}/);
      if (m) {
        try {
          const j = JSON.parse(m[0]);
          mcLog(`AP Direct : ${j.ap_ssid} -> ${j.ap_ip}:${j.port}`);
          mcLog(`Box Wi-Fi : ${j.sta_ssid || "(non configuré)"} | ${j.sta_ok ? "CONNECTÉ -> " + j.sta_ip + ":" + j.port : "non connecté"}`);
          if (j.sta_ssid) $("mc-wifi-ssid").value = j.sta_ssid;
          if (j.sta_ok && j.sta_ip) $("mc-ic-ip").value = j.sta_ip;
          else if (j.ap_ip) $("mc-ic-ip").value = j.ap_ip;
        } catch (_) {}
      } else {
        mcLog(out || "(aucune réponse — vérifiez que le firmware MeshCore Open705 est flashé)");
      }

      const nm = mcCleanReply(await mcUsbCmd("get name", 350), "get name");
      if (nm) {
        $("mc-node-name").value = nm;
        mcLog(`Nœud : ${nm}`);
      }
      const bn = mcCleanReply(await mcUsbCmd("get ble.name", 350), "get ble.name");
      if (bn) $("mc-ble-name").value = bn;

      const rad = mcCleanReply(await mcUsbCmd("get radio", 350), "get radio");
      const rm = rad.match(/([\d.]+)\s*,\s*([\d.]+)\s*,\s*(\d+)\s*,\s*(\d+)/);
      if (rm) {
        $("mc-radio-freq").value = rm[1];
        $("mc-radio-bw").value = rm[2];
        $("mc-radio-sf").value = rm[3];
        $("mc-radio-cr").value = rm[4];
        const presetSel = $("mc-radio-preset");
        let matched = "custom";
        for (const [k, p] of Object.entries(MC_RADIO_PRESETS)) {
          if (Math.abs(parseFloat(p.freq) - parseFloat(rm[1])) < 0.002 &&
              Math.abs(parseFloat(p.bw) - parseFloat(rm[2])) < 0.5 &&
              p.sf === rm[3] && p.cr === rm[4]) {
            matched = k;
            break;
          }
        }
        presetSel.value = matched;
        mcLog(`Radio LoRa : ${rm[1]} MHz | BW ${rm[2]} kHz | SF${rm[3]} | CR4/${rm[4]}`);
      }

      const tx = mcCleanReply(await mcUsbCmd("get tx", 300), "get tx");
      if (/^-?\d+$/.test(tx)) {
        $("mc-radio-tx").value = tx;
        mcLog(`Puissance TX : ${tx} dBm`);
      }
      const rxg = mcCleanReply(await mcUsbCmd("get radio.rxgain", 300), "get radio.rxgain");
      if (rxg) $("mc-radio-rxboost").checked = rxg.toLowerCase().includes("on");
    }

    $("mc-radio-preset").addEventListener("change", () => {
      const p = MC_RADIO_PRESETS[$("mc-radio-preset").value];
      if (!p) return;
      $("mc-radio-freq").value = p.freq;
      $("mc-radio-bw").value = p.bw;
      $("mc-radio-sf").value = p.sf;
      $("mc-radio-cr").value = p.cr;
    });

    $("btn-mc-usb-connect").addEventListener("click", async () => {
      if (!("serial" in navigator)) { mcLog("Web Serial non supporté (utilisez Chrome / Edge)."); return; }
      try {
        await mcUsbDisconnect();
        mcPort = await navigator.serial.requestPort({ filters: [{ usbVendorId: 0x10c4, usbProductId: 0xea60 }] })
          .catch(() => navigator.serial.requestPort());
        await mcPort.open({ baudRate: 115200 });
        try { await mcPort.setSignals({ dataTerminalReady: false, requestToSend: false }); } catch (_) {}
        mcClosing = false;
        mcWriter = mcPort.writable.getWriter();
        mcReader = mcPort.readable.getReader();
        mcUsbReadLoop();
        mcSetHeltecUi(true);
        $("mc-usb-log").textContent = "Connecté au Heltec V3 (115200 bauds).\n";
        const ver = mcCleanReply(await mcUsbCmd("ver", 450), "ver");
        if (ver) mcLog("Firmware : " + ver);
        await mcQueryAllHeltec();
      } catch (err) {
        mcLog("Connexion annulée / erreur : " + err.message);
        await mcUsbDisconnect();
      }
    });

    $("btn-mc-usb-disconnect").addEventListener("click", async () => {
      await mcUsbDisconnect();
      mcLog("Déconnecté du Heltec V3.");
    });

    $("btn-mc-usb-info").addEventListener("click", async () => {
      try { await mcQueryAllHeltec(); }
      catch (err) { mcLog("Erreur : " + err.message); }
    });

    $("btn-mc-usb-reboot").addEventListener("click", async () => {
      try {
        mcLog("Redémarrage du Heltec V3…");
        await mcUsbCmd("reboot", 300);
        await new Promise((r) => setTimeout(r, 5000));
        await mcQueryAllHeltec();
      } catch (err) { mcLog("Erreur : " + err.message); }
    });

    $("btn-mc-usb-save").addEventListener("click", async () => {
      const ssid = ($("mc-wifi-ssid").value || "").trim();
      const pwd = $("mc-wifi-pwd").value || "";
      if (!ssid) { mcLog("Indiquez le SSID Wi-Fi de votre box (2,4 GHz)."); return; }
      try {
        mcLog(`Envoi SSID « ${ssid} »…`);
        await mcUsbCmd(`set wifi.ssid ${ssid}`, 450);
        if (pwd) {
          mcLog("Envoi mot de passe Wi-Fi…");
          await mcUsbCmd(`set wifi.pwd ${pwd}`, 450);
        }
        await mcUsbCmd("set wifi.enabled 1", 450);
        mcLog("Redémarrage du Heltec V3 et attente de l'adresse IP (8 s)…");
        await mcUsbCmd("reboot", 300);
        await new Promise((r) => setTimeout(r, 8000));
        await mcQueryAllHeltec();
      } catch (err) {
        mcLog("Erreur configuration Wi-Fi : " + err.message);
      }
    });

    $("btn-mc-id-save").addEventListener("click", async () => {
      const nm = ($("mc-node-name").value || "").trim();
      const bn = ($("mc-ble-name").value || "").trim();
      const pin = ($("mc-ble-pin").value || "").trim();
      try {
        if (nm) mcLog("Nom nœud : " + mcCleanReply(await mcUsbCmd(`set name ${nm}`, 400), `set name ${nm}`));
        if (bn) mcLog("Nom BLE : " + mcCleanReply(await mcUsbCmd(`set ble.name ${bn}`, 400), `set ble.name ${bn}`));
        if (/^\d{6}$/.test(pin)) mcLog("PIN BLE : " + mcCleanReply(await mcUsbCmd(`set pin ${pin}`, 400), `set pin ${pin}`));
      } catch (err) { mcLog("Erreur identité : " + err.message); }
    });

    $("btn-mc-radio-save").addEventListener("click", async () => {
      const freq = ($("mc-radio-freq").value || "").trim();
      const bw = ($("mc-radio-bw").value || "").trim();
      const sf = ($("mc-radio-sf").value || "").trim();
      const cr = ($("mc-radio-cr").value || "").trim();
      const tx = ($("mc-radio-tx").value || "").trim();
      const rxg = $("mc-radio-rxboost").checked ? "on" : "off";
      try {
        const r1 = mcCleanReply(await mcUsbCmd(`set radio ${freq},${bw},${sf},${cr}`, 450), "");
        const r2 = mcCleanReply(await mcUsbCmd(`set tx ${tx}`, 350), "");
        const r3 = mcCleanReply(await mcUsbCmd(`set radio.rxgain ${rxg}`, 350), "");
        mcLog(`Radio : ${r1} | TX : ${r2} | RX Boost : ${r3}`);
        mcLog("Redémarrage du Heltec V3 pour appliquer la radio (5 s)…");
        await mcUsbCmd("reboot", 300);
        await new Promise((r) => setTimeout(r, 5000));
        await mcQueryAllHeltec();
      } catch (err) { mcLog("Erreur radio : " + err.message); }
    });

    $("btn-mc-cli-send").addEventListener("click", async () => {
      const cmd = ($("mc-cli-in").value || "").trim();
      if (!cmd) return;
      try {
        mcLog(`> ${cmd}`);
        const out = await mcUsbCmd(cmd, 500);
        mcLog(out || "(pas de réponse)");
        $("mc-cli-in").value = "";
      } catch (err) { mcLog("Erreur CLI : " + err.message); }
    });
    $("mc-cli-in").addEventListener("keydown", (e) => {
      if (e.key === "Enter") { e.preventDefault(); $("btn-mc-cli-send").click(); }
    });

    /* WebSerial ESP32-S3 Flasher (esptool-js) */
    $("btn-mc-flash").addEventListener("click", async () => {
      if (!("serial" in navigator)) { $("mc-flash-status").textContent = "Web Serial requis (Chrome / Edge)."; return; }
      const mode = $("mc-flash-mode").value;
      const baud = parseInt($("mc-baud").value, 10) || 115200;
      const url = mode === "merged"
        ? "./firmware/meshcore/Heltec_v3_open705_wifi-v1.19.0-merged.bin"
        : "./firmware/meshcore/Heltec_v3_open705_wifi-v1.19.0.bin";
      const addr = mode === "merged" ? 0x0 : 0x10000;
      const statusEl = $("mc-flash-status");
      const progWrap = $("mc-prog-wrap");
      const progBar = $("mc-prog-bar");
      const btn = $("btn-mc-flash");

      await mcUsbDisconnect();
      let port = null;
      let transport = null;
      btn.disabled = true;
      progWrap.hidden = false;
      progBar.style.width = "0%";
      $("mc-usb-log").textContent = "";

      try {
        statusEl.textContent = "Téléchargement du firmware MeshCore Open705…";
        const resp = await fetch(url, { cache: "no-store" });
        if (!resp.ok) throw new Error(`HTTP ${resp.status} sur ${url}`);
        const binBytes = new Uint8Array(await resp.arrayBuffer());
        mcLog(`Firmware prêt : ${fmtSize(binBytes.length)} -> 0x${addr.toString(16)}`);

        statusEl.textContent = "Chargement esptool-js…";
        const { ESPLoader, Transport } = await import("https://cdn.jsdelivr.net/npm/esptool-js@0.4.5/bundle.js");

        statusEl.textContent = "Sélectionnez le port USB du Heltec V3 (CP2102)…";
        port = await navigator.serial.requestPort({ filters: [{ usbVendorId: 0x10c4, usbProductId: 0xea60 }] })
          .catch(() => navigator.serial.requestPort());
        transport = new Transport(port, true);

        const term = {
          clean: () => {},
          writeLine: (d) => mcLog(String(d)),
          write: (d) => {
            const s = String(d).replace(/\r/g, "");
            if (s.trim()) mcLog(s.trim());
          },
        };
        const loader = new ESPLoader({ transport, baudrate: baud, romBaudrate: 115200, terminal: term });
        statusEl.textContent = `Connexion ESP32-S3 (${baud} bauds)…`;
        await loader.main();

        statusEl.textContent = "Écriture flash en cours…";
        await loader.writeFlash({
          fileArray: [{ data: bytesToBinStr(binBytes), address: addr }],
          flashSize: "keep",
          eraseAll: false,
          compress: true,
          reportProgress: (_i, written, total) => {
            const pct = Math.min(100, Math.round((written * 100) / Math.max(1, total)));
            progBar.style.width = `${pct}%`;
            statusEl.textContent = `Flashage Heltec V3 : ${pct}% (${fmtSize(written)} / ${fmtSize(total)})`;
          },
        });

        try {
          await transport.setDTR(false);
          await transport.setRTS(true);
          await new Promise((r) => setTimeout(r, 120));
          await transport.setRTS(false);
        } catch (_) {}
        try { await transport.disconnect(); } catch (_) {}
        progBar.style.width = "100%";
        statusEl.textContent = "Flashage terminé ! Le Heltec V3 redémarre (MeshCore Open705). Cliquez à droite sur « Connecter Heltec V3 » pour régler le Wi-Fi et la radio.";
        mcLog("OK — Flashage terminé et redémarré.");
      } catch (err) {
        statusEl.textContent = `Erreur flashage : ${err.message} (essayez 115200 bauds, maintenez BOOT+RST, ou utilisez esptool local ci-dessous).`;
        mcLog("ERREUR : " + err.message);
        try { if (transport) await transport.disconnect(); else if (port) await port.close(); } catch (_) {}
      } finally {
        btn.disabled = false;
      }
    });

    /* IC-705 Open705 MeshCore link, channel manager (0..7), discovery & messages */
    async function refreshMcChannels() {
      const tb = $("mc-ch-tbody");
      if (!radio.connected) return;
      try {
        const out = await radio.command("meshcore ch", 3000);
        const rows = [];
        for (const line of out.split(/\r?\n/)) {
          const m = line.match(/ch\s+(\d+)(\s*\*)?:\s+(.+?)\s+\[([0-9a-fA-F]{32})\]/);
          if (m) {
            rows.push({ idx: parseInt(m[1], 10), active: !!m[2], name: m[3].trim(), key: m[4] });
          }
        }
        if (!rows.length) {
          tb.innerHTML = '<tr><td colspan="4" class="muted">Aucun canal actif reçu (vérifiez que l\'IC-705 est connecté au Heltec V3).</td></tr>';
          return;
        }
        tb.innerHTML = rows.map((r) => {
          const badge = r.active ? ' <span class="status-pill status-ok" style="padding:1px 6px;font-size:11px">ACTIF</span>' : "";
          const delBtn = r.idx > 0 ? `<button type="button" class="btn btn-danger btn-sm mc-ch-del" data-idx="${r.idx}">Suppr.</button>` : "";
          return `<tr>
            <td class="mono">${r.idx}</td>
            <td><strong>${escapeHtml(r.name)}</strong>${badge}</td>
            <td class="mono small muted" title="${r.key}">${r.key.slice(0, 8)}…${r.key.slice(-4)}</td>
            <td class="act" style="white-space:nowrap">
              <button type="button" class="btn btn-ghost btn-sm mc-ch-use" data-idx="${r.idx}">Activer</button>
              ${delBtn}
            </td>
          </tr>`;
        }).join("");
        tb.querySelectorAll(".mc-ch-use").forEach((b) => {
          b.addEventListener("click", async () => {
            try {
              $("mc-ic-out").textContent = (await radio.command(`meshcore ch ${b.dataset.idx}`, 3000)).trim();
              await refreshMcChannels();
            } catch (err) { $("mc-ic-out").textContent = err.message; }
          });
        });
        tb.querySelectorAll(".mc-ch-del").forEach((b) => {
          b.addEventListener("click", async () => {
            if (!confirm(`Supprimer le canal slot ${b.dataset.idx} sur le Heltec V3 ?`)) return;
            try {
              $("mc-ic-out").textContent = (await radio.command(`meshcore ch del ${b.dataset.idx}`, 3000)).trim();
              await new Promise((r) => setTimeout(r, 400));
              await refreshMcChannels();
            } catch (err) { $("mc-ic-out").textContent = err.message; }
          });
        });
      } catch (err) {
        tb.innerHTML = `<tr><td colspan="4" class="muted">Erreur : ${escapeHtml(err.message)}</td></tr>`;
      }
    }

    async function refreshMcNodes() {
      const tb = $("mc-nodes-tbody");
      if (!radio.connected) return;
      try {
        const out = await radio.command("meshcore nodes", 3000);
        const rows = [];
        for (const line of out.split(/\r?\n/)) {
          const m = line.match(/^\s*\d+:\s+(.+?)\s+\|\s+(\S+)\s+\|\s+hops=(\d+)(?:\s+\|\s+(-?\d+),(-?\d+))?/);
          if (m) {
            const hops = parseInt(m[3], 10);
            const gps = (m[4] !== undefined) ? `${(parseInt(m[4], 10) / 1e6).toFixed(4)}, ${(parseInt(m[5], 10) / 1e6).toFixed(4)}` : "—";
            rows.push({ name: m[1].trim(), type: m[2], hops: hops === 255 ? "Direct/Flood" : `${hops}`, gps });
          }
        }
        if (!rows.length) {
          tb.innerHTML = '<tr><td colspan="4" class="muted">Aucun nœud encore reçu. Cliquez sur « Découvrir nœuds proches ».</td></tr>';
          return;
        }
        tb.innerHTML = rows.map((r) => `<tr>
          <td><strong>${escapeHtml(r.name)}</strong></td>
          <td class="mono">${escapeHtml(r.type)}</td>
          <td class="mono">${escapeHtml(r.hops)}</td>
          <td class="mono small muted">${escapeHtml(r.gps)}</td>
        </tr>`).join("");
      } catch (err) {
        tb.innerHTML = `<tr><td colspan="4" class="muted">Erreur : ${escapeHtml(err.message)}</td></tr>`;
      }
    }

    async function refreshMcMsgs() {
      if (!radio.connected) return;
      try {
        const out = await radio.command("meshcore msgs", 3000);
        $("mc-msgs-out").textContent = out.trim() || "Aucun message.";
      } catch (err) { $("mc-msgs-out").textContent = err.message; }
    }

    $("btn-mc-ic-apply").addEventListener("click", async () => {
      const ip = ($("mc-ic-ip").value || "").trim();
      const port = ($("mc-ic-port").value || "5000").trim();
      if (!ip) { $("mc-ic-out").textContent = "Indiquez l'adresse IP du Heltec V3."; return; }
      try {
        const r1 = await radio.command(`meshcore host ${ip} ${port}`, 3000);
        const r2 = await radio.command("meshcore on", 3000);
        await new Promise((r) => setTimeout(r, 1500));
        const r3 = await radio.command("meshcore", 3000);
        $("mc-ic-out").textContent = [r1, r2, r3].map((x) => x.trim()).filter(Boolean).join("\n");
        await refreshMcChannels();
        await refreshMcNodes();
      } catch (err) { $("mc-ic-out").textContent = err.message; }
    });

    $("btn-mc-ic-direct").addEventListener("click", async () => {
      try {
        $("mc-ic-ip").value = "192.168.4.1";
        $("mc-ic-port").value = "5000";
        const r1 = await radio.command("wifi join MeshCore-705 open705mesh", 4000);
        const r2 = await radio.command("meshcore host 192.168.4.1 5000", 3000);
        const r3 = await radio.command("meshcore on", 3000);
        $("mc-ic-out").textContent = [
          "Mode Direct Terrain activé (SSID MeshCore-705 -> 192.168.4.1:5000) :",
          r1.trim(), r2.trim(), r3.trim(),
        ].filter(Boolean).join("\n");
      } catch (err) { $("mc-ic-out").textContent = err.message; }
    });

    $("btn-mc-ic-status").addEventListener("click", async () => {
      try {
        $("mc-ic-out").textContent = (await radio.command("meshcore", 3000)).trim();
        await refreshMcChannels();
      } catch (err) { $("mc-ic-out").textContent = err.message; }
    });
    $("btn-mc-ic-open").addEventListener("click", async () => {
      try { $("mc-ic-out").textContent = (await radio.command("meshcore open", 3000)).trim(); }
      catch (err) { $("mc-ic-out").textContent = err.message; }
    });
    $("btn-mc-ic-discover").addEventListener("click", async () => {
      try {
        const r = await radio.command("meshcore discover", 3000);
        $("mc-ic-out").textContent = r.trim() + "\nÉcoute des réponses 0-hop 868 MHz (3,5 s)…";
        await new Promise((res) => setTimeout(res, 3500));
        const nb = await radio.command("meshcore nearby", 3000);
        await refreshMcNodes();
        await refreshMcChannels();
        const st = await radio.command("meshcore", 3000);
        $("mc-ic-out").textContent = [nb.trim(), st.trim()].filter(Boolean).join("\n");
      } catch (err) { $("mc-ic-out").textContent = err.message; }
    });
    $("btn-mc-ic-adv").addEventListener("click", async () => {
      try { $("mc-ic-out").textContent = (await radio.command("meshcore advert", 3000)).trim(); }
      catch (err) { $("mc-ic-out").textContent = err.message; }
    });

    $("btn-mc-ch-refresh").addEventListener("click", refreshMcChannels);
    $("btn-mc-ch-add-hash").addEventListener("click", async () => {
      let name = ($("mc-ch-hash").value || "").trim().replace(/\s+/g, "");
      if (!name) { $("mc-ic-out").textContent = "Indiquez un nom de canal (ex. #france)."; return; }
      if (!name.startsWith("#")) name = "#" + name;
      try {
        const r = await radio.command(`meshcore ch add ${name}`, 3000);
        $("mc-ic-out").textContent = r.trim();
        $("mc-ch-hash").value = "";
        await new Promise((res) => setTimeout(res, 500));
        await refreshMcChannels();
      } catch (err) { $("mc-ic-out").textContent = err.message; }
    });

    $("btn-mc-ch-genkey").addEventListener("click", () => {
      const b = new Uint8Array(16);
      crypto.getRandomValues(b);
      $("mc-ch-priv-key").value = Array.from(b, (x) => x.toString(16).padStart(2, "0")).join("");
    });

    $("btn-mc-ch-set-priv").addEventListener("click", async () => {
      const slot = $("mc-ch-slot").value;
      const name = ($("mc-ch-priv-name").value || "").trim().replace(/\s+/g, "_");
      const key = ($("mc-ch-priv-key").value || "").trim().toLowerCase();
      if (!name || !/^[0-9a-f]{32}$/.test(key)) {
        $("mc-ic-out").textContent = "Indiquez un nom (sans espace) et une clé hex de 32 caractères (16 octets).";
        return;
      }
      try {
        const r = await radio.command(`meshcore ch set ${slot} ${name} ${key}`, 3000);
        $("mc-ic-out").textContent = r.trim();
        await new Promise((res) => setTimeout(res, 500));
        await refreshMcChannels();
      } catch (err) { $("mc-ic-out").textContent = err.message; }
    });

    $("btn-mc-nodes-refresh").addEventListener("click", refreshMcNodes);
    $("btn-mc-msgs-refresh").addEventListener("click", refreshMcMsgs);
    $("btn-mc-msg-send").addEventListener("click", async () => {
      const txt = ($("mc-msg-in").value || "").trim();
      if (!txt) return;
      try {
        const r = await radio.command(`meshcore send ${txt}`, 3000);
        $("mc-ic-out").textContent = r.trim();
        $("mc-msg-in").value = "";
        await new Promise((res) => setTimeout(res, 400));
        await refreshMcMsgs();
      } catch (err) { $("mc-ic-out").textContent = err.message; }
    });
    $("mc-msg-in").addEventListener("keydown", (e) => {
      if (e.key === "Enter") { e.preventDefault(); $("btn-mc-msg-send").click(); }
    });
  }

  /* Init */
  renderMemAll();
  renderGwTable();
  loadReleases();
})();

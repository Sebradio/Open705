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
    "IDS.BIN": "Base d'identifiants DMR/Ham",
    "WIFI.TXT": "Configuration Wi-Fi",
    "SETTINGS.BIN": "Réglages sauvegardés",
    "TETRAIDS.BIN": "Base d'IDs TETRA",
    "LAYOUT.JSC": "Mise en page écran",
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
    ];
    controls.forEach((c) => { c.disabled = !on; });
    document.querySelectorAll(".quick-cmd").forEach((b) => { b.disabled = !on; });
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

  /* ---- Releases & Same-Origin Firmware Manifest Loader (zero CORS!) ---- */
  async function loadReleases() {
    elRelSelect.innerHTML = `<option value="">Chargement des firmwares…</option>`;
    elRelAssets.innerHTML = `<p class="muted">Lecture du manifeste…</p>`;
    releases = [];

    // 1) Same-origin manifest hosted on GitHub Pages (./firmware/manifest.json): zero CORS, instant 1-click USB flash!
    try {
      const mr = await fetch("./firmware/manifest.json", { cache: "no-cache" });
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

    // 2) Also fetch GitHub Releases for history / direct DL links
    try {
      const r = await fetch(`https://api.github.com/repos/${GH_REPO}/releases`, {
        headers: { Accept: "application/vnd.github+json" },
      });
      if (r.ok) {
        const ghRels = await r.json();
        if (Array.isArray(ghRels)) {
          ghRels.forEach((rel) => releases.push(rel));
        }
      }
    } catch (_) {}

    if (releases.length === 0) {
      elRelSelect.innerHTML = `<option value="">Aucun firmware distant</option>`;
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
          <td class="act">${isDir ? "" : `<button type="button" class="btn btn-danger btn-sm">Supprimer</button>`}</td>
        `;
        const delBtn = tr.querySelector("button");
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

  /* Init */
  loadReleases();
})();

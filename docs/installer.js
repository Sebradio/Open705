/* Open705 by Sebradio — Local First-Time SD Installer (pure JS, zero upload)
 * Ports decoder/extract_streams.py, decoder/ic705_decode.py, hook/make_dat.py
 * and tools/dsp_split.py directly into the browser.
 * No proprietary Icom firmware leaves the user's computer.
 */
(function (root) {
  "use strict";

  const STOCK_BOOTSTRAP_MD5 = "9f97d0004c205a5d5bb247578098e153"; // IC-705 E/J 1.40 & 1.41
  const EXPECTED_HOOK_SHA256 = "c4afccbcdc21acae6e14821c18e948cfd125ebc81e4f4062627238b8777dccc7";
  const HOOK_AT = 0x5000;
  const HOOK_END = 0xFF00;
  const MAIN_START = 0x64;
  const MAIN_END = 0x9C0064;
  const MARKER_TEXT = "SX4075 V0.10-000";

  // ------------------------------------------------------------------ Helpers

  function readU32LE(u8, off) {
    return (
      u8[off] |
      (u8[off + 1] << 8) |
      (u8[off + 2] << 16) |
      (u8[off + 3] << 24)
    ) >>> 0;
  }

  function writeU32LE(u8, off, val) {
    u8[off] = val & 0xFF;
    u8[off + 1] = (val >>> 8) & 0xFF;
    u8[off + 2] = (val >>> 16) & 0xFF;
    u8[off + 3] = (val >>> 24) & 0xFF;
  }

  function writeU16LE(u8, off, val) {
    u8[off] = val & 0xFF;
    u8[off + 1] = (val >>> 8) & 0xFF;
  }

  function bytesToHex(u8, start, end) {
    const s = start || 0;
    const e = end === undefined ? u8.length : end;
    let out = "";
    for (let i = s; i < e; i++) {
      out += u8[i].toString(16).padStart(2, "0");
    }
    return out;
  }

  function eqBytes(u8, off, expected) {
    if (off + expected.length > u8.length) return false;
    for (let i = 0; i < expected.length; i++) {
      if (u8[off + i] !== expected[i]) return false;
    }
    return true;
  }

  function asciiOf(u8, off, len) {
    let s = "";
    for (let i = 0; i < len; i++) {
      const c = u8[off + i];
      s += c >= 32 && c < 127 ? String.fromCharCode(c) : ".";
    }
    return s;
  }

  function fmtSize(n) {
    if (n >= 1024 * 1024) return (n / (1024 * 1024)).toFixed(2) + " Mo";
    if (n >= 1024) return (n / 1024).toFixed(1) + " Ko";
    return n + " o";
  }

  // ------------------------------------------------------------------ MD5 (RFC 1321)

  const MD5_S = [
    7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
    5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
    4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
    6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
  ];
  const MD5_K = new Uint32Array(64);
  for (let i = 0; i < 64; i++) {
    MD5_K[i] = Math.floor(Math.abs(Math.sin(i + 1)) * 0x100000000) >>> 0;
  }

  function md5Bytes(input, start, end) {
    const sOff = start || 0;
    const len = (end === undefined ? input.length : end) - sOff;
    const nBlocks = ((len + 8) >>> 6) + 1;
    const bufLen = nBlocks << 6;
    const block = new Uint8Array(64);
    const view = new Uint32Array(block.buffer);

    let a0 = 0x67452301;
    let b0 = 0xEFCDAB89;
    let c0 = 0x98BADCFE;
    let d0 = 0x10325476;

    const fullBlocks = len >>> 6;
    for (let bi = 0; bi < nBlocks; bi++) {
      if (bi < fullBlocks) {
        const off = sOff + (bi << 6);
        block.set(input.subarray(off, off + 64), 0);
      } else {
        block.fill(0);
        const startByte = bi << 6;
        if (startByte <= len) {
          const rem = len - startByte;
          if (rem > 0) block.set(input.subarray(sOff + startByte, sOff + len), 0);
          if (rem < 64) block[rem] = 0x80;
        }
        if (bi === nBlocks - 1) {
          const bitLenLo = (len << 3) >>> 0;
          const bitLenHi = (len >>> 29) >>> 0;
          writeU32LE(block, 56, bitLenLo);
          writeU32LE(block, 60, bitLenHi);
        }
      }

      let a = a0, b = b0, c = c0, d = d0;
      for (let i = 0; i < 64; i++) {
        let f, g;
        if (i < 16) {
          f = (b & c) | (~b & d);
          g = i;
        } else if (i < 32) {
          f = (d & b) | (~d & c);
          g = (5 * i + 1) & 15;
        } else if (i < 48) {
          f = b ^ c ^ d;
          g = (3 * i + 5) & 15;
        } else {
          f = c ^ (b | ~d);
          g = (7 * i) & 15;
        }
        f = (f + a + MD5_K[i] + view[g]) >>> 0;
        const sh = MD5_S[i];
        const rot = ((f << sh) | (f >>> (32 - sh))) >>> 0;
        a = d;
        d = c;
        c = b;
        b = (b + rot) >>> 0;
      }
      a0 = (a0 + a) >>> 0;
      b0 = (b0 + b) >>> 0;
      c0 = (c0 + c) >>> 0;
      d0 = (d0 + d) >>> 0;
    }

    const out = new Uint8Array(16);
    writeU32LE(out, 0, a0);
    writeU32LE(out, 4, b0);
    writeU32LE(out, 8, c0);
    writeU32LE(out, 12, d0);
    return out;
  }

  function md5Hex(input, start, end) {
    return bytesToHex(md5Bytes(input, start, end));
  }

  async function sha256Hex(u8) {
    if (typeof crypto !== "undefined" && crypto.subtle) {
      const buf = await crypto.subtle.digest("SHA-256", u8);
      return bytesToHex(new Uint8Array(buf));
    }
    return null;
  }

  // ------------------------------------------------------------------ CRC32 (ZIP)

  const CRC32_TAB = new Uint32Array(256);
  for (let i = 0; i < 256; i++) {
    let c = i;
    for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ (c >>> 1) : c >>> 1;
    CRC32_TAB[i] = c >>> 0;
  }

  function crc32(u8) {
    let c = 0xFFFFFFFF;
    for (let i = 0; i < u8.length; i++) {
      c = CRC32_TAB[(c ^ u8[i]) & 0xFF] ^ (c >>> 8);
    }
    return (c ^ 0xFFFFFFFF) >>> 0;
  }

  // ------------------------------------------------------------------ Uncompressed ZIP builder

  function buildZip(entries) {
    // entries: [{ name: "IC-705/BOOT.BIN", data: Uint8Array }, ...]
    const enc = new TextEncoder();
    const localParts = [];
    const centralParts = [];
    let offset = 0;

    for (const entry of entries) {
      const nameBytes = enc.encode(entry.name.replace(/\\/g, "/"));
      const data = entry.data instanceof Uint8Array ? entry.data : new Uint8Array(entry.data);
      const crc = crc32(data);
      const size = data.length;

      const lh = new Uint8Array(30 + nameBytes.length);
      writeU32LE(lh, 0, 0x04034B50);
      writeU16LE(lh, 4, 20);
      writeU16LE(lh, 6, 0x0800); // UTF-8
      writeU16LE(lh, 8, 0); // STORE
      writeU16LE(lh, 10, 0);
      writeU16LE(lh, 12, 0x21);
      writeU32LE(lh, 14, crc);
      writeU32LE(lh, 18, size);
      writeU32LE(lh, 22, size);
      writeU16LE(lh, 26, nameBytes.length);
      writeU16LE(lh, 28, 0);
      lh.set(nameBytes, 30);

      localParts.push(lh, data);

      const ch = new Uint8Array(46 + nameBytes.length);
      writeU32LE(ch, 0, 0x02014B50);
      writeU16LE(ch, 4, 20);
      writeU16LE(ch, 6, 20);
      writeU16LE(ch, 8, 0x0800);
      writeU16LE(ch, 10, 0);
      writeU16LE(ch, 12, 0);
      writeU16LE(ch, 14, 0x21);
      writeU32LE(ch, 16, crc);
      writeU32LE(ch, 20, size);
      writeU32LE(ch, 24, size);
      writeU16LE(ch, 28, nameBytes.length);
      writeU16LE(ch, 30, 0);
      writeU16LE(ch, 32, 0);
      writeU16LE(ch, 34, 0);
      writeU16LE(ch, 36, 0);
      writeU32LE(ch, 38, 0);
      writeU32LE(ch, 42, offset);
      ch.set(nameBytes, 46);

      centralParts.push(ch);
      offset += lh.length + size;
    }

    let cdSize = 0;
    for (const p of centralParts) cdSize += p.length;

    const eocd = new Uint8Array(22);
    writeU32LE(eocd, 0, 0x06054B50);
    writeU16LE(eocd, 4, 0);
    writeU16LE(eocd, 6, 0);
    writeU16LE(eocd, 8, entries.length);
    writeU16LE(eocd, 10, entries.length);
    writeU32LE(eocd, 12, cdSize);
    writeU32LE(eocd, 16, offset);
    writeU16LE(eocd, 20, 0);

    const total = offset + cdSize + eocd.length;
    const out = new Uint8Array(total);
    let pos = 0;
    for (const p of localParts) { out.set(p, pos); pos += p.length; }
    for (const p of centralParts) { out.set(p, pos); pos += p.length; }
    out.set(eocd, pos);
    return out;
  }

  // ------------------------------------------------------------------ IC-705 DAT Codec

  function feedbackReverse(data, start, end, base, lastClear, key) {
    const lc = lastClear === undefined ? 255 : lastClear;
    const k = key === undefined ? 0x19 : key;
    const len = end - start;
    const out = new Uint8Array(len);
    let p = lc;
    for (let i = len - 1; i >= 0; i--) {
      out[i] = p;
      p = ((data[start + i] ^ p) - base - i + k) & 0xFF;
    }
    return { clear: out, iv: p };
  }

  function feedbackDecode(data, start, end, base, prev, key) {
    const k = key === undefined ? 0x19 : key;
    const len = end - start;
    const out = new Uint8Array(len);
    let p = prev & 0xFF;
    for (let i = 0; i < len; i++) {
      p = (data[start + i] ^ ((p + base + i - k) & 0xFF)) & 0xFF;
      out[i] = p;
    }
    return { clear: out, last: p };
  }

  function feedbackEncode(data, start, end, base, prev, key) {
    const k = key === undefined ? 0x19 : key;
    const len = end - start;
    const out = new Uint8Array(len);
    let p = prev & 0xFF;
    for (let i = 0; i < len; i++) {
      const ch = data[start + i];
      out[i] = (ch ^ ((p + base + i - k) & 0xFF)) & 0xFF;
      p = ch;
    }
    return { cipher: out, last: p };
  }

  function lzssDecode(data, expectedSize) {
    if (expectedSize <= 0 || expectedSize > 64 * 1024 * 1024) {
      throw new Error("Taille LZSS invalide : " + expectedSize);
    }
    const ring = new Uint8Array(4096);
    let cursor = 0xFEE;
    let pos = 0;
    let flags = 0;
    const out = new Uint8Array(expectedSize);
    let outPos = 0;

    while (outPos < expectedSize) {
      flags >>= 1;
      if ((flags & 256) === 0) {
        if (pos >= data.length) throw new Error("Flux LZSS tronqué");
        flags = data[pos++] | 0xFF00;
      }
      if (flags & 1) {
        if (pos >= data.length) throw new Error("Flux LZSS tronqué");
        const v = data[pos++];
        out[outPos++] = v;
        ring[cursor] = v;
        cursor = (cursor + 1) & 4095;
      } else {
        if (pos + 2 > data.length) throw new Error("Flux LZSS tronqué");
        const lo = data[pos++];
        const hi = data[pos++];
        const index = lo | ((hi & 0xF0) << 4);
        const len = Math.min((hi & 0x0F) + 3, expectedSize - outPos);
        for (let j = 0; j < len; j++) {
          const v = ring[(index + j) & 4095];
          out[outPos++] = v;
          ring[cursor] = v;
          cursor = (cursor + 1) & 4095;
        }
      }
    }
    return { data: out, consumed: pos };
  }

  function parseContainer(raw) {
    if (raw.length < 100 || raw[0] !== 0x44 || raw[1] !== 0x00 || raw[2] !== 0x77 || raw[3] !== 0x55) {
      throw new Error("Ce fichier n'est pas un conteneur firmware IC-705 (en-tête D\\0wU manquant).");
    }
    const mainSize = readU32LE(raw, 0x38);
    if (mainSize !== 0x9C0000) {
      throw new Error("Disposition IC-705 inattendue (mainSize = 0x" + mainSize.toString(16) + ").");
    }
    const aux1Size = readU32LE(raw, 0x44);
    const aux1Target = readU32LE(raw, 0x48);
    const aux2Size = readU32LE(raw, 0x4C);
    const aux2Target = readU32LE(raw, 0x50);
    const dspSize = readU32LE(raw, 0x54);
    const dspTarget = readU32LE(raw, 0x58);
    const wlanSize = readU32LE(raw, 0x5C);
    const wlanTarget = readU32LE(raw, 0x60);

    const expectedLen = 100 + mainSize + aux1Size + aux2Size + dspSize + wlanSize + 66;
    if (raw.length !== expectedLen) {
      throw new Error("Taille de fichier invalide (" + raw.length + " o, attendu " + expectedLen + " o).");
    }

    let p = 100 + mainSize;
    if (!eqBytes(raw, p, md5Bytes(raw, 100, p))) {
      throw new Error("MD5 principal invalide — le fichier est corrompu.");
    }
    const checks = { main: true };
    p += 16;

    const bundleStart = p;
    const parts = {};
    parts.aux1 = { offset: p, size: aux1Size, targetSize: aux1Target };
    p += aux1Size;
    parts.aux2 = { offset: p, size: aux2Size, targetSize: aux2Target };
    p += aux2Size;

    if (p === bundleStart) {
      for (let i = 0; i < 16; i++) {
        if (raw[p + i] !== 0) throw new Error("Bloc MD5 auxiliaire vide invalide.");
      }
      checks.auxiliary = "omitted_zero_placeholder";
    } else {
      if (!eqBytes(raw, p, md5Bytes(raw, bundleStart, p))) {
        throw new Error("MD5 auxiliaire invalide.");
      }
      checks.auxiliary = true;
    }
    p += 16;

    for (const [name, sz, tgt] of [["dsp", dspSize, dspTarget], ["wlan", wlanSize, wlanTarget]]) {
      if (!eqBytes(raw, p + sz, md5Bytes(raw, p, p + sz))) {
        throw new Error("MD5 " + name.toUpperCase() + " invalide.");
      }
      parts[name] = { offset: p, size: sz, targetSize: tgt };
      checks[name] = true;
      p += sz + 16;
    }
    if (raw.length - p !== 2) {
      throw new Error("Pied de conteneur invalide.");
    }
    return { size: raw.length, checks, parts };
  }

  function inspectOfficialDat(srcRaw) {
    const container = parseContainer(srcRaw);
    const { clear: bootRev, iv } = feedbackReverse(srcRaw, MAIN_START, 0x10064, 0x64);
    const vecOk = eqBytes(bootRev, 0, [0x18, 0xF0, 0x9F, 0xE5, 0x18, 0xF0, 0x9F, 0xE5]);
    if (!vecOk) {
      throw new Error("Vecteurs de démarrage (bootstrap) non reconnus.");
    }
    const bootMd5 = md5Hex(bootRev, 0, 0x10000);
    if (bootMd5 !== STOCK_BOOTSTRAP_MD5) {
      throw new Error(
        "Bootstrap non reconnu (MD5 " + bootMd5 + "). Ce fichier n'est pas un firmware IC-705 1.40/1.41 d'origine (ou il est déjà patché)."
      );
    }
    return { container, iv, bootMd5 };
  }

  function patchBytes(boot, at, oldArr, newArr) {
    if (!eqBytes(boot, at, oldArr)) {
      throw new Error(
        "Bootstrap 0x" + at.toString(16) + " : octets inattendus (" + bytesToHex(boot, at, at + oldArr.length) + ")."
      );
    }
    boot.set(newArr, at);
  }

  function u32Bytes(v) {
    const b = new Uint8Array(4);
    writeU32LE(b, 0, v);
    return b;
  }

  function ffBytes(n) {
    const b = new Uint8Array(n);
    b.fill(0xFF);
    return b;
  }

  function buildPatchedPackage(srcRaw, hookU8) {
    const { container, iv } = inspectOfficialDat(srcRaw);
    if (HOOK_AT + hookU8.length > HOOK_END) {
      throw new Error("hook.bin trop volumineux (" + hookU8.length + " o).");
    }

    const { clear: body } = feedbackDecode(srcRaw, MAIN_START, MAIN_END, 0x64, iv);
    const boot = body.slice(0, 0x10000);
    if (md5Hex(boot) !== STOCK_BOOTSTRAP_MD5) {
      throw new Error("Incohérence bootstrap après décodage complet.");
    }

    const stub = new Uint8Array(8);
    writeU32LE(stub, 0, 0xE51FF004);
    writeU32LE(stub, 4, 0x18005000);

    patchBytes(boot, 0x0088, u32Bytes(0x9BC), u32Bytes(0x9C4));
    patchBytes(boot, 0x49BC, ffBytes(8), stub);
    patchBytes(boot, 0x4944, u32Bytes(0xEBFFFF2A), u32Bytes(0xEB00001C));
    patchBytes(boot, HOOK_AT, ffBytes(hookU8.length), hookU8);

    if (asciiOf(boot, 0x4F00, 16) !== MARKER_TEXT) {
      throw new Error("Marqueur " + MARKER_TEXT + " altéré.");
    }
    for (let i = HOOK_END; i < 0x10000; i++) {
      if (boot[i] !== 0xFF) throw new Error("Zone finale 0xFF altérée à 0x" + i.toString(16));
    }

    body.set(boot, 0);
    const { cipher: stored } = feedbackEncode(body, 0, body.length, 0x64, iv);

    const out = new Uint8Array(srcRaw);
    out.set(stored, MAIN_START);
    out.set(md5Bytes(stored, 0, stored.length), MAIN_END);

    // Full round-trip verification (same check as hook/make_dat.py)
    const verifyContainer = parseContainer(out);
    if (!Object.values(verifyContainer.checks).every((v) => v === true || v === "omitted_zero_placeholder")) {
      throw new Error("Vérification finale du conteneur patché échouée.");
    }
    const { clear: verifyBoot, iv: verifyIv } = feedbackReverse(out, MAIN_START, 0x10064, 0x64);
    if (verifyIv !== iv || !eqBytes(verifyBoot, 0, boot)) {
      throw new Error("Vérification octet par octet du bootstrap patché échouée.");
    }

    return { data: out, md5: md5Hex(out), hookSize: hookU8.length, container };
  }

  function extractFpgaBin(srcRaw, existingContainer) {
    const container = existingContainer || parseContainer(srcRaw);
    const dsp = container.parts.dsp;
    if (!dsp || dsp.size <= 0) throw new Error("Section DSP/FPGA introuvable dans le fichier.");
    const domainIv = ((srcRaw[dsp.offset] ^ 0xFF) - 0x4B) & 0xFF;
    const { clear: lzssStream } = feedbackDecode(srcRaw, dsp.offset, dsp.offset + dsp.size, 0x64, domainIv);
    const { data: dspImg, consumed } = lzssDecode(lzssStream, dsp.targetSize);
    if (consumed !== lzssStream.length) {
      throw new Error("Flux LZSS DSP non consommé intégralement (" + consumed + "/" + lzssStream.length + ").");
    }
    if (dspImg.length !== 2 * 1024 * 1024) {
      throw new Error("Image DSP/FPGA invalide (" + dspImg.length + " o, attendu 2 Mo).");
    }
    const tag = asciiOf(dspImg, 0x180000, 8);
    let end = 0x200000;
    while (end > 0x180008 && dspImg[end - 1] === 0xFF) end--;
    const fpga = dspImg.slice(0x180008, end);
    return { data: fpga, tag };
  }

  // Export for Node.js verification tests
  if (typeof module !== "undefined" && module.exports) {
    module.exports = {
      STOCK_BOOTSTRAP_MD5,
      EXPECTED_HOOK_SHA256,
      md5Hex,
      parseContainer,
      inspectOfficialDat,
      buildPatchedPackage,
      extractFpgaBin,
      buildZip,
    };
  }

  // ------------------------------------------------------------------ Browser UI

  if (typeof document === "undefined") return;

  function init() {
    const panel = document.getElementById("panel-sdinst");
    if (!panel) return;

    const $ = (id) => document.getElementById(id);
    const logEl = $("sdinst-log");
    const progFill = $("sdinst-prog-fill");
    const progLabel = $("sdinst-prog-label");
    const progPct = $("sdinst-prog-pct");
    const datStatus = $("sdinst-dat-status");
    const bkpStatus = $("sdinst-bkp-status");
    const outStatus = $("sdinst-out-status");
    const fsWarn = $("sdinst-fs-warn");
    const ackCheck = $("sdinst-ack-backup");
    const datInput = $("sdinst-dat-file");
    const btnBkpZip = $("btn-sdinst-backup-zip");
    const btnBkpDir = $("btn-sdinst-backup-dir");
    const btnWriteSd = $("btn-sdinst-write-sd");
    const btnDlZip = $("btn-sdinst-dl-zip");
    const btnDlSdb = $("btn-sdinst-dl-sdb");
    const btnDlFpga = $("btn-sdinst-dl-fpga");
    const missingHint = $("sdinst-missing-hint");
    const pkgSummary = $("sdinst-pkg-summary");

    const hasDirPicker = typeof window.showDirectoryPicker === "function";
    if (!hasDirPicker && fsWarn) fsWarn.hidden = false;
    if (!hasDirPicker) {
      if (btnBkpZip) btnBkpZip.disabled = true;
      if (btnBkpDir) btnBkpDir.disabled = true;
      if (btnWriteSd) btnWriteSd.disabled = true;
    }

    let sdHandle = null;
    let datFile = null;
    let datBytes = null;
    let datName = "705E140.dat";
    let builtCache = null; // { patched, fpga, sdbName, openFiles, sdbSha, fpgaSha }

    function log(msg) {
      const ts = new Date().toLocaleTimeString("fr-FR");
      logEl.textContent += "[" + ts + "] " + msg + "\n";
      logEl.scrollTop = logEl.scrollHeight;
    }

    function setProgress(pct, label) {
      const p = Math.max(0, Math.min(100, Math.round(pct)));
      progFill.style.width = p + "%";
      progPct.textContent = p + " %";
      if (label) progLabel.textContent = label;
    }

    function triggerDownload(u8, filename, mime) {
      const blob = new Blob([u8], { type: mime || "application/octet-stream" });
      const url = URL.createObjectURL(blob);
      const a = document.createElement("a");
      a.href = url;
      a.download = filename;
      document.body.appendChild(a);
      a.click();
      a.remove();
      setTimeout(() => URL.revokeObjectURL(url), 5000);
    }

    function updateReadyState() {
      const ok = !!datBytes && !!ackCheck.checked;
      btnWriteSd.disabled = !ok || !hasDirPicker;
      btnDlZip.disabled = !ok;
      btnDlSdb.disabled = !datBytes;
      btnDlFpga.disabled = !datBytes;
      if (missingHint) {
        if (ok) {
          missingHint.innerHTML = "<span style=\"color:var(--green)\">✓ Prêt : cliquez sur <strong>Télécharger le ZIP complet (6 fichiers)</strong> ou <strong>Copier sur la carte SD</strong>.</span>";
        } else {
          const miss = [];
          if (!datBytes) miss.push("sélectionnez votre fichier <code>705E140.dat</code> (étape 2)");
          if (!ackCheck.checked) miss.push("cochez la case de confirmation (étape 1)");
          missingHint.innerHTML = "Pour activer les boutons principaux : " + miss.join(" et ") + ".";
        }
      }
    }

    async function fetchWithTimeout(url, timeoutMs) {
      const ctrl = new AbortController();
      const timer = setTimeout(() => ctrl.abort(), timeoutMs || 20000);
      try {
        return await fetch(url, { cache: "no-store", signal: ctrl.signal });
      } finally {
        clearTimeout(timer);
      }
    }

    async function pickSdRoot() {
      if (sdHandle) {
        try {
          if ((await sdHandle.queryPermission({ mode: "readwrite" })) === "granted") {
            return sdHandle;
          }
          if ((await sdHandle.requestPermission({ mode: "readwrite" })) === "granted") {
            return sdHandle;
          }
        } catch (_) {
          sdHandle = null;
        }
      }
      sdHandle = await window.showDirectoryPicker({ id: "open705-sd", mode: "readwrite" });
      return sdHandle;
    }

    async function collectIc705Entries(rootDir) {
      let icDir;
      try {
        icDir = await rootDir.getDirectoryHandle("IC-705", { create: false });
      } catch (_) {
        return [];
      }
      const list = [];
      async function walk(dir, rel) {
        for await (const [name, handle] of dir.entries()) {
          const path = rel ? rel + "/" + name : name;
          if (handle.kind === "file") {
            const f = await handle.getFile();
            list.push({ path: "IC-705/" + path, handle, size: f.size });
          } else if (handle.kind === "directory") {
            await walk(handle, path);
          }
        }
      }
      await walk(icDir, "");
      return list;
    }

    async function writeFileToDir(rootDir, relPath, u8) {
      const parts = relPath.split("/");
      let dir = rootDir;
      for (let i = 0; i < parts.length - 1; i++) {
        dir = await dir.getDirectoryHandle(parts[i], { create: true });
      }
      const fh = await dir.getFileHandle(parts[parts.length - 1], { create: true });
      const w = await fh.createWritable();
      await w.write(u8);
      await w.close();
    }

    // Load manifest summary right away so the user sees which 3 Open705 files will be included
    async function loadManifestInfo() {
      try {
        const res = await fetch("./firmware/manifest.json?ts=" + Date.now(), { cache: "no-store" });
        if (!res.ok) throw new Error("HTTP " + res.status);
        const m = await res.json();
        const names = (m.files || []).map((f) => f.name + " (" + fmtSize(f.size) + ")").join(" • ");
        pkgSummary.innerHTML =
          "Version Open705 incluse automatiquement : <strong>" + (m.version || "?") +
          "</strong> — <code>" + names + "</code>";
      } catch (e) {
        pkgSummary.textContent = "Impossible de lire firmware/manifest.json : " + e.message;
      }
    }
    loadManifestInfo();

    // ---- Step 1: Backup SD card ----

    async function backupToZip() {
      try {
        bkpStatus.textContent = "Sélection de la carte SD…";
        const rootDir = await pickSdRoot();
        const files = await collectIc705Entries(rootDir);
        if (!files.length) {
          bkpStatus.innerHTML = "<span class=\"hi-amber\">Aucun dossier <code>IC-705/</code> trouvé sur cette carte (carte vierge).</span>";
          log("Sauvegarde SD : aucun dossier IC-705 existant.");
          return;
        }
        setProgress(5, "Lecture de la carte SD pour sauvegarde…");
        const zipEntries = [];
        for (let i = 0; i < files.length; i++) {
          const item = files[i];
          const f = await item.handle.getFile();
          const buf = new Uint8Array(await f.arrayBuffer());
          zipEntries.push({ name: item.path, data: buf });
          setProgress(5 + ((i + 1) / files.length) * 85, "Sauvegarde : " + item.path);
        }
        const zip = buildZip(zipEntries);
        const stamp = new Date().toISOString().slice(0, 10);
        const fname = "IC705-SD-backup-" + stamp + ".zip";
        triggerDownload(zip, fname, "application/zip");
        setProgress(100, "Sauvegarde SD prête");
        bkpStatus.innerHTML = "<span style=\"color:var(--green)\">✓ Sauvegarde téléchargée : <code>" + fname + "</code> (" + files.length + " fichier(s), " + fmtSize(zip.length) + ").</span>";
        log("Sauvegarde SD ZIP créée : " + fname + " (" + files.length + " fichiers).");
      } catch (e) {
        if (e.name === "AbortError") return;
        bkpStatus.innerHTML = "<span style=\"color:var(--red)\">Erreur sauvegarde : " + e.message + "</span>";
        log("ERREUR sauvegarde : " + e.message);
      }
    }

    async function backupToFolder() {
      try {
        const rootDir = await pickSdRoot();
        const files = await collectIc705Entries(rootDir);
        if (!files.length) {
          bkpStatus.innerHTML = "<span class=\"hi-amber\">Aucun dossier <code>IC-705/</code> trouvé sur cette carte (carte vierge).</span>";
          log("Sauvegarde SD : aucun dossier IC-705 existant.");
          return;
        }
        const dstDir = await window.showDirectoryPicker({ id: "open705-backup", mode: "readwrite" });
        const stamp = "IC705-SD-backup-" + new Date().toISOString().slice(0, 10);
        const subDir = await dstDir.getDirectoryHandle(stamp, { create: true });
        for (let i = 0; i < files.length; i++) {
          const item = files[i];
          const f = await item.handle.getFile();
          const buf = new Uint8Array(await f.arrayBuffer());
          await writeFileToDir(subDir, item.path, buf);
          setProgress(((i + 1) / files.length) * 100, "Copie : " + item.path);
        }
        bkpStatus.innerHTML = "<span style=\"color:var(--green)\">✓ Sauvegarde copiée dans <code>" + stamp + "/</code> (" + files.length + " fichier(s)).</span>";
        log("Sauvegarde SD copiée vers " + stamp + " (" + files.length + " fichiers).");
      } catch (e) {
        if (e.name === "AbortError") return;
        bkpStatus.innerHTML = "<span style=\"color:var(--red)\">Erreur sauvegarde : " + e.message + "</span>";
        log("ERREUR sauvegarde dossier : " + e.message);
      }
    }

    if (btnBkpZip) btnBkpZip.addEventListener("click", backupToZip);
    if (btnBkpDir) btnBkpDir.addEventListener("click", backupToFolder);
    ackCheck.addEventListener("change", updateReadyState);

    // ---- Step 2: Select & verify official 705E140.dat ----

    datInput.addEventListener("change", async () => {
      builtCache = null;
      datBytes = null;
      outStatus.textContent = "";
      const f = datInput.files && datInput.files[0];
      if (!f) {
        datStatus.textContent = "Aucun fichier sélectionné.";
        updateReadyState();
        return;
      }
      datFile = f;
      datName = f.name || "705E140.dat";
      datStatus.textContent = "Vérification en cours (MD5 du conteneur et du bootstrap)…";
      setProgress(10, "Analyse de " + datName + "…");
      try {
        const raw = new Uint8Array(await f.arrayBuffer());
        await new Promise((r) => setTimeout(r, 15));
        const info = inspectOfficialDat(raw);
        datBytes = raw;
        const verTag = datName.toUpperCase().includes("J") ? "J (Japon)" : "E (Export)";
        datStatus.innerHTML =
          "<span style=\"color:var(--green)\">✓ Firmware officiel intact : <code>" + datName +
          "</code> (" + fmtSize(raw.length) + ", version " + verTag +
          ", bootstrap MD5 <code>" + info.bootMd5.slice(0, 12) + "…</code>).</span>";
        log("Firmware vérifié : " + datName + " (" + raw.length + " o, MD5 sections OK, bootstrap 1.40/1.41 confirmé).");
        setProgress(25, "Firmware officiel validé");
      } catch (e) {
        datStatus.innerHTML = "<span style=\"color:var(--red)\">✗ Refusé : " + e.message + "</span>";
        log("REFUSÉ (" + datName + ") : " + e.message);
        setProgress(0, "En attente d'un firmware officiel valide");
      }
      updateReadyState();
    });

    // ---- Step 3: Build 705SDB40.dat + FPGA.BIN + fetch Open705 3 files ----

    async function ensureBuilt() {
      if (!datBytes) throw new Error("Sélectionnez d'abord votre firmware officiel 705E140.dat.");
      if (builtCache) return builtCache;

      setProgress(30, "Téléchargement de hook.bin…");
      const hookRes = await fetchWithTimeout("./firmware/hook.bin?ts=" + Date.now(), 20000);
      if (!hookRes.ok) throw new Error("Impossible de charger firmware/hook.bin (HTTP " + hookRes.status + ").");
      const hookU8 = new Uint8Array(await hookRes.arrayBuffer());
      const hookSha = await sha256Hex(hookU8);
      if (hookSha && hookSha !== EXPECTED_HOOK_SHA256) {
        log("ATTENTION : SHA-256 de hook.bin inattendu (" + hookSha.slice(0, 12) + "…).");
      }
      log("hook.bin chargé : " + hookU8.length + " o" + (hookSha ? " (SHA-256 " + hookSha.slice(0, 12) + "…)" : ""));

      setProgress(45, "Génération & vérification de 705SDB40.dat…");
      await new Promise((r) => setTimeout(r, 15));
      const patched = buildPatchedPackage(datBytes, hookU8);
      const sdbSha = await sha256Hex(patched.data);
      log("705SDB40.dat généré et re-vérifié : MD5 " + patched.md5 + (sdbSha ? ", SHA-256 " + sdbSha.slice(0, 12) + "…" : ""));

      setProgress(60, "Extraction de FPGA.BIN…");
      await new Promise((r) => setTimeout(r, 15));
      const fpga = extractFpgaBin(datBytes, patched.container);
      const fpgaSha = await sha256Hex(fpga.data);
      log("FPGA.BIN extrait : " + fpga.data.length + " o (tag " + fpga.tag + (fpgaSha ? ", SHA-256 " + fpgaSha.slice(0, 12) + "…" : "") + ")");

      setProgress(68, "Lecture de manifest.json…");
      const mRes = await fetchWithTimeout("./firmware/manifest.json?ts=" + Date.now(), 20000);
      if (!mRes.ok) throw new Error("Impossible de charger firmware/manifest.json (HTTP " + mRes.status + ").");
      const manifest = await mRes.json();
      const files = manifest.files || [];
      const openFiles = [];
      for (let i = 0; i < files.length; i++) {
        const f = files[i];
        setProgress(70 + i * 5, "Téléchargement de " + f.name + " (" + (i + 1) + "/" + files.length + ")…");
        const res = await fetchWithTimeout(f.url + "?ts=" + Date.now(), 20000);
        if (!res.ok) throw new Error("Téléchargement impossible : " + f.name + " (HTTP " + res.status + ").");
        const buf = new Uint8Array(await res.arrayBuffer());
        openFiles.push({ name: f.name, data: buf });
        log("Open705 chargé : " + f.name + " (" + buf.length + " o)");
      }
      if (openFiles.length < 3) {
        throw new Error("manifest.json incomplet (" + openFiles.length + " fichiers au lieu de 3).");
      }

      const sdbName = "705SDB40.dat";
      builtCache = { patched, fpga, sdbName, openFiles, sdbSha, fpgaSha, version: manifest.version || "" };
      setProgress(85, "Tous les fichiers sont prêts");
      return builtCache;
    }

    async function writeAllToSd() {
      try {
        btnWriteSd.disabled = true;
        // Request SD folder FIRST while the user click gesture is still fresh (Chrome/Edge)
        const rootDir = await pickSdRoot();
        const b = await ensureBuilt();

        const plan = [
          ...b.openFiles.map((f) => ({ path: "IC-705/" + f.name, data: f.data })),
          { path: "IC-705/FPGA.BIN", data: b.fpga.data },
          { path: "IC-705/Firmware/" + b.sdbName, data: b.patched.data },
          { path: "IC-705/Firmware/" + datName, data: datBytes },
        ];

        for (let i = 0; i < plan.length; i++) {
          const item = plan[i];
          setProgress(75 + ((i + 1) / plan.length) * 25, "Écriture : " + item.path);
          await writeFileToDir(rootDir, item.path, item.data);
          log("Écrit sur SD : " + item.path + " (" + item.data.length + " o)");
        }
        setProgress(100, "Carte SD prête !");
        outStatus.innerHTML =
          "<span style=\"color:var(--green)\">✓ <strong>Carte SD prête !</strong> Les 6 fichiers sont installés (Open705 " +
          b.version + ", <code>" + b.sdbName + "</code> SHA-256 <code>" + (b.sdbSha || "").slice(0, 12) +
          "…</code>). Éjectez proprement la carte et passez à l'étape 4 sur la radio.</span>";
      } catch (e) {
        if (e.name === "AbortError") {
          setProgress(0, "Annulé");
        } else {
          outStatus.innerHTML = "<span style=\"color:var(--red)\">✗ Erreur : " + e.message + "</span>";
          log("ERREUR : " + e.message);
        }
      } finally {
        updateReadyState();
      }
    }

    async function downloadAllZip() {
      try {
        btnDlZip.disabled = true;
        const b = await ensureBuilt();
        setProgress(88, "Création de l'archive ZIP…");
        const entries = [
          ...b.openFiles.map((f) => ({ name: "IC-705/" + f.name, data: f.data })),
          { name: "IC-705/FPGA.BIN", data: b.fpga.data },
          { name: "IC-705/Firmware/" + b.sdbName, data: b.patched.data },
          { name: "IC-705/Firmware/" + datName, data: datBytes },
        ];
        const zip = buildZip(entries);
        const fname = "Open705-SD-install.zip";
        triggerDownload(zip, fname, "application/zip");
        setProgress(100, "ZIP téléchargé");
        outStatus.innerHTML =
          "<span style=\"color:var(--green)\">✓ Archive <code>" + fname + "</code> (" + fmtSize(zip.length) +
          ") prête. Décompressez-la à la racine de votre carte SD FAT32.</span>";
        log("ZIP généré : " + fname + " (" + zip.length + " o, 6 fichiers).");
      } catch (e) {
        outStatus.innerHTML = "<span style=\"color:var(--red)\">✗ Erreur : " + e.message + "</span>";
        log("ERREUR ZIP : " + e.message);
      } finally {
        updateReadyState();
      }
    }

    btnWriteSd.addEventListener("click", writeAllToSd);
    btnDlZip.addEventListener("click", downloadAllZip);

    btnDlSdb.addEventListener("click", async () => {
      try {
        const b = await ensureBuilt();
        triggerDownload(b.patched.data, b.sdbName);
        setProgress(100, b.sdbName + " téléchargé");
        outStatus.innerHTML =
          "<span style=\"color:var(--green)\">✓ <code>" + b.sdbName + "</code> (" + fmtSize(b.patched.data.length) +
          ") téléchargé. Placez-le dans <code>\\IC-705\\Firmware\\</code> (ou utilisez le ZIP complet).</span>";
        log("Téléchargement individuel : " + b.sdbName);
      } catch (e) {
        outStatus.innerHTML = "<span style=\"color:var(--red)\">✗ Erreur : " + e.message + "</span>";
        log("ERREUR : " + e.message);
      }
    });

    btnDlFpga.addEventListener("click", async () => {
      try {
        const b = await ensureBuilt();
        triggerDownload(b.fpga.data, "FPGA.BIN");
        setProgress(100, "FPGA.BIN téléchargé");
        outStatus.innerHTML =
          "<span style=\"color:var(--green)\">✓ <code>FPGA.BIN</code> (" + fmtSize(b.fpga.data.length) +
          ") téléchargé. Placez-le dans <code>\\IC-705\\</code> (ou utilisez le ZIP complet).</span>";
        log("Téléchargement individuel : FPGA.BIN");
      } catch (e) {
        outStatus.innerHTML = "<span style=\"color:var(--red)\">✗ Erreur : " + e.message + "</span>";
        log("ERREUR : " + e.message);
      }
    });

    updateReadyState();
    log("Prêt. Tout le traitement du firmware Icom s'exécute 100 % localement dans votre navigateur.");
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", init);
  } else {
    init();
  }
})(typeof window !== "undefined" ? window : globalThis);

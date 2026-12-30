// Film Drawer Darkroom: runs the engine (engine/filmlut.js, the camera's filmlut.c) off the page's thread.
// Messages: {op:"load", name, bytes} -> as-shot preview {w, h, px} (the original, shown while the photo is held)
//           {op:"preview", look, wbMode, glow, format} -> {w, h, px, crop: [x, y, w, h], note}
//           {op:"convert", look, wbMode, grain, halation, format, description} -> {bytes, secs, note}
// look = {lut (bytes), wb, wbShare, wbRed, wbDay} (looks.txt). Photos stay in this worker's memory; nothing is sent anywhere.
import FilmLut from "./engine/filmlut.js";

const PREVIEW = 1600;                       // long side of the on-screen preview
let M, photo = null;                        // the engine; the photo's path in its in-memory files
let balanced = { key: null, lut: null, note: "" };   // the look with this photo's Film white balance (one at a time)

function bytesIn(u8) {                      // copy into the engine's memory: [ptr, len]
  const p = M._malloc(u8.length || 1);
  M.HEAPU8.set(u8, p);
  return [p, u8.length];
}

function str(s) { const n = s.length * 3 + 1, p = M._malloc(n); M.stringToUTF8(s, p, n); return p; }

function takeBytes(p, len) { const b = M.HEAPU8.slice(p, p + len); M._fd_free(p); return b; }

/** The look as the camera would use it for this photo: White balance: Film folded in (JobQueue.prepare). */
function lookFor(look, wbMode) {
  if (!(wbMode > 0 && look.wb > 0)) return { lut: look.lut, note: "" };
  const key = [photo, look.id, wbMode].join("|");
  if (balanced.key !== key) {
    const path = str(photo), [lp, ll] = bytesIn(look.lut);
    const r = M._fd_film_balance(path, lp, ll, wbMode, look.wb, look.wbShare, look.wbRed, look.wbDay);
    const note = M.UTF8ToString(M._fd_message());
    M._free(path); M._free(lp);
    balanced = { key, lut: r ? takeBytes(r, ll) : look.lut, note };
  }
  return { lut: balanced.lut, note: balanced.note };
}

/** The glow as the engine takes it: the two CineStill films' tight red-orange ring marked (FILMLUT_GLOW_RING 256),
 *  and 800T's redder rim round tubes (FILMLUT_GLOW_RIM 512). As Looks.java glow(). */
function glowOf(look, v) { return v > 0 ? v + ({ cs800t: 256 + 512, cs50d: 256 }[look.id] || 0) : v; }

function preview(lut, glow, adobeDone) {
  const path = str(photo);
  let [lp, ll] = lut ? bytesIn(lut) : [0, 0];
  if (lp && !adobeDone) {                                 // Adobe RGB photos: the preview needs the look made for them (the conversion does this itself)
    const a = M._fd_adobe_lut(path, lp, ll);
    if (a) { M._free(lp); lp = a; }
  }
  const r = M._fd_preview(path, PREVIEW, PREVIEW, lp, ll, glow | 0);
  M._free(path); if (lp) M._free(lp);
  if (!r) throw new Error(M.UTF8ToString(M._fd_message()));
  const w = M.HEAP32[r >> 2], h = M.HEAP32[(r >> 2) + 1];
  const argb = M.HEAP32.subarray((r >> 2) + 2, (r >> 2) + 2 + w * h);
  const px = new Uint8ClampedArray(w * h * 4);
  for (let i = 0, o = 0; i < argb.length; i++, o += 4) {
    const v = argb[i];
    px[o] = (v >> 16) & 255; px[o + 1] = (v >> 8) & 255; px[o + 2] = v & 255; px[o + 3] = 255;
  }
  M._fd_free(r);
  return { w, h, px };
}

/** The photo as shot. Adobe RGB photos go through a look that changes nothing, which the engine makes for Adobe RGB,
 *  so they show in their true colours as the developed preview does; others need no look at all. */
let IDENTITY = null;
function asShot() {
  if (!IDENTITY) {
    const n = 33; IDENTITY = new Uint8Array(5 + n * n * n * 3);
    IDENTITY.set([70, 76, 85, 84, n]);                          // "FLUT", n
    let o = 5;
    for (let b = 0; b < n; b++) for (let g = 0; g < n; g++) for (let r = 0; r < n; r++)
      for (const v of [r, g, b]) IDENTITY[o++] = Math.round(v * 255 / (n - 1));
  }
  const path = str(photo), [lp, ll] = bytesIn(IDENTITY);
  const a = M._fd_adobe_lut(path, lp, ll);
  M._free(path); M._free(lp);
  return a ? preview(takeBytes(a, ll), 0, true) : preview(null, 0);
}

function crop(format) {                     // exactly what the conversion will keep (the engine's own window)
  const path = str(photo);
  const p = M._fd_crop_window(path, format | 0) >> 2;
  M._free(path);
  return Array.from(M.HEAPF32.subarray(p, p + 4));
}

function convert(m) {
  const { lut, note } = lookFor(m.look, m.wbMode);
  M._filmlut_set_grain(m.grain);
  M._filmlut_set_halation(glowOf(m.look, m.halation));
  M._filmlut_set_grain_top(m.look.grainTop);
  M._filmlut_set_grain_size(m.look.grainSize);
  M._filmlut_set_grain_bw(m.look.grainBw ? 1 : 0);
  M._filmlut_set_crop(0);
  M._filmlut_set_format(m.format || 0);
  const d = str(m.description || ""); M._filmlut_set_description(d); M._free(d);
  const out = "/out/photo.jpg";
  const [lp, ll] = bytesIn(lut);
  const pi = str(photo), po = str(out);
  const t0 = performance.now();
  const err = M.UTF8ToString(M._fd_apply(pi, po, lp, ll, 95));
  const secs = (performance.now() - t0) / 1000;
  M._free(pi); M._free(po); M._free(lp);
  if (err) throw new Error(err);
  const bytes = M.FS.readFile(out);
  M.FS.unlink(out);
  return { bytes, secs, note };
}

onmessage = async (e) => {
  const m = e.data;
  try {
    if (!M) {
      M = await FilmLut();
      M.FS.mkdir("/in"); M.FS.mkdir("/out");
    }
    let r;
    if (m.op === "load") {
      if (photo) M.FS.unlink(photo);
      // the photo's own name: the engine seeds each photo's grain from it, so a photo gets the same grain as on the camera
      photo = "/in/" + (String(m.name || "photo.jpg").replace(/[\/:]/g, "_") || "photo.jpg");
      M.FS.writeFile(photo, new Uint8Array(m.bytes));
      balanced = { key: null, lut: null, note: "" };
      r = asShot();
    } else if (m.op === "preview") {
      const { lut, note } = lookFor(m.look, m.wbMode);
      r = { ...preview(lut, glowOf(m.look, m.glow)), crop: crop(m.format), note };
    } else if (m.op === "convert") r = convert(m);
    else if (m.op === "ping") r = { cores: navigator.hardwareConcurrency };
    postMessage({ id: m.id, ok: true, ...r }, r && r.px ? [r.px.buffer] : r && r.bytes ? [r.bytes.buffer] : []);
  } catch (err) {
    postMessage({ id: m.id, ok: false, error: String(err && err.message || err) });
  }
};

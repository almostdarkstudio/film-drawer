// Film Drawer Darkroom: runs the engine (engine/filmlut.js, the camera's filmlut.c) off the page's thread.
// Messages: {op:"load", name, bytes} -> {w, h, px} as-shot preview; {op:"preview", lut, glow} -> {w, h, px};
// {op:"convert", lut, look settings} -> {bytes}. Photos stay in this worker's memory; nothing is sent anywhere.
import FilmLut from "./engine/filmlut.js";

const PREVIEW = 1600;                       // long side of the on-screen preview
let M, photo = null;                        // the engine; the photo's path in its in-memory files

function bytesIn(u8) {                      // copy into the engine's memory: [ptr, len]
  const p = M._malloc(u8.length || 1);
  M.HEAPU8.set(u8, p);
  return [p, u8.length];
}

function str(s) { const n = s.length * 3 + 1, p = M._malloc(n); M.stringToUTF8(s, p, n); return p; }

function preview(lut, glow) {
  const path = str(photo);
  const [lp, ll] = lut ? bytesIn(lut) : [0, 0];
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

function convert(m) {
  M._filmlut_set_grain(m.grain);
  M._filmlut_set_halation(m.halation);
  M._filmlut_set_grain_top(m.grainTop);
  M._filmlut_set_grain_size(m.grainSize);
  M._filmlut_set_crop(m.crop || 0);
  M._filmlut_set_format(m.format || 0);
  const d = str(m.description || ""); M._filmlut_set_description(d); M._free(d);
  const out = "/out/photo.jpg";
  const [lp, ll] = bytesIn(m.lut);
  const pi = str(photo), po = str(out);
  const t0 = performance.now();
  const err = M.UTF8ToString(M._fd_apply(pi, po, lp, ll, m.quality || 95));
  const secs = (performance.now() - t0) / 1000;
  M._free(pi); M._free(po); M._free(lp);
  if (err) throw new Error(err);
  const bytes = M.FS.readFile(out);
  M.FS.unlink(out);
  return { bytes, secs, stats: M.UTF8ToString(M._filmlut_stats()) };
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
      r = preview(null, 0);
    } else if (m.op === "preview") r = preview(m.lut, m.glow);
    else if (m.op === "convert") r = convert(m);
    else if (m.op === "ping") r = { cores: navigator.hardwareConcurrency };
    postMessage({ id: m.id, ok: true, ...r }, r && r.px ? [r.px.buffer] : r && r.bytes ? [r.bytes.buffer] : []);
  } catch (err) {
    postMessage({ id: m.id, ok: false, error: String(err && err.message || err) });
  }
};

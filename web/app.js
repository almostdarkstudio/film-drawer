// Film Drawer Darkroom (proof of concept): pick a JPEG and a look, see a preview, develop it full size.
// The looks and their defaults are the camera's own (luts/looks.txt, the same files the app ships).
const FORMATS = ["35mm (3:2)", "4:3", "6x4.5", "6x6", "6x7", "6x9", "XPan"];   // MainActivity.FORMAT_NAMES
const WB_NAMES = ["Camera", "Film (lab scan)", "Film (full)"];                    // MainActivity.WB_NAMES
const $ = (id) => document.getElementById(id);
const worker = new Worker("worker.js", { type: "module" });
let seq = 0, looks = [], fileName = "photo.jpg", loaded = false, busy = 0;
const waiting = new Map();

function call(msg, transfer = []) {
  return new Promise((ok, fail) => {
    const id = ++seq;
    waiting.set(id, { ok, fail });
    worker.postMessage({ ...msg, id }, transfer);
  });
}
worker.onerror = (e) => status("The engine did not start: " + (e.message || "worker error"));
addEventListener("error", (e) => status("Error: " + e.message));
addEventListener("unhandledrejection", (e) => status("Error: " + (e.reason && e.reason.message || e.reason)));
worker.onmessage = (e) => {
  const w = waiting.get(e.data.id); waiting.delete(e.data.id);
  e.data.ok ? w.ok(e.data) : w.fail(new Error(e.data.error));
};

function status(s) { $("status").textContent = s; }

// looks.txt: id|TAG|Name|grain|halation|group;short|sharpness|white balance|grain top|grain size|helper (Looks.java)
async function loadLooks() {
  const txt = await (await fetch("luts/looks.txt")).text();
  looks = txt.split(/\r?\n/).filter((l) => l.split("|").length >= 3).map((l) => {
    const p = l.split("|").map((s) => s.trim()), n = (i) => parseInt(p[i]) || 0;
    const size = n(9);
    // white balance "<kelvin>:<lab share %>[:<red push %>[:<daylight K>]]", as Looks.java reads it
    const kelvin = (v) => { const k = parseInt(v); return k >= 2500 && k <= 9900 ? k : 0; };
    const wb = (p[7] || "").split(":"), share = parseInt(wb[1]), red = parseInt(wb[2]);
    return { id: p[0], name: p[2], grain: n(3), halation: n(4), group: (p[5] || "").split(";")[0],
             grainTop: n(8), grainSize: size ? Math.max(50, Math.min(300, size)) : 0, helper: p[10] || "", lut: null,
             grainBw: (p[11] || "") === "grain=bw",
             wb: kelvin(wb[0]), wbShare: wb.length > 1 && !isNaN(share) ? Math.max(0, Math.min(100, share)) : 65,
             wbRed: wb.length > 2 && !isNaN(red) ? Math.max(0, Math.min(150, red)) : 0, wbDay: wb.length > 3 ? kelvin(wb[3]) : 0 };
  });
  const sel = $("look");
  let og;
  for (const [i, lk] of looks.entries()) {
    if (!og || og.label !== lk.group) { og = document.createElement("optgroup"); og.label = lk.group; sel.append(og); }
    og.append(new Option(lk.name, i));
  }
  for (const [i, f] of FORMATS.entries()) $("format").append(new Option(f, i));
  for (const [i, f] of WB_NAMES.entries()) $("wb").append(new Option(f, i));
  $("wb").value = 1;                                             // Film (lab scan): the camera's default (0.65)
}

async function lutOf(lk) {
  if (!lk.lut) lk.lut = new Uint8Array(await (await fetch(`luts/${lk.id}.lut`)).arrayBuffer());
  return lk.lut;
}

function look() { return looks[+$("look").value]; }

async function lookMsg(lk) {                                     // what the worker needs of a look
  return { id: lk.id, lut: await lutOf(lk), wb: lk.wb, wbShare: lk.wbShare, wbRed: lk.wbRed, wbDay: lk.wbDay,
           grainTop: lk.grainTop, grainSize: lk.grainSize, grainBw: lk.grainBw };
}

function wbLine(lk, note) {                                      // what White balance did, in a few words
  if (+$("wb").value === 0) return "As the camera balanced it";
  if (!lk.wb) return "This look keeps the camera's balance";
  if (!note || /no as-shot/.test(note)) return "Camera's balance kept: Film needs a Sony a7R II photo";
  const m = note.match(/auto (\d+) K -> (\d+) K/);
  return m ? `Camera ${m[1]} K, film ${m[2]} K` : note;
}

// Holding the photo shows the original (as shot, the whole frame); letting go, the developed preview again.
let original = null, developed = null, holding = false;
function draw() {
  const r = holding && original ? original : developed;
  if (r) show(r, r === original);
  $("stage").classList.toggle("orig", holding && !!original);
}
function hold(on) { if (holding !== on) { holding = on; draw(); } }

function show(r, bare) {
  if (!bare) developed = r;
  if (holding && original && !bare) return;                     // a new preview while the original is held: shown on release
  const c = $("view"), g = c.getContext("2d");
  c.width = r.w; c.height = r.h;
  g.putImageData(new ImageData(r.px, r.w, r.h), 0, 0);
  if (!bare && r.crop && (r.crop[2] < 0.999 || r.crop[3] < 0.999)) {     // the format: what falls outside is cut off
    const [x, y, w, h] = [r.crop[0] * r.w, r.crop[1] * r.h, r.crop[2] * r.w, r.crop[3] * r.h];
    g.fillStyle = "rgba(11, 11, 11, 0.72)";
    g.fillRect(0, 0, r.w, y); g.fillRect(0, y + h, r.w, r.h - y - h);
    g.fillRect(0, y, x, h); g.fillRect(x + w, y, r.w - x - w, h);
    g.strokeStyle = "#F2A83B"; g.lineWidth = Math.max(2, r.w / 600);
    g.strokeRect(x, y, w, h);
  }
  c.hidden = false; $("drop").hidden = true; $("holdhint").hidden = false;
}

let pending = null;
async function refresh() {                       // the preview, with the latest settings (drops stale requests)
  if (!loaded) return;
  if (pending) { pending.again = true; return; }
  pending = { again: false };
  try {
    const lk = look();
    const r = await call({ op: "preview", look: await lookMsg(lk), wbMode: +$("wb").value, glow: +$("glow").value,
                          format: +$("format").value });
    show(r);
    $("wbnote").textContent = wbLine(lk, r.note);
  } catch (e) { status("Preview failed: " + e.message); }
  const again = pending.again; pending = null;
  if (again) refresh();
}

function lookChanged() {
  const lk = look();
  $("grain").value = lk.grain; $("glow").value = lk.halation;
  $("helper").textContent = lk.helper;
  sliders(); refresh();
}
function sliders() { $("grainv").textContent = $("grain").value; $("glowv").textContent = $("glow").value; }

async function open(file) {
  if (!file) return;
  if (!/jpe?g$/i.test(file.type) && !/\.jpe?g$/i.test(file.name)) { status("JPEG photos only, for now."); return; }
  fileName = file.name; $("done").hidden = true; status("Reading " + file.name + "…");
  try {
    const bytes = await file.arrayBuffer();
    original = null; developed = null;
    const o = await call({ op: "load", name: file.name, bytes }, [bytes]);
    original = { w: o.w, h: o.h, px: o.px };
    loaded = true; $("convert").disabled = false;
    status(file.name);
    await refresh();
  } catch (e) { status("Could not read the photo: " + e.message); }
}

async function develop() {
  const lk = look(), fmt = +$("format").value;
  $("convert").disabled = true; $("done").hidden = true; status("Developing at full size…");
  try {
    const d = lk.name + (fmt ? ", " + FORMATS[fmt] : "");          // as the camera writes it (JobQueue.description)
    const r = await call({ op: "convert", look: await lookMsg(lk), wbMode: +$("wb").value, grain: +$("grain").value,
                           halation: +$("glow").value, format: fmt, description: d.slice(0, 31) });
    const name = fileName.replace(/\.jpe?g$/i, "") + "-" + lk.id + ".jpg";
    const out = new File([r.bytes], name, { type: "image/jpeg" });
    const a = $("save");
    if (a.href.startsWith("blob:")) URL.revokeObjectURL(a.href);
    a.href = URL.createObjectURL(out); a.download = name;
    // Phones: the share sheet (Save Image, Photos, AirDrop…). It must start from a tap, and the
    // develop has used up the original one, so it gets its own button. Elsewhere: download as before.
    const canShare = navigator.canShare && navigator.canShare({ files: [out] });
    $("share").hidden = !canShare;
    $("share").onclick = () => navigator.share({ files: [out] }).catch((e) => {
      if (e.name !== "AbortError") status("Sharing failed: " + e.message + ". Use Save file instead.");
    });
    $("done").hidden = false;
    if (!(canShare && matchMedia("(pointer: coarse)").matches)) a.click();   // desktop: download straight away
    status(`Developed in ${r.secs.toFixed(1)} s: ${name}`);
  } catch (e) { status("Developing failed: " + e.message); }
  $("convert").disabled = false;
}

$("file").onchange = (e) => open(e.target.files[0]);
$("look").onchange = lookChanged;
$("grain").oninput = sliders;
$("glow").oninput = sliders;
$("glow").onchange = refresh;
$("convert").onclick = develop;
{
  const v = $("view");
  v.addEventListener("pointerdown", (e) => { if (e.button === 0) { v.setPointerCapture(e.pointerId); hold(true); } });
  for (const t of ["pointerup", "pointercancel", "lostpointercapture"]) v.addEventListener(t, () => hold(false));
  v.addEventListener("contextmenu", (e) => e.preventDefault());   // long press on a phone: no menu
}
$("wb").onchange = refresh;
$("format").onchange = refresh;
for (const t of [document.body]) {
  t.ondragover = (e) => e.preventDefault();
  t.ondrop = (e) => { e.preventDefault(); open(e.dataTransfer.files[0]); };
}

(async () => {
  if (!crossOriginIsolated) { status("This page needs cross-origin isolation (see web/_headers)."); return; }
  try {
    await loadLooks();
    await call({ op: "ping" });
    const q = new URLSearchParams(location.search);              // testing: ?look=<id>&photo=<url>
    if (q.get("look")) { const i = looks.findIndex((l) => l.id === q.get("look")); if (i >= 0) $("look").value = i; }
    if (q.get("wb")) $("wb").value = q.get("wb");
    if (q.get("format")) $("format").value = q.get("format");
    lookChanged();
    status("Ready. Choose a JPEG.");
    if (q.get("photo")) {
      const b = await (await fetch(q.get("photo"))).blob();
      await open(new File([b], q.get("photo").split("/").pop(), { type: "image/jpeg" }));
    }
  } catch (e) { status("The engine did not start: " + e.message); }
})();

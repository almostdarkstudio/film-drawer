// Film Drawer Darkroom (proof of concept): pick a JPEG and a look, see a preview, develop it full size.
// The looks and their defaults are the camera's own (luts/looks.txt, the same files the app ships).
const FORMATS = ["35mm (3:2)", "4:3", "6x4.5", "6x6", "6x7", "6x9", "XPan"];   // MainActivity.FORMAT_NAMES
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
    return { id: p[0], name: p[2], grain: n(3), halation: n(4), group: (p[5] || "").split(";")[0],
             grainTop: n(8), grainSize: size ? Math.max(50, Math.min(200, size)) : 0, helper: p[10] || "", lut: null };
  });
  const sel = $("look");
  let og;
  for (const [i, lk] of looks.entries()) {
    if (!og || og.label !== lk.group) { og = document.createElement("optgroup"); og.label = lk.group; sel.append(og); }
    og.append(new Option(lk.name, i));
  }
  for (const [i, f] of FORMATS.entries()) $("format").append(new Option(f, i));
}

async function lutOf(lk) {
  if (!lk.lut) lk.lut = new Uint8Array(await (await fetch(`luts/${lk.id}.lut`)).arrayBuffer());
  return lk.lut;
}

function look() { return looks[+$("look").value]; }

function show(r) {
  const c = $("view");
  c.width = r.w; c.height = r.h;
  c.getContext("2d").putImageData(new ImageData(r.px, r.w, r.h), 0, 0);
  c.hidden = false; $("drop").hidden = true;
}

let pending = null;
async function refresh() {                       // the preview, with the latest settings (drops stale requests)
  if (!loaded) return;
  if (pending) { pending.again = true; return; }
  pending = { again: false };
  try {
    const lk = look();
    show(await call({ op: "preview", lut: await lutOf(lk), glow: +$("glow").value }));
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
  fileName = file.name; status("Reading " + file.name + "…");
  try {
    const bytes = await file.arrayBuffer();
    await call({ op: "load", name: file.name, bytes }, [bytes]);
    loaded = true; $("convert").disabled = false;
    status(file.name);
    await refresh();
  } catch (e) { status("Could not read the photo: " + e.message); }
}

async function develop() {
  const lk = look(), fmt = +$("format").value;
  $("convert").disabled = true; status("Developing at full size…");
  try {
    const d = lk.name + (fmt ? ", " + FORMATS[fmt] : "");          // as the camera writes it (JobQueue.description)
    const r = await call({ op: "convert", lut: await lutOf(lk), grain: +$("grain").value, halation: +$("glow").value,
                           grainTop: lk.grainTop, grainSize: lk.grainSize, format: fmt, description: d.slice(0, 31) });
    const a = document.createElement("a");
    a.href = URL.createObjectURL(new Blob([r.bytes], { type: "image/jpeg" }));
    a.download = fileName.replace(/\.jpe?g$/i, "") + "-" + lk.id + ".jpg";
    a.click(); setTimeout(() => URL.revokeObjectURL(a.href), 10000);
    status(`Developed in ${r.secs.toFixed(1)} s: ${a.download}`);
  } catch (e) { status("Developing failed: " + e.message); }
  $("convert").disabled = false;
}

$("file").onchange = (e) => open(e.target.files[0]);
$("look").onchange = lookChanged;
$("grain").oninput = sliders;
$("glow").oninput = sliders;
$("glow").onchange = refresh;
$("convert").onclick = develop;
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
    lookChanged();
    status("Ready. Choose a JPEG.");
    if (q.get("photo")) {
      const b = await (await fetch(q.get("photo"))).blob();
      await open(new File([b], q.get("photo").split("/").pop(), { type: "image/jpeg" }));
    }
  } catch (e) { status("The engine did not start: " + e.message); }
})();

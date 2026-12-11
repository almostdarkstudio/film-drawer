"""Film Drawer Darkroom: put the site together, and serve it locally as Cloudflare Pages will.

  python web/site.py build          -> build/site/: these pages + engine/ + luts/ (the app's own)
  python web/site.py serve [port]   build, then serve build/site/ at http://localhost:8000 with the isolation headers
  python web/site.py record         (native/web/build-web.ps1 runs this) note which engine source the build is from

Cloudflare Pages deploys from GitHub with "python3 web/site.py build", output "build/site". Its build machines have
no Emscripten (and the repo has no libjpeg-turbo source), so the engine is committed as built here, the same files
that were checked byte for byte against the camera's engine. engine/BUILD.json records the source it was built from;
build stops if filmlut.c has changed since, so the site can never ship an engine behind the camera's.
The looks are not copied into git twice: the site takes them from filmlut/assets/luts at build time.
"""
import hashlib, http.server, json, shutil, sys
from pathlib import Path

WEB = Path(__file__).resolve().parent
APP = WEB.parent
SITE = APP / "build" / "site"
PAGES = ["index.html", "app.js", "worker.js", "_headers", "icon.png"]


ENGINE_SOURCE = ["native/filmlut.c", "native/filmlut_balance.c", "native/filmlut.h", "native/web/filmlut_wasm.c"]


def source_hash():
    h = hashlib.sha256()
    for f in ENGINE_SOURCE: h.update((APP / f).read_bytes().replace(b"\r\n", b"\n"))   # same on a Windows or Linux checkout
    return h.hexdigest()


def record():
    eng = WEB / "engine"
    rec = {"source_sha256": source_hash(), "sources": ENGINE_SOURCE,
           "files": {f.name: hashlib.sha256(f.read_bytes()).hexdigest() for f in sorted(eng.glob("filmlut.*"))}}
    (eng / "BUILD.json").write_text(json.dumps(rec, indent=2) + "\n", encoding="utf-8")
    print("recorded", eng / "BUILD.json")


def build():
    eng = WEB / "engine"
    if not (eng / "filmlut.wasm").exists(): sys.exit("no engine: run native/web/build-web.ps1 first")
    rec = json.loads((eng / "BUILD.json").read_text(encoding="utf-8"))
    if rec["source_sha256"] != source_hash(): sys.exit("the engine is older than native/filmlut.c: run native/web/build-web.ps1")
    for name, sha in rec["files"].items():
        if hashlib.sha256((eng / name).read_bytes()).hexdigest() != sha: sys.exit(f"engine/{name} is not the recorded build")
    if SITE.exists(): shutil.rmtree(SITE)
    (SITE / "luts").mkdir(parents=True)
    for p in PAGES: shutil.copy2(WEB / p, SITE / p)
    shutil.copytree(eng, SITE / "engine", ignore=shutil.ignore_patterns("BUILD.json"))
    shutil.copytree(WEB / "fonts", SITE / "fonts")
    luts = APP / "filmlut" / "assets" / "luts"
    for f in luts.iterdir():
        if f.suffix in (".lut", ".txt"): shutil.copy2(f, SITE / "luts" / f.name)
    n = sum(1 for _ in SITE.rglob("*") if _.is_file()); mb = sum(f.stat().st_size for f in SITE.rglob("*") if f.is_file()) / 1e6
    print(f"{SITE}: {n} files, {mb:.1f} MB")


class Isolated(http.server.SimpleHTTPRequestHandler):
    extensions_map = {**http.server.SimpleHTTPRequestHandler.extensions_map, ".wasm": "application/wasm", ".js": "text/javascript", ".woff2": "font/woff2"}
    def end_headers(self):
        self.send_header("Cross-Origin-Opener-Policy", "same-origin")
        self.send_header("Cross-Origin-Embedder-Policy", "require-corp")
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else "build"
    if cmd == "record": record(); sys.exit()
    build()
    if cmd == "serve":
        port = int(sys.argv[2]) if len(sys.argv) > 2 else 8000
        h = lambda *a, **k: Isolated(*a, directory=str(SITE), **k)
        print(f"http://localhost:{port}/")
        http.server.ThreadingHTTPServer(("127.0.0.1", port), h).serve_forever()

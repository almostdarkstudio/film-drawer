# Film Drawer Darkroom (proof of concept)

Film Drawer's looks in a web browser, developed by the camera app's own engine (`native/filmlut.c`) compiled to WebAssembly. Photos are developed on the visitor's device and never uploaded.

## How it fits together

| Where | What |
|---|---|
| `native/filmlut.c` | the engine, shared with the camera app |
| `native/web/filmlut_wasm.c` | the browser bridge (the camera app's is `native/filmlut_jni.c`) |
| `native/web/build-web.ps1` | builds `web/engine/` with Emscripten, and a Node build of the test harness |
| `filmlut/assets/luts/` | the looks, shared with the camera app; copied into the site when it is built |
| `web/` | the page (`index.html`, `app.js`), the worker that runs the engine, `_headers` |
| `web/engine/` | the built engine, committed, with `BUILD.json` |

## Deploying (Cloudflare, from GitHub)

- **Workers:** build command `python3 web/site.py build`, deploy command `npx wrangler deploy`. `wrangler.jsonc` at the repo root sets the output folder and the name, `film-drawer-darkroom`, which must match the project's name in the dashboard.
- **Pages:** build command `python3 web/site.py build`, build output directory `build/site`.

`_headers` sets the cross-origin isolation the engine's threads need. Without it, the page says so and stops.

Cloudflare's build machines have no Emscripten, so the engine is committed as built: the same files that were checked byte for byte against the camera engine's output. `engine/BUILD.json` records the engine source the build was made from. `site.py build` stops if `filmlut.c` has changed since, so the site can't ship an engine older than the app's.

## Working on it

- `native/web/build-web.ps1` rebuilds the engine (needs emsdk).
- `python web/site.py serve` serves the site locally, with the same headers, at http://localhost:8000.

To check the engine, run `build/web-test/filmlut_test.js` under Node with the same arguments and `FILMLUT_*` settings as `filmlut_test.exe`. The two outputs must be identical.

Not in the browser yet: Film white balance, the B&W filters and the daylight filter for tungsten looks. They are in the camera app's Java and will move into the shared engine.

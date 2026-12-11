# Film Drawer Darkroom (proof of concept)

Film Drawer's looks in a web browser, developed by the camera app's own engine (`native/filmlut.c`) compiled to WebAssembly. Photos are developed on the visitor's device and never uploaded.

## How it fits together

| Where | What |
|---|---|
| `native/filmlut.c` | the engine, shared with the camera app |
| `native/filmlut_balance.c` | White balance: Film, shared (the camera app still uses its Java copy) |
| `native/web/filmlut_wasm.c` | the browser bridge (the camera app's is `native/filmlut_jni.c`) |
| `native/web/build-web.ps1` | builds `web/engine/` with Emscripten, and a Node build of the test harness |
| `filmlut/assets/luts/` | the looks, shared with the camera app; copied into the site when it is built |
| `web/` | the page (`index.html`, `app.js`), the worker that runs the engine, `_headers` |
| `web/engine/` | the built engine, committed, with `BUILD.json` |
| `web/fonts/` | Merriweather 900 and IBM Plex Mono, cut down to Latin, as WOFF2 (SIL Open Font License, texts alongside). Served from the site, so the page loads nothing from elsewhere |

## Deploying (Cloudflare, from GitHub)

- **Workers:** build command `python3 web/site.py build`, deploy command `npx wrangler deploy`. `wrangler.jsonc` at the repo root sets the output folder and the name, `film-drawer-darkroom`, which must match the project's name in the dashboard.
- **Pages:** build command `python3 web/site.py build`, build output directory `build/site`.

`_headers` sets the cross-origin isolation the engine's threads need. Without it, the page says so and stops.

Cloudflare's build machines have no Emscripten, so the engine is committed as built: the same files that were checked byte for byte against the camera engine's output. `engine/BUILD.json` records the engine source the build was made from. `site.py build` stops if `filmlut.c` has changed since, so the site can't ship an engine older than the app's.

## Working on it

- `native/web/build-web.ps1` rebuilds the engine (needs emsdk).
- `python web/site.py serve` serves the site locally, with the same headers, at http://localhost:8000.

To check the engine, run `build/web-test/filmlut_test.js` under Node with the same arguments and `FILMLUT_*` settings as `filmlut_test.exe`. The two outputs must be identical.

White balance: Film is `native/filmlut_balance.c`, a port of the camera app's `FilmBalance.java` and `Looks.filmK`. It was checked byte for byte against the Java (`filmlut_test balance`, the same arguments as `luts/FilmBalanceTest.java`). The camera app still runs the Java until it switches over. Not in the browser yet: the B&W filters (`BwFilter.java`).

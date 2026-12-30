# Film Drawer for the Sony a7R II: developer notes

Working name until 0.30: Film LUT. The package id (`dev.filmlut.app`), source names and the `FILMLUT` card
folder keep it.

A camera app (Android 2.3 / PlayMemories platform) that applies film looks to JPEGs in the camera.
Originals are never modified; results go to `FILMLUT\<DCF folder>\<TAG><number>.JPG` (the card only
accepts 8.3 names).

## Apps
- `filmlut/` - **Film Drawer** (`dev.filmlut.app`).
  - Shoot mode (default): live view; shutter saves the photo as normal; each new JPEG is queued and
    converted in the background with the current look. Wheel / up-down: look. Left/right: jump
    between look groups (`## Group` lines in `luts/app-looks.txt`). OK: help. PLAY: browse. MENU: menu (exit is in it).
  - Screen (0.14): one top bar (look, grain, JPEG size, base), conversion status/notes top right,
    exposure bottom left; help shows for 4 s at start/mode change (OK toggles it in shoot mode).
  - Quick review (0.14): ~2-3 s after a shot (when the file is on the card) the photo is shown in its
    look for 2 s; skipped when another shot was taken or half-press is held; any key ends it (trash,
    MENU, OK, Fn, C1/C2 only dismiss it). Look card: changing look in shoot mode shows the newest
    photo in that look (bottom right, 2.5 s). Shoot mode stays at 4444 overlay depth: switching to
    8888 while live view ran (0.14) made the app stall and crash on the camera.
  - Unfinished conversions are kept in the app's private preferences (not the card) and resume at the
    next start (a job resumed 3 times without finishing is dropped).
  - Browse mode: preview of the look on any photo, or the converted file itself if it exists.
    Left/right: photo. Wheel / up-down: look. OK: convert. Trash: before/after. PLAY or half-press:
    back to shooting. MENU: menu. Previews include halation (same highlight map as the conversion,
    cached per photo) but not grain, which averages away at screen size.
  - Base (Fn in shoot mode): Standard (default) / Neutral / Camera settings. Sets Creative Style +
    contrast/saturation 0 so the LUTs always start from a known image. The user's own values are saved
    to prefs before any change and restored when leaving shoot mode (or on the next launch after an
    abrupt exit). Uses Sony's CameraEx.ParametersModifier, as Sony's own apps do (setColorMode).
  - JPEG size while shooting in the app (C1): M / S / L, megapixels read from the camera (default: the largest up to ~20 MP), via
    ParametersModifier.setImageSize ("midium"/"small"/"large"). Saved and restored with the base
    style; RAW stays full size. Smaller JPEGs convert much faster (decoder is the bottleneck).
  - Dials (0.7+): front = aperture; rear = shutter (S/M) or EV (A/P); wheel = look.
  - DRO is switched off with the base style (DRO Auto re-tones each scene), saved/restored likewise.
  - Grain (C2): Auto (per-look default in `luts/app-looks.txt`) / Off / Low 25 / Medium 50 / High 80.
    Grain after the LUT, strongest in the lower mids and mids, little in dense highlights (tones relative to the
    look's own black and white, 0.59), deterministic per pixel position (parallel == serial). Not shown in the
    browse preview.
  - 41 looks in 8 groups (`luts/app-looks.txt`, assembled by `luts/assemble.py`). Aerochrome is our own
    (`luts/aerochrome.py`: estimated infrared -> red, red -> green, green -> blue; `luts/original.txt`). Almost Dark is derived from
    the Vision3 500T look (`luts/almostdark.py`).
- `hello/` - test app (`dev.filmlut.hello`) used to bring up the toolchain and engine.

- Previews (0.16) decode the embedded MPF preview (a7R II: 1616x1080, ~1 MB) when it is at least as
  wide as needed: ~6x faster than DCT-scaling the full photo; the preview halation map is built from
  it too. Full conversions never use it (byte-identical to 0.15). Files without MPF fall back.
- Diagnostics (0.15, `Diag.java`): FILMLUT/CRASH.TXT (uncaught exceptions) and FILMLUT/HANG.TXT
  (UI thread stuck > 3 s: its stack + the last 80 app events); FILMLUT/TRACE.TXT (the event trace,
  written on leaving the app).

## Engine (`native/`)
- `filmlut.c`: streaming JPEG -> 3D LUT (tetrahedral, 33^3) -> JPEG. Keeps EXIF, 4:2:2, q95.
  Writes `*.TMP` then renames; refuses damaged/incomplete JPEGs; supports cancel and progress.
  - Parallel path (default): 1 decoder thread + 3 LUT+encoder threads. MCU rows are dealt round-robin;
    each encoder uses one restart interval per MCU row, writes to memory, and the rows are stitched
    in order (SOF height patched, RSTs renumbered). Decodes pixel-identical to the serial path.
    Uses ~output size (~15 MB) of native memory; falls back to the serial path if memory/threads fail.
  - Serial path (fallback): decoder, 2 LUT workers, 1 encoder.
  - Camera timing (0.7, serial): encoder busy ~45-56 s = bottleneck; decoder ~30-38 s; LUT ~24 s.
    The a7R II CPU has no NEON (VFPv4 only).
- libjpeg-turbo 2.1.5.1 (`vendor/`), built with ndk-build (`libjpeg.mk`). armeabi-v7a also gets the
  NEON intrinsics, enabled at run time only if `/proc/cpuinfo` lists `neon`.
- `test/`: PC harness (Zig, 32-bit). `powershell -File film-app\native\test\build-test.ps1`, then
  `film-app\build\test\filmlut_test.exe apply|cancel|expectfail|preview ...`.
  Verified: PC pipeline output is byte-identical to the camera's single-threaded output (DSC02097).

## Looks (`luts/`)
- Source: RawTherapee Film Simulation Collection 2015-09-20, CC BY-SA 4.0 (Pat David, Pavlov Dmitry,
  Michael Ezra). `looks.txt` picks 20 and gives each a 3-char tag; `convert.py` resamples to 33^3
  `.lut` files (FLUT format), writes `LICENSE.txt` and a preview sheet.

- Trial: `xmp2lut.py` bakes Lightroom presets from EmulsionPresets (MIT, `vendor/EmulsionPresets`
  @ 4312c97) into LUTs (`emulsion-trial.txt` -> `out-emulsion/`). This is an approximation of
  Lightroom's per-pixel adjustments; grain/clarity/dehaze/halation are ignored. Not yet in the app.

- Look review (`lookreport.py`: ColorChecker metrics; `looksheet.py`: contact sheets on test photos in
  `samples/test`, kept local). Outcome 0.11: per-look strength in `app-looks.txt` (blend toward the
  original, baked by `assemble.py`) for Portra 160/400/800, Superia 400, Kodachrome, Ektachrome VS,
  Astia, Polaroid 669; HP5 Plus 400 replaced by standard HP5 (`candidates-rt.txt`). Portra NC was no
  better than the standard Portra files; CineStill 800T kept (strong at night, warm in daylight).

- Batch 2 (0.13): Superia 1600 and Delta 3200 (RawTherapee); Kodak 2383 print (80%), Fuji Pro 160NS,
  Classic Chrome, Classic Negative, Polaroid SX-70 (EmulsionPresets). Rejected: Polaroid PX-70 (strong
  yellow cast), EmulsionPresets Delta 3200 (xmp2lut does not implement the Lightroom B&W mixer), the
  EmulsionPresets Superia 1600 (barely changes the image). Sheets in `luts/report/batch2/`.

- Halation (0.12): per-look default (4th number in `app-looks.txt`; CineStill 800T 65, 50D 30).
  Pre-pass decodes at 1/4, max-pools 2x2 into a highlight map (brightest channel 0.86-0.99), blurs
  it at two scales (tight + wide) and keeps only the OUTWARD spread (blurred minus source), so lit
  walls/skies are not tinted; applied after the LUT as a red-orange screen blend, before grain.
  Deterministic (parallel == serial). Costs ~20% extra on the PC, CineStill looks only.

## Build and install
    powershell -ExecutionPolicy Bypass -File film-app\build.ps1 filmlut
    powershell -ExecutionPolicy Bypass -File src\pmca.ps1 install-built filmlut -DryRun
    powershell -ExecutionPolicy Bypass -File src\pmca.ps1 install-built filmlut      # camera in MTP mode

Toolchain (per user, no admin): Temurin JDK 17, Android SDK (platform android-10, build-tools
35.0.1), NDK r15c (`%LOCALAPPDATA%\Android\Sdk\ndk-r15c`, the last with android-9 headers; the build
lowers its platform floor and checks every native symbol against Android 2.3), Zig for PC tests.
Sony classes are compiled against stand-ins in `filmlut/stubs/` (never packaged).

## Camera facts learned
ARMv7 rev 1, 4 cores, armeabi-v7a, 24 MB Java heap, card mounted 8.3-only (long names refused),
single-threaded C engine: 58.6 s for a 42 MP JPEG (before pipelining/NEON).

## Public release (0.18+)
    powershell -ExecutionPolicy Bypass -File film-app\make-release.ps1 [-DonationLink <url>]
Builds `release\FilmDrawer-<version>\`: the release-signed APK, user guide (`docs\USER-GUIDE.md`), LICENSE
(MIT), NOTICE (libjpeg-turbo, looks, trademarks), LOOKS-LICENSE, SHA256SUMS and a source zip made from an
explicit file list (never `samples\`, `luts\report\`, `luts\out*\`, `build\`, `keys\`). Nothing is uploaded.
- Release key: `%USERPROFILE%\.filmlut-release\` (release.jks + pass.txt), outside the project. Back it
  up; every update must be signed with it. `build.ps1 -Release` writes `build\filmlut-release.apk` and no
  install record, so `install-built` keeps installing the debug-signed build on the dev camera.
- Diagnostics in all builds: HANG.TXT / CRASH.TXT only on failure. LOG.TXT, TRACE.TXT, PARAMS.TXT and the
  unknown-key pop-up only when `FILMLUT\DEBUG.TXT` exists on the card.

## CineStill 800T revision (0.23, from a review of night shots DSC02152-02163)
- Grain (all looks): clumpy (two offset 2x2-cell grids + fine noise), weighted to shadows/low mids
  (rational bell, peak ~30% grey, 0.6 in black, 0.45 in highlights). Still deterministic per pixel.
- Halation: wide glow ~1.4% of width per pass (was 0.9%), weight 3.2; glow colour graded from amber
  near the light (soft source map) to red further out; lamp centres stay white (tinting clipped
  cores directly turned them khaki). 800T halation 80 (was 65), grain 75 (was 60).
- `luts/tweaks.txt`: hue-selective saturation baked by assemble.py; 800T yellow 0.48, green 0.62.
- Per-look camera sharpness (5th number in app-looks.txt, looks.txt field 7): 800T -3, 50D -2.
  Set via ParametersModifier.setSharpness while shooting (base style only), user's value saved and
  restored like the other settings; applied 0.4 s after a look change, or at once on shutter.

## 0.29 - 0.31 (from night and indoor shots on the camera)
- `tweaks.txt` / `assemble.py`: `toe_*` (deeper blacks, fitted to edited pairs), `keep_hue` (a look that caps
  red turned bright oranges khaki), `mid` (darker upper mids); the 800T yellow/green mute was halved.
- Halation: all-channel clipped cores go back to white; the glow fades on already bright pixels (no contours on
  lit walls) and large blown areas glow less than lamps.
- Almost Dark (`luts/almostdark.py`): own look derived from Vision3 500T.
- The AF/MF-AEL button does not reach the app as 533/532 on the a7R II; focus mode is in the menu.
- Icon: `icon/make-icon.py`.

## 0.32 (other cameras)
- Quality = RAW: `storage-fmt` raw is switched to rawjpeg while the app is open (pref `userStorageFmt`, put back in
  `closeCamera`). If refused, the app says so and queues nothing. Not yet tried on a camera.
- JPEG size labels come from `image-pixel-size-<l|m|s>-<aspect>`; letter only if missing or in APS-C crop.
- Engine checked on the PC at 12 sizes from 1920x1080 to 7952x5304 in 4:2:0, 4:2:2 and 4:4:4 (parallel == serial).
- Grain was a fixed size in pixels until 0.52; since 0.53 it follows the photo size (below).

## 0.33 (first report from another camera: ILCE-7, firmware 3.20, app 0.31)
- It ran and converted: M 10 MP in 26 s, L 24 MP in 58 s (4 CPUs, no NEON), about half the a7R II's speed per pixel.
  Its PARAMS.TXT from a later session showed the tester's own style (deep), DRO (auto) and size (L) at start.
- Adobe RGB (`color-space=expanded`, files `_DSCnnnn.JPG`, EXIF uncalibrated + interop R03) was treated as sRGB: colours
  came out about 15% less saturated, and the output was still marked Adobe RGB. Now a per-job LUT takes Adobe RGB in
  (`filmlut_lut_adobe`), and the output EXIF says sRGB. sRGB photos are byte-identical to 0.32.
- "Converted photos" skipped outputs of `_DSCnnnn` files (C8TC1527: not 5 digits).
- Menu: ISO, Dials (swap front / rear), Wheel (looks or ISO). The wheel's own codes (522/523) are unconfirmed on the a7.
- Opening the camera reads the parameters once instead of five times (HANG.TXT: 3 s in applyEvDial under load).
- Converted files have no embedded preview, so viewing them takes 3-6 s on the a7.

## 0.34
- Mode dial (ISV_KEY_MODE_DIAL 572) was ignored, so the exposure mode stayed as it was when the app opened. Now its
  status is mapped to scene-mode, with a camera reopen as fallback. The codes themselves have not been logged.
- The menu measures the screen and picks the largest text that fits (13 rows at size 18 did not).

## 0.35 - 0.36 (focus area, folder)
- `Focus.java`: boxes over the live view from `CameraEx.getFocusAreaInfos` (argument: 0 = 3:2, 1 = 16:9), focus result
  from `AutoFocusDoneListener`, area from `setFocusAreaMode`, spot from `setFocusPoint(x, y)`. The autofocus itself is
  the camera's. What the a7R II reported (units, box 0, spot size, refused Zone) is in the class comment.
- The spot is rounded to the camera's own grid (asked for -663, got -665), so a move is judged by the read-back.
- The menu scrolls (15 rows, 11 shown).
- Card folder FILMLUT -> FILMDRAW (8.3 names only); the old one is still read. The package name stays `dev.filmlut.app`,
  so updates install over earlier versions.

## 0.37
- Menu speed: camera values are read once when the menu opens (and after Focus / ISO change), not twice per key; the
  text size is fitted once; the exposure bar is not refreshed behind the menu.

## 0.38
- Browse opens on the newest photo. All photos are ordered by file number, so Adobe RGB (`_DSC`) ones are not last.
- The back wheel sends 635/634 (dial 3) on the a7, 522/523 on the a7R II; both are the wheel now. (a7, 0.34: the wheel
  moved the shutter instead.) The mode dial reports ISV_KEY_MODE_* there (540 = M), as assumed in 0.34.
- `Controls.java`: dials follow the camera's own set-up via `ScalarInput.getKeyLogicCode(key, mode, 1)`, if it answers
  with a known FUNC_* code; otherwise as before. What it answers is written to KEYS.TXT (with DEBUG.TXT).
- Eye AF: `executeAutoFocusStartTrigger` (TRIGGER_EYE_START) exists from interface version 16; not used.

## 0.39
- MENU > Controls holds focus, focus area, move focus point, ISO, dials and wheel; the button guide too; the main menu has 9 rows and no
  longer scrolls. Trash (shooting) opens Controls directly. The camera's values are read when Controls opens, so the main menu opens without a camera call.

## 0.40
- PLAY opens the converted photos (all photos if there are none yet); Fn or the menu goes to all photos.

## 0.41 (preview and thumbnail in converted photos)
- `extras_*` in filmlut.c: an 808-wide preview (look + halation, no grain) after the main picture, listed in an MPF
  APP2 segment as in the camera's own JPEGs, and an EXIF thumbnail in the look (the original's was kept before). Made
  from the source's embedded preview. The segment is named FDP until the preview is safely appended, then MPF.
- Checked on the PC: main picture's scan data byte-identical with and without it; parallel and serial; 3 libraries
  (libjpeg-turbo, PIL, ffmpeg); 1001x667 to 7952x5304 in 4:4:4 / 4:2:2 / 4:2:0; cut-off and corrupted inputs.
- CineStill 50D halation 30 -> 50 (at 30 it was barely visible).

## 0.42
- "Loading..." goes away when browse is left before the photo has loaded.
- KEYS.TXT (0.38, a7R II): getKeyLogicCode(key, mode, status) answers with nonsense (dials = EXPOSURE_MODE), so "As
  camera" never did anything there. Eye AF: executeAutoFocusStartTrigger is not on the a7R II.

## 0.43
- "As camera" removed (see Controls.java). Three 0.41 files written by an a7R II were byte-identical to the PC's.

## 0.44
- Looks reordered within their groups (the most wanted first, families together, gentle to strong); first start opens
  on Portra 400. The look is saved by id (`lookId`); a position saved by an earlier version is converted.
- "HP5 (standard)" is called Ilford HP5 (its source is "Ilford HP5 2"; "HP5 Plus 400" is another one).

## 0.45
- Trash in the converted view: delete the converted photo (asks first, Cancel preselected). `Photos.deleteOutput` only
  accepts the app's own outputs (FILMDRAW|FILMLUT/<folder>/<TAG>...JPG): originals are in DCIM and never deleted, since
  that would also leave the camera's image database out of step.
- Photos' delete guard was tested on the PC against a fake card (originals, RAWs, logs, other files and folders refused).
  Installed and checked on the a7R II.

## 0.46
- a7 tester (0.45): leaving the photos with a half-press, `startPreview` blocked about 4 s and threw "startPreview
  failed"; the app did not try again. Cause not known (a 24 MP decode was running until just before; S1 was pressed).
  Now: the preview decode is stopped when leaving the photos (`filmlut_preview_abort`), the live view is tried again
  (startPreview, then once with the camera released and opened, then only on half-press), and each failure and
  recovery is in HANG.TXT. A camera that failed while opening is released. The reopen does not restore the user's
  settings through the failed camera (openCamera does, as after an abrupt exit) and is split over several messages, so
  keys never wait 5 s (ANR). Not tried on a camera: nothing here runs unless the live view fails.
- Shooting help is a line shorter on the a7.

## 0.47
- `UserSettings`: the user's focus mode, sharpness, Creative Style, JPEG size, DRO and quality are forgotten only when
  the camera reports them again after putting them back. If not, each group is sent again on its own, then at every
  open / close, 6 times in all (then the app shows what to check). Until then the saved value is never overwritten with
  the app's. Not reported = trusted, as before. Failures are in HANG.TXT. No Android or Sony calls in it: tested on the
  PC with fake cameras (ignoring, refusing or not reporting each setting, dead for a while, saved by 0.46, 20000 random
  histories).
- Full card (PC, writes failing at 19 points of the file, parallel and serial, new and redo): never a broken or partial
  file, no .TMP left, the earlier version kept on a failed redo; when only the preview does not fit, the photo is
  complete without one. "write failed (card full?)". No change was needed.
- Builds: the classes go to d8 as one jar (since 0.46).
- Open: contrast, saturation and sharpness may belong to each Creative Style on the camera. Then the user's own values
  for Standard / Neutral would stay at the app's. To check on a camera.
- Installed and run on the a7R II. The per-style question is not answered yet.

## 0.48
- a7 tester (0.46 or 0.47): all the retries failed too, with the camera released and reopened. So something outlives the
  camera. The one thing the app did unlike PMCADemo (and unlike its own start): the live view's surface was kept while
  photos were shown, across two changes of the framebuffer's depth. Now the surface is dropped with the photos (INVISIBLE) and
  made anew. Also: the camera is opened when the shutter button is released (1 s at most), cancelAutoFocus is only
  called after autoFocus, and a retry makes a new surface too. Not proven: no cause is known for sure.
  Next ideas if it still fails: a lens not waking in time; keeping the camera open while browsing.
- Focus: AF-S / AF-A / AF-C (`af-mode`; the a7 has no af-a) besides DMF and MF. The app's choice is kept for the session (as
  the focus area); the user's is saved and put back (`G_AF`). Before, a focus mode chosen in the app was lost on viewing photos.
- Lock-on AF: the a7 reports no tracking-focus at all; the a7R II has startTrackingFocus(x, y), not tried.
- a7R II (Android 4.1; the a7 is 2.3): 6 live view starts of 6, 8-23 ms each. One 4 s freeze on PLAY 1.6 s after two shots:
  probably `Photos.allOutputs()` (a stat per file) on the UI thread while the camera saves RAWs. To move off it.
- KEYS.TXT (a7R II): no order of getKeyLogicCode's arguments gives the user's dial settings. "As camera" is dropped.

## 0.49
- The photo lists (PLAY, Fn) are read in the background, with "Loading..." until then; a list no longer wanted (left,
  switched) is dropped by `listGen`. The dates of converted photos are read once per file and at the start of the app.
- TRACE / HANG.TXT: how long the list and the change of colour depth took, to see what froze PLAY after two shots.
- a7R II: four RAW+JPEG shots in 6 s, then PLAY: nothing in HANG.TXT (it records 3 s and more). The cause of the freeze is not proven.

## 0.50
- Favourites: marked in MENU > Favourites only (no new buttons). `Looks.nav` = copies of the favourites (group "Favourites",
  same id / tag / LUT) + all; the wheel and left / right go through it. Saved by id (`favourites`, unknown ids are kept);
  `lookFav` = the look in use is the one in Favourites. `current` is what the shot watcher reads, not an index.

## 0.51
- Favourites after Controls in the menu (0.50, not published: under Look).
- 0.50 checked on the a7R II: marking, the group, reopening, converting. 0.51 itself was not installed before publishing.

## 0.52: CineStill 800T against real scans
- Compared with 64 openly licensed real 800T photos (kept private, nothing from them is in the app). `scan800t` in
  assemble.py: warm colours less saturated and less red, greens to teal, cooler shadows and mids, white 225 -> 245.
  Checked on 584 photos not used for tuning (colour statistics, distance in spreads of the real scans): by day 0.52
  camera, 0.49 before, 0.32 now; by night 0.86, 0.79, 0.68. It replaces the earlier colours.
- Halation (800T and 50D): discs (DISC_*): a small lamp in the dark gets a red-orange disc, as on film. Large bright areas
  get far less. The wide glow is at 0.60 of before. The same in previews.
- Known: a lamp with a big lens bloom gets little red (the bloom is bright in the JPEG). Daylight scenes are bluer on film
  than here: the camera has already balanced the white.
- Cross-check of warm surfaces in dark photos (hue, 0 = red; real 22 in shadow, 26 lit): 0.51 15 / 26, 0.52 18 / 26. Lit brick and
  wood given back a little saturation (`lit` in scan800t); more would overdo night oranges.
- Discs fade where the surroundings (sources left out) are bright, DISC_DARK..DISC_BRIGHT: without it a nearly white woven
  cloth went pink and white objects in daylight got red edges.
- Two photos converted on the a7R II: byte-identical to the PC. Red round blown-out windows: as in a real scan of the same kind of scene.

## 0.53: grain like film, and colours against real scans
- Reference scans (openly licensed, private, nothing from them is in the app): Openverse and Wikimedia Commons, 10 colour
  films and Tri-X / Delta 3200. Scores are on held-out photographers. Changed only where better on nearly every split:
  Portra 400, Portra 160, ColorPlus, UltraMax (warm colours too saturated), Velvia 50 (blues too weak). `mute` in assemble.py
  (keys warm, blue, leaf in tweaks.txt). Checked and kept: Ektar, Gold 200, C200, CineStill 50D, Provia 100F.
  Too few scans: Vision3 500T, Portra 800. Not checked: the other Fuji negatives, Reala, Astia, Kodachrome, Ektachromes.
- Grain: until 0.52 2-3 pixels whatever the photo size, nearly invisible at 42 MP. Now 1/1988 of the long side (4 pixels at
  42 MP), interpolated noise, strength 100 = sd ~18. Black and white looks (neutral LUT) have their own tone curve: full
  grain in mids and light tones. At 1024 pixels wide, residual in smooth areas (dark / mid / light), real and app:
  Delta 3200 4.5/8.2/8.3 and 4.5/7.5/7.0 at strength 80 (now 85; was 2.1/3.0/1.3), Portra 400 4.0/4.2/2.0 and 3.2/3.7/1.9.
  Defaults changed: 800T 50 (75), Tri-X, HP5 65 (55), T-Max 45 (40), Delta 85 (80), Superia 1600 60 (70), Almost Dark 45 (55).

## 0.54: the other Kodak and Fuji looks against real scans
- Same method as 0.53, twelve more films. Changed (held-out splits won, of 16): Fuji 400H (16; skin saturation 43, real 25),
  Superia 400 (16; 46, real 30), Ektachrome 100VS (15; warm colours softened less than the test asked, it is a vivid film),
  Portra 800 (14). Checked and kept: Pro 160NS (10), Kodachrome 64 (11), Astia 100F (4).
- Too few scans or photographers to decide: Reala 100, Ektachrome E100, Vision3 250D, Vision3 500T, Superia 1600.
- Only the colours of these four looks changed.
- Previews: area-weighted shrink (808 -> 640 is not a whole step, so whole-pixel boxes looked jagged) and smooth colour
  upsampling. Photos are byte-identical without their previews; the preview copy in the file also has smoother colour.

## 0.55: the character of the grain
- 0.53/0.54 added one noise to R, G and B alike: no colour variation, and grey-black dots on saturated colours. Now: a
  shared noise plus own noise per layer (two lattices each, half a cell off), each layer scaled by its OWN tone, so a layer
  with little dye has little grain. Larger, softer cells (1/1050 of the long side), a few stronger grains (GR_TAIL), less near
  black. Strength per look as before. Black and white looks: one layer. GR_* in filmlut.c.
- Measured in smooth areas at 1024 pixels wide, against real scans. Colour grain ONLY against scans saved 4:4:4, with ours
  reduced but not re-saved: 4:2:0 hides most of it. (The first 0.55 was tuned through a 4:2:0 re-save and came out three times
  too colourful and too fine, like digital noise; it was never released.) Colour against brightness variation: real 0.4-0.7,
  0.54 0.25-0.4, now 0.45-0.56. Neighbour correlation of the colour: real 0.63, now 0.54-0.67. Brightness neighbour
  correlation (Delta, mids) real 0.35, 0.54 0.20, now 0.35. Excess kurtosis real +0.3..0.6, 0.54 0..0.15, now 0.2..0.3.
- Cost: the grain step for colour is about 1.8x as slow as before on one core (PC, no vectorisation), black and white the same.
- CineStill 800T: camera sharpness -1 while shooting (was -3), a judgement, not measured. Checked with and without grain: grain does not blur (coarse and
  medium detail keep 96-100%), it only hides detail, and the new grain hides less medium and fine detail than 0.31-0.54.

## 0.56: preview made alongside the conversion
- Camera timings (FILMDRAW/LOG.TXT, 0.55, a7R II, 18 MP; the camera has no NEON): 800T 37-48 s, of which ~13 s is the
  glow pre-pass and 4-6 s the preview + thumbnail, both on one core with three idle; Gold/Portra/HP5 16-20 s, already
  balanced (decode ~13.5 s on one core, each of three workers ~14 s).
- The preview and thumbnail (extras_build) now run on their own thread during the conversion. The header's MPF
  placeholder is written when a preview is planned; the EXIF thumbnail is put in at the stitch (same length, in place).
  Output byte-identical to 0.55 (16 conversions: 6 looks, 10, 18 and 24 MP, parallel and serial).
- Glow rows (halo_row): column positions computed once per photo (halo_prepare), rows with no glow or core skipped, the
  glow colour only where there is glow. Same arithmetic in the same order: 39 outputs byte-identical to 0.55 (13 photos,
  both pipelines, on-screen preview). 10-70% less time in that stage, most on night shots with separate lamps.
- Rejected: the glow map from the embedded preview (about 40% less pre-pass, but ~10% glow difference). The look comes
  first; speed changes must leave the output byte-identical.

## 0.58: Film mode, Developed note, date and roll folders
- When a photo is converted the corner shows "Developed <film>" (the film name in edge-print orange, 0xFFFFAA28) for
  NOTE_MS, instead of "Saved <file> <s>". Notes now replace the progress while they show.
- Film mode (Roll.java): a roll of one look. The first frame loads it with the look, grain index, base and size of the
  moment; those are locked (filmLocked) until the roll is rewound or finished. Frames convert as usual, into
  FILMDRAW/ROLLnnnn, but are hidden (Photos.setHidden) from PLAY and All photos until every frame of the roll is done
  (Roll.develop, checked on each job done, each frame and at start). PLAY and All photos are off while Film mode is on.
  State is in the app's settings (film_*, roll_*), saved after each frame. At the last frame the Film mode menu opens.
  Off with frames on the roll asks: develop (OK) or keep paused (Left/Right). Rewind & develop needs OK twice.
- Outside Film mode, new conversions go to FILMDRAW/<YYYYMMDD> from the photo's EXIF DateTime (the app's clock is not
  set: 1970); without one, the DCF folder as before. Photos.findOutput looks a converted photo up by name in an index of
  the app's folders read once at start (Photos.warm) and kept current by outputChanged, so lookups do not stat folders.
- Once on the a7R II, a conversion into a just-created date folder reported OK but left a 0-byte file (cause not found;
  the next ones into the same folder were fine). JobQueue now makes the folder when a job is queued, checks each result
  (under 16 KB: deleted and converted once more, then failed), and LOG.TXT gives each result's folder and size.
- Film mode had a quick run-through on the a7R II before release; not yet run on another camera.

## 0.59: grain by tone, halation by brightness
From an outside review of the 800T conversions (DSC02273-76): halation and the tungsten shift convincing; the grain gave
it away (the same size and strength everywhere, flat sky and highlights included; even per-pixel noise rather than
clumps), the halos were too even across lamps of different brightness and a little pinky-red.
- Grain amplitude per tone (grain_tables, per look, at the start of each conversion): tone measured between what the look
  makes of black and of white, per channel. Colour: 0.42 in deep black, full 0.22-0.32, then cleaning up from just above
  mid grey: 0.55 at 0.55, 0.14 at 0.80, 0.04 at white. Before, a fixed curve on absolute values only fell to 0.45, and
  800T (white ~245) kept about two-thirds of its grain in skies and highlights. Black and white: 0.60 at 0.90, 0.25 at
  white (were 0.75 / 0.50).
- Second review of the first 0.59 (full grain up to t 0.45, scale 378): structure and halation better, but grain "a stop
  heavier than an 800T scan, like pushed two stops", and a lit facade at night as gritty as the sky and the street. The
  facade is ~100 of 255 (t 0.4): a midtone in numbers, a highlight to the eye in a night scene, so the fade now starts
  just above mid grey. Overall scale 378 -> 250 (all looks, black and white too: the larger grain shows more at screen
  size). The reviewer also saw the shadows of the dark building closer to black: its mean (~27) and 5th percentile
  (11-12) are the same as in 0.58; the clumps made it read darker. 800T's black is (6, 8, 14); a lifted blue-green floor
  would be a LUT change.
- The shared grain follows the pixel's luminance, each layer's own grain its own tone. Both per layer turned the shared
  grain into red-cyan noise in pale skies (red still in the mids, green and blue in the highlights).
- 800T, grain 50, DSC02276, std of the added grain (0.58 -> 0.59): dark building 4.5 -> 2.4, lit facade 6.0 -> 3.2,
  sky 4.6 -> 2.2; by output tone, lower mids 6.1 -> 3.6, 192-255 3.4 -> ~1.0. No mean shift (an earlier try with the
  clumps multiplying themselves brightened by 0.3).
- Structure: cells 1050 -> 920 per long side, per-pixel noise 30 -> 10, plus a clump grid 2.5 cells across that adds
  slow mottle (GR_COARSE) and raises or lowers the grain around it (GR_CLUMP). Tail 160 -> 70: with the clumps it made
  white specks in skies. Correlation at 4 pixels 0.33 -> 0.52. 820 cells looked too coarse at screen size.
- Halation: white-hot cores (clipped in all channels) also count over a ~2.5x wider radius (HOT_*), needing ~10 map
  pixels of core for a full ring: the nearest headlights and street lights get the widest rings, small and coloured
  lamps keep their disc. Coloured sources 0.45 -> 0.42. The `rest` buffer holds the map in between (no extra memory).
- Halo colour towards orange: far (1, .22-.24, .06-.12) -> (1, .28, .03), near the source amber as before. The blue
  share screened to pink over 800T's blue night. Tried (1, .32, .04): read as peach.
- Third review ("CineStill 800T, would not question it"; grain amount and tones right) left two refinements:
  - The nearest headlights had less red ring than distant tail lights. The surroundings test (DISC_DARK..DISC_BRIGHT)
    was the cause: a headlight lights the road and the car in front, so it kept 0.22-0.55 of its halo, tail lights
    0.8-1. Around a compact white-hot source (the HOT_* ring, kept in its own map) that test now takes away at most
    15% (HOT_KEEP). Large bright areas are still held back by the area test.
  - Shadows nearly black: 800T's floor lifted blue-green, (6, 8, 14) -> (8, 15, 21), fading out by the mids (grey in 127
    and above unchanged). `floor_*` in tweaks.txt, a step at the very end of apply_tweaks in assemble.py. The
    intermediate LUTs (luts/out) were not on the Mac this was done on, so cs800t.lut got the same function directly
    (assemble.floor on the 0.58 file); a full assemble run should give the same bytes.
- Fourth review: would accept the preset; grain "crept up a touch" in the sky and lower half. The raised floor moved
  tones up the grain curve (measured: sky +5%, facade +3%, lower half +1%, dark building -4%). Grain scale 250 -> 240.
- Parallel == serial (pixels) for 800T, HP5, Gold 200, Classic Neg. Not yet timed on a camera (one more interpolated
  grid and a luminance per pixel in grain_row).
- Kodak Gold 200 against the user's own lab scans (two Noritsu rolls: 33 and 37 untouched frames, many in low light, so
  grainier than the norm) and an outside review of a garden portrait (DSC09078). Measured at 1024 px on 10 a7R II ISO
  100 daylight photos:
  - Colour, `warm_tones` (new, assemble.py; skin_shift / warm_sat) and a warm floor, in tweaks.txt. Skin hue (Lab)
    56.7 -> 66.0 (scans 61-70), shaded skin 54.5 -> 63.9 (62-70); shadow b 0.5 -> 6.1 (7.1, 12.5); black (1, 6, 10)
    -> (12, 9, 2), darkest 2% L 2.4 -> 3.5 (4.7-6.1). Warm-tone saturation only +5%: the reviewer asked for more, but
    the scans were no more saturated in warm tones than the look already was (29-33, look 37). Gold had no tweaks
    before, so gold200.lut got the full apply_tweaks directly; a full assemble run gives the same bytes.
  - Grain, not changed yet: at default 35 Gold adds 1.7 in the mids at screen size, about half the lowest real estimate
    (~3.5); light tones keep ~70% of the mid grain in every split of the scans, the brightest ~35%, here ~40% and ~15%.
    The scans are grainier than the norm (mostly low light), and the reviewer wants Gold 200 grain fine in well-exposed
    daylight skin, so the default stays at 35. A gentler highlight fade for all colour looks is still open (re-check
    800T if so).
  - Second review: signed off ("reads clearly as Gold"). Saw grain a little stronger in the arms' skin: measured on
    DSC09078, luma grain on skin 1.57 -> 1.60, each channel within 0.03; the warmer, slightly more saturated skin likely
    shows the same grain more. Left as is.
- Vision3 500T against the user's own ECN-2 roll (36 frames, Noritsu; 30 batch-rotated in Photoshop by the lab before
  delivery, the 6 untouched agree) and two outside reviews. Halation stays off: Vision3 keeps its remjet.
  - Blacks: fully crushed at (0, 0, 3) and cool; the scans keep lifted, slightly warm blacks (darkest 2% L 6.7-10). Floor
    -> (21, 15, 14), floor_p 5 so it stays in the blacks (p 3 also paled daylight skin, chroma 26.7 -> 25.4).
  - Grain default 45 -> 35. The scans are ~3x grainier than the look (lab scans run grainy), but 500T is fine-grained
    for its speed and the review saw a trial at 55 as coarser than 800T, "backwards". At 35 it is 19-25% under 800T at
    50 on the same night frame (sky, tower, dark building).
  - Dusk sky dull grey-blue (Lab b -19, 800T -25): `blue_sat` 1.25 (new in warm_tones, blues only) -> -23. Daylight
    skin a touch drained: warm_sat 1.10, skin chroma 26.7 -> 28.7. Gold's LUT is unchanged by the new parameter.
  - Almost Dark (derived from 500T, our own look) not changed.
- Black and white grain: the colour scale cut (378 -> 240) had taken Delta 3200, Tri-X and HP5 38-48% under 0.58 at
  1024 px, and 0.58 matched real scans (measured here the same way: 0.58 Delta at 85 4.5 / 7.5 / 7.5 dark / mid / light,
  the 0.53 real scans 4.5 / 8.2 / 8.3). Black and white now has its own scale (GR_MONO_SCALE 390): within -9..+5% of
  0.58 at every tone, with the new softer, clumped structure. The first 0.59's lower densest highlights for black and
  white (0.60 / 0.25 at 0.9 / 1, no evidence) are back to the measured 0.75 / 0.50.
- Not acted on: the user's Kodak HP4 cine roll (18 selects, Noritsu, edited in RawTherapee) loses grain in light tones
  (0.59x mid, brightest 0.35x), where the Tri-X / Delta curve keeps it (0.97x, 0.74x). A different film and edited
  frames; worth a look with untouched black and white scans.
- Blind outside review of Tri-X 400 (default grain 65, garden portrait DSC09078): read as "Tri-X pushed a stop or two,
  or Delta 3200". Gave away: clipped highlights, grain all the way down into the blacks, grain "fine and even, like
  noise". Changes:
  - Highlights: Tri-X and HP5 (the same curve) squeezed the sunlit fur (206-238 in the camera's JPEG, almost nothing
    clipped) into 232-250. `shoulder` (new, assemble.py, applied before floor) 0.5 for both: fur -> 222-249, at 250 or
    above 11.7% -> 6.9%, mid grey 147 -> 146. Delta 3200 and Pan F crowd less; T-Max and Acros not at all. Both LUTs had
    no tweaks, so a full assemble run gives the same bytes.
  - Black and white grain curve: 0.10 at black (was 0.40), 0.28 at 0.05: the deepest blacks about half as grainy (Tri-X
    2.26 -> 1.18 at 1024 px).
  - Bigger, clumpier black and white grain: GR_CELLS_MONO 700 (colour 920), GR_COARSE_MONO 45, GR_CLUMP_MONO 620;
    correlation two pixels apart at 1024 px 0.01 -> 0.20. GR_MONO_SCALE 390 -> 345 keeps 0.58's measured level: Delta,
    Tri-X, HP5 mids and light tones within -2..+5%.
- Second blind review of Tri-X: blacks, grain structure and highlight texture fixed ("a clear step closer"); grain now
  heaviest and "sparkly, gritty" in near-white fur. Black and white grain curve made a bell: full 0.42-0.65, 0.62 at
  0.80, 0.35 at 0.90, 0.12 at white (was 0.75 / 0.50 at 0.9 / 1). At 1024 px, brightest tones 0.82x -> 0.46-0.49x the
  mid grain, light greys 0.91-0.93x; mids unchanged (Delta, Tri-X, HP5). The user's HP4 roll: 0.59x / 0.35x.
  The review read it as "Tri-X at 1600 or Delta 3200". The user wants the black and white looks at box speed: defaults
  Tri-X 65 -> 45 and HP5 65 -> 45 (two stops of push is roughly 1.4-1.5x the grain), T-Max 400 45 -> 30 (much finer
  than Tri-X, RMS granularity ~10 vs 17). Delta 3200 stays 85 (fast at box speed; matched to real Delta scans), Acros 25
  and Pan F 10 unchanged.
- Third review of Tri-X: grain fixed (peaks in the mids, clean blacks, no grit in the whites); the right-hand toy's face
  "close to flat white", suspected clipped in the source. It is not clipped (camera JPEG 226-244, no channel at 254) but
  out of focus at f/2.5: a third of the left toy's fine detail in the source (0.75 vs 2.18), which no curve can add.
  The top of the Tri-X / HP5 curve still met white like a wall (241-251): `shoulder2` 0.7 from 0.85 of white, inputs
  207 / 223 / 239 -> 220 / 231 / 246 (were 222 / 238 / 249); mid grey and the image median unchanged.
- CineStill 50D in daylight (10 garden photos, EV 12-14, halation 50): the 0.59 wide ring for white-hot sources and the
  lit-surroundings exemption put orange-brown glows on black trousers next to white piping and sunlit toys (red added
  +40% on 6 of 10 frames, locally +50..72 levels). A JPEG cannot tell a lamp from sunlit white cloth; the exposure can.
  photo_ev() (new, EXIF ExposureTime / FNumber / ISO) gates both: in full up to EV 8 (HOT_EV_FULL), none from EV 11
  (HOT_EV_NONE); night streets here are EV 5-6. No EXIF: in full. Night 800T byte-identical; daylight 50D back to 0.58
  within 3 levels (the remainder is the warmer tint). 0.58 itself already put a pink glow on the trousers there: the
  disc and glow, unchanged here.
- filmlut_is_adobe now reads EXIF through app1_load(), shared with photo_ev().
- Almost Dark (our own look, from Vision3 500T) takes 500T's fixes, keeping its deeper blacks for punch (the user):
  grain 45 -> 35 like 500T; a small warm floor (7, 4, 0), black (7, 7, 10) -> (14, 11, 10), darkest L about 3.3
  against 500T's 5.0; mids unchanged; no warm_sat / blue_sat (it is already the punchier of the two). It had no tweaks
  before, so almostdark.lut got apply_tweaks directly.
- Outside review of 50D in the garden: grain, colour, sharpness right for 50D (the close-up "at the cold end": its fur
  is neutral in both the camera JPEG and the look, b +2.9 / +3.9; the cold read is pale-blue toys in open shade with the
  camera's auto white balance; not changed). Halation still "too wide and patchy" in daylight even at 0.58's level: in
  daylight 50D shows "a thin red rim on the brightest specular edges". The same exposure weight now also shrinks the
  wide glow (DAY_WIDE 0.25) and the disc (DAY_DISC 0.20) by day; the tight rim stays. Red added on the 10 garden frames:
  about a quarter of 0.58's; area lifted more than 8 levels 1.8-8.8% -> 0.2-2.5%. Night byte-identical.
- Idea, not done: real film has a fixed balance (a daylight stock goes cool in shade, warm under tungsten); the app keeps
  the camera's auto white balance. A per-look fixed white balance while shooting would be closer to film.
  (0.62: done, opt-in: Controls > White balance: Film; see below.)
- Portra 400 against 37 openly licensed Portra 400 scans (Wikimedia Commons, 24 photographers, 2048 px; one digital
  "Portra filter" imitation left out) and an outside review, which named it Portra 400 blind. On the 10 garden photos:
  - Shadows: deeper and slightly green (darkest 2% L 1.1, a -1.4) where the scans are lifted and warm (2.7, a +1.6,
    b +4.6). A first lift to (12, 9, 6) matched the numbers but turned dark fabric "milky navy-grey"; floor (6, 4, 0)
    -> black (9, 7, 3): dark fabric L 1.9 -> 3.1, "blacks have weight again ... still a gentle lift".
  - Skin "a little pink-magenta in the cheeks": skin_shift 4, hue 60.5 -> 65.9 (warm peach).
  - Greens: foliage chroma 32.5, scans 21.3 (Gold's scans showed the same); "closer to Ektar or Gold than Portra".
    `green_sat` (new in warm_tones, yellow-green to green) 0.70 -> 27.7. A sunlit garden is more vivid than the scans'
    mixed scenes, so not pushed to 21.
  - Portra 400 already had warm / blue / leaf (mute), which run before the new steps: portra400.lut got only the new
    steps, which is what a full assemble run gives. Portra 160 and 800 not changed yet.
- Portra 160 and 800 follow Portra 400 (skin_shift 4, warm floor, green_sat). 160: green_sat 0.68, floor as 400, the
  softest of the three. 800, after two outside reviews ("reads well as Portra 800"): punchier and warmer by design
  (green_sat 0.74, warm golden skin kept); a bigger warm-brown toe, floor (21, 13, 4) p 3 -> black (23, 16, 7), deepest
  hedge / grass L 5.6 -> 7.4 / 5.0 -> 6.9; default grain 50 -> 60. At 50 it already added 800T's grain per tone, but 42%
  of the sunlit garden frame was crushed shade, where grain cannot show. At 100% on the same frame: shade / mid 3.70 /
  3.37 against Vision3 500T's 2.32 / 2.10, fading to 0.76 on the brightest. Both had warm / blue / leaf tweaks before
  the new steps: their LUTs got only the new steps, as for Portra 400.
- Fujicolor C200 against 27 openly licensed C200 scans (Wikimedia Commons, 17 photographers, 1920 px) and two outside
  reviews. Foliage sat at Lab hue 114, like the Kodak looks (Portra scans 115, the user's Gold scans 100); C200 scans
  132, "that vivid, cool emerald is the Fuji 200 signature". The YCbCr steps cannot reach yellow-green foliage without
  moving yellows (side by side on that wheel), so `green_hue` (new, assemble.py) rotates in Lab, hue ~105-165 only:
  18 -> foliage 134, strong yellows 95 -> 93. Skin, shadows and balance follow the review, not the Commons scans (which
  measured warmer skin, 64 against 57, and slightly magenta shadows): skin left at C200's own (56.4, cooler, slight pink),
  a small lift keeping a green-cyan toe (shadow a -4.9, darkest L 0.9 -> 2.4), `balance` (new: a mid-tone colour
  balance, black and white untouched) -4 / 0 / +3: highlights b 3.8 -> 3.0. Grain 35 kept (Gold's level). fujic200 had
  no tweaks, so its LUT got apply_tweaks directly; every LUT changed earlier is byte-identical with the new steps.
- Fuji negatives: Superia 400, Superia 1600, 400H and Pro 160NS all put foliage at Kodak-like hues (113-123; C200
  scans 132). Pro 160NS done, after three outside reviews ("reads as Pro 160NS now ... clearly different from both your
  Fuji 200 and your Portra presets"): the first trial (Fuji greens only) read "closer to Fuji 200 than a professional
  portrait stock", more saturated than Portra 400. Now Fuji's hue muted to sage (green_sat 0.62; foliage chroma 35.5 ->
  21), all chroma down (`sat`, new in warm_tones, 0.80; median 12.5 -> 8.1, Portra 400 8.7), skin cooler and less
  saturated (hue 56.8 -> 50.6, chroma 27.8 -> 18.2), cool mids (balance -3 / 0 / +4), an airy cool lift reaching into the
  lower tones (black (14, 18, 22); dark fabric on the wide shot L 9.4, "charcoal, not black"). Grain 25 -> 20 (50D's).
  Superia 400 / 1600 and 400H: trials with Fuji greens (and a cool lift for 400H) not committed; the review's numbered
  reads could not be matched to them with confidence.
- Superia 1600: Fuji greens (green_hue 8, foliage hue 123 -> 129) and a little blue out of its lifted shadows (floor_b
  -4; its LUT already lifts black to cyan (16, 25, 25)): dark navy fabric read "cool magenta-purple" in the review; now
  a green-cyan toe (dark fabric hue 210 -> 169, L unchanged). Grain 60 kept.
- Superia 400 (outside review: "reads as Superia 400 now ... clearly separate from your Fuji 200"): Fuji greens
  (green_hue 12, foliage 118 -> 130); Superia's green-cyan toe, lifted into the lower tones (floor 2 / 12 / 9, p 2.5:
  darkest 15% L 2.2 -> 5.6, a -2.1 -> -6.6; C200 3.1, -2.9); skin a touch cooler (skin_shift -3, warm_sat 0.92: hue 61.5
  -> 59.6, chroma 22.7 -> 20.4); grain 40 -> 55 (at 100%: shade 3.27, C200 2.35, Portra 800 3.70). Its warm / blue /
  leaf tweaks run before the new steps: superia400.lut got only the new steps.
- Fuji 400H after three outside reviews ("reads as 400H ... clearly lighter and mintier than your 160NS"). The first
  trial (greens and a cool lift) was "too dense and too saturated", with a purple-magenta toe on navy fabric. Now: mid-tones
  lifted (balance +32 / +35 / +34 on all channels: median L over the 10 garden photos 23 -> 33, Pro 160NS 31), whites kept
  off the wall (shoulder 0.35 from 0.6: toys at 250 or above 8.7% -> 7.3%, fine detail up), minty greens (green_hue 26,
  green_sat 0.65: foliage hue 146, chroma 30.5 -> 22.6, lighter), paler skin (sat 0.76, warm_sat 0.90: chroma 20.9 ->
  15.6), a soft teal toe with little red (floor 3 / 21 / 20, p 2: dark fabric L 4 -> 10, hue 185). Its warm / blue / leaf
  tweaks run before the new steps: fuji400h.lut got only the new steps. All Fuji negatives now have Fuji's greens.
- New look: Infrared (INF), black-and-white infrared in the spirit of Kodak HIE / Rollei Infrared behind a deep red
  filter, our own (luts/infrared.py, MIT, listed in original.txt). Infrared is estimated from visible colour as in
  aerochrome.py (vegetation strong, blue sky / water weak, other surfaces about their red); output is neutral, so the app
  treats it as black and white (lut->mono: its grain curve and scale). Foliage glows white (Wood effect), skies go nearly
  black, skin pale; HIE contrast with a soft top. Default grain 50 (35 from the indoor review, see below). Build: `python -I luts/infrared.py
  luts/out-original/infrared.lut` before assemble.py (out-original was not on the Mac where it was made: the asset was
  written directly by the same script).
  Outside review of the first version ("a good first pass", read as Kodak HIE): foliage clipped to flat cut-outs,
  shaded leaves black, cheeks blown, "closer to a threshold". Now vegetation is keyed on how green a colour is for its
  brightness (shaded leaves count), leaves roll off (1 - exp(-4.5 g)), a milder S-curve and a shoulder. On DSC09076:
  sunlit leaves at 250 or above 100% -> 17%, texture 1.0 -> 2.1; shaded leaves 64 -> 89; bright skin clipped 51% -> 3%.
- Glow for black and white looks (bloom_build, glow_build in filmlut.c): HIE had no anti-halation layer, so glowing
  foliage bled light around it ("a soft, dreamy glow ... the biggest difference"). The glow comes from what the LOOK makes
  bright: the 1/8-scale map (average-pooled) is run through the LUT, output 0.62-0.92 -> glow, blurred at two radii
  (width / 200 and / 50), added as a white screen by halo_row (halo_t.neutral), fading on already bright pixels as the
  halation does, so the foliage keeps its texture. Only for black and white looks with halation on: colour looks go
  through halo_build as before (800T night, 50D day, Tri-X and the 800T screen preview byte-identical). The screen preview
  of a black and white look (every pixel grey after the LUT) builds the same glow from the preview (preview_bloom).
  Infrared: halation 50; adds 6 levels on average, ~50 at the brightest edges. Stays grey; parallel == serial.
- Second outside review of Infrared: "a very convincing IR preset", but "wavy, contour-like outlines around the leaf
  clusters, almost like topographic lines" in the brightest foliage. Two causes, both fixed:
  1. The LUT (main cause). It switched between a leaf formula and a non-leaf one with a vegetation mask. A blurred edge
     between a pale out-of-focus blob (163,163,139 -> 162) and a dark leaf (32,53,0 -> 142) is a mix of the two, which
     the mask counted as "not quite leaf": 70/30 came out at 150, darker than both ends, a dark line round every blob.
     Now the leaf term is ADDED to the base (from green above red and blue, past a 0.03 dead zone; steep, 1 - exp(-22 e);
     smaller on already bright surfaces), with a soft knee from 0.7 to white at 1.2. The same blend now rises 158 -> 182.
     On 150,000 neighbouring-pixel pairs 4-40 px apart (quarter-size garden photos), worst dips below both ends (p99)
     13.6 / 15.6 levels -> 4.7 / 9.9. Sunlit leaves 195-204 -> 228-237 (the same spread: texture kept), deep-shade leaves
     87 -> 108, skin 245 -> 232, sky and neutrals unchanged.
  2. The glow blend. halo_row faded the glow by each pixel's own brightness (150 -> 250); with the white glow, which
     covers whole areas of foliage, that tone curve flattened to a slope of 0.2 between 165 and 200 at strength 50 (81
     input levels in 150-230 -> 35 outputs) and folded back at 100. The white bloom now fades per AREA, in its map
     (bloom_map: brightness blurred at the tight radius, faded up to 85% from 0.59 to 0.98), and halo_row adds it as a
     plain screen. The screen preview uses the same bloom_map. Colour halation unchanged (800T and Portra 400 with
     halation 60 byte-identical); parallel == serial pixels.
  Third review ("close to finished"): the shaded hedge had slipped back to black, and the right-hand face was near
  clipping. The hedge is around 10 in the camera's JPEG (6,14,1; 7,19,7), and 62% of it fell inside the leaf term's
  0.03 dead zone: now 0.012 (near-black noise such as 3,5,2 still 0). Hedge median 0 -> 30, p75 31 -> 68; those
  colours 24 / 43 -> 66 / 79. (A dead zone scaled by brightness lifted the hedge as well but brought the dips back,
  p99 4.7 -> 13; the constant 0.012 gives 5.6.) Skin: base from 0.92 x red (was 0.96), a little more shoulder: face
  p90 237 -> 230, at 245 or above 0.7% -> 0.3%; white unchanged. Pale blobs a little brighter (182 -> 198). The faint
  rings left at the top are out-of-focus highlight discs in the source.
- Quick review after a shot: off by default (it added little) and moved from the menu into MENU > Controls (still Off /
  2 s / 4 s). Saved under a new key ("review2"): the app saved "review" on every pause, so nearly everyone had the old
  default 2 s stored, and keeping it would have left the review on.
- Aerochrome (luts/aerochrome.py; asset written directly by the script, as before), from an outside review that read it as
  Aerochrome but "a hue rotation rather than a channel remap". It already was the remap (IR -> R, red -> G, green -> B);
  the tells came from the IR estimate:
  - Shade-lit white fur and pale stripes went vivid cyan: slightly bluish, they counted as sky (b - r), which cut their
    IR. Sky is now blue for its brightness ((b - r) / (b + 0.04), 0.18 -> 0.42): white fur 185,213,225 -> 237,183,222
    (pale pink-lavender, was 135,183,255); blue sky unchanged (110,150,210 -> 40,98,223).
  - Foliage "flat and uniform, like a mask", most leaves at full red: the leaf term is now added and graded (as in
    infrared.py), smaller on bright surfaces, with a soft knee to white at 1.3: sunlit 255,172,191, mid 226,67,96, dark
    195,16,40, deep shade 127,8,20.
  - Skin lemon-yellow: on non-foliage, non-sky colours, the yellow is halved (blue lifted halfway to the red / green
    average): 220,170,140 -> 237,222,202 (was 255,222,174).
  - An orange acer went yellow-olive: saturated warm colours (r - b 0.35 -> 0.65) get extra IR and a little less green:
    200,110,40 -> 255,143,104 (was 232,200,104). Dark fabric stays black.
  Second review: skin and hair "almost monochrome, a grey-yellow", mouths and teeth greenish-yellow. Of the yellow
  (red / green average above blue) on non-foliage, non-sky colours, 35% now goes into blue and 25% off green: skin
  220,170,140 -> 237,208,194, lips 190,110,105 -> 206,166,137, teeth and whites barely move.
- Glow for colour infrared (Aerochrome, default 50; the review preferred the glow mock-up "with two tweaks"). A look is
  colour infrared when mid-green foliage (70,115,45) comes out strongly red (lut->irc, from the LUT's content like
  mono; only aerochrome.lut, no other look within 60 levels). It gets bloom_build, not halation:
  - weighted to foliage, "where the IR is": a cell glows only where red stands 0.06-0.25 above green and blue, so white
    toys and pale skin do not (the mock-up's bloom round a white toy "reads as haze");
  - pink (1, 0.45, 0.55), about the average foliage colour;
  - blacks kept (a slide film): the glow fades out below 80 by the brightest channel, which only steepens the curve
    (slope >= 1 - a), so no banding. Dark pixels (< 40) move 0.2-1 level on average (the mock-up lifted them to
    navy-grey).
  The screen preview needs the look to choose the glow: filmlut_preview_halation / Native.previewHalation now take
  the look's LUT (MainActivity.withLook passes the one it just applied). Halation (800T, Portra 400) and Infrared
  byte-identical to before; parallel == serial pixels.
- withLook: lutFor() throws, so it is called inside the try again (the first 0.59 did not compile).

### 0.59 grain: accurate rather than heavy (decision, after review on Windows)
The aim from 0.59 on is accurate grain: grain that behaves like film by tone, not 0.58's mostly uniform overlay, and
nothing that reads as digital noise. The defaults stay as set here; 0.58's heavier levels are not restored on purpose.
Checked on the 8 own photos (grainm.py measure, 1024 px), 0.59 / 0.58 at each look's default setting:
- Colour mids 0.63-0.87, darks 0.39-0.91, light tones 0.25-0.60. Fine and slide films lose least in the mids (Ektar,
  E100, Kodachrome, 50D, Velvia 0.81-0.87); looks with a lifted black lose most in the darks (2383, SX-70, Polaroid
  669, Metropolis, 800T 0.39-0.48), as their darks sit at the look's own black, where the curve is 0.42.
- Black and white near 0.58 in the mids (Tri-X 0.96, Delta 3200 0.89), light tones 0.70-0.76.
- No look got heavier, none stands out. Getting 0.58's mid level back would need about 1.5x the setting (UltraMax ~68).
- UltraMax's two usable real scans measure far noisier than even 0.58 (scanner noise): no guide to the level.
- Running time (PC, 32-bit plain C, median of 5): 800T, Portra 400, HP5 and Aerochrome as 0.58 within noise; Infrared's
  glow adds ~150 ms (~40%), to be timed on the camera. A full assemble.py run here gives all 41 LUTs byte for byte.


### Infrared indoors (review of INF02279, ISO 6400, on the camera)
"Fix the highlight grain and it's a convincing indoor IR frame." The pale wall, a white scarf and a bottle had fine speckle
that read as sensor noise. The camera's JPEG is smooth there: it was our grain. mono_weight keeps full grain up to t 0.65,
and Infrared makes much of a frame light grey. Infrared (lut->ir: mono, foliage 70,115,45 -> >150, blue sky -> <60; only
infrared.lut) now has ir_weight: full in the mids, 0.45 at 0.68, 0.15 at 0.82, 0.03 at white. Default grain 50 -> 35
("closer to pushed 3200"). Other looks byte-identical; parallel == serial pixels.
The glass "glowing like a light source" holds yellow juice, which the look turns white (as IR film does). A tighter glow
(wide radius halved, weight 0.9 -> 0.6) changed little round it and would weaken the foliage glow: kept as it was.
Not yet checked on the earlier garden frames (not on this PC).

## 0.60: halation as one model (800T and 50D)
Two outside reviews of 0.59's 800T on 25 night frames (`samples/run-800t-set`, DSC02166-02178 and 12 others): colour and
grain right, but the halation "looks like an effect laid on top": flat red discs with an edge and a dark gap round
street lamps, all the same size; the brightest source (a floodlight, DSC02174) with no red; a tube glowing at one end
(DSC02173); orange-lit shirt stripes and a hand glowing like neon while the windows behind did not (DSC01831). The
house frame (DSC02166) was the one that worked.
- Cause: halation had become a stack of fixes since 0.23 (outward-only glow, discs, area and surroundings damping, a fade
  on every pixel from 150 up, a wide ring for white-hot lamps). It followed edges and contrast, not light: sources were
  picked by the brightest channel (orange stripes counted), the fade removed the red over a lamp's own bloom, and the
  surroundings test held back the brightest lamps.
- Now (halo_build, halo_row): source = luminance 0.75-0.95 (max-pooled to 1/8); all-channel clipped cores count 3x.
  Three blurs (map width / 300, / 100, / 35), each growing as (light gathered)^0.4 (C 0.52 / 0.20 / 0.045), summed,
  1 - exp. Colour amber where the tight part dominates, red further out (tint as 0.59). halo_row: no glow inside blown
  areas (output luminance 205-240, tubes stay white), a screen, and a pull of 0.33 towards the glow colour at the same
  brightness (half that at white): a screen alone over a floodlight's bright bloom went pinkish-white.
- Tried on the way: linear growth (the church windows flooded the top half red); saturating each blur (flat discs
  again); a stronger colour pull 0.5 (the garage brick looked lit by an orange lamp: "pull it back by a third"); the
  colour pull fully off on bright pixels (the floodlight lost its rim).
- Daylight (50D, 15 frames from the card, `samples/run-50d-day`, EV 9.6-14): the first version added ten times 0.59's red
  (sunlit whites and sky are near-white sources too). The whole glow now falls to 0.10 by day and the wide part further,
  steeply from EV 8 to 11 (day^2). Red added (mean / 99th percentile): 0.59 0.1-0.5 / 3-10, 0.60 -1.1-0.6 / 1.5-2.5 on
  the sunlit frames; the overcast garden DSC02105 (EV 9.6) 2.6 / 17.5 (0.59 0.3 / 7.5), a faint warmth on a white cushion.
  Night (EV <= 8) is unaffected by the daylight gate.
- Grain colour (GR_CHROMA 50 -> 25) tried for the campfire's purple wall ("coloured speckle"): at 100% hardly different;
  most of that speckle is the camera's own ISO noise. Kept at 50.
- Byte-identical to the approved prototype on 7 frames (800T and 50D, night and day); Infrared and Aerochrome unchanged;
  parallel == serial pixels; preview, cancel and bad-file tests pass. PC timing 800T 463 -> 505 ms (pow per map cell).

## 0.61: Fuji 400H shadows (test set, outside review)
- The test set (`samples/testset`, 34 of the user's frames by situation, `luts/testset.py`) compared 0.58 and 0.60 for
  every reworked look. Only 400H moved a lot (about +25 levels everywhere: the 0.59 rework). An outside review of that
  sheet kept 0.60's skies (paler, cyan rather than lavender), skin, greens and high-key, but found night shadows tinted
  teal rather than dark (car park, stairs, house, restaurant; the dusk tower) and tungsten skin grey-sallow.
- Cause: the 0.59 teal floor (+21 green, +20 blue at black, p 2). Now `band` (new in assemble.py, after the floor): a
  tint in the lower mids only, none at black, peaking at a quarter of the look's luminance range, gone at white;
  400H's mint goes there (green 7, blue 6), with a near-neutral charcoal floor (12/14/14, p 3: black (8,26,23) ->
  (17,19,17)) and warm_sat 0.90 -> 1.0.
- Five versions: B and C (weaker floors) fixed the teal, C was the reviewer's pick but crushed the stairs' shadows (400H
  shadows go milky, not inky); D and E lift the black. E taken after a full-size check: green tint in the darkest 30%
  of the night frames 0.60 ~15 -> E 1.8-4.2 (D 1.6-4.1), shadow spread unchanged (E 1.1-6.1, D 1.2-6.4), darkest 1%
  ~4 levels above D. Only `fuji400h.lut` changes; daylight frames essentially unchanged.

## 0.62: Ektachrome E100 as slide film (test set, outside reviews)
- E100 had never been tuned (the EmulsionPresets bake at 55%; too few real scans to match). On the test set it read as
  "camera with more contrast and bluer skies": a print-film amount of contrast (+8), skin warmer than the camera's.
- New tweaks in assemble.py: `slide` (a per-channel reversal S-curve between the look's black and white, steepest at
  `slide_pivot` just below mid so shadows fall off sooner; hard toe and shoulder) and `red_pure` (pure reds and
  crimsons only, angle 55-122, skin at 125-140 untouched). E100: slide 0.20, pivot 0.48, a slightly cool toe (4/3/0,
  p 3), reds x1.08, blue as before. Greys: input 32 -> 13-18 (was 19), 223 -> 238 (was 235); black and white unchanged.
- On the way: slide 0.3-0.5 with blue x1.10-1.15 and reds x1.15-1.25 (A, B) went to "Velvia ... electric blue", skin
  clipping and crushing, tungsten scenes dark and red. At full size the reviewer chose the gentlest of three as "the
  safest single profile across every lighting group"; this is that colour with a slightly firmer curve.
- Not in the look: under tungsten E100 should go amber (it is daylight balanced), but the camera's auto white balance has
  already neutralised those scenes. A per-look fixed white balance while shooting is still only an idea (see above).
- Then, from real frames shot with White balance: Film (DSC02292, a domestic lamp at 5300 K): "saturated warm grading
  rather than slide film under tungsten". Greys were neutral per channel; the look raised chroma in every hue by ~25%,
  which multiplies a lamp's cast. Oranges and yellows only back to the camera's (warm_sat 0.78, run before red_pure):
  skin chroma 39 -> 48 -> 38, amber 67 -> 84 -> 66, yellow 80 -> 99 -> 77; reds 105 and sky 77 kept.
- Only `e100.lut` changes.

## 0.62: White balance: Film (opt-in)
- Real film has a fixed balance (a daylight stock goes amber under tungsten, 800T blue in daylight); the app kept the
  camera's auto white balance, which has already neutralised such scenes before the look is applied (outside review of
  E100: "tungsten frames barely change"). Parked since 0.54 as an idea.
- MENU > Controls > White balance: Camera (default) / Film / Film (full). It sets `whitebalance=color-temp` and
  `color-temperture-white-balance` (Sony's spelling; 2500-9900 K on the a7R II and a7, PARAMS.TXT) to the look's kelvin
  while shooting: `wb=<full>:<film>` in app-looks.txt, the 8th field of looks.txt (0 = the camera's). Full: 3200 K for
  800T, 500T, Almost Dark; 5500 K for 50D, 250D, Kodachrome, E100, Ektachrome VS, Provia, Astia, Velvia. Negatives keep
  auto (lab scans are colour-corrected, which auto resembles), and instant, B&W and creative looks.
- Film (the middle step) is centred on the tuning: the looks were tuned on photos where auto had chosen ~3900 K (800T's
  night streets) and ~4900 K (daylight), read from the 34 test-set RAWs (`luts/wbsim.py`). About 65% of the way from
  there to the film's own (3450 K, 5300 K) keeps the tuned look close on average while each scene moves with its own
  light; an outside review suggested 60-70% "as Frontier / Noritsu scans partly corrected the cast". Those kelvin are on
  the estimated scale (camera colour matrix, CCT) until a RAW shot with the setting ties it to the camera's own.
- Simulation (wbsim.py): each RAW decoded with the as-shot multipliers and with those for the target kelvin; the 3x3
  between the two (linear sRGB) applied to the camera JPEG. Auto chose: daylight 4550-5275 K, indoor bulbs 2700-2925 K,
  night lights 2625-4250 K, dusk 5075-6950 K. 800T night at full 3200 K: house R-B +15 -> -2, stairs 0 -> -19 (reviewer:
  "the cool-ambient, warm-practicals split ... exactly what tungsten film does", stairs "at the strong end"); at 3900 K
  +12 and -5. E100 food at 5500 K went red-orange in the simulation (the shift is applied after the camera's saturation
  there; on the camera it comes first): to be checked on a real frame.
- Like sharpness: the user's own mode and temperature are saved first (UserSettings group G_WB, prefs userWb /
  userWbTemp) and put back on close, on open after an abrupt exit, and when the look has no balance or the option is
  turned off. Not changed if it cannot be read first, or the camera has no color-temp mode. Applied with the look's
  sharpness (after the 400 ms settle), on the base settings, and before the shutter if a look change is pending.
- On the a7R II (0.62 debug, DEBUG.TXT): TRACE.TXT "white balance 5300 K: camera has color-temp 5300" on every look
  change; after MENU > Exit the camera's own white balance was back to Auto. Calibration (`samples/wb-cal`): 800T at
  Film 3450 K read 3275 K from its RAW (DSC02290/91), E100 at 5300 K read 5165 K (DSC02292): the estimate runs ~150 K
  below the camera's scale, so the tuning photos' auto values were ~4050 K (night) and ~5050 K (daylight) on it, and
  65% of the way gives 3500 K / 5350 K: within 50 K of 3450 / 5300, kept. E100 under a domestic lamp on the camera came
  out amber-gold with believable skin, not the simulation's red-orange (the camera balances before its own saturation).
- Opt-in for now. Film may become the default once the full sheets are reviewed (and the a7 is checked).

## 0.63: E100's top end, and a white balance diagnostic
- E100 (outside review, after the white balance question was settled: a 2700 K bulb against 5300 K is the light, not
  the look): "on a slide, overexposed areas go towards clear film base ... the deep orange should sit in the midtones
  and then desaturate towards white at the very top". It already rolled off (saturation 0.89 -> 0.42 up the brightest
  channel in DSC02292) but ended cream-yellow (250,237,145). New tweak `white_roll` (assemble.py): above output
  luminance 200, each colour moves towards neutral at its own brightest channel, up to 0.7 at 240 (smoothstep). Now
  (250,245,213), saturation 0.15; the orange mids (brightest channel 220-240) unchanged. Only saturated colours roll
  off (saturation 0.15 -> 0.40): ungated it also took the cream out of a golden-hour sky (DSC00788, 38% of pixels
  moved > 3 levels, (244,241,228) -> (244,243,236)); gated, 1-2% of bright daylight frames move (a crisp's yellow
  highlight goes paler). Only `e100.lut` changes.
- Diagnostic for the lab-scan idea (debug only, DEBUG.TXT): each shutter press logs the camera's white-balance
  parameters to TRACE.TXT at the press and 1.5 s after, to learn whether the camera reports the temperature its auto
  white balance chose. If it does, White balance: Film can shoot at the film's balance and correct each frame by a share
  of that (65% for negative and cine stocks, ~15% for slides, which labs matched rather than corrected); if not, the
  cast is estimated from the photo (`luts/scancorr.py`: plain grey-world reads blue skies as a cast, needs better).
  Target for either: per-frame kelvin 65% (in mired) from the film's balance to the frame's auto value, simulated from
  the RAWs (`white-balance-*-camera-full-lab.jpg`): 800T daylight skin R-B +26 / -22 full / +10 lab, dusk -32 / -135 /
  -70, night unchanged.
- Battery level, bottom right while shooting (the user: the app is full screen, so the camera's own icon is hidden):
  Android's sticky ACTION_BATTERY_CHANGED (level / scale), read every 30 s with the exposure text; amber at 15% and below;
  hidden if the camera reports no level. With DEBUG.TXT each new reading goes to TRACE.TXT. Works on the a7R II
  (64% -> 62% over 90 s of live view).
- The camera keeps colour temperature in 100 K steps (TRACE: 3450 K set, 3400 K reported): the tungsten Film value is now
  3500 K, the calibrated 65% value.
- Camera check (TRACE, White balance: Camera, Auto): the camera reports whitebalance=auto with the stored manual value
  (3600 K) at the shutter and after, not what auto chose: the lab-scan correction has to estimate the cast from the photo.
  And just after opening it ignored the app's 5300 K ("camera has auto 3600" at 2 s, taken 11 s later at a look change):
  applyLookWb now reads back and retries every 0.75 s, up to 8 times (then a report).
  Confirmed with RAWs DSC02303-08 (samples/wb-cal): auto chose 2950-4225 K while the camera reported 3600 K throughout.

## 0.64: White balance: Film from the JPEG's own record (lab scan)
- The camera does not report its auto white balance to the app (TRACE: stored 3600 K while auto chose 2950-4225 K),
  and estimating the cast from the photo (luts/wbest.py: grey pixels on the black-body locus, an exposure prior) was
  only ~39 mired median against the truth. But every a7R II JPEG records it: Sony maker note 0x9408, deciphered (b ->
  i where i^3 mod 249 = b, as ExifTool), uint16 R, G, B at offset 698 = the RAW's as-shot multipliers (34 / 34 test
  frames, exact). So the camera's auto white balance is the lab scanner.
- `FilmBalance.java` (pure Java, PC-tested via luts/FilmBalanceTest.java): reads those levels (a7R II only, checked
  plausible; else the camera's balance is kept), finds what auto chose on the locus through the camera's XYZ matrix
  (DNG ColorMatrix2, the same 150 K scale offset), and the final balance in mired: film K + share x (auto - film).
  The 3x3 (linear sRGB) between the two is folded into a per-photo copy of the look's LUT: ~3 ms on the PC, so no extra
  native work. Conversions (JobQueue, mode saved with the job) and previews (lutFor) use it; LOG.TXT notes auto and final K.
- looks: `wb=<K>:<lab %>`: 800T, 500T, Almost Dark 3200:65; 50D, 250D 5500:65; slides 5500:15 (an outside review:
  slides were matched, not corrected). Film = that share, Film (full) = 0.
- Against the RAW-built lab target (luts/wbsim.py at per-frame kelvin), 800T: warmth within ~2 in every situation
  (daylight skin target +10, app +8; sky -100 / -103; night +1 / +1), mean |difference| 1.4-2.9 levels, dusk 6.
- The camera's white balance is no longer set (0.62-0.63 code removed; a value saved then is still put back once).
  Works on photos taken outside the app too, if they were shot on Auto.

## 0.65: White balance: Film is the default
- Outside review of the 0.64 sheets (Camera / Film / Film (full), 34 frames, 800T, E100, 50D): "the three columns now do
  distinct, sensible things, and the defaults are in the right place"; 50D "right", 800T's lab-scan daylight "looks
  like a real scan of 800T used outdoors", full "a striking look ... worth keeping as an option"; E100 at full size
  (DSC02292): the curtain rolls off to (250,245,212), saturation 0.15, folds kept. The user: "as close to film as we
  can get it".
- Film is the default: saved as "wbMode2" (default 1), so everyone starts on Film once (0.62-0.64's "wbMode" is dropped).
  Only the 11 looks with a balance change, only on the a7R II; the 800T night look holds on average (R-B +3 -> +1).
- README garage example re-rendered with Film: auto had chosen 3150 K, the film is 3200 K: |diff| 1.7 levels.

## 0.66: E100 holds its shadows
- Outside review of the 0.64/0.65 sheets: white balance finished on all three stocks; E100's daylight frames still too
  contrasty (hedge and wall shadows almost pure black, hard patio highlights, deep saturated skies). E100 is punchy but
  holds more shadow detail.
- Two steps on the test set (current / B / C): B (slide 0.13, floor 5, blue 0.88) was hard to see at full size; C taken
  (the user: "don't have to correct too hard"): slide 0.20 -> 0.08, an even floor of 9 (p4), blue_sat 0.80. Grey
  31 -> 24 (was 15), 63 -> 46 (39), 127 and 255 unchanged; a sky blue (89,140,217) -> (79,142,213) (was 61,147,236).
- Only `e100.lut` changes.

## 0.67: the film white balance for colour negatives and instant film
- Test set, Camera / Film / Film (full) for Portra 400, Gold 200, Superia 400 and Polaroid 669 (FilmBalanceTest per-photo
  tables, 5500 K, lab 65% and 15%). Daylight barely moves (auto chose ~4900-5100 K); lamp-lit frames go golden (Portra
  DSC01424: auto 2850 K -> 3416 K); the LED kitchen (auto 5050 K) does not move.
- Outside review: negatives behave like 50D (the reference), Portra and Superia stay distinct under tungsten, Gold the
  warmest in every column; Polaroid is a positive print with no scanner, so with the slides at 0-25%. "The white-balance
  system finished across the whole set."
- `wb=5500:65` for the 14 colour negatives, `wb=5500:15` for Polaroid 669, SX-70 and FP-100C. B&W, the Fuji simulations,
  2383, Eterna and the creative looks keep the camera's. Only `looks.txt` changes (no look table).

## 0.68: Portra's lamp-lit skin peach, not lemon
- Outside review of 0.67: Portra faces under lamps read lemon, not peach; Superia too close to Portra; Gold's yellow right.
- Measured on the indoor warm-skin frames (hue angle on the YCbCr chroma plane, orange skin ~125-140, yellow 171): the
  shift itself is amber (skin 139, no look); Portra's table turns it to 148, Gold's to 145, Superia's leaves it at 141.
- FilmBalance `redPush` (looks.txt field 8, third number, %): the red channel's change ^(1 + p/2), the blue's ^(1 - p/2):
  the cast turns towards amber at about the same strength (a red-only push made it 45% stronger). Scales with the cast:
  daylight frames move < 1 level on average.
- Portra 1.0 went past amber (outside review: white top and the wall in the cat frame pink): 0.6, white top hue
  148 -> 142, cheek 143 -> 140. Superia 0.3 (review: lemon gone, a little greener and cooler than Portra). Gold none.
- `looks.txt` (Portra 160/400/800 `5500:65:60`, Superia 400/1600 `5500:65:30`), FilmBalance, Looks, JobQueue, MainActivity.

## 0.69: Fuji 400H under lamps
- All 14 colour negatives measured on the indoor warm-skin frames (Film against Camera, each at its own setting): skin
  hue after 129-142 for all but Gold (146, accepted as Gold's) and Fuji 400H (148, lemon: the shift turned to 151).
- 400H red push 60 (as Portra): push direction 151 -> 138, skin 148 -> 145, white top 149 -> 141. Outside review: the
  old column "sallow, almost yellow-green" (Fuji's green bias plus the lemon cast); now "pale, clean, slightly pink ...
  400H's portrait look"; whites a touch pink but suit its pastels. Stocks leaning green need more of the push.
- Only `looks.txt` changes (`fuji400h ... 5500:65:60`).

## 0.70: grain per photo, new black and white grain, and the speed ladder
- Outside review of unscaled 800x800 crops (blue sky and a defocused white top, 14 stocks in speed order): colour and
  structure 9/10 (grain almost all luminance, B&W clumped), speed ladder 6/10.
- Measured (high-pass luminance on the sky): the colour speckle seen earlier is the camera's own chroma noise made more
  saturated by vivid looks (Ektar sky 0.89 -> 1.44 with grain on or off), not the grain. On the white top (level
  180-210) colour grain is faded out by design; B&W keeps it.
- Grain seeds were fixed constants: every photo of a size had the same pattern (Delta 3200's bright specks would sit
  in the same place every frame). Now XORed with an FNV-1a hash of the file name: the same photo converts the same
  (checked byte-identical), two names correlate 0.15 (the shared photo content), strength unchanged (4.01 / 4.06).
- Strengths: 800T 50 -> 65 (sky 2.00 -> 2.33; Portra 800 2.21), Superia 1600 60 -> 80 (2.60 -> 3.17; Superia 400
  2.22, Delta 3200 3.94), HP5 45 -> 52 (2.15 -> 2.37; Tri-X 2.19).
- Not changed: 400H (same grain as Portra 400 in the same tone; its pastel sky is brighter, 179 against 143, in the
  highlight fade), 50D / Ektar (err lighter). Open: a per-look highlight fade (faster and pastel stocks keep a faint
  texture in upper mids) and per-look grain size (HP5 softer than Tri-X).
- Second review (speed ladder 6 -> 8/10): B&W grain "wormy" at 100% (HP5, Delta 3200: curls "like short curls of
  thread"; it was there before, the same code since 0.59). Cause: one scale of value noise twice (two grids half a cell
  apart), linear blends (faint diagonal creases), and the clump field multiplying it 0.4-1.6x. New `grain_row_mono`:
  two octaves at different scales (the second 0.6x the cells: coarser), smoothstep blends, clump modulation 620 -> 380,
  weights calibrated back to the approved strength (sky: Tri-X 2.19 -> 2.17, HP5 2.37 -> 2.34, Delta 3.94 -> 3.90).
  A finer second octave (1.7x) removed the strands but read even and noise-like and lost Delta's clumps. Colour grain
  is byte-identical. B&W conversion ~7% slower on the PC harness (Delta x3: 1747 -> 1878 ms).
- 400H 35 -> 45 (second review: "still on the clean side").
- Third review (9/9/8 pending): the smoothstep blend made each cell a small square plateau, "stair-stepped edges ...
  a coarse pixel lattice". Now cubic B-spline over 4 x 4 cells (`bs_oct`, both octaves and the clump field): no
  plateaus, no creases, no grid. The B-spline low-passes (grain twice the size, soft crescents at 700 cells), so cells
  700 -> 1100 and weights recalibrated: sky Tri-X 2.17, HP5 2.34, Delta 3.89 (approved 2.19 / 2.37 / 3.94). B&W
  conversion ~13% slower on the PC (Delta x3 1688 -> 1917 ms); colour byte-identical.
- Per-look colour grain in light tones: `gtop=` in app-looks.txt -> looks.txt field 9 -> `Native.setGrainTop` ->
  `filmlut_set_grain_top`, blending colour_weight towards a soft curve above t 0.45 (0.86 / 0.78 / 0.66 / 0.45 / 0.15
  at 0.45 / 0.55 / 0.65 / 0.80 / 1). 800T gtop 100, grain 65 -> 58 (white top 1.24 -> 1.44, Portra 800 1.48; sky
  2.33 -> 2.40); Superia 1600 gtop 60 (white top 1.32 -> 1.60); 400H gtop 80 (sky 1.30 -> 1.55, Portra 400 1.53).
  Test harness: FILMLUT_GRAINTOP.

## 0.71: no clouds in black and white light areas
- Outside review of 0.70 on full frames: Delta 3200's white letters and a white poster showed "large, soft, cloudy
  mottling ... plasma or cloud noise at a much bigger scale than the grain" (also in 0.69); 800T's dusk sky "slightly
  blotchy and coloured".
- Measured on a flat board in the Delta frame (band-pass std; no grain / 0.70): 12-40 px 1.34 / 3.80, 40-120 px 1.23 /
  2.45. Sources: the slow clump field added directly (GR_COARSE_MONO 45), the clump modulation, the coarser second
  octave (0.6x cells) and a main grain (1100 cells, B-spline) whose energy sat in the 12-40 px band.
- B&W: GR_COARSE_MONO 45 -> 0, clump 380 -> 200, second octave 0.6x -> 1.3x cells (finer), cells 1100 -> 1500,
  weights 385/274 -> 250/178 (sky Delta 3.78, Tri-X 2.12, HP5 2.28; approved 3.94 / 2.19 / 2.37). Board: 12-40 px
  3.80 -> 2.18, 40-120 px 2.45 -> 1.43 (grain's share of the large mottle down ~2/3). Colour byte-identical.
- 800T dusk sky: the fine colour is the camera's (0.98 without grain, 1.01 with); 40-120 px only 0.84 (Delta was
  2.45); a smaller colour clump layer (GR_COARSE 30 -> 10, clump 420 -> 300) moved it to 0.74 only: not changed.
- Second look (review: T "blur-scale" 6.0 -> 4.1 by their measure, asked for one more cut): clump modulation 200 -> 100
  or 0 and moving weight to the finer octave in light tones left the T at 3.54-3.57 (0.70 7.38, no grain 2.84): what
  is left is the letter's own surface and the averaged grain. Not changed; the remaining lever is less Delta grain in
  light tones (a strength choice against the real-scan curve), left for later.

## 0.72: colour grain in the new shape, and Superia 1600
- Colour grain still had the 0.59 shape (one scale twice, linear blends, clump field 0.6-1.4x, slow layer added), the
  ingredients behind the B&W worms, blocks and clouds; it showed as 800T's "patchy colour mottle" in a dusk sky.
- Test shape (`grain_row_colour`): shared grain as B&W (two B-spline octaves, second 1.3x finer, 1900 cells, no slow
  layer, clump 150/1024), each layer's own colour grain B-spline at GR_CW 3/8 of the cells. Calibrated on the sky patch
  to the approved strengths and colour (shared weights 330/235, chroma 32): every colour stock within 2% (50D 1.23,
  Ektar 1.47, E100 1.50, Portra 160 1.16, Gold 1.28, Portra 400 1.55, 400H 1.55, Superia 400 2.23, Portra 800 2.25,
  800T 2.45, Superia 1600 3.20).
- Outside review, blind A (0.71) / B (new) on 800T dusk, Portra 400 lamps, Superia 1600 night, full view and 100%:
  B for all three ("smaller, lower-chroma grain is right across the set"; A's 1600 "coarse, coloured speckle, more like
  a pushed phone image"; Portra "a wash"). Superia 400 vs 1600 in B at 100%: 1600 clearly coarser, no change.
- Old colour path, grain_cell / grain_cell2 and the colour-only defines removed. B&W byte-identical to 0.71. Colour
  conversion ~16% slower on the PC harness (Portra x3 2023 -> 2348 ms).
- Review of Superia 400 vs 1600 in B: "neighbouring speeds rather than two stops apart" (their crop readings 4.0 /
  4.7). On the fire-lit wall the wall's texture and camera noise alone read 3.7-4.0, so grain alone was ~1.4x. New
  per-look grain size (`gsize=`, looks.txt field 10, `Native.setGrainSize`, harness FILMLUT_GRAINSIZE; cells / size,
  colour grain x size^1.5 to keep its share). Superia 1600 grain 80 -> 100, gsize 120: grain alone 1.72x Superia
  400's, colour 1.65x, colour/brightness 0.184 (400: 0.192). Other looks unchanged (size 100: byte-identical).
- Review of 0.72 conversions made on the camera (winter garden, samples/cam072; 41 s Superia 400, 28-35 s Superia
  1600, 36 s Aerochrome, 28 s Gold, 22 s Delta per photo):
  - Aerochrome: a magenta band in the pale sky near the horizon (b 0.98, (b-r)/(b+.04) 0.17-0.28 missed the sky cut
    and counted as IR-bright white). Very bright faint blues now count as sky (smoothstep 0.06-0.16 x b 0.72-0.90):
    pale blue to near-white at the horizon. Pinks 12% less saturated (where red leads).
  - Gold 200 "fairly neutral and cool": its table was neutral in daylight (mid grey R-B -1; the warmth under lamps
    came from the film white balance). bal 7 / 2 / -7: R-B +13. The lavender bare branches are in the camera's JPEG.
  - Superia 1600 punchier than 400 ("backwards"): slide -0.18, sat 0.83, lifted floor: saturation 0.272 (400: 0.338),
    contrast 54.6 (58.2), grey 63 -> 57-69 (was 48-63). Grain kept.
  - Delta 3200 skies clean: gtop now also for B&W (mono_soft_top_weight); Delta 100: a near-white sky 0.79 -> 1.92.
    The garden frames' brightness difference is the camera's exposure (1/640 vs 1/320), not the look.
  - Second look: Superia 1600, Aerochrome sky and Delta skies confirmed fixed. Gold "only partly better", still neutral
    with cool grass: new `hilite` tweak (hi_r/g/b, x^3(1-x), peak at 3/4 of the range), Gold 9 / 6 / -12: light grey
    191 -> (201, 194, 164). Aerochrome pinks: the key (red over green and blue) missed pinks, which carry blue ("-2%, not visible"); now red over green, 28%: grass saturation 0.726 -> 0.633.

## 0.73: Almost Dark, graded
- Brief (the user): Vision3 500T is the ungraded cinema negative, its strength the detail it holds; Almost Dark is what
  it becomes graded for a film: the same detail where there is light, blacker blacks, more punch, high impact. Until
  now it had only had 500T's fixes (0.59) and read as "the camera JPEG, richer": on four night frames its tones sat
  within a few levels of the camera's, mid saturation +25-30%.
- Reference: the user's own edits of an ECN-2 roll (Italy; private, not in the repo). Night frames: 41-67% of the
  frame below 25, median 20-38, lamplit stone saturation 0.38-0.65 and gold (mid R-B +50..+100), blacks ~13-16 and
  neutral (no teal). Lamps: a thin warm rim and a soft amber bloom, gone ~100 px out; not 800T's halo.
- `grade()` in luts/almostdark.py, after the existing steps: low mids down (L - 0.82 x (1-x)^5, most at L ~0.2:
  greys 35 -> 23, 69 -> 56, 105 -> 98, lights unchanged); warm lit surfaces (hue 12-88, clear colours only, not
  near-whites) up to 2.5x chroma, easing for strong colours and never below 40% of the weakest channel (plain
  clipping drew grid steps of 64), then toward gold; deep shadows 60% less colour; whites back toward neutral
  (251, 249, 239) -> (251, 251, 244): the first try's cream read as Portra rather than cinema.
- Halation 25 (was 0): visible as a soft amber bloom on lamps at night, nothing by day (the exposure gate).
- On the winter night frames, film white balance on: below 25 24-46% -> 41-60%, median 28-44 -> 19-31, lamplit
  saturation up to 0.41. Max grid step 20 -> 35 (the chroma gain; shipped looks go
  to 90), no banding seen on lamplit stone at 100%.
- The asset was made by grading the 0.72 asset (out-emulsion / out-original are not on this Mac), so after the
  tweaks' floor. assemble.py now does the same (`grade_built`, after tweaks.txt; almostdark.py writes the look before
  its grade): a full rebuild gives the shipped 0.73 asset byte for byte, and the other 40 looks are unchanged.
- Skin "quite yellow" (the user): the lamplight boost reached skin (hue ~6-34 overlaps lamplit stone ~25-45). Boost
  now from hue 20-38, the shift toward gold only from 30-42, and 70% less on bright tones (daylight skin, L 0.45-0.85).
  Sunlit skin (DSC09071) hue 34.4 -> 30.4 (camera 27.5), saturation 0.39 -> 0.31; lamplit saturation 0.36 -> 0.33.
  Moving the bands further (24 / 34) changed skin by under 0.5 degrees: the rest is the look's base, a matter of taste.
- Outside review of the skin fix: daylight skin "healthy peach", the night set "coherent ... finished". Three points:
  - Sunlit faces "a slightly hot, pink-magenta cast on the cheeks and forehead": from the base (500T and the 0.31
    steps), not the grade: camera skin hue 22-23 in every brightness band, the base 12 / 2 / 338 from mid to brightest
    skin. A last grade step gives pale warm colours in the lights green back toward hue ~20 (L 0.35-0.60 up, saturation
    under 0.25-0.50, red-led): 15.5 / 7.9 / 335 -> 19.9 / 14.6 / 344 (the last band is near-white, saturation 0.05).
    Its ramps are wide against the grid: the first, narrow ones drew steps of 71.
  - A soft white halo from the plush toys onto black tops: the 10% of the glow kept by day (HAL_DAY), on white fur.
    filmlut.c: a mild glow is a night effect, the daylight trace scaled by smooth(30..45) of the strength
    (HAL_MILD_LO / HI): Almost Dark (25) none by day, 50D (50) and 800T (80) byte-identical by day and night.
    Pixels changed by more than 8 on DSC09076: 262k -> 12k.
  - The bird table's sodium light "near-orange", "at the edge of the range": very saturated oranges (saturation
    0.45-0.75, hue from 12) also shift toward gold; warm-lit hue there 32 -> 35, the other night frames within 1.
  - Grid steps back to max 35.
- Second review of v3:
  - "Lilac in the snow highlights": not the grade (bluish snow in, the same out), the glow. Near-white snow (camera
    L 0.75-0.85) counted as a halation source and laid a red-orange veil over the snowfields: brightest snow R-G
    -3.5..-5.7 / B-G +13..+16 with no glow, +0.8..+3.0 / +8..+10 at 25. filmlut.c: a mild glow (below HAL_MILD_HI)
    takes its light only from white-hot sources (clipped in every channel: lamps), m *= dmild + (1 - dmild) km.
    Snow back to cool blue; glow kept on the street lamps (07787, 07789, 07801), none from lamplit walls or snow.
    The preview's cached glow map was always built at 100: now at the look's strength below HAL_MILD_HI, rebuilt
    when that changes (g_ph_bs). 50D and 800T byte-identical (day, night, snow).
  - The toys' bloom by day: gone with the daylight change above (the reviewer saw the earlier set).
  - DSC07805 (about 3 stops under, camera median 5.6) "almost all black": the pull crushed the toe. It now eases
    near the floor (x smooth(0.04..0.17) of L): p90 18 -> 22, sky and roof edges back; grey 2/32 18 (was 15).
    The hedge stays close to black: the look's soft floor (~12, the user's edits 13-16) against the camera's 2.
    Night frames below 25: 44 / 38 / 57 / 21 / 40% (were 50 / 42 / 60 / 25 / 45).
- Third review: the night look "distinctive enough that I'd recognise a set shot with it"; daylight "punchy colour film,
  less of its own character", suggesting cooler shadows and less saturated greens. Greens: strong ones (hue 65-185,
  saturation 0.35-0.70 up) 18% less chroma: sunlit foliage 0.71 -> 0.62 and 0.65 -> 0.57 (camera 0.82 / 0.73);
  night frames change by under 0.05 levels on average. Shadows kept neutral: the user's edits have neutral blacks, and
  the slate-blue night the review liked comes from the film white balance (3200 K), not the grade.
- Grain 35 -> 55, size 115 (the user). At 35 it barely showed against the user's ECN-2 edits: dark-tone residual at
  2400 px 3.5-5.0 in the edits (lab scans add their own), 1.5 at 35, 1.7 at 55 (camera noise alone 1.3). 55 puts it
  level with 800T (58), reading as cinema grain rather than noise; size 115 for the clumpier texture of the scans
  (same residual as 55 at 100: bigger grains, not more).
- Code review of the branch:
  - The white-hot core lift (halo_row, `kc * ks`) ignored the daylight gate: by day Almost Dark lifted clipped skies and
    fur toward white, up to 31%. A mild glow's core lift now follows its glow (night only). High-key daylight frames:
    pixels lifted by more than 4 against no glow 1.5% -> 0.
  - `m *= ...` also reduced the "not on the source cells" mask (`w = g (1 - m)`): snow and walls next to a lamp got the
    glow and its HAL_COL pull. The gate now applies to the glow's light only; m is kept for the mask.
  - Lamps clipped in one channel only (sodium) give no glow below HAL_MILD_HI. Counting them too (brightest channel
    clipped, saturation 0.15-0.35 up) made lamplit walls sources: tungsten interiors glowed over 13-31% of the frame
    (was 0-7%). Left as is; the night set glows as reviewed (amount within 0.02 levels).
  - The chroma boost can take a channel past 1 before the clip (343 of 35,937 entries, at most 6/255): left, too small
    to see in a reviewed look. assemble.py prints the grade's grid step (35).
  - `--grade` removed (it could grade a graded LUT twice); almostdark.py prints its usage when run without arguments;
    `dmild` declared with the block's other variables.
  - 50D and 800T byte-identical on all 34 test-set frames.

## 0.74: Almost Dark, cinematic by day
- "The darkness is a little linear ... digital you see down dark tunnels as grey ... but a dark image doesn't preserve
  enough of the core subject" (the user). 0.73's pull was strongest at camera grey ~48 and still -7 at 96 (faces), while
  grey 16-24 barely moved. Now a toe from the floor to L 0.45 (cubic, slope 0.15 rising to 1) takes the deep shadows
  to black, and 0.73's pull keeps the subject's surroundings dark but eases off from L 0.30 to 0.42; the darker of the
  two. Camera grey 16 / 32 / 48 / 64 / 80 / 96 -> 14 / 23 / 38 / 56 / 79 / 104 (0.73: 18 / 25 / 38 / 56 / 77 / 98).
  The toe alone (subject surroundings lifted, colour drained from the falling shadows) "reduced the pop": chroma now
  falls with the square root of the darkening, and shadow colour is back to 0.73's.
- Portraits "don't look cinematic as such" (the user). Measured on a daylight portrait: forehead camera 225/195/184 ->
  228/213/223 (lavender), background 229/224/216 -> 213/233/250 (cyan): a tungsten film shot by day without the 85
  filter. Three changes:
  - A print's shoulder from L 0.70: white 251 -> 237, camera grey 191 / 223 -> 208 / 226.
  - Bright skin (hue ~0-40, saturation 0.08-0.80, L 0.40-0.60 up) 6% denser, 15% less chroma.
  - Daylight balance: looks.txt white balance takes a fourth value, the film's balance by day (`wb=3200:65:0:5500`,
    Almost Dark only: 800T and 500T going blue by day is part of those films). Looks.filmK() reads the photo's
    exposure (Native.photoEv, the EXIF reading halation already used): 3200 K up to EV 8, 5500 K from 9.5. The test
    set: night, dusk and lit interiors EV -1.8 to 7.8, daylight 9.6 (a shaded portrait) to 15.3, so none in between.
    The portrait: forehead 227/198/177, background 230/223/204.
- Only almostdark.lut and its looks.txt line change; the other 40 looks rebuild byte for byte.

## 0.75: B&W filters
- Controls > B&W filter (the user, after 0.74's daylight 85 filter: "filters is an interesting addition ... black and
  white filters is the obvious one"): None, Yellow 8, Orange 21, Red 25, Green 11. BwFilter.java rebuilds the look's LUT
  (no native change), at conversion (JobQueue, after the film balance; saved with queued jobs as a 7th field) and in
  the preview (MainActivity.lutFor, cached per look + filter).
- How: the look's grey curve and its own R/G/B sensitivity (least-squares fit over its LUT: Tri-X leans blue, as the
  film does) give each colour's light as one number, through the filter's transmission and the filter factor (grey
  unchanged: 146 -> 146 on Tri-X). Two first tries failed: feeding the filtered colour back into the look as a colour
  left a pale sky lighter through red than through orange, and made a clipped red darker through a red filter (no
  channel can rise past the camera's clip). The camera's channels overlap, so colours are taken 2x further from their
  grey first (SEP), or a filter only half acts.
- Tri-X, blue sky (DSC01554) none / yellow / orange / red / green: 152 / 128 / 96 / 65 / 146; skin (DSC00745) 161 / 170 /
  187 / 209 / 150; foliage (DSC00398) 83 / 93 / 92 / 78 / 96. Max grid step 12-29 (Tri-X itself 19).
- Infrared (HIE behind an R72: the user asked for its filters, and about light-blocking ones and one that undoes the
  effect): None is the R72 built in ("None (R72 built in)" in the menu); red 25 / orange / yellow let in 40 / 55 / 70%
  visible light (HIE's: blue and red, little green), less of the effect each: sky 12 -> 21 / 45 / 93, sunlit foliage
  214 -> 188 / 177 / 162. Green does not apply ("not on infrared film"). An infrared-blocking filter would undo it
  entirely: that is the other B&W looks.
- Shooting screen in the filter's colour: the top bar shows a dot (yellow / orange / red / green; drawn as a ShapeDrawable
  in an ImageSpan, as Droid Sans has no filled circle) while a filter changes the look in use, nothing for colour
  looks ("could it be a circle with the colour of the filter? ... the screen is quite text heavy", the user).

## 0.75: less text on screen, readable menus
- The user agreed to three of five suggestions ("readability is important"):
  - Key help: the full three lines for the first 5 app starts (prefs "starts"), then a one-line "Film Drawer 0.75 · OK:
    help" for 2.5 s at start, and none on switching between shooting and photos. OK still shows it all.
  - Top bar: only what differs from the defaults: Grain only if not Auto, size only if not M, base only if not
    Standard (Film mode keeps the frame count). Usually just the look's name.
  - Menus in Droid Sans, not monospace; values at a tab stop (TabStopSpan, after "Move focus point"), Favourites with a
    stop after the box. The fit tries 22 down to 10 for the main menu's height and the widest value any menu shows
    (a look name, "Film (full), camera's for this look", "Orange (21), B&W looks only"): text ~1/3 larger, panel no
    wider. publish/tools/screens.py draws the same (README screenshots).
  - Menus split (the user agreed): MENU has what changes how photos look (Look, Grain, B&W filter, White balance),
    Controls how the camera works (focus, ISO, JPEG size, Base style, dials). Both 10 rows, Controls 11 with Viewfinder;
    the menu fit allows for the tallest.
- Viewfinder (the user: "if we were being quirky, we'd reproduce some kind of viewfinder effect"). Mock-ups of a
  rangefinder frame, an SLR screen with a split prism and a ground glass went to an outside review: keep Clean the
  default (the preview is for judging the look); no vignette or texture (they suggest the photo has them, and blending
  every frame could cost live view frame rate on these bodies); no ornamental prism; bright frame lines only if they
  mark a real crop. Built: Controls > Viewfinder: Clean / Corner marks (FrameMarks.java, a static view over the live
  view, 7% in, arms 3% of the width, white over dark like the focus boxes; shooting only).
- Frame lines 1.4x (the user chose one crop, about 1.4x, after the review: bright lines only if they mark a real crop):
  - Native: filmlut_set_crop(pct). The decoder keeps the centre 1/1.4 (jpeg_crop_scanline, the left edge on an iMCU
    boundary; rows above skipped, below left unread: jpeg_abort_decompress), so the look, grain, glow and encoders see
    a smaller picture. The glow map (built from the whole frame) takes the window (halo_t.win: halo_prepare / halo_row
    map output pixels onto the frame); the preview and thumbnail are cut to it (crop_probe, from a 1.4x larger decode,
    so the preview keeps its 808 px); grain cells / 1.4 (the negative enlarged). Uncropped: the same arithmetic, byte-
    identical to 0.74 (30 files: 5 looks incl. 800T glow, B&W and infrared bloom, Aerochrome; parallel and serial).
  - Cropped (grain 0) = the full-frame conversion's centre, pixel for pixel (mean difference 0.00; 800T, Tri-X,
    Infrared; both paths): 7952x5304 -> 5680x3784 (42.2 -> 21.5 MP, 1.400x). EXIF and the MPF preview kept.
  - App: Viewfinder: Frame lines 1.4x (FrameMarks mode 2: the kept area outlined, the rest dimmed 35%, drawn once);
    shots taken with it queue with crop 140 (Job.crop, saved with the job); conversions from All photos are not cropped.
  - Then 1.2x ("quite a big crop actually, maybe 1.2?", the user): CROP_PCT 120, 42 -> ~29 MP. The engine takes any %.
- "Doesn't really look like a traditional viewfinder?" (the user): mock-ups of an SLR eyepiece (Pentax ME Super: LED
  shutter-speed column, split image and microprism collar) and a Leica M rangefinder; the user chose the Leica. Frame
  lines became Rangefinder 1.2x: no dimming (a rangefinder shows the view at full brightness), the finder window's
  rounded corners (3.5% of the width), thin warm lines (#FFECBE) with the Leica's inward corner ticks, and the exposure
  line as a red LED readout (bold, centred, black). No focusing patch: it could not show a real double image (no live
  pixels or phase data), and the focus box already shows focus.
- Default Viewfinder: Corner marks, not Clean (the user: "if we default to off, most people will never see it"): they change
  nothing in the photo and show the setting exists; Rangefinder (a crop) stays opt-in.
- The red LED readout for every viewfinder, not only the rangefinder (the user: "I like how the red becomes quite stylised,
  could our default borrow something similar? 'dating' the interface is a nice touch"): the exposure line bold, centred, red
  (#FF3424) on black. The top bar stays white.
- Corner marks gained ticks at the thirds (on the marks' frame, 1.6% of the width) and a small centre cross: a thirds
  grid "looks too digital" (the user); ticks, as engraved on old focusing screens, give the thirds with nothing across
  the picture. Mock-ups of a full grid, a square grid and thirds crosses were turned down.
- The filter dot got a thin light rim (FilterDot): plain, a red one in the corner read as a recording light and sat close
  to the red exposure readout (checked with every viewfinder, Film mode and each filter colour).
- The bars in the black bands (top bar, exposure, battery) are 26 px: no font padding, 3 px above and below. At 28 px (4 px
  padding) plus Android's font padding they hung over the picture, a dark sliver under the bar (the user).
- Shutter lag (the user, on the camera with DEBUG.TXT: "a bit of a lag between pressing shutter and taking photo ... may have
  been like this for a while"): the shutter path is unchanged since 0.72, but since 0.63 a card with DEBUG.TXT read all
  the camera's parameters (the white-balance trace) BEFORE takePicture on every shot. Now just after it (posted); the
  trace also notes how long the press took ("shutter: takePicture returned after N ms", and sharpness applied first).
  Cards without DEBUG.TXT never had this.
- Empty conversions (30 Nov, 0.75 on the camera): DSC02346-48 (Almost Dark x2, Tri-X + red) all "came out empty (0 bytes)",
  both tries, into the day's new folder 20261130, which was left with no file and no .TMP; the engine's own stats show
  a full write. Seen before only on the first conversion into a new day folder (DSC02277, 27 Nov; DSC02282, 28 Nov),
  fine on the second try. Since 0.58 the queue deletes a "0 byte" result and converts again: if the size only shows
  late, it deletes good files. Now it looks again (4 x 0.4 s) before that, and logs exists() and the folder's listing.

## 0.76: the readout without a box
- On the camera the live picture reaches under the bottom band this code took to be black: the red readout's solid black
  box hid the bottom of the frame ("our new black bar at the bottom is actually covering part of the image", the user).
  No box now; the red text with a soft dark shadow (setShadowLayer 3, 0, 1). The same explains the Rangefinder lines
  sitting off: the overlays assume the picture centred in 640x480 at 3:2, which the camera does not do. Open.
- Then every bar (top bar, readout, battery: barLabel) floats over the picture with the shadow, no box: the top bar's box
  covered the picture as the readout's did. screens.py draws the picture filling the screen and the bars floating (its
  earlier drawings mixed letterboxed and full pictures: "two still have a bottom bar and another has a new double bar at
  the top", the user). Where the camera puts its 3:2 live picture on the 640x480 screen is still not known: the frame
  marks and Rangefinder lines are placed as if it were centred.
- Settled on the camera: the live picture fills the whole 640x480 screen. The Rangefinder's rounded corners (placed for a
  3:2 picture letterboxed to 427 lines) showed under the top bar, not in the screen's corners (the user). FrameMarks now
  lays out the marks and frame lines on the whole view. Focus.BoxView still maps focus areas onto a letterboxed 3:2
  picture: to check on the camera (a box near the top or bottom edge would sit up to ~27 px off).
- Corrected: the camera draws the live picture from the TOP of the screen (640x427 at 3:2) with a 53 px black strip at the
  bottom only. The user: "a full-width strip" of black at the bottom; with that, every report fits (frame lines low,
  rounded corners under the top bar: all were 27 px low, centred). FrameMarks and Focus.BoxView lay out on the picture
  from y = 0; the red readout and battery sit in the middle of the strip (bottom margin 13). The top bar floats over the
  picture's top edge (shadow, no box).
- Empty conversions, solved: the three photos (DSC02346-48, byte-identical to the card's) convert fully on the PC through
  the same chain (the film balance matches the camera's log to the kelvin: 5050 -> 4192 K etc.), and reconverting them
  on the camera failed again with "folder: 1 files [ALD02346.JPG=0]". The user deleted FILMDRAW61130 on the PC;
  the app made it again and DSC02346 converted. So the folder's entries were damaged, most likely by an install
  (18:13) closing the app while it wrote DSC02346's conversion into that new folder. Lesson: install only when no
  conversion is running.

## 0.77: written to the card straight away
- Every empty or vanished conversion was in a brand-new day folder (27, 28, 30 Nov). The camera's file system keeps
  file and folder changes in memory a while; an interruption then leaves the folder half-written. The engine now
  flushes (fsync): the output's folder and its parent when a conversion starts (the folder was made at queue time),
  the finished file before it is closed (also after the preview is appended), and the folder after the rename.
  Errors ignored; a no-op on the PC test build. The pixels are unchanged. Not proven to be the cause: the user chose to
  ship it rather than first reproduce the loss by switching the camera off right after "Developed".

## 0.78: Send to phone
- Sony's phone app is slow and unpredictable, and only sees DCIM, so it cannot send Film Drawer's photos at all (the user).
  Research on a branch (wifi-research, docs/research/WIFI.md): three probes on the a7R II showed an app can run Wi-Fi
  Direct (getSystemService("wifip2p") = Sony's WifiP2pExtManager; the radio must be switched on first with
  WifiManager; then createGroup makes the camera's own DIRECT- network, which a phone joins).
- WifiShare.java: C1 in the gallery opens Send to phone: the camera's network (name, passphrase, address on screen) and
  a read-only page on port 8080: the converted photos (Photos.allOutputs, newest first), each with its embedded MPF
  preview (from the last 280 KB of the file), tap for the full photo. Files only by their number in that list, only GET.
  Any button (or leaving the app) stops it: server closed, group removed, Wi-Fi Direct off, the radio back as it was.
- On the camera: a full photo in a few seconds; saved from the browser; the camera stayed awake (the same APO/NO
  signal as conversions while the screen is open); restarting works. Two fixes on the way: a group left by an earlier
  run made the next start "busy" (now removed first), and closing a connection with the request unread reset it and the
  browser showed a blank page (now the whole request is read and the socket closed gently).
- New permissions: ACCESS_WIFI_STATE, ACCESS_NETWORK_STATE, CHANGE_WIFI_STATE, INTERNET (local only: the camera's own network).

## 0.79: infrared under stage light, grain in light tones
- New test-set group "saturated colour" (6 frames from the user's card: magenta, violet and blue stage light, orange
  light on a face, autumn foliage, a yellow top) and `luts/satcheck.py`: per look, new clipping, hue shift per colour
  family and chroma kept on strongly coloured pixels. Baseline 0.78: clipping at most 3.5% (Vision 500T); the Fuji
  negatives move greens 47-65 deg towards teal; Portra 400 / 400H turn blue LED light lavender. No change made from it.
- Infrared: the sky term (b - (r+g)/2, darkened 80%) also caught blue / violet / magenta stage light, and party frames
  went 39-89% black. Sky in the 40 frames always has g > r (lowest p1 g-r of any sky frame about -0.04) and d/b <= 0.53;
  LED blue d/b ~0.9, magenta / violet g-r down to -0.6. Now sky *= (1 - smoothstep(0.62, 0.85, d/b)) *
  smoothstep(-0.30, -0.02, g - r), and pure blue keeps 0.70 b as a floor. Party frames 17-31% black; sky, dusk,
  daylight and street-light frames unchanged (no pixel > 8); largest LUT step 47 (0.78: 42; a narrower g-r window gave 81).
  Note: own looks are generated into luts/out-original/ and assemble.py copies them from there: regenerate it too.
- Grain clump size by tone on real scans (14 films): flat for colour negatives, slightly finer in light tones for
  Tri-X / Delta, so one grain texture per look is right. Light tones: real scans keep ~half their shadow grain (same
  clump: grain, not scanner noise), Portra 400 / Gold 200 / UltraMax kept ~30%. gtop 100 / 50 / 100 (outside review
  asked 100 for all; Gold kept at 50 as it matches its scans and an earlier review wanted it fine). Tried and not
  shipped: softening the image under the grain ("the image must not be sharper than the grain"): invisible at 0.6 px,
  costs real detail at 1.0 px.

## 0.80: folders made only when the camera has finished writing
- A fourth empty conversion (1 Dec, V5T02356, 0.79-faces), again the first into a new day folder, again empty on the
  second try. TRACE: shutter 69.2 s, the JPEG seen and the job queued 75.9 s, and add() made the day folder at that
  moment, while the camera may still have been writing (the RAW comes after the JPEG). 0.77's fsync did not cure it.
  Likely cause: the camera's own system and Linux both write the card; a folder made during the camera's write is left
  damaged, and every file written into it comes out empty until it is deleted on a computer (what fixed it before).
- add() no longer makes the folder. Before each job, waitQuiet(): the photo's DCIM folder file count and the sizes of
  the photo and its .ARW unchanged for 2 s (every 0.5 s, at most 30 s); then the folder is made and the photo
  converted. Adds ~2 s per job; LOG.TXT notes longer waits. Not proven yet: watch the next new-day folders.
- Rejected (the user): deleting and remaking a folder that keeps coming out empty ("I don't like a destructive self repair").
- That was not it: on 0.80 the same photo, re-converted from All photos into a folder freshly made after the user deleted
  the old one in Explorer, and with the camera quiet (waited 4.3 s), still came out empty, and so did a new shot. The card
  has 72 GB free (exFAT). The real cause is ours: extras_append() reopens the just-written .TMP to add the preview, reads
  its size with fseek/ftell, and on failure "cuts back" with truncate(path, end). On the camera a file just written in a
  new folder can read as 0 bytes for a moment (noted in 0.75), so end = 0, no segment is found, and the photo was
  truncated to 0. Now the writer records ftell before fclose (g_written); extras_append() leaves the file alone unless it
  reads as exactly that ("preview skipped (file read as X of Y bytes)" in LOG.TXT), and never truncates to 0. Output
  byte-identical on the PC. JobQueue's re-check of a small result 1.6 -> 4 s. waitQuiet() kept (harmless, ~2 s).
- Face detection (test build 0.79-faces, branch faces-test): CameraEx.startFaceDetection(0) -> RuntimeException
  "FaceDetection() failed" on the a7R II; the listener is onFaceDetected(com.sony.scalar.meta.FaceInfo[], CameraEx).
  No faces reached the app. The camera's own AF already uses faces (face-detection-mode=auto). Not shipped; other
  start values untried.

## 0.81: round glows, no glow from bright areas, 800T glow 60
- First outside photographer's set (a reviewer's a7R II, 800T, 17 night and dusk frames, exported through Capture One at
  2560 px): small lamps had soft orange SQUARES round them; dark wires and branches against a bright dusk sky turned
  solid orange; the glow wrapped forecourts and shop fronts in orange fog. Glow strength has no user setting, so this
  was the default 80, on scenes with far more clipped lamps than our UK night set.
- Squares: each glow blur (3-pass box, zero past 3 radii: a square) went through pow(gathered, 0.4), which lifts the
  faint tail up to the square's edge. Now (g_halo_round) the rule is applied at the source: each source cell weighted by
  gathered^(P-1), then blurred again linearly with radius r / sqrt(0.4) (pow of a Gaussian = a wider Gaussian), times
  HAL_ROUND_K 0.82 so the total matches 0.80 on the 800T night frames (02166 4.78 -> 4.75 mean glow; 01667 +15%).
  Shown on a stretched glow-only map: rounded-square -> round.
- Bright areas: a source cell whose wide neighbourhood (r3) is 15-40% near-white or more counts only if white-hot
  (clipped in every channel). A dusk sky or sunlit wall glowed as a whole, and since glow is kept off source cells it
  all landed on the dark things inside: orange wires. Also removed most of a green glow on sunlit stone (DSC01554).
  Night frames' glow on darker pixels unchanged within a few % (02166 10.63 -> 10.63, 00664 11.91 -> 11.33).
- 800T halation default 80 -> 60. Almost Dark (25) and 50D (50) within ~15% of 0.80; looks without glow byte-identical.
- Test harness: FILMLUT_HALROUND=0 (the old glow), FILMLUT_HALAREA=lo,hi.
- Open from the review: flat, hard-edged highlights (laundromat ceiling, pineapple leaves) - ours or his Capture One
  export? - and cyan dusk skies (800T's white balance). Waiting for his camera originals.

## 0.82: coloured lights keep their colour
- Outside review of 0.81 on 10 openly licensed camera night photos (samples/web-night, Wikimedia Commons, private;
  luts/proto-scans/webnight.py): green neon and canopies went cream with orange, blue neon ("STARLITE") pink-white.
  Measured on web-006 green-lit pixels: camera 50,190,141 -> 0.81 164,198,134 (the glow adding ~100 red on top).
- Halation is light that crossed every layer and came back off the base into the red-sensitive layer; green and blue
  light are mostly absorbed on the way. A source now counts as far as it has red: smooth01(0.45, 0.80, R) times the old
  luminance test (g_red_src). White and orange lamps unchanged (our 6 night frames and the white-lit web frames within
  0.1 of glow on darker pixels); STARLITE stays blue (red over blue-lit pixels 161 -> 89), MOTEL red with a red glow.
- No glow on coloured cores either: halo_row's core fade (output luminance 205-240) also takes the brightest channel
  (185-230, g_core_any): a clipped green tube is ~50,214,213 after 800T, luminance 179, and got the full glow on top.
- 800T green_back=0.5 (assemble.py green_back(), tweaks.txt): saturated green INPUTS (Lab hue 105-175, chroma 30-60
  ramp) have their output hue moved half way back to the input's. Neon cores hue 158 -> 193 (aqua) -> 176 (teal-green),
  lit green surfaces 143 -> 164 -> 155; foliage, skin and night frames < 2% of pixels by > 4 levels. Only cs800t.lut changed.
- 100% check of one small lamp (DSC02166): 0.80's glow a soft square, 0.81/0.82 round (glow-only map x4).
- Test harness: FILMLUT_REDSRC=0, FILMLUT_COREANY=0[,lo,hi] give 0.81's behaviour.

## 0.83: orange glow, closer to real 800T in strength
- Measured round lamps (light added in rings at 0.6-1.5 / 1.5-3 / 3-6% of the width, minus the 9-12% ring): real 800T
  (64 scans, 361 lamps) G/R 0.97 / 0.99 / 1.03, red added 76 / 41 / 30; 800T without glow 0.97 / 0.97 / 0.95, 69 / 40 / 21
  (the table alone matches); with 0.82's glow 0.71 / 0.51 / 0.50, 90 / 63 / 41: far redder and ~50% more light.
- Two rounds of options with an outside reviewer: glow colour C (0.50/0.25/0.10/0.15) "right hue", nudged a quarter back
  towards red for a redder edge: g_tint 0.445/0.2625/0.0825/0.1425. 800T glow 60 -> 45. A cap on the summed glow (D/E,
  then a knee) cut lone lamps too (near any bright lamp the glow is already at cluster level). Instead the mid and wide
  glow grow with gathered light as ^0.2 (tight part ^0.4), never above ^0.4's value and equal at 150 map cells: lone
  lamps unchanged (100% crop of a small lamp: 6.40 -> 6.17; car park 98%, house 93% of the glow), forecourt canopies
  91-93%. Also applies to 50D and Almost Dark (same glow colour and cluster rule).
- Test harness: FILMLUT_GLOWTINT=g0,g1,b0,b1, FILMLUT_PWIDE=p,qref, FILMLUT_GLOWKNEE=k,max (off by default).

## 0.84: a lone strip light keeps its halo
- Re-rendering the README garage (DSC02173, now kept in samples/readme with the coast and field originals) showed 0.83
  had taken most of the strip light's halo (red added 3.9; 0.80 8.4): the cluster rule counted one long bright source as
  a cluster. Outside review: "a bug, not a tuning choice"; target about half way, ~6.2.
- Clusters are now counted, not measured: connected groups of CORE cells (white-hot, km > 0.5) are labelled as separate
  sources (blob = each one's light; labelling every source cell joined downlights with their lit ceiling into one).
  The mid and wide weight is multiplied by (gathered / own)^(0.2 - 0.4): one source, any size, x1; N similar sources
  grow as N^0.2. And one large core glows closer to in proportion: above 120 cells, x (own / 120)^(0.55 - 0.4).
  Strength 45 kept (55 lifted every lamp ~25%). Garage 3.9 -> 6.2; vs 0.83: car park 100%, Ouvert 102%, Metro 108%,
  Dotonbori 103%, San Petroleum 116% (its large star sign blooms again), house windows 108%.
- README examples re-rendered with 0.84 (garage) and current looks (coast Tri-X, field 400H; grain now finer than the
  0.60/0.61 renders), Film white balance through FilmBalanceTest on the camera originals.
- Test harness: FILMLUT_CLCOUNT=0 (0.83's size rule) / 2 (label every source cell), FILMLUT_BIG=p,ref.

## 0.85: glow no longer depends on the JPEG size; 50D below 800T
- A reviewer's 35 night originals through 9 stocks (private). Outside review:
  50D halated MORE than 800T over the canopy (measured: the same light as 800T at 45), and 800T's canopy glow was still
  "a bit of a cloud" above the roof, guessed to be the globe sign and the green strip joined into one core.
- They were not joined (the green strip is not clipped in every channel): the globe alone is a core of 1712 map cells.
  The real cause: light was counted in map cells, the map is 1/8 of the photo, so an L-size JPEG (7952 px, the reviewer's
  and 31 of our 40 test frames) has 2.4x the cells of an M (5168): glow (light^0.4) 24-37% stronger at L than at M for
  the same scene, and big cores got a bigger boost. Now counted per M-size cell ((646 / map width)^2): M frames
  byte-identical (README garage: same pixels; only its embedded screen preview changes, which now matches the photo),
  L within 8-12% of M (was 24-37%). The reviewer's 800T set vs real scans (red added, near / far rings): 0.84 53.4 / 34.9,
  0.85 50.3 / 32.6, real 40.8 / 29.5. Canopy cloud above the roof mostly gone at 100%. (Anchoring to L instead, so L
  frames stay as 0.84, was tried and reverted; FILMLUT_REFW=994 in the harness.)
- 50D halation 50 -> 40 (about 70% of 800T's glow; slow, fine-grained stock, same no-remjet mechanism).
- Also found, not changed (look decisions): 50D clips warm whites under tungsten (its table pushes bright tones ~+30,
  then film white balance adds the warmth; Portra rolls off and does not); 500T / Almost Dark pin blue in dusk skies.
- Test harness: FILMLUT_RESNORM=0 (0.84's per-cell light).
- Portra 800 floor 21/13/4 -> 18/14/12 (black (23,16,7) -> (20,17,15)). Outside review: its deepest tones went
  brown-sepia on any mostly-dark frame (night sky over a forecourt, dark desk backgrounds; Portra 400 near-neutral there):
  the 0.59 "warm-brown floor" suited shade in daylight, not night. Dark areas of the reviewer's night frames R-B 15 -> 5; the
  warmth above input ~96 is the look's own and unchanged (grey ramp identical from 96 up). Portraits (daylight and
  indoor warm skin): faces (tones 90-170) blue +2..4 only, shaded skin and hair blue +4..6. Sheets: Film Drawer test
  set/portra800-floor-0.85. `luts/greyramp.py` prints a look's grey ramp.
- Almost Dark (luts/almostdark.py grade), from an outside review of the reviewer's set ("leans olive or lime instead of amber"
  on a sodium-lit crosswalk, a warm shower wall, lit windows) and a colourist's walkthrough the user liked ("cooler and
  greener shadows ... makes the skin tone stand out"):
  - the shift toward gold stops at amber (hue window 26-34 up, 38-46 down; was on to 88);
  - an amber guard: dark-to-mid saturated yellows (hue 42-62, L < ~0.6) turn back toward hue 40 (AMBER 0.7); the
    crosswalk road 48 -> 43 deg (camera 41, 500T 43, Portra 40); bright yellows (a lit sign) keep their hue;
  - the cinema split: teal-green in the low mids of neutral and cool tones only (SPLIT -.014/.004/.012, peak L ~0.15,
    none at black, none on warm colours): grey 40 (27,30,33) -> (24,31,36); skin, lamplight, black and white unchanged.
  Sheets: Film Drawer test set/almostdark-split.

## 0.86: the wheel no longer changes the stock while browsing (Wheel: ISO); Superia 400 closer to real scans
- A tester: "it's randomly changing the film stock at times ... I disabled the back dial to change it but it still
  happens". Controls > Wheel: ISO only covered shooting: in the photo browser the wheel and the front dial still changed
  the look (and so the stock of the next shots), and the camera's own playback scrolls photos with the wheel. Now, with
  Wheel: ISO, the wheel and the front dial scroll photos in the browser too, and looks are on Up/Down; help texts follow.
  Wheel: Looks unchanged. Nothing else changes the look without a button (Film mode resume says so on screen).
- Superia 400 (tweaks.txt): greens no longer turned toward cyan, less green shadows (see below for its highlights).
- Ektachrome 100 and 100VS (the same tester: 100VS "looks more like the real stuff than Ektachrome 100"): real scans
  put blues further toward blue than the average film. A Lab hue turn (assemble.py blue_hue, kept, unused) turned skies
  and sea lavender (it adds red). New tweak blue_deep pulls green out of blues instead (no red added), only in BRIGHT,
  CLEAR blues (saturation from deep_from, 0.42, +0.18; value 0.52 -> 0.65), capped at hue 228. An outside review of a
  first version (no brightness gate, no cap) saw a hazy sky go lavender and a violet cast over a sea frame on 100VS:
  haze, sea, water and blue shadows are now left (measured: haze +0, water +1-1.5, faces in a dark sea +1.4/+2.7 deg),
  clear skies 207-220 -> 223-227. E100 blue_deep 0.55, blue_sat 0.80 -> 0.95; 100VS 0.8, deep_from 0.50 (its own
  boost lifts haze to 0.43). The scan match barely moves (E100 0.19, 100VS 0.58): the scans' blue hue counts every
  blue pixel, haze and water included, which the review wants left alone; judged on clear skies.
  Second review: distant mountains (mid-blue haze, value 0.50) still leaned violet with the value gate at 0.40 ->
  0.55: now within 1 deg of 0.85 (E100 215.4 -> 215.9, 100VS 212.0 -> 213.1), clear skies unchanged. 100VS clear sky at
  100% without grain: no banding (largest row-to-row step 0.78 levels, 0.85 0.69; no outlier steps); colour noise
  1.19 -> 1.06, luminance noise 1.45 -> 1.86 (the grain covers it).
- Superia 400's cooler highlights only on near-neutral tones (hilite hi_neutral=1): the review: "Fuji's blues lean
  cyan, the move towards violet weakens what separates Superia from Kodak"; skies now as 0.85, match 0.42 -> 0.46.
- charac.py caches its measurements (samples/.charac-cache; looks by a hash of their table): a quick check while tuning
  re-measures only changed looks (--only id,id prints just those); --nocache for a clean run before a release.

## 0.87: a steeper halo, closer to real 800T
- A tester: "CineStill 800T may be too subtle now". Against 64 real 800T scans (halocol.py, red added round lamps; rings
  next to the lamp / a little out / far): real 75.8 / 40.8 / 29.5, 0.86 65.0 / 48.8 / 31.5 on the reviewer's 21 frames:
  the ring at the lamp too weak, the haze round it too strong. Tried: strength 55 (75.7 / 55.1 / 35.8: the cloud back),
  the tight stage alone (no headroom next to a lamp: 67 at x1.6), mid up + wide down (outside review: "right direction",
  but large sources got a visible rim, a "bubble": cutting the wide stage cut the glow's long tail; measured as the fade
  per 100 px above a globe sign dipping to 0.40). Real halation keeps its tail (far ring ~3/4 of the near one).
- Now (outside review picked "K" of four): the mid stage x1.6 at 0.6 of its radius, the wide tail kept at 0.9:
  69.6 / 46.8 / 29.0 (total error 12.7, 0.86 20.8); the fade above the globe even (spread of per-100 px ratios 0.074,
  0.86 0.100, the rim version 0.170). N2 (x2.2 / 0.5 / wide 1.0: 69.7 / 46.0 / 29.8) put back 0.86's haze above the
  canopy and on a facade: the wide stage at 1.0 gives exactly 0.86's haze 400-600 px above the globe. Quiet single
  lamps at the light: car park -6%, README garage tube -5%, wall lamp -10%, house windows -11%, fire -18% (its halo
  moves off the faces onto the flames); none "barely there", the review's condition for raising wide to 1.0.
- Test harness: FILMLUT_KSCALE=tight,mid,wide FILMLUT_RMID= FILMLUT_RMID2= (0.86 = KSCALE=1,1,1 RMID=1).
  Sheets: Film Drawer test set/800t-halo-0.87 (round3-*, quiet-*).

## 0.88: strip lights get a tight red-orange rim instead of a haze
- A tester's README garage remark ("the early versions suited the garage") led to checking strips against the 64 real
  800T scans (tubes.py: elongated clipped blobs, colour beside them by distance, side only). 16 clean strips (a tube, a
  ceiling panel, a lit window's edges, sparks): a tight rim hugging the light, white core inside, glow down to 8% of
  its peak by 1.5-3% of the frame width, 3% by 3-6%; added green/red 0.23 next to it (red-orange). Round lamps keep a
  far tail (~40%). 0.87 beside a strip (strip/tubeglow.py: render minus the same render without halation): no rim, a
  haze growing outward (garage tube 5 next to it, 34 at 3-6%), green/red 0.45.
- Causes: the glow faded out on the bright pixels just beside a tube (0.60's fade from luminance 205, 0.82's
  coloured-light rule on the brightest channel), exactly where film draws the rim; and 0.84's big-source boost
  raised all three stages, the wide one too.
- Now, for core blobs above 120 cells, by elongation (second moments, length/width 3..6; globes and signs keep 0.87):
  the boost goes to the tight stage and a faint wide one; the strips' tight light (and their dimmer stretches nearby)
  is the "band"; its share colours the glow red-orange, orange nearest the tube; inside it the glow fades only on
  clipped and coloured pixels, and what it covers is pulled towards its colour; not inside the core's own soft edge
  (core map dilated one cell); scaled for weaker glows by (strength/45)^3. Constants STRIP_* in filmlut.c.
- Outside review, four rounds: I (rim right, salmon-pink: an added glow cannot remove the blue of a near-white
  surround, hence the pull), T (thin tubes orange edge to edge), U (white lift: tubes fatter, rim too bright, 50D like
  800T), V ("V is the one"). Dropped on the way: weighting by how dark the surface is (erased the rim: a tube's
  surround is bright), a lifted white edge, measuring the share against nearby glow only (red blocks), counting a lit
  side face as part of the tube (no visible change).
- Measured: strips green/red next to the light 0.18 (real 0.23); round lamps at the same positions: other night
  frames identical, a reviewer's set +2.8 at the light (towards real), mid/far within 0.6. 50D keeps ~75% of 800T's
  glow with a softer rim; Almost Dark about unchanged. FILMLUT_STRIPS=0 reproduces 0.87 byte for byte. ~6% more time
  for the glow on the PC.
- Known limit: a tube with a lit side face (a reviewer's pineapples frame) gets the rim only on its open side; past the
  face it arrives as amber.
- Sheets: Film Drawer test set/strip-lights (round1-3 and V).

## 0.89: film formats; the look in the photo's description
- MENU > Format (the user): 35mm (3:2), 4:3, 6x4.5, 6x6, 6x7, 6x9, XPan. The conversion is cut to the format's shape,
  centred (inside the 1.2x frame lines' crop if on), long side along the frame's long side. The decoder can only start
  a crop on an iMCU edge (16 px), so the rows are trimmed to the exact width just before they are written (rows_cut):
  6x6 is 5304 x 5304, not 5316; heights stay multiples of 8 (6x9 1.502, XPan within 0.3%). The preview and thumbnail are
  cut the same way. Without a Format the output is byte-identical to 0.88 (checked against a test build of the 0.88
  source, crop 100 and 120, grain on and off).
- 120 formats as from the larger negative (the user chose this over a plain crop): grain cells x (cut long side /
  frame long side) x neg, halation and bloom radii / neg, neg = short side / 24 mm (6x4.5 1.73, 6x6-6x9 2.33). 4:3 and
  XPan are 35 mm film (neg 1). Outside review: "the 6x7 forecourt ... looks like a scan from a Mamiya"; XPan's haze
  matches 35 mm. Same-spot 100% sheets: Film Drawer test set/formats-0.89. Framing stays centred (the viewfinder shows
  it; an automatic shift towards the brightest part would make it wrong); no vignette for now (the user).
- Viewfinder: FrameMarks shades what the format cuts away (translucent; to be checked for live view smoothness on the
  camera); corner marks and rangefinder lines on the format's frame. Clean with a format: the shade only.
- EXIF ImageDescription (IFD0 0x010E) gets the look, B&W filter and format ("Portra 400, 6x7"), written in place: the
  a7R II reserves 32 bytes of spaces there, so nothing in the file moves. Not written if the tag is missing.
- Test harness: FILMLUT_FORMAT=0..6, FILMLUT_DESC="...".

## 0.90: faster conversions (same pixels); finer timings in LOG.TXT
Speed only; the output is byte-identical to 0.89 (90 conversions against a test build of the 0.89 source: 800T, 50D,
Almost Dark, Tri-X and Aerochrome bloom, glow 25-100, Formats, 1.2x crop, strips off).
- The camera's photos have no restart markers (checked: no DRI in an M-size file), so the decode cannot be split
  across cores. On the camera a conversion is bound by the three look/glow/grain/encode threads; all four cores are
  busy most of the time, so the gains are in doing less work, not in more threads.
- Glow map (halo_build), which ran on one core before anything else started:
  - the three stages (tight, mid, wide) run side by side (halo_stage), each on its own map from shared read-only
    inputs;
  - a cell that is no light source gets weight 0 whatever its pow() terms: they are skipped (most cells; on the PC
    the stages' pow() calls were 10x the cost of the blurs);
  - reduced decode: a pixel whose brightest channel is under 190 cannot be a source (HAL_LO is 191.25) or white-hot:
    skipped before any float maths;
  - box_blur's vertical pass goes row by row with a running sum per column: the same operations in the same order
    per cell, read in memory order (falls back to the old loop without memory).
  PC, M-size garage, 800T: map maths 65 -> 20 ms, whole conversion 0.50 -> 0.46 s. The reduced decode (60 ms on the
  PC) is now most of the map. The camera has no NEON and a slow pow(), so the share there should be larger: to be read
  from LOG.TXT.
- LOG.TXT: after "lut+encode busy": [lut, glow, grain, encode] seconds summed over the threads, and "glow map"
  seconds with its reduced decode. PC split of the threads' time: grain 40%, look 23%, encode 20%, glow rows 17%.
- Next, once the camera's numbers are in: grain (five noise layers per pixel for colour), then starting the glow map
  while Java prepares the look (film balance, 2-3.5 s before the conversion starts).
- Grain, looked at and left alone: it is integer-only already, about 35 multiplies per pixel (five B-spline octaves x 4,
  the fine hash, the tone tables). Tried: keeping each octave's four cell rows of noise between a thread's picture rows
  instead of hashing them again per row (about 5 hashes per pixel saved). Byte-identical, but 15% SLOWER on the PC
  (0.42 -> 0.49 s summed): the hash costs no more than reading the kept value back. Not kept (the tried source is not
  in the tree). What is left in grain is the blends themselves; cutting those (colour octaves at half resolution, say)
  changes pixels and would be a look change. Decide from the camera's [grain] figure in LOG.TXT.
- On the camera (four test builds, 3 Dec; logs in samples/perf090, b, c, d). Nothing like the PC:
  - threads' time for an M-size photo: grain 34-48 s of 55-99 s (60%; 40% on the PC), look 9-12, encode 12-19, glow
    rows 9-20; the glow map 9-12 s on one core even after the savings above (reduced decode 5-8 s, maths 3.5-4.5 s).
    The library loaded is the v7 VFP one (BUILD_TAG in the log line).
  - grain benchmark (grain_bench, off by default: g_bench_grain): a row cost 1.5-2.2 us per pixel, its hashes alone
    0.12 and its blends alone 0.3: the five-octave loop compiled to ~300 instructions and ~200 loads and stores per
    pixel. Rewritten as passes (oct_run: per 512 pixels, each octave's column values, then its blends, then one loop
    combining them; the old rows kept as *_ref, FILMLUT has no switch, filmlut_set_grain_ref for tests): 1.0-1.2 us
    per pixel on the camera, the threads' grain 37 -> 27-29 s. Byte-identical (137 conversions against 0.89, colour
    and B&W, sizes, formats, crop, a small image, the serial path). The kept-cell-rows idea was slower there too.
  - JobQueue: the look is prepared (film balance, filter) and the halation map started (Native.glowStart ->
    filmlut_glow_start, taken by glow_take if it is for the same photo, strength and format) while the card is
    watched; nothing is written before the card is quiet, and a change seen while watching throws the prepared work
    away. waitQuiet counts its 2 s by the clock (four readings took 4.2 s: listing the folder takes ~0.35 s).
    Result: card check 4.2-5.9 -> 3.2-3.5 s, a no-glow job 26-33 -> 22.5 s. Glow jobs 35-41 s (38-58 before): the map
    started early takes longer (its decode 7-10 s while the camera is still busy after the shot), so the
    conversion still waits ~7 s for it.
  - Not checked: that the camera's output is byte-identical to the PC's (the PC checks compare PC builds).
- Left: the decode (11-15 s busy, one core) and the threads are now about level for a no-glow photo; encode and look
  are libjpeg and table lookups. Further gains mean changing pixels (grain layers at lower resolution, a faster DCT).

## 0.91: the card check back to its proven length
- 0.90's waitQuiet counted "unchanged for 2 s" by the clock. 0.80's version, the one that has run without an empty
  conversion since, took four equal readings 0.5 s apart, and as listing the photo folder takes ~0.35 s on the camera
  that was ~3.4 s of quiet. 0.90 shortened the proven window and its notes called the rule unchanged (it was published
  on "push" before the planned new-day-folder session; the developer should have flagged that first).
- Now: four equal readings after the first AND at least 3.5 s since the files last changed (QUIET_MS), so never less
  than 0.80 in either. The look is still prepared and the halation map started during the wait, so most of 0.90's gain
  stays: the card check costs about what it did in 0.89, the preparation after it is gone. Pixels unchanged.

## 0.92: choosing a look is a step of its own (OK)
- A tester: "when I press the ISO button, the film switching interface comes up", with Wheel set to ISO. On the a7R II
  the ISO button is the control wheel's right press, which the app read as Right: next look group, with the look card.
  Up/Down (Up is DISP) and the wheel (Wheel: Looks) also changed the look at any time while shooting.
- Now (the user's choice, two steps): OK opens the choice and keeps the card up; Up/Down/Wheel change the look,
  Left/Right the group; OK, half-press (or any other control) ends it, as does PICK_MS (8 s) without a change. Outside
  it, while shooting, Up/Down/Left/Right do nothing to the look (Right notes where ISO is; Up/Down note "OK: choose a
  look") and the wheel is ISO or nothing: Controls > Wheel is now "Off" / "ISO" (pref value 0 was "Looks"). MENU > Look
  still works. Help moved off OK: MENU > Controls > What buttons do, and the automatic help on the first starts.
- Browsing photos is unchanged (looks there are for converting, and 0.86 already keeps the wheel off them with ISO).
- Pixels unchanged (Java only).

## 0.93: more looks against real scans and the makers' datasheets; Agfa Ultra 100; a line of character on the look card
- Reference scans (openly licensed, Flickr-hosted via Openverse, private; `luts/proto-scans/stockdl6.py`) topped up or
  fetched for 30 stocks, each folder sorted by eye (`refsheet.py` sheets; `skip.txt`, `_sorted.txt`, `_sortnotes.md`):
  digital fakes, presets, other films, wrong process, pre-2018 "E100" (old Ektachrome), double exposures, borders out.
- Checks: `charac.py` (colour, each film against the average film), the new `bwcharac.py` (black and white tone: black,
  percentiles, contrast, local contrast, deep black, paper white), `nightcharac.py` (night scans only; too few so far),
  `tune5.py` (held-out check of tweaks.txt lines, optionally from another look's base: `<ref>@<base>`). Print and slide
  film tone against Kodak/Fuji datasheet curves (2383; E100, E100VS, Kodachrome 64, Velvia 50, Provia 100F, Astia 100F),
  digitised from the PDFs' plots. Every change below went through outside review of 100% crops where it could be seen.
- Colour (tweaks.txt; aerochrome.py): Portra 400 and 160's yellows calmer (x0.8 on yellows only: real 28.8 / 26.8, ours
  37.7 / 35.4 -> 34.1 / 32.7; skin, greens and greys unchanged; held-out picked 14/16 and 16/16); Vision3 250D, Reala 100, Agfa Vista 200 and Lomo Metropolis less saturated
  (Metropolis' blues toward cyan; Vista's warm reds partly restored after review, 250D taken lower to keep it calmer than
  Vista, as the real films are); Kodak 2383 a deep neutral black (was lifted, teal); Kodachrome 64 more contrast (1.07 ->
  1.20) and deeper shadows; E100's black neutral (9, 9, 12 -> 9, 9, 10); Delta 3200's highlights duller (a roll-off);
  FP-100C cooler and cleaner with its yellows kept (khaki in the first pass); Classic Chrome's skies and water toward
  cyan (blue hue 217 -> 207, real 205; 79 camera JPEGs, 33 photographers, held-out 16/16); Reala's violets back toward
  the camera's hue (`violet_keep`: 311 -> 300); Acros lighter in the lower and middle tones with a slightly deeper black
  (mid grey 113 -> 145; tone match to real Acros 0.14 -> 0.88); Aerochrome's foliage now leans magenta-pink over red
  (real 1.30 : 1, ours 0.33 in 0.92; 34 scans, 10 photographers, Ektachrome Infrared E-4 frames left out). Greys stay
  neutral in all of them (the rule: a tint that only fixes a film's average colour is not taken, as scanners tint too).
- Saturated light (`edge_light`, every colour look except Infrared and Aerochrome): most looks darken saturated blue to
  magenta, which squeezed LED stage and club light (camera saturation ~0.9) into a flat dark band. Half of the darkening is
  given back, measured as true luminance in linear light, ramping in over HSV saturation 0.30-0.60, hues 220-310 with
  30-degree edges. On continuous hue x saturation sweeps lightness now only falls with saturation (no ridges; a first,
  brightest-channel version lifted violets past their neighbours, and a luma version left a hot-pink bump at hue ~300) and
  Vista's dark blues no longer collapse to one navy. Daylight scan scores move under 0.006.
- Grain: black and white by the real/ours ratio across looks plus Kodak/Fuji RMS granularity and 100% crops: HP5 52 -> 70
  (light tones 50), T-Max 30 -> 25, Acros 25 -> 21. Vision3 500T 35 -> 48 (light tones 50): CineStill 800T is the same
  emulsion rated 2/3 stop faster, and 500T was 0.58x our 800T (now 0.82x). Small steps where colour scans could be
  measured: Fujicolor C200 35 -> 42, Vista 35 -> 40, FP-100C 30 -> 26, Metropolis 45 -> 38. Most colour stocks had too
  few large scans to measure grain on; their grain stays as reviewed in 0.70.
- New look: Agfa Ultra 100 (Fuji & Agfa negative; 58 scans, 21 photographers): no film we had was near it (nearest 1.60
  against a median of 0.80 between existing films). Built on Velvia 50's curve, then warmer, purer reds (held-out 0.433 ->
  0.395, 15/16). Not added: Konica Centuria (0.63 from Ektar), Pro 800Z (0.95 from Portra 800), Plus-X (needs its
  datasheet), Portra 400VC, Portra 160NC, Natura 1600, Neopan 1600.
- Film skies: lab-scanned colour negatives put skies ~10 degrees nearer cyan than the camera's JPEG (real HSV hue
  200-208, ours 212-218, camera 219), while slide films match the camera (real 213-217, ours within 4): the control that
  rules out scene mix. `blue_hue` toward each film's measured sky: full turns where held-out agrees (Portra 160 -13,
  Ektar -10, CineStill 50D -9, ColorPlus -12, Pro 160NS -14; 15-16/16), half turns where held-out is neutral and the
  all-scan score improves (Portra 800 -6, UltraMax -6, Portra 400 -5, Vista -5). Not 250D (3/16), 800T/500T (night
  scans), Kodachrome (scan casts). Greys and smoothness unchanged; checked on the test set's skies (no lavender, no teal).
  Outside review: Portra and 50D spot on, Ektar's deepest skies "toward turquoise". Measured: Ektar's skies overall
  still sit slightly bluer than its scans, but on a very deep sky a turn toward cyan at fixed Lab chroma lifts saturation
  fast (church frame: HSV 199 at saturation 0.99; real Ektar's deepest skies 206). New `blue_hue_hi`: full turn up to
  Lab chroma 20, easing to that share by 40. Ektar 0.2: that sky 204 / 0.82, ordinary skies and held-out score unchanged,
  no hue folds, no greenish seams on blue-to-white ramps, no saturated blues pushed under hue 195.
- Headline stocks re-checked on the current builds: Ektar, Superia 400, Fuji 400H and CineStill 800T dialled in (no
  candidate beats them held-out). Gold 200 reads far more saturated than its scans, but most of that is its warm cast,
  which labs neutralise (not chased). Skies: most looks sit ~10 degrees nearer ultramarine than real scans (Gold and 400H
  do not): see film skies above.
- Checked and kept: Provia, Velvia (cooler in scans, but only a grey tint closes it), Ektachrome E100VS, Astia, Superia
  1600, Vision3 500T's colour (its scans are mostly night: scene, not film), Eterna (13 frames from 3 photographers; its
  contrast is the lowest of the cinema looks, as it should be), Infrared, Tri-X, Pan F.
- Look card: one line of character under the look's name while choosing (`luts/helpers.txt`, looks.txt field 11;
  `Looks.helper`), e.g. "Warm skin, soft contrast".
- Engine unchanged (native code identical to 0.92). Regression pass (all 42 looks x the 54-frame test set at 1/8): no
  failed or blank conversions; looks whose LUT and settings are unchanged convert byte-identically to 0.92; no look's
  grey tint grew or tone reversed. Grid-step flags on Classic Chrome and Metropolis were encoded-red near 0 (perceptual
  stretch as 0.92 for Classic Chrome; Metropolis within the range of shipping looks; no ridges on sweeps).

## 0.94: lamp edges: every light glows (800T, 50D, Almost Dark)

The user's kitchen frame: three downlights with 800T's glow and one, shining into the lens, left cyan-white ("leaving out
lights unearths that it's just an effect").

- Cause: a lamp with a wide lens bloom is near-white in the look's output right round the core, and the glow fades on
  bright output pixels (HAL_CORE_LO) and on any pixel with a bright channel (the coloured-light rule, 0.82). The glow's
  strength was the same as the other lamps' (0.39 of full at 100 px against 0.40), but it landed beyond the bloom, and
  a screen blend cannot warm a near-white, bluish bloom.
- Real 800T (22 night scans with blown lights; the zone beside each light against the same frame's surroundings
  further out, R-B, `lampedge.py` idea): mid-tones +31 warmer, near-white about neutral (+2). 0.93: -11 (cooler beside
  the light than away from it), now +5. Small isolated lamps (the 0.87 ring check) unchanged: 85.4 / 66.4 / 38.3 ->
  84.7 / 64.1 / 38.6.
- The rule (`g_lamp_*` in filmlut.c): round lamps get the strip-light rule of 0.88 (the glow fades only on what is
  clipped in the PHOTO or saturated, and pulls what it covers towards its colour) at 0.6 of the glow, weighted by
  nearness to a white-hot core (the core map blurred by 2% of the map width, `halo_t.kn`). Tried and dropped: nearness
  by the soft source map (it also holds bright walls and windows: a lit doorway went cream, lit pavement peach), the
  rule everywhere (same), strength 1.0 (lamps plainly orange), 0.33 without the photo-clip fade (too faint to notice).
- Guards, each from a frame that failed:
  - blown areas are not lamps: where white-hot cells cover 10-30% of the neighbourhood within 8% of the width the rule
    is off (brickwork against a blown sky went orange);
  - coloured surfaces: the rule fades out as the pixel's own saturation goes 0.20-0.45 (a green sign face beside its
    white rim went olive, hue 90 -> 75; blue and violet stage light never moved);
  - pockets inside a light: a lit sign is one clipped blob with unclipped pockets and gaps between its letters; each
    counted as "beside a lamp" and the sign face went blotchy orange (a tester's forecourt). The core map is closed
    (grown, then shrunk, by 2.5% of the width; a monotonic-queue max / min filter, one pass per line) and what fills
    in gets no rule; the light's outer edge keeps it.
- Checked: the 54-frame test set, 31 night frames, 7 Commons frames fetched for the scenarios (green pharmacy crosses,
  neon, dark rooms with bright windows; no camera data, so treated as night), the tester's originals at L size, 50D and
  Almost Dark on 8 frames each. 62 of 85 frames change in under 0.05% of pixels; the most is a lit sign with a canopy
  lamp, 0.7%. `FILMLUT_LAMPRIM=0` in the test harness is 0.93 byte for byte; looks without a glow are unchanged.
- Cost: about 6% of a conversion on the PC for a 24 MP frame (568 -> 604 ms), 13% at 42 MP; not yet timed on the camera.
  A first version (a plain 2r+1 window, a pow() per glow pixel) cost several times that; the faster one is byte-identical.
- Open: on real film the near-white zone beside a light stays neutral and the warmth sits in the mid-tones; ours also
  warms a pale surface next to a bright sign (a soft rim on a white canopy panel). Lower the strength if that reads orange.
- Also seen (0.92, same file code): the first conversion into a new day folder read its own file back as 0 bytes and
  skipped the large built-in preview ("preview skipped" in LOG.TXT); the photo itself was complete. Not changed here.

## 0.95: new icon: film rolls in a drawer

The icon is now four film rolls standing in an open drawer, the coral one lifted as if being picked (the user chose it from
four concepts, then from four refinements). `icon/make-icon.py` draws it on a 240 grid at 4x and saves the 96x96 launcher
icon and the 240x240 `docs/icon.png`. Photos and looks are unchanged from 0.94 (same native code and LUTs).

## 0.96: browsing shows the originals; the look only when asked

Browsing All photos used to draw the current look on every photo as it came up (decode, LUT, glow map; grain left
out). Old traces: about 0.5-0.65 s a photo on the a7R II when idle, up to 5-6 s for some, and 4-11 s on the a7 while
converting. The user: browsing is scrolling the originals by design, and developing a frame should not be frictionless.
Now moving to a photo shows the original (its embedded preview, no look), or the converted file if it is already done in
the current look. Changing the look (wheel, menu, white balance, B&W filter) or Trash (original / look) draws the look:
the original goes up at once with "Developing...", then the look replaces it. The look card and the quick review after
a shot are unchanged. Not measured on the camera yet (create FILMDRAW/DEBUG.TXT for render times in TRACE.TXT).

Portra skin (0.96): the user found Portra 400 skin leaning slightly yellow. The Portras turned skin 4 degrees towards
yellow (skin_shift, from the 0.59 review's "pink-magenta in the cheeks"). Held-out against real scans (tune5.py, 16
splits by photographer), less turn wins on all three: skin_shift 0 picked 13/16 (400), 16/16 (160), 15/16 (800); all-data
score 400 0.294 -> 0.283, 160 0.439 -> 0.411, 800 0.368 -> 0.360. A warm_sat boost on top scored worse. Shipped at 1 (a
hint of the review's fix kept) on Portra 160, 400 and 800; every other look byte-identical. charac.py character match for
Portra 400 r +0.24 -> +0.27..0.35 (mid tones redder, as the real film). Indoors, White balance: Film keeps 65% of a warm
light's cast by design (a daylight film under lamps), which reads more yellow than the camera's own balance.
Checked after an outside review (swatches, Lab, turn 4 -> 1): deeper skin (Monk 7-8, deep browns) 3-5 degrees less
yellow, chroma unchanged, still warmer than the camera (not ashy or pink); flushed and ruddy skin still less red and
less saturated than the camera's (no beetroot); tungsten-lit and blue-shade skin move the same way; beige walls,
olive-grey and taupe dE <= 0.1; wood (skin hue) dE 1.1-1.6. The bald-head frame's background moved dE 0.9 (median).
Second review: light-to-medium skin (Monk 3-6) "ashy", both turns. Portra 400 does take chroma out there (Monk 6 Lab C
27.9 -> 23.5, Monk 5 23.4 -> 14.7). Tried a narrow skin_sat (skin hues, luma 0.4-0.95, chroma 0.045-0.2, so neutrals and
oranges untouched) at 1.15 / 1.3 / 1.45: held-out 0/16 on all three Portras, every step further from the real scans
(real Portra keeps skin and yellows less saturated than ours already). Not shipped; assemble.py unchanged. The
bald-head frame's background is a warm brown wall (Lab hue ~70, C ~18: skin hue, as Monk 7-8), so the turn moves it:
turn 4 put it 7 degrees yellower than the camera, turn 1 4 degrees.

## 0.97: C3 zooms the browse view

The user's idea; C3's scan code (588) found by the user on the camera. In browse (all photos and converted), C3
zooms in on the centre: the photo is decoded at 1616x1080 (the camera's embedded preview; converted files have none, so a
1/4-scale decode), put through the look as the normal view would show it (LUT, glow; no grain, as before), kept whole,
and a 640x427 window of it shown: about 2.5x. The arrows move the window by an eighth of the photo (Up/Down no longer
change the look and Left/Right no longer the photo while zoomed); the wheel still changes the look, in the zoomed view.
Changing photo, Fn, PLAY or leaving browse zooms out. Portrait photos: the window is worked out on the upright photo and
mapped back to the stored orientation. Not 100%: a full-size crop would need the whole JPEG decoded (seconds).

Shoot mode, C3 (the user's choice of press / hold): a press cycles the focus modes (as MENU > Controls > Focus); held
about half a second it steps the camera's own live view magnifier: off -> level 100 -> 200 -> off (a7R II about 5.9x and
11.7x; the factor comes from the camera's PreviewMagnificationListener). The arrows move the magnified area (position
-1000..1000 from the centre, steps of 500/factor, limited to 1000 - 1000/factor, as LegacyLenses does). The API
(CameraEx.setPreviewMagnification / stopPreviewMagnification, in OpenMemories-Framework's stubs) is used by other
PlayMemories apps (LegacyLenses, AstroILCE); not yet tried in this app on the camera. The magnifier is switched off when
choosing a look, opening the menu, changing focus mode with C3 and when the camera is closed.
Focus ring (655, found by the user): with DEBUG.TXT it showed as an unknown control while focusing; now known. In MF and
DMF, turning it opens the magnifier at the first step, as the camera's own MF Assist (the user: the camera's screen does,
the app did not); it closes 2 s after the ring stops. A magnifier opened with C3 stays until C3 closes it.

## 0.98: Almost Dark stone at dusk, Pro 160NS against real scans

An outside review of a dusk-and-daylight set (little artificial light, so colour and tone rather than halation).
- Almost Dark: "the violet has spread into the stonework and the spoil heap ... keep the lavender in the sky, pull the
  magenta out of the midtones". Measured on the engine house: the look adds no magenta (Lab a* unchanged) but blue (b*
  -9.7 -> -13.8; chroma 10.9 -> 14.7), on stone the camera already records a little violet at dusk. The fixed Vision3
  500T keeps that stone at the camera's colour (10.6); Almost Dark's own steps (darkening that keeps chroma, the 0.85
  low-mid split) add the rest. 500T's 0.59 fixes (warm_sat, blue_sat) are not inherited on purpose: they make it worse
  (18.9). New violet guard in almostdark.py (VIOLET 1.0): pale-to-moderate blue-violets (hue ~240-320), dark to mid
  tones, lose their colour before the split, judged on the CAMERA's saturation (the LUT's input grid, passed to grade()):
  a dusk cast comes in at 0.18-0.30, real purples (a painted wall, fabric) at 0.28-0.56 and keep theirs (a first version
  judged after the grade and greyed a blue-hour wall). Wall 16.6 -> 13.0, spoil 10.4 -> 5.1; purples, skies, night
  blues, skin and lamplit stone unchanged; test set: 8 of 54 frames untouched, the most a blue-hour wall going bluer.
- Kodachrome 64 ("muted, cool-neutral, reads like Classic Chrome; needs warmth, density, contrast"): not changed. Kodak
  E-55 (2009): layers neutral through the mids, the deepest shadows slightly cool, "reproduces subtle color naturally";
  41 real scans: cooler and calmer than ours (mid R-G 1.5 vs 17, saturation 22.5 vs 27). 100% strength (from 75) lost
  every held-out split (current picked 15/16) and dulled greens; contrast was already fitted to E-55 in 0.93. Against
  Classic Chrome on the same photos it is warmer (mid R-G 17 vs 5), more saturated (27 vs 20) and darker in the shadows.
- Pro 160NS ("the foreground grass has gone dark and teal ... 160NS keeps foliage lighter and minty"): 63 real scans
  agreed in part: the airy lift too high and blue (blacks +16.8 against the average film, real +1.9; shadow B-G +5.4,
  real -2.1), skies not cyan enough (blue hue -0.8 vs -10), greens too teal and muted (23.9 vs 29.3). Floor 14/16/19 ->
  7/7/5 (still lifted: charcoal, as three reviews asked), bal_b 4 -> 1, blue_hue -14 -> -24, green_hue 18 -> 14,
  green_sat 0.62 -> 0.80. Held-out better in 16/16 (0.520 -> 0.435; all data 0.437 -> 0.343); character r 0.50 -> 0.72.
  The grass stays dark where the camera's frame is backlit and dark: a lift would need the upper-mid tweak (mid), which
  leaves it alone, and the scans' mid-tones are already in range. Test set: deeper neutral blacks, skin unchanged.
- Velvia 50 ("restrained ... could pass for Ektar; greens almost electric, denser shadows"): not changed. Its blues and
  greens already sit at real Velvia's (38 vs 40, 40.7 vs 40.0); on the same photos it is far more saturated than Ektar
  (35 vs 25.5, greens 41 vs 30.5). Stronger blues/greens: better in 7/16 held-out (noise). Real scans are cooler and
  darker in the highlights, but the cool cast only closes with a grey tint (the 0.93 rule: not taken) and the tone was
  fitted to Fuji's datasheet in 0.93 (dark Velvia scans also reflect underexposure, as it was shot).
- Grain on the walk's in-camera frames (100% sky crops): B&W right (Delta 3200 > HP5 > Tri-X); colour negatives nearly
  clean in pale skies (Portra 400 +0.5, 500T +0.8): the light-tone side finding of 2026-12-01 again; not acted on.

## 0.99: light-tone grain for every look, from real scans

- The walk's pale skies (above), measured by tone shape rather than level: the aim is a great scan, so the level stays
  under real scans (scans exaggerate grain) and only the share of grain kept in light (140-200) and pale (200-240) tones
  against the mids is compared. Real scans: total residual in the flattest 16 px patches at 1024 px; ours: added grain
  (with minus without) on the own test frames, at grain 100 so low-grain looks measure cleanly (strength does not change
  the shape), for gtop 0 / 50 / 100.
- At the old settings most colour looks with the default fade kept 20-50% of the scans' light-tone share; looks with
  gtop 80-100 were at 65-120%. Slides (Velvia, Provia) and Ektar already matched with gtop 0.
- gtop set for ~0.9 of the scans' light share, lower where the pale share would pass ~1.2 of the scans' (Reala, Superia
  400, Vista, Astia, Polaroid 669): Portra 160 90, Portra 800 85, ColorPlus 100, 500T 60, 250D 70, 50D 20, Eterna 65
  (13 scans), 400H 80 -> 100, Pro 160NS 100, Reala 40, Superia 400 80, C200 100, Vista 80, Agfa Ultra 100, Kodachrome 45,
  E100 30, 100VS 55, Astia 95, Polaroid 669 85, FP-100C 100, Metropolis 100, Aerochrome 45.
- Without scans of film: Classic Chrome as Kodachrome (45), Classic Negative as Superia 400 (80), Almost Dark as 500T (60).
- Gold 200 50 -> 70 (the user; an earlier review had wanted it fine). Rechecked: real light / pale share 0.53 / 0.29
  (resampled 90%: 0.43-0.70 / 0.22-0.35); at default grain 35, 85 gave 0.52 / 0.30 (at the scans), 70 0.48 / 0.28;
  added grain in light tones 0.38 -> 0.45, mids unchanged. Kept: Portra 400, UltraMax, 800T (100),
  Superia 1600 (60). Black and white not changed: right in light tones; HP5 and Delta 3200 keep ~1.8x the scans' pale share,
  from reviews asking for texture in bright skies.
- Walk frame DSC02454, 100% sky: 500T high-pass 0.67 -> 0.71 (gtop 50 -> 65 during testing), Pro 160NS 0.62 -> 0.66.
  LUTs byte-identical; only looks.txt field 9 changes. Scripts: scratch gtopm.py, allgtop.py, allgtop2.py.

## 1.00: grain checked against the makers' grain figures and real scans; clumped grain; leaner zoom

- Lab grain figures, no scanner involved: Fujifilm Professional Data Guide (AF3-207U) diffuse RMS granularity, Kodak
  E-4000 (E100 RMS 8) and E-55 (Kodachrome 10), Kodak Print Grain Index (E-4040 Portra 160 28 / 400 37 / 800 48,
  E-7022 Gold 200 44, Ektar <25; UltraMax 46 from secondary sources). Ours: added mid-tone grain at 1024 px, flat
  patches, measured at grain 100 and scaled to each look's default (linear; the low-level readings were too noisy).
- Slides were in reverse order (Astia 0.58 grainiest, Velvia 0.39 finest; published Astia 7, Provia 8, E100 8,
  Velvia 50 8, Kodachrome 10). Set proportional to RMS at the same average: Astia 20 -> 14, Provia 20 -> 19,
  E100 15 -> 17, Velvia 15 -> 18, Kodachrome 20 kept. 100VS left (no maker figure found).
- Kodak negatives: order right except Gold 200 (PGI 44, ours 1.07) sitting under Portra 400 (PGI 37, ours 1.15);
  UltraMax a little low, Portra 800 a little high. Gold 200 35 -> 42: its real scans agree (mid-tone grain 1.12x
  Portra 400's, 51 vs 76 scans), so two independent sources; ours 0.91x -> 1.10x, just short of the scans. UltraMax not
  changed (PGI from a secondary source puts it right; scans say heavier). Portra 800 not changed: PGI and scans both put
  it ~1.3x Portra 400 against ours 1.8x, but it anchors the 0.70 review's 800T and Superia 1600 strengths.
- Fuji negatives: RMS 3-4 for Pro 160NS, Reala, 400H and Superia 400 alike (7 for Superia 1600). RMS at density 1.0
  does not show print graininess between speeds (why Kodak moved to PGI), so not used to flatten the 400s; Superia
  1600 / 400 is 1.75 published, 1.96 ours, and Reala sits just above Pro 160NS (0.72 / 0.63) as published (4 / 3).
- The grain's character against real scans (flattest 16 px patches at 1024 px; colour only against scans saved 4:4:4;
  ours at grain 100 so the camera's own noise doesn't dominate). Matching: skew by tone, which layer is grainiest, colour
  share in mid-tones, colour clump size at one pixel. Not matching: real grain gathers in patches (excess kurtosis
  0.4-0.6 in every stock, colour and B&W; ours 0.12) and its colour mottle spreads wider (correlation two pixels out 0.30,
  ours 0.12). The extra colour in our light tones is the camera's own noise (there with grain off), not the grain.
- Engine: clumping GR_CLUMP_CBS 150 -> 1000, GR_CLUMP2_MONO 200 -> 1050 (kurtosis 0.12 -> 0.34, just short of the scans);
  colour cells GR_CW 3 -> 2 (two pixels out 0.31). Strength +1% (colour and B&W), so no look's grain setting changes;
  same cost (constants only). A stronger tail (GR_TAIL) reached the same kurtosis but made the grain 10-20% heavier.
  Outside review of 100% sky crops (Portra 400, 800T, Superia 1600, HP5): strength within 3%, colour speckle 4-8% lower,
  clumps more defined, "reads more like silver or dye grain and less like softened noise"; asked for a night check.
  Night shadows (14 night / dusk / tungsten test frames, flat dark patches at 100%; 800T, Portra 400, Superia 1600,
  500T): no blotches or patterning;
  low-frequency colour down 4-12%, colour share down 3-12% (most on Superia 1600).
- Zoom (C3, 0.97) once said "Not enough memory to zoom" on a Delta 3200 photo: the Java heap had no free ~7 MB block
  (the 1616x1080 zoom image). Not new (0.97 code, unchanged), but leaner now: the look is written over the decoded image
  instead of into a second ~7 MB copy, and if memory still runs out the browse cache (~4 MB) is dropped and it tries
  once more before the message (TRACE.TXT: "zoom out of memory, attempt n").

## 1.01: zoom image in native memory; memory log

- With DEBUG.TXT on the card the app writes FILMDRAW/MEM.TXT: a line every 10 s and at browse, shoot, zoom (start, done,
  out of memory), each conversion (start, done) and leaving the app (with the session's peaks). Figures in KB: Java heap
  used / its limit, bitmap memory (Android 2.3 counts it against the same limit), native heap (conversions), the
  process's resident size and peak, the system's free and cached memory. To see how close browsing, zoom and conversions
  come to the limits before changing the preview cache (4 converted previews, ~4.4 MB) or the zoom size (~7 MB).
- First log (M photos, browse + ~20 zooms + 2 conversions): Java heap limit 24 MB; 4-7 MB shooting, 8-12 browsing,
  18-20 zoomed (peak 20.3); native up to 25 MB (a conversion and a zoom decode at once), process peak 60 MB, the system
  keeping 40-65 MB of cache throughout. Conversions on the PC: L 23 MB peak, M 11 MB (the previews and zoom are the same
  size for any photo). Tried and dropped: keeping one ~7 MB zoom array for the whole browse session (Dalvik on Android
  2.3 never compacts its heap); it left scrolling ~5 MB and previews failed with OutOfMemoryError while just scrolling.
- The cause: the zoom image (1616 x 1080, ~7 MB) was a Java array, copied out of the native decode, of which only a
  640 x 427 window is ever shown; with a look applied until 1.00 there were two. Next to the browse previews that reached
  the 24 MB Java heap, and freeing and re-making 7 MB blocks leaves the never-compacted heap in pieces too small for the
  next one. Now the zoom image stays in native memory (Native.zoomLoad: decode, LUT, glow, kept; zoomCrop: the window
  shown, ~1 MB Java, on every pan; zoomFree on zooming out). Zoom costs ~1 MB of Java heap instead of 7-14, browsing
  keeps the room it had before zoom existed, and the 1.00 retry is gone.

## 1.02: Vision3 500T skies; the user's 500T roll re-checked

- The user's own Vision3 500T roll (the 0.59 reference: 36 frames, Noritsu, lab-corrected) measured with the 1.00 tools.
  Grain: real mid-tone grain over ours 4.18, as Portra 400 (4.28) and Gold 200 (4.21) against their web scans, so 500T's
  grain 48 is right (`lvl500.py`). Light tones keep more grain in the roll (0.56 of mid, ours ~0.42) but scanner noise
  in dense negative makes that an upper bound: not acted on. Halation: string-light bulbs clean, only a thin red line at
  the leader's edge: glow stays off.
- Colour (`owncharac.py`: the roll against the average film, each frame counted on its own, beside the web scans): the
  roll and the web scans disagree on casts (lab corrections), agree that highlights are warmer than average (ours
  already) and that blues sit nearer cyan.
- Skies: the 0.93 film-skies turn skipped 500T because its web scans are mostly night; the roll is mostly daylight.
  `blue_hue` -14 with `blue_hue_hi` 0.2 (Ektar's easing on deep blues): web scans' blue hue 206, ours 218 -> 209, better
  in 13/16 held-out splits; green_sat 0.85 did nothing. Test set: skies lavender -> clean blue, blue stage light stays
  blue (no teal). Only vision500t.lut changed. The other negative looks without a turn re-checked: C200 0/16, Reala 2/16,
  Superia 400 0/16, Superia 1600 0/16, Gold 200 1/16, 400H 0/16, 250D 2/16; Agfa Ultra 9/16 but within 2.5 degrees of
  its scans: none changed.

## 1.03: Almost Dark greens, from the photographer's edits of the 500T roll

- Nine of the roll's frames as the photographer edited them (Luminar Neo, 1400 px), against the lab scans and against
  Almost Dark from the camera's JPEG (`editdelta.py`; distributions, as edits are cropped). Judged as the target in
  absolute terms (Almost Dark starts from the camera's JPEG, not from a scan).
- Greens: every edited frame with foliage turned greens toward teal (+1 to +16 degrees, Lab hue ~130 by day, ~134 at
  night); Almost Dark sat at ~115 / ~104. `green_hue` 10 (yellows, skin and greys stay): test-set lawns, cliffs and a
  green dress go deeper blue-green; LUT smoothness unchanged (neighbour dE p99 11.7 -> 12.1). Only almostdark.lut changed.
- Colour density a step down, a middle ground (the user: the look keeps its richness): `sat` 0.85 before the grade.
  The edits' mid tones are much less saturated (Lab chroma 17 by day, 27 at night; Almost Dark 34 / 32), partly scene
  mix (overcast Paris, green-lit night). Now night mids 32 -> 29 (edits 27), warm tones 35 -> 32 (28), day mids 34 -> 30,
  skin 27 -> 25 (25); greens 23 -> 22 (`green_sat` to hold them barely moves them: the grade governs foliage). Test set:
  stage purples, sunsets and amber interiors a step calmer, still dense. Smoothness p99 11.7 -> 11.2, grey tint 7.0 -> 6.3.
- Not acted on: the edits' mid tones lean yellow-green rather than red-gold, and their low mids are a little less deep
  (night p10 L 8.7 vs 3.7): scene mix, and against the Italy edits Almost Dark was tuned on.
- Halation on the roll at 100%: no red or orange rim round any light (string bulbs, strip tube, door lamp, park lamps);
  only a soft bloom in the light's own colour, 10-60 px at 3130 px wide, likely partly the lens. Vision3 500T's glow stays off.

## 1.04: Film white balance keeps a lamp's green

- The photographer's 500T scan of a grey garage door under a fluorescent tube came out mint green (Lab chroma 17, hue
  136); the camera's JPEG of the same door is grey (chroma 3), and so were both looks. The camera's auto white balance
  also takes out green-magenta casts (off the black-body line), and Film white balance only gave back the warm-cool part.
- FilmBalance.tintOf: the camera's multipliers against the line at its own kelvin, on G (log; R and B residuals agree
  within ~0.01 on 307 photos, so it is one axis). Zero is -0.02 (daylight's median; the DNG matrix's line, not Sony's).
- Kept like the kelvin: (1 - share) of it, so Film (lab scan) 35%, Film (full) all of it. Only green and only under
  lamps (`lampWeight`: full to 4200 K camera kelvin, none from 5200 K): auto also takes green out of grey daylight (an
  overcast December walk, 4500-6650 K: kept, mint skies) and adds it at dusk and by a fire (kept: lavender walls, the
  colour 0.93 and the violet guard removed); no common light is magenta. Exposure does not separate them (the walk was EV
  4.7-8.7), kelvin does: green-lit night frames (tubes, LED canopies, car parks, street lamps) read 3100-4200 K.
- Garage, 500T shutter chroma 2.4 -> 4.2 (35%) / 8.3 (all; the scan's 17 at twice the lightness), hue 104 -> 131-139
  (scan 136); Almost Dark 3.1 -> 6.5 / 12.3, hue 144-151 (the photographer's edit 144). Warm indoor LED skin (01610,
  01422) picks up 0.03 at 35% (barely visible; sallow at all kept). Test set: 37 of 54 byte-identical both ways; the
  rest are lamp-lit. Shift is the same 3x3 folded into the LUT, no extra time.
- Outside review: keep the gate (without it: mint overcast skies, periwinkle dusk, lavender wall by the fire); 35% the
  default, 60% "the strongest sensible" (all of it turned the garage and street-lamp halos plainly green). TINT_MAX 0.6:
  Film (full) keeps 60%. The ramp (smoothstep over 4200-5200 K) moves at most 0.15 of the weight per 100 K: 0.005 of
  green at 35% on a strong +0.10 cast, so frames either side of the cut-off cannot differ visibly.
- Skin: no photo on hand has a face under tubes; every face the gate reaches is under warm indoor bulbs (2850-3075 K,
  probably LEDs, tint +0.04 to +0.09). Same skin pixels, green share alone: 35% turns skin 2-5 Lab degrees toward yellow
  (a* -1 to -2, chroma unchanged), 60% 4-9 degrees (a* -2 to -3.5). Still open: a face under cool tubes, from the camera.
- Second review: skin holds (patch R/G 197/138 -> 194/138 -> 192/138 at 0 / 35 / 60%), but were the warm portraits LED
  or tungsten? Tungsten sits on the line, so any off-line correction there is auto guessing. Measured on 114 lamp-lit
  photos: auto's magenta side (all guesswork, no lamp is magenta) reaches 0.077 (p90 0.067); the portraits sat at
  0.037-0.086, inside that; tubes, LED canopies and street lamps at 0.12-0.16; beyond 0.08 only green (18 to 0).
  `spikeWeight`: none up to 0.07, all from 0.12. The portraits now keep 0-0.007 (35%), the garage, petrol station and
  street lamps unchanged (0.042-0.056). Cost: a weaker tube (pineapples DSC0033, 0.087) keeps 0.008. Test set: 47 of 54
  photos byte-identical at each setting (was 37).
- Cool-light faces (the second review's worst case): no a7R II original found (photo sites strip the maker note), so
  public straight-from-camera JPEGs from another Sony body (a7 III: Shenzhen metro commuters under LED tubes, indoor
  event portraits) were given a tube's reading as an a7R II would record it (4150 K, tint +0.136, inside the measured
  0.12-0.16; the simulation reproduces the garage's real result within 50 K / 0.002). Face skin, Lab hue (a*):
  Portra 400 none 52-64 -> 35% 59-72 (a* -2.5 to -3) -> 60% 64-78; Vision3 500T 44-65 -> 54-79 -> 61-87 (a* to 0.8 on
  the palest face). 35% reads as a slightly cooler, less pink face, not green; 60% turns pale faces sallow-olive on 500T.
  Only the camera-space multiplier is simulated; how skin renders under a tube's spiky spectrum is not.
- Third review, on those renders: locked, 35% default and 60% cap. Each step takes 3-5 levels of red off faces and adds
  about 1 of green (still pink-peach at 60%); the green lands in the neutrals (Portra's white wall 219/214/208 -> 212/214/
  202 -> 206/213/198, mint at 60%; 500T's teal), the fluorescent-on-film look, right for Film (full).

## 1.05: Rollei Ortho 25

- An orthochromatic black and white look, the first: ortho film is blind to red, so red lips, brick, rust and sodium
  lamps go dark and blue skies pale. From the same RawTherapee HaldCLUT collection as HP5, Delta 3200 and Pan F
  (`Black-and-White/Rollei/Rollei Ortho 25.png`, CC BY-SA 4.0), in `candidates-rt.txt`; every entry neutral, so the app
  treats it as black and white (grain curve, B&W filter).
- Checked against HP5 on the source table (output 0-255): red (0.8, 0.1, 0.1) 28 vs 114, green 164 vs 176, blue 186 vs
  159, blue sky 249 vs 227. On the garden and winter frames the orange sodium lamp and the red shrub turn near black.
- Its grey curve rises fast (0.75 input -> 252), so the sunlit face and white plush toys in the garden frames clipped
  flat. `tweaks.txt`: a long shoulder from 0.45 (0.8) plus Tri-X's top roll-off: grey 0.5 159 -> 141, 0.75 252 -> 247,
  sunlit skin 189 -> 173 (a little darker, as ortho renders faces), black and white unchanged.
- Outside review: the red-blindness reads (skin darker and denser than Pan F, lips and the mauve top dark, blues light),
  but the orange acer sat about as light as the foliage round it and the sodium street lamp still glowed. Ortho 25 sees to
  ~600 nm, and the camera's green channel holds an orange's 570-600 nm light, so the HaldCLUT alone leaves oranges fairly
  light. New tweak `orange_dark` (assemble.py): saturated red-to-amber inputs (HSV hue 0-45, out by 60 and from 340;
  saturation 0.35-0.75, so skin barely moves) toward the look's black. 0.45: acer 54 -> 35 (foliage 62, Pan F 76), lamp
  halo 97 -> 65 (Pan F 138), skin -2; the lamp's core was clipped white in the camera, so it stays white. 0.65 (acer 27,
  lamp 52) turned rosy cheeks blotchy. Max grid step 13 -> 26 (Almost Dark 35, Aerochrome 90).
- The same review thought Pan F's sunlit faces were near clipping: measured at full size they are not (right-hand face:
  none at 245 or above, 99th percentile 234), so Pan F is unchanged.
- Grain 12 (ISO 25: between Pan F 10 and Acros 21). Menu: Black & white, after Pan F. Tag ORT.
- README and user guide: 44 looks with Colour Ortho below (they said 41; Agfa Ultra 100, added in 0.93, was missing
  from their tables too).

### Colour Ortho

- A second look from Ortho 25, after a recent feature film shot with an orthochromatic colour process: ortho
  lightness (reds and oranges dark, blues light) with a little of the photo's own colour laid back over it. Own look,
  `luts/colourortho.py`; derived from the CC BY-SA HaldCLUT, so CC BY-SA 4.0, not MIT (LICENSE.txt and NOTICE say so;
  assemble.py adds the notice and keeps it off the MIT list). Menu: Cinema, after Eterna. Tag COR.
- Build: `python -I luts/colourortho.py luts/out-cand/ortho25.lut luts/tweaks.txt luts/out-original/colourortho.lut`
  before assemble.py. It applies ortho25's tweaks itself, so it starts from the shipped Ortho 25 tones. `tweaks.txt`
  `colourortho edge_light=0` (the automatic edge light for colour looks would lift the inky lows).
- Steps: lightness Y = Ortho 25's grey; inky lows (Y - 0.35 Y (1-2Y)^2); whites muted to 0.88 (225) from mid-grey up,
  mids unchanged; colour = 20% of the photo's chroma (24% on red-amber hues), scaled by Y / photo lightness and never
  raised (a cap of 1 stops blue stage light going lavender), under a soft ceiling (0.09); a faint cool green-grey
  cast in the mids. Bright saturated amber light (firelight, lamps; hue 10-60, saturation and value above ~0.45)
  keeps a lightness floor of half its own and more amber (45%, ceiling 0.16): in the film's firelit scenes flames
  and faces stay amber-sepia rather than ortho-black. A LUT cannot tell firelight from a warm daylight subject, so
  a bright orange object in daylight also goes amber-brown rather than near black.
- Checked against five official production stills (not kept here): mid-tone colour spread 6-9 levels with a faint
  cool green; ours 6-8. The film is darker overall (whites 45-175 in those stills), hence the muted white point.
  Test set: the 54 frames, original / Ortho 25 / Colour Ortho.
- Grain: the film's grain is coarse and colourless. Colour grain at that size turned into colour speckle, so a new
  looks.txt field 12, `grain=bw`: a colour look gets black-and-white grain, by luma, added equally to the three
  channels and 1.75x stronger (`GR_BW_BOOST`, mono grain alone read weaker than the film's). `Native.setGrainBw`,
  `filmlut_set_grain_bw`, harness `FILMLUT_GRAINBW`, web bridge `_filmlut_set_grain_bw`. The grain size limit is now
  50-300 (was 200). Colour Ortho: grain 80, gtop 40, gsize 250. Flat-patch grain at 1600 px: film 5.7-9.0, ours 6.5
  by day, 4.6 at night; colour speckle 0.6 (film 0-0.6; colour grain gave 1.7).
- The other 43 looks: byte-identical to before (3 frames each), and their LUTs reassemble byte-identical. The
  browser engine matches the PC harness, Colour Ortho included.

### Heavier fast black and white

- A user found Delta 3200 still a bit clean. Mid-tone grain against real scans (1024 px, flat patches; real / ours):
  Tri-X 2.32, HP5 2.34, Delta 3200 2.10, while the fast colour films sit at 1.4-1.95 (CineStill 800T 1.57, Portra 800
  1.95, Superia 1600 1.42); Tri-X's light tones were cleanest of all (3.87). Scans exaggerate grain, so the goal is
  just short of the colour films, ~2.0.
- Tri-X 45 -> 60 with light tones 50 (2.03, light 2.69), HP5 70 -> 85 (2.06), Delta 3200 85 -> 100 with grain size 120
  (1.83: the coarsest of the three, as the film is). looks.txt only; every LUT byte-identical. Delta's night shadows at
  100% get slightly coarser, with no speckle.
- Outside review: right direction for all three; check that Tri-X does not now read grainier than HP5. On the 16
  daylight test frames HP5 adds 1.28 / 1.35 / 1.41x Tri-X's grain in dark / mid / light tones (real scans: HP5 1.25x
  Tri-X in mids, 1.08x in light tones), so HP5 stays the grainier of the two.
- Second review: ship all three; it suggested a finer, crisper Tri-X grain. Not taken: at viewing size real Tri-X scans
  clump slightly more than HP5's (lag-1 0.44 vs 0.39), and ours already match (0.45, 0.41).

## 1.06 (first compact: Sony DSC-HX60, firmware 2.10)

- Installed and opened, but every photo in the browser said "Cannot read" and shots were not converted. Its trace
  showed the photo `_DSC~555.JPG`: the card had been opened on a Mac, which leaves a 4 KB AppleDouble file
  (`._DSC06183.JPG`) beside each photo; the HX60 cannot read long names and lists them by their short names. They
  ended in .JPG, so they were taken for photos, and `~555` sorted as the newest. The HX60 also keeps `DCIM/MISC`
  (video index), which sorted after `100MSDCF` and was watched for new shots instead of it.
- `Photos`: only DCF names count: photo folders `[1-9][0-9]{2}[A-Z0-9_]{5}`, photos `[A-Z0-9_]{4}[0-9]{4}.JPG`
  (DSC01234, _DSC1234). Converted names fit the same pattern. The a7R II's photos all fit, so nothing changes there
  unless a Mac has touched the card.
- Also from its logs: no NEON (slower conversions), ~2.5 MB of free system memory while browsing, Android clock at
  1970 (date folders), zoom lever keys 610 / 611 / 645 not used yet.
- Zoom lever (610 T, 611 W, 645 released; directions confirmed by the user): drives the lens zoom while shooting.
  Camera.Parameters says zoom-supported=false, so CameraEx's startZoom / stopZoom and its TELE / WIDE constants are
  looked up on the camera (the compile stubs have none); what was found goes to TRACE.TXT, and PARAMS.TXT now also
  lists CameraEx's methods and int constants.
- Frame marks: the picture's shape from image-aspect (4:3, 1:1 as well as 3:2, 16:9). At 4:3 the HX60's live view
  fills the 640x480 screen; the marks were drawn for 3:2 (the user: "too small for the screen size"). They are
  redrawn when the shape changes. 3:2 and 16:9 as before.

## 1.07: faster conversions (same pixels), measured by counting the camera's own instructions
Speed only: byte-identical to 1.06. Not yet timed on the camera.
- Method: `filmlut.c` + libjpeg compiled with the NDK's compiler and the v7 flags, run in an ARM emulator (Unicorn) on 24
  rows of a real photo, instructions counted per function. Checked against LOG.TXT of 5-6 Dec: seconds per counted
  instruction agree within ~35% over decode, look, grain and encode, where the PC's timings had been misleading (0.90).
  It counts instructions, not cache misses.
- Instructions per pixel, 1.06 -> 1.07 (Portra 400 / Tri-X where they differ):
  - decoder thread 116 -> 75. It hands over the planes as decoded (jpeg_read_raw_data); upsampling and YCbCr to RGB run on
    the other threads (ycc_row, 41). Only for uncropped 4:2:2 at full size without NEON, else as before. The file is read
    64 KB at a time: with libjpeg's 4 KB, half the MCUs missed its fast Huffman path (src_file; the glow map too).
  - look 110 -> 68 / 50 (lut_pack: a grid point in one word, red and blue in one multiplication, no clamp; one channel for
    black and white).
  - grain 265 -> 190 / 159 -> 116 (grain_rows: tiles of 64 x 8 pixels; a cell hashed once per tile, blend weights loaded
    once per 8 rows, one-instruction clamp). 0.90's kept cell rows were slower because they fell out of the cache.
  - encode 164 -> 148 / 162 -> 70 (enc_fast: colour by multiplying, a quantiser that asks first whether the result is 0,
    and for black and white looks no Cb / Cr work: they are always 128).
- The decoder thread, when all slots are full, does look, glow and grain itself (par_help) instead of waiting. LOG.TXT:
  "decoder helped" with its own [look glow grain]; "raw" when the planes were handed over. The [lut] figure now includes
  ycc_row. Slots 12 -> 8 plus 4 spare sets of rows in raw mode: the same memory.
- Tried, not kept: ycc_row and the look in one loop (124 instructions against 109 apart: too few registers).
- apply_serial (the fallback) keeps the old look and encoder code; it shares grain_rows' formulas only through grain_row.
- Checked against a build of the 1.06 source: 54 test-set photos over all 44 looks; formats, crop, grain sizes 50-300,
  bw grain, 1/2 and 5/8 scale, prestarted glow, tiny and odd sizes, restart markers, a cut-off file, the serial path,
  cancel, 40 conversions 8 at a time. The quantiser against true rounding for every table value; the look against lut_px
  (a third of all colours, 44 looks); YCbCr to RGB for all 16.7M. ARM code (24 rows of one photo, Portra 400 and Tri-X):
  each stage's output equal to 1.06's; the glow was not run there. Web engine: 50 conversions (44 looks) equal to 1.06.
- The web engine (web/engine) is rebuilt from this source.

## 1.08: faster glow, same pixels
Speed only: byte-identical to 1.07. Not yet timed on the camera.
- Glow on each row (halo_cells, bloom_cells): map cell by map cell, not pixel by pixel; one-byte terms from tables, no
  divisions whose result is clamped away, whole cells without glow skipped. ARM instructions per pixel where everything
  glows (a made-up map): halation 426 -> 281, Aerochrome's bloom 144 -> 81, white bloom 118 -> 73. halo_row's old loop is
  the fallback for unusual settings.
- The early start (0.90) now also covers the bloom looks (Infrared, Aerochrome): their reduced decode does not depend on
  the look (bloom_src), so it runs during the card check; the look's part follows in the conversion (bloom_finish).
  Native.glowStart(path, bloom). Its map takes half the memory (16-bit sums).
- Glow map: no strip-light blurs unless a light is over g_big_ref; empty rows skipped in box_blur; bloom's three blurs side
  by side.
- Not changed: the reduced decode itself. Over half of it is Huffman decoding, which has to run in order.
- Test tools (kept with the private test photos, not in this repo):
  - regress.sh: this source against a baseline build, byte for byte. `regress.sh baseline` before a change, `regress.sh`
    after it (232 comparisons, ~2.5 min; or one of looks / options / glow / robust). Needs the private photos.
  - unit_test.c: quantiser, packed looks and YCbCr to RGB against the plain formulas (regress.sh runs it).
  - arm/count.sh: ARM instructions per pixel by stage and function, and a hash of the pixels after each.
- publish.sh stops if the website's engine is older than filmlut.c, or was not copied into the repo.

## 1.09: glow only on lights, not on glints or sky; red lights glow; 800T's and 50D's ring
The user: the glow is "over sensitive to little reflections". Two causes in the red glow (800T, 50D, Almost Dark, and any
colour look with its glow turned up). Constants SMALL_* and SKY_* in filmlut.c.
- Specks: glow grows as light^0.4, which also lifts sources of less than a cell's light. Boot eyelets, a scaffolding joint
  and a glint on car paint glowed half as much as a lamp. Below 5 cells of gathered light it now falls in proportion to
  the light. 800T, red added round isolated sources on 18 night and dusk frames: faint specks 37.6 -> 19.0, in between
  49.5 -> 34.2, white-hot lamps 68.3 -> 65.5. Off at strength 25 and below (it cost Almost Dark's lamps a fifth and its
  specks barely glowed), full from 40. A 10-cell limit removed more but dimmed real distant lamps (DSC02166).
- Sky behind branches (DSC0017: a whole tree orange). 0.81's area rule took the plain share of near-white cells, which
  branches cut below its limit. The share is now taken with small gaps closed (lamp_rank), and blown patches in a large
  COOL near-white area no longer count as lamps. In two of the 64 real 800T scans dark shapes against a bright sky stay dark.
- Also gone: the glow's veil over sunlit autumn leaves (DSC02338) and a navy dress (DSC00745) by day.
- Other stocks: Aerochrome, Infrared and Tri-X bloom by another rule, without the lift: files byte-identical to 1.08.
- Checks: FILMLUT_TARGET=0 (test harness) = 1.08 byte for byte, 232 comparisons; early start = the same file; web engine =
  the same files (9). Glow map about 0.01 s longer on the PC; not timed on the camera.
- Open: a warm, broken-up sky (sunset) keeps its blown patches as lamps; "in between" sources are glints and small lamps
  mixed.
- Red lights (red neon, signs, tail lamps) now halate; before, a source needed luminance above 0.75, which pure red never
  has. Constants RED_* in filmlut.c. A clipped, clearly red cell counts if its surroundings are dark in red (mean red
  0.45-0.65 fades it out) and the photo is not red-lit as a whole (7-14% of it): without the second guard orange-lit
  clothes (DSC01835, DSC01838) glowed at their edges; now they do not change. One plain blur (r2), red (c = -1.1),
  strength by eye: few of the 64 scans show red lights (008, 010, 067). Worked out after the stages' maps are freed.
  Checked: 88 photos in 800T, 47 in 50D and Almost Dark (22 of 182 conversions change by more than 0.05 levels on average);
  FILMLUT_TARGET=0 FILMLUT_REDLIGHT=0 = 1.08 byte for byte (232); web engine the same (9); no measurable time on the PC.
- 800T's ring (FILMLUT_GLOW_RING, added to the glow strength: per map, so previews and conversions of different looks do not
  mix; Looks.glow(), worker.js glowOf()). Radial profiles outward from isolated lamps, 64 real scans (26 photos with such
  lamps, both halves agree): real glow is tight and turns red outward; ours was wide and amber. Glow left at 10-20 px of
  1024 against 1.5-3.5: real 14%, before 30%, now 20%. Green/red at 5-10 px: 0.54, 0.74, now 0.55. RING_TINT, RING_KSCALE;
  strips and red lights keep their colour. 0.83's "less red" average came from the near-neutral edge. 800T and 50D: every other
  look is byte-identical without the flag. 71 photos looked at, no hard edge round globes or signs (0.87's "bubble").
  Known: downlights on white ceilings read slightly pink; small lamps still glow more than on film (kept on purpose).
- 50D has the ring too (Looks.glow(), glowOf(); no engine change). Thin evidence: of 92 real scans 9 are dark and only 3
  (038, 057, 072) show white lights, measured by hand. Glow left further out against close in 0.05-0.19, green/red 0.36-0.78;
  ours on a forecourt lamp 0.21 and 0.81, with the ring 0.12 and 0.59. It agrees with how the film is made (no
  anti-halation layer, as 800T). 71 photos with and without: the 16 that change most looked at, less haze, nothing broken.
  Almost Dark keeps its amber glow: its own look, not a film.
- 800T's tubes: a redder rim (FILMLUT_GLOW_RIM, a second flag, only with the ring; RIM_C, RIM_GRAD). Added green/red at 4, 6,
  8 px of 1024 on the dark side: 4 tubes in real scans (018, 034) 0.27 0.21 0.18, before 0.36 0.33 0.32, now 0.25 0.21 0.21
  (one garage photo). Same width; the real rim is still stronger: more strength made ours wide and hard-edged. 50D without
  it, byte-identical: its one scan with tubes is more orange. 85 photos: 14 change by more than 0.05 levels. Bright thin
  streaks of sunlight count as tubes and get a slightly redder edge too.

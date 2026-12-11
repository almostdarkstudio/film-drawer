# Builds Film Drawer Darkroom's engine: filmlut.c + libjpeg-turbo (plain C, as on the camera) to WebAssembly.
#   web\engine\filmlut.js + filmlut.wasm   the browser build (threads: the page must be cross-origin isolated)
#   build\web-test\filmlut_test.js (+wasm) the PC test harness (test\test_main.c) under Node, to check the browser
#                                          engine's output byte for byte against filmlut_test.exe
# Needs emsdk (%LOCALAPPDATA%\Programs\emsdk, "emsdk install latest" + "activate latest").
$ErrorActionPreference = "Stop"
$Web = $PSScriptRoot
$Native = Split-Path -Parent $Web
$App = Split-Path -Parent $Native
$Jt = Join-Path $App "vendor\libjpeg-turbo"
$Emsdk = Join-Path $env:LOCALAPPDATA "Programs\emsdk"
$Emcc = Join-Path $Emsdk "upstream\emscripten\emcc.exe"
if (-not (Test-Path $Emcc)) { throw "emsdk not found: $Emsdk" }
$env:EMSDK = $Emsdk
$env:EM_CONFIG = Join-Path $Emsdk ".emscripten"

$jpeg = "jcapimin jcapistd jccoefct jccolor jcdctmgr jchuff jcicc jcinit jcmainct jcmarker jcmaster jcomapi jcparam " +
        "jcphuff jcprepct jcsample jctrans jdapimin jdapistd jdatadst jdatasrc jdcoefct jdcolor jddctmgr jdhuff jdicc " +
        "jdinput jdmainct jdmarker jdmaster jdmerge jdphuff jdpostct jdsample jdtrans jerror jfdctflt jfdctfst jfdctint " +
        "jidctflt jidctfst jidctint jidctred jquant1 jquant2 jutils jmemmgr jmemnobs jsimd_none"
$srcs = @($jpeg -split ' ' | ForEach-Object { Join-Path $Jt "$_.c" }) + @("$Native\filmlut.c", "$Native\filmlut_balance.c")
$common = @("-O2", "-Wall", "-Wno-unused-but-set-variable", "-DNO_GETENV", "-DNO_PUTENV", "-pthread",
            "-I", "$Native\jpeg-config", "-I", $Jt, "-I", $Native,
            "-sALLOW_MEMORY_GROWTH=1", "-sMAXIMUM_MEMORY=2GB", "-sINITIAL_MEMORY=128MB", "-sPTHREAD_POOL_SIZE=8",
            "-sSTACK_SIZE=1MB", "-sDEFAULT_PTHREAD_STACK_SIZE=1MB")

# --- the browser build
$Out = Join-Path $App "web\engine"
New-Item -ItemType Directory -Force $Out | Out-Null
$exports = "_fd_apply,_fd_preview,_fd_adobe_lut,_fd_crop_window,_fd_film_balance,_fd_message,_fd_free,_malloc,_free," +
           "_filmlut_progress,_filmlut_cancel,_filmlut_stats,_filmlut_set_grain,_filmlut_set_grain_top," +
           "_filmlut_set_grain_size,_filmlut_set_grain_bw,_filmlut_set_crop,_filmlut_set_format,_filmlut_set_description," +
           "_filmlut_set_halation,_filmlut_set_scale,_filmlut_glow_start,_filmlut_glow_cancel,_filmlut_photo_ev"
& $Emcc @common @srcs "$Web\filmlut_wasm.c" -o "$Out\filmlut.js" `
    -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=FilmLut "-sENVIRONMENT=web,worker" `
    "-sEXPORTED_FUNCTIONS=$exports" "-sEXPORTED_RUNTIME_METHODS=FS,ccall,cwrap,UTF8ToString,stringToUTF8,HEAPU8,HEAP32,HEAPF32"
if ($LASTEXITCODE -ne 0) { throw "emcc (browser) failed" }
Write-Host "Built $Out\filmlut.js + filmlut.wasm"
python (Join-Path $App "web\site.py") record
if ($LASTEXITCODE -ne 0) { throw "site.py record failed" }

# --- the test harness under Node, with the PC's files (NODERAWFS)
$TOut = Join-Path $App "build\web-test"
New-Item -ItemType Directory -Force $TOut | Out-Null
& $Emcc @common @srcs "$Native\test\test_main.c" -o "$TOut\filmlut_test.js" -sNODERAWFS=1 -sENVIRONMENT=node -sEXIT_RUNTIME=1 --pre-js (Join-Path $Web "test-env.js")
if ($LASTEXITCODE -ne 0) { throw "emcc (test) failed" }
Write-Host "Built $TOut\filmlut_test.js"

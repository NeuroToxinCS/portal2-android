# Portal 2 on Android 0.1.2 (based on source-recomp 0.4.0)

An unofficial Android (arm64) port of the project's native Portal 2 build, done by extending
`kanapitsas/source-recomp` 0.4.0 with an Android platform layer. Personal use with your own copy of
the game. Android port by Dr. Ali Toma, written with an AI coding agent (Anthropic's Claude) and debugged step by step with a Windows PC and a
Galaxy Tab S8 Ultra, the main test device. Not affiliated with Valve or with source-recomp's author.

## Install (Windows PC)

The setup builds the app on your PC from **your own copy of Portal 2**. No ready-made app is offered:
it would contain Valve's game code. For the same reason, do not share the app you build.

**You need**
- Portal 2 installed with Steam (about 14 GB), on the account that owns it, and an internet connection.
- A Windows 10 or 11 PC: 8 GB of memory (16 is better), 10 GB of free disk space, 5 GB more if the
  Android tools are not installed yet.
- An Android 10 or newer device, 64-bit, with 16 GB free, a USB data cable, and a **controller**: there
  are no touch controls for playing yet.
- A **Snapdragon** device (Adreno GPU) for the fast Vulkan renderer. Others fall back to OpenGL ES,
  which is slower and barely tested. Only a Galaxy Tab S8 Ultra has been tested so far.

**What the setup gets for you**, after asking where it installs something:

| What | From | Size |
|---|---|---|
| Portal 2's Linux files | your own Steam account: you paste one command in the Steam console | 90 MB |
| Modified DXVK and the Turnip graphics driver | this project's Releases page; the driver author's GitHub | 5 MB |
| SDL, OpenAL Soft, FreeType, gl4es (source code) | their official sites | small |
| Python, Git, Java, Android tools | official sources, only those missing on the PC | up to 5 GB installed |

**Steps**
1. On the Releases page, download "Source code (zip)" and unpack it in a short folder, such as `C:\portal2`.
2. If the setup asks for `android-dxvk-....zip`, take it from the Releases page and put it in that folder.
3. Double-click `setup-android.cmd`. It asks before installing missing tools (Python, Git, Java, Android SDK).
4. When it opens the Steam console, paste the command it shows (already copied) and press Enter.
5. On the device, turn on USB debugging and connect it. The setup explains how, then installs the app and
   copies the game (about 14 GB).

The first build took about 35 minutes on the test PC and can take over an hour on a slower one. If something stops, fix
what the message says and run it again: finished work is kept. `setup-android.cmd --check` only lists what
is there and what is missing. To update, unpack the new version over the old folder and run the setup again: only what changed is built and
copied. **Uninstalling the app deletes
your saves.**

## Which devices work?

**Only one has been played through: the Galaxy Tab S8 Ultra (Adreno 730).** The rest of this table is an expectation, from
the chips named in the bundled Turnip driver and what its makers say. None of that has been tried with this port.

| GPU | Tested | Expectation |
|---|---|---|
| Adreno 730 | **Yes, works** | |
| Adreno 750 (Galaxy S24 Ultra, Android 17) | **Yes** | |
| Other Adreno 7xx (710, 720, 725, 735, 740...) | No | Best chance: same family as the tested one |
| Adreno 6xx (610 to 690) | No | Should start; often slower, with less memory |
| Adreno 8xx (810, 825, 829, 830, 840...) | No | Least certain: the driver's support is newer |
| Adreno 5xx and older | No | Not supported by Turnip: OpenGL ES renderer at best |
| Mali, PowerVR, Xclipse and others | No | The device's own Vulkan 1.3 driver if it fits, else OpenGL ES |

If Turnip does not start, the app tries the device's own Vulkan driver, then OpenGL ES. It does not switch by itself
when Turnip starts but crashes or draws wrongly: see `P2_VK_DRIVER` in "Vulkan renderer" to choose another driver.

**Please report your device**, working or not, under [Issues](../../issues): model, chip or GPU, Android version, how far
the game gets, and what looks wrong. If it fails, attach `game.log`: with the device connected,
`python tools/android_data.py log` saves it as `build/game/android/game.log`. Read it before posting, it can contain folder names from your PC.

## Status (26 December 2026)

| | |
|---|---|
| Builds | **Yes.** NDK 30, API 29 (native ELF TLS; was 28), arm64-v8a. `libmain.so` ~285 MB stripped, APK ~306 MB with DXVK + Turnip. |
| Installs and starts | **Yes**, on the Galaxy Tab S8 Ultra (Android 16) and the Galaxy S24 Ultra (Android 17). |
| Gets to | **the end of the game**: the person testing finished all of Portal 2 on the Tab S8 Ultra (reported 24 Dec; not seen by the author). MP3 voices need the Miles plugins on the phone. |
| Fixed | menu text (Troubleshooting 13), menu fonts (14), Xbox controller (16), portal views (17), buffer-upload stalls (18), black screen after Home (20), crash at quit (21). |
| Renderer | **Direct3D 9 through DXVK on Vulkan (Turnip), default** since 6 Dec; OpenGL ES (togl -> gl4es) as fallback. See "Vulkan renderer". |
| Lighting bug (19) | **Gone with DXVK** (GLaDOS eye, dark walls; reported by the person testing, 6 Dec). Still present on the OpenGL fallback. |
| Performance | Native 2960x1848: GLaDOS wake-up scene 35 FPS (GPU-bound, thermally throttled); 3/5-1/2 resolution with GSR 1: 58-63. Gel no longer drops to ~10 FPS. See "Vulkan renderer". |
| Sharp HUD | **Works** (25 Dec, off by default; button in the game's menus): HUD, menus and text at the full screen size over a smaller scene. Crosshair at its native size (smaller, expected); open portals, water and gel not checked yet. See "Render scale". |
| Not done | touch controls, CPU overhead work, FSR 1 option, frame generation, OpenGL fallback re-test, resume inside a level. |

Everything marked "believed" below was reasoned from the source or the logs and not confirmed.

**Portal 2 release (25 Dec):** built for Valve's Linux release of 7 December 2026 (Steam console:
`download_depot 620 661 6767451192724244061`); `gameprep.py` and `build_android.py` stop on any other
one. The base is still upstream 0.4.0, plus some pieces of upstream main
(listed in the commit "Portal 2's Linux release of 7 December 2026").
On the Tab S8 Ultra it starts, loads saves made with the older release (sp_a1_wakeup, sp_a2_intro),
saves and loads again, and quits cleanly. Not tested: a full playthrough.
The app, `linux/` and `prep/` must come from the same release: update all three together.

## How it works

Android is built through the project's iOS code paths: `runtime/android/TargetConditionals.h` sets
`TARGET_OS_IPHONE` to 1 (no Cocoa window, gl4es over OpenGL ES, offline Steam stub, case-insensitive
path recovery, minimal fontconfig). The Objective-C files of `runtime/ios` have C ports in
`runtime/android/`:

* `gl_android.c` (EGL/GLES context through SDL, gl4es hooks), `gl4es_direct.h` (direct GL calls go
  through gl4es's lookup function: on Android its headers do not rename them like on Apple),
* `sdl_android.c`, `lifecycle_android.c`, `power_android.c`, `metal_android.c`, `touch_android.c`,
  `settings_android.c`.

Apple headers the shared runtime includes have shims in `runtime/android/` (`mach/`, `os/lock.h`,
`sys/sysctl.h`, `mach-o/dyld.h`, `OpenAL/`, `OpenGLES/`, `execinfo.h`); `compat.h` is force-included
in every runtime file (pthread/stat/clock names, `shm_open`, `getloadavg`, signal-context registers).
`xlocale.h` there only forwards to the NDK's own: a copy that replaced it broke the build once.

`android/main_android.c` is the entry point (SDL calls `SDL_main`); it prepares the data folders,
`env.txt` and `launch.args`, redirects stdout/stderr to `game.log`, and calls the runtime's main.

Edits to upstream sources, all `#ifdef __ANDROID__` or equivalent: `runtime/libc.c` (errno values are
already Linux's), `net.c` (no `sin_len`), `posix.c` (statfs), `procfs.c`, `rt.c` (no Mach),
`profile.c` (signal registers), `sdl_video.c` (no objc header), `game_data.c` (the check says why
it fails), `ios/game_ios.c`, `ios/gl_ios.h`, `tools/build_game.py` (`P2_CLANG`).

## Requirements

Windows PC (used here), Android SDK (platform, build-tools, platform-tools, **CMake** from SDK Tools),
NDK, a JDK or Android Studio, git, Python 3; your Portal 2 Steam install and the Linux depot
(`app_620/depot_661`), both set in `config/local.json` (`game_root`, `linux_root`); a phone with USB
debugging on and ~15 GB free.

## Build and run, in order (PowerShell, from the project folder)

Run these one at a time and stop at the first error.

1. `python tools/gameprep.py --game portal2` — prepared Linux modules in `build/game/prep` (the
   app cannot start without them; deterministic from the depot). Stops if the depot is not the supported release.
2. `python android/deps/build_deps.py` — SDL2, FreeType, gl4es (+ the project's patch, with its
   run-at-load constructor removed), OpenAL Soft, into `..\work\android-deps\arm64-v8a`.
   A download that times out: the script tries mirrors, then tells you which file to save by hand.
3. `python tools/build_android.py --release --jobs 4`, the first time and after every new `prep`: lifts the game C
   into `build/game/gen` (12 min on Windows, one job at a time: no `fork`). Later add `--reuse-generated`, which
   refuses C made from another `prep`. First full compile ~20 min;
   objects are cached, later runs take seconds to minutes. Errors: `build/game/android/compile-errors.txt`
   and `link-errors.txt`, with a de-duplicated summary printed.
4. `python tools/android_apk.py` — debug-signed APK from the SDK tools, no Gradle.
5. `python tools/android_data.py install`
6. `python tools/android_data.py data` — copies `prep`, `linux` and `game` (~14 GB, resumable, then
   copies the Miles audio plugins to `linux/bin/linux32`, opens permissions). `python tools/android_data.py prep`
   copies only `prep` (and the plugins) again.
7. `python tools/android_data.py run 60` — starts the game, then prints game.log, the engine
   console, and how Android says the process ended.

Two phones: `$env:ADB_SERIAL="<serial>"` (see `adb devices`); every command needs the data copied to
that phone.

## On the phone

The game runs from `/sdcard/Android/data/com.p2recomp.portal2/files/`: `game/` (your Steam install's
`bin platform update portal2 portal2_dlc1 portal2_dlc2`), `linux/` (the Linux depot), `prep/`,
`portal2-userdata/` (written by the game: saves, config.cfg, console.log), `game.log` (overwritten at each
launch; also copied to `build/game/android/game.log` on the PC), optional `env.txt` and `launch.args`.
`tools/android_data.py` (adb) copies there directly. Most file managers cannot write to `Android/data`.

**Import folder `/sdcard/Portal2`** (6 Dec, tested from a clean uninstall): copy the same layout into
`Portal2` at the top of internal storage with any file manager or a USB cable. The launcher screen
(`ImportActivity` in `tools/android_apk.py`) then shows, in order:
* no data and no `Portal2`: "Game files are missing" with copy instructions and a Quit button;
* a `Portal2` folder without "All files access": "Allow access" (opens Android's setting; Android 10:
  storage prompt) and Quit;
* files in `Portal2`: their count and size, "Move files and start game" and Quit. The move uses rename
  when possible (instant on internal storage), otherwise a copy to `<name>.p2part`, then rename and delete
  the source; progress bar; existing files are replaced. Failed files stay in `Portal2`, reported on
  screen, retried at the next launch;
* data present and `Portal2` empty or absent: straight into the game.
`android/main_android.c` does the same move without a progress screen when `P2Activity` is started
directly (`adb shell am start`).
Why not run from `Portal2`: tried 6 Dec. Through MediaProvider's FUSE layer the game crashed at startup
(SIGBUS in `vaudio_miles` on a file mapping). The private folder is read directly.
Moving files with `adb shell mv` between the two folders copies them (about 2 minutes for 13 GB). Files the
app created (`portal2-userdata`) are owned by the app; adb can read them only after
`adb shell run-as com.p2recomp.portal2 chmod -R a+rwX <folder>` (the APK is debuggable).
To share with another Portal 2 owner: give the APK only; they copy their own Steam folders into
`Portal2/game/`, plus `linux/`, `prep/` and `launch.args` from a working device (the Linux depot and
generated data, not in a Windows install), then start the app once. Never package the game data into an APK.

## `tools/android_data.py` commands

`install` · `data` · `prep` · `run [seconds]` · `log` · `crash` (last native crash with libmain.so frames
resolved to functions and lines, plus the exit reason) · `check` (is `portal2_dlc2/scripts/editoritems.txt`
on the PC and the phone) · `perms` (make adb-copied files readable by the app) · `env KEY=VALUE ...` ·
`args -condebug ...` · `console` (the engine's console log) · `ls <folder>` · `shell`.

Useful settings: `env P2_SYS_ERROR_CRASH=1` (a fatal engine error becomes a real crash with a guest
backtrace instead of exit status 100), `env P2_IOS_MAX_FPS=30`; `args -condebug` (the engine writes
its console to `portal2-userdata/portal2/console.log`).

## Troubleshooting: what actually went wrong, and the fix

1. **`build_deps.py` download timeout** (savannah.gnu.org): fixed by mirrors; or save the file under
   `..\work\android-deps\src\`.
2. **`build\game\prep\layout.json` missing**: run `tools/gameprep.py`.
3. **`FileNotFoundError` at the Miles plugin step**: Windows has no `objdump` on PATH; `build_android.py`
   now passes the NDK's `llvm-objdump`. `mssmixer.mix not found` is expected: that mixer is for
   Half-Life 2 only (comment in `build_game.py`).
4. **`unknown type name 'locale_t'`** in every runtime file: a shim `xlocale.h` hid the NDK's own.
5. **Compile errors in `gl.c`, `rt.c`, ...**: no gl4es header renaming on Android; Darwin register
   names in signal handlers (inside `#if __aarch64__`, so a Linux x86 check cannot see them); missing
   `shm_open`/`getloadavg` in bionic API 28. All handled in `runtime/android/`.
6. **App dies at start, backtrace in `GetHardwareExtensions`**: gl4es initializes itself at library load
   with no GL context yet. `build_deps.py` removes that constructor; the runtime calls
   `initialize_gl4es` itself after context creation.
7. **"game data is incomplete ... Permission denied"** though the file is there: files pushed by `adb` belong
   to the `shell` user and the app is denied them. `perms` fixes it (`data`, `prep`, `env`, `args` do it
   for you). `adb shell run-as` is not a valid test: it can read what the running app cannot.
8. **`env.txt` / `launch.args` seem ignored**: same cause (believed). The app's next build prints whether
   each was read.
9. **`reason=1 (EXIT_SELF) status=100`** in `crash`: the engine hit a fatal error and quits quietly
   (`runtime/process.c`). **Cause found: the manifest lacked `android.permission.INTERNET`**, so `socket()`
   failed with EPERM (`NET_OpenSocket`) and the engine quit. Fixed in `tools/android_apk.py`; rebuild the APK.
10. **Log lines believed harmless**: `failed to dlopen game_shader_dx6..9.so`, `/proc is not emulated`,
    `Could not load program cache file glshaders.cfg`.
11. **`adb` not recognized**: it is not on PATH; the scripts find it in the SDK.
12. **MP3 voices (announcer, GLaDOS) silent**: `pe_mssmp3.c` is built into `libmain.so` but the plugin files were
    not on the phone. For Portal 2 they live in the Steam install (`bin/linux32/*.asi`), not in the Linux depot,
    and `runtime/paths.c` looks for `bin/` files under `linux/`. `data` and `prep` now copy them to
    `files/linux/bin/linux32/`.
13. **Menu text shows raw `#Portal2_...` keys** (fixed 5 Dec 2026, confirmed on the Tab S8 Ultra). The files
    were found and opened; the conversion failed. Localization files are UCS-2 text and the engine converts
    them with `iconv_open("UCS-4LE", "UCS-2LE")`. macOS's libiconv knows those names; bionic's iconv (API 28+)
    only knows UTF-16/UTF-32, so `iconv_open` failed and every string stayed a key. `runtime/iconv.c` now maps
    `UCS-2LE`→`UTF-16LE`, `UCS-4LE`/`WCHAR_T`→`UTF-32LE` on Android. Loading only the first copy of each
    file (e.g. `portal2_dlc2/resource/basemodui_english.txt`) is normal engine behaviour, not the bug.
    To trace file opens: `python tools/android_data.py env P2_TRACE_FILES=english`, `run 40`, then
    `Select-String build\game\android\game.log -Pattern "english"`.
14. **Menu fonts all look like the clock font** (fixed 5 Dec 2026, confirmed on the Tab S8 Ultra).
    `runtime/ios/fontconfig_min.c` fell back to "Helvetica" (iOS only), so the first indexed font
    (`/system/fonts/AndroidClock.ttf`) replaced Impact, Trade Gothic Bold and others. On Android it now falls
    back to Roboto, then Droid Sans (real Bold face), with monospace → Droid Sans Mono and serif → Noto Serif.
    Roboto is not picked on the Tab S8 Ultra (believed: its variable-font file is not indexed by this
    FreeType build), so Droid Sans is what is used. For the original look, copy the real fonts (e.g.
    `impact.ttf`) to a folder on the phone and add it to `P2_FONT_DIRS` (colon-separated, include
    `/system/fonts`).
16. **Xbox controller not working** (fixed 5 Dec 2026, Xbox Series X controller over Bluetooth, menu and
    in-level confirmed on the Tab S8 Ultra). Two causes: (a) SDL Android lists the accelerometer as joystick #0
    and the engine made it the active one; `runtime/sdl_video.c` sets `SDL_HINT_ACCELEROMETER_AS_JOYSTICK=0`
    before `SDL_Init`. (b) The engine reads the controller only through `SDL_AddEventWatch`, and SDL Android
    pushes controller events from its Java thread, where no guest CPU exists, so the runtime skipped them.
    `runtime/sdl_input.c` now queues such events and delivers them to the watch at the next guest
    `SDL_PollEvent`. `P2_INPUT_LOG=1` lists joysticks found and logs controller events.
15. **Building from a different folder**: the object cache does not carry over, so the first compile is a
    full one (~15 min). `build_android.py` and `android_apk.py` both take `--deps <path>` when the
    dependencies are not in `../work/android-deps/arm64-v8a`; if `android_apk.py` fails, `install` puts the
    *previous* APK on the phone.

17. **Portals show only their closed surface (no view through them)**: the video-config autodetection
    stores `r_portal_stencil_depth 0` in `config.cfg` for the Adreno, so the client never draws portal
    views (found 6 Dec through the console: `cvarlist r_portal`). The packaged `launch.args` now adds
    `+r_portal_stencil_depth 2` (`tools/build_android.py`, `launch_args`), which runs after `config.cfg`.
    Diagnostics added on the way: `P2_PASS_TRACE=/sdcard/.../files/pass.trigger` traces one frame
    (passes, clears, stencil calls, occlusion queries) each time that file is created (`adb shell touch`);
    the log reports the default framebuffer's depth/stencil bits. Live console from the PC: launch with
    `android_data.py args -condebug +con_enable 1`, then `adb shell input keyevent 68` (opens the console),
    `adb shell input text "cvarlist%sr_portal"`, `adb shell input keyevent 66`; output in `android_data.py console`.

18. **20 FPS, then corruption after the first fix (buffer streaming)**: `stream_subdata` (runtime/gl.c) appends
    to dynamic buffers through `glMapBufferRange(UNSYNCHRONIZED)` in `es3_buffer_sub_data`
    (runtime/android/gl_android.c). With `GL_MAP_INVALIDATE_RANGE_BIT` the Adreno driver allocated a staging
    copy per call (simpleperf: ~half the frame). Without any invalidation the image corrupted progressively.
    Fix: no per-write invalidation, `GL_MAP_INVALIDATE_BUFFER_BIT` on the first append after
    each `glBufferData` (`rt_ios_gl_unsync_next == 2`). 20 -> 40-60 FPS, clean image (confirmed by the user).
    `P2_MAP_INVALIDATE=1` restores the old flag; `P2_STREAM_STATS=1` logs `[stream]`/`[stream-es]` counters;
    `P2_GL_STREAM_UNSYNC=0` disables the unsynchronized path (not yet tried for bug 19).
    Then API 28 -> 29: emulated TLS (`__emutls_get_address`) was hot in profiles.

19. **Lighting bug: gone with the DXVK renderer (6 Dec, reported by the tester); still open on the OpenGL fallback** (6 Dec). Symptoms: GLaDOS's yellow eye is black; Wheatley's breaker-room switch
    (sp_a1_wakeup) changes nothing on screen; some textures dark; white particles/splashes under GLaDOS
    as she drags on the floor. Believed to be one cause. Ruled out (each tested on the device, no change):
    `cpu_level` 2, `mat_hdr_level` 1/0, `P2_IOS_BGRA=0`, `P2_IOS_SRGB=0` (only darker),
    `mat_force_tonemap_scale 1`, an RGBA16->RGBA16F rewrite in gl.c (reverted), shader compile/link errors
    and texture upload GL errors (none logged).
    Game files ruled out (6 Dec): after a Steam "verify integrity", MD5 of all 3,654 files under the
    tablet's `files/game` matched the Windows install exactly; console.log shows no missing-file or shader errors. Facts: on the switch the engine **does** upload full
    512x256 RGBA/UNSIGNED_SHORT `glTexSubImage2D` to the lightmap pages (textures 840, 842); the eye frame
    has ~80 additive draws with ordinary DXT textures. Compile flags for generated code are identical to
    iOS (`build_android.py` vs `build_ios.py`). Android converts 16-bit textures itself
    (`tex_image_2d`/`tex_sub_image_2d` in gl_android.c: RGBA16 -> RGBA16F half floats, value/65535, or
    narrowed to 8 bits); sub-uploads choose half vs 8-bit from a per-texture-name table set at
    `glTexImage2D` time. **Next steps**: (a) log, per lightmap sub-upload, which path ran, the GL error,
    and the mean texel vs the previous upload (brighter data lost on the GPU side, or engine data
    unchanged = guest/CPU-side); (b) try `P2_GL_STREAM_UNSYNC=0` (vertex colours of sprites/particles);
    (c) compare with a Mac run of the same map if available.
    **6 Dec, lightmap log** (`P2_LIGHTMAP_LOG=1` in env.txt, `[u16]` lines in game.log, runtime/android/gl_android.c
    `u16_log`): on sp_a1_wakeup all lightmap pages (512x256 RGBA/UNSIGNED_SHORT) go through the half-float
    path, no PBO. When Wheatley flips the switch the engine re-uploads page 813 ten times with **identical
    data** (mean 44, max 1782 of 65535, first channel, every 7th texel): the new light never reaches the data.
    So the lightmap **composition on the CPU** (lifted engine code adding light styles) is the prime suspect,
    not the GPU path; the whole game being dim (user: always, everywhere) fits the same cause. Every 16-bit
    upload is followed by GL error 0x500, possibly stale from an earlier call (not yet isolated).
    Caution: the sampling (every 7th texel, one channel) could miss a small brightened area; a full diff
    against the previous upload is still needed before calling it CPU-side. Upstream's docs say the iPhone
    gl4es path is also "too dark" and Metal fixes it, which points at the GL ES chain instead.
    User observation 6 Dec: lightmapped world surfaces (walls) look right; **models** look dark (doors, the
    moving breaker-room panel, GLaDOS's eye). Models are lit in the vertex/pixel shader from constants
    (ambient cube, per-draw light list), not from lightmaps, so the prime suspect is now that shader path
    on GL ES (light constants, bool/int "dynamic combo" constants through togl -> gl4es -> essl3.c),
    not the CPU. Next: dump the shaders and constants of one dark-door draw (`P2_IOS_SHADER_DUMP` exists
    only in debug builds; enable it for release, plus `P2_PASS_TRACE`).
    Shader dump (6 Dec, `P2_SHADER_DUMP=<device dir>` now works in release, 5,410 shaders on sp_a1_wakeup):
    model vertex shaders loop `for (i < i0)` over lights and some declare `bool b0..b3`. The pass trace now
    logs per draw the current program and its `i0`/`b0-b3` values: looking at the dark moving panel, model
    draws had `i0` = 1 or 2 (3 draws 0): **the light count arrives**, so that path is ruled out. Next
    suspects: the light/ambient-cube values in the `vc[]` array, and self-illumination (GLaDOS's eye).
    Light values (pass trace now also logs `vc[27]`, `vc[32]`, `vc[21]`, `vc[24]` per draw): in a frame
    looking at a dark door (83 draws) **no draw used the light-loop shaders**, so the door is lit another
    way (likely baked per-vertex lighting of a static prop, or a different shader). Next: map program ids
    to the dumped sources (log the program id at link time with the dump file name) to see which shader
    draws the door. Alternative under consideration: desktop OpenGL through Zink on Turnip (Vulkan),
    which removes gl4es, the ES conversion and the sRGB emulation in one step.
    Ruled out 6 Dec: a missing sRGB encode on the default framebuffer (`P2_SRGB_STATS=1` counts draws to
    FBO 0 with GL_FRAMEBUFFER_SRGB on: 0 in 220,000 draws; `P2_SRGB_DEFAULT_FB=1` therefore changes nothing).
    Next: compare the engine's light-style values/scales (console, or a hook in the lifted code) with
    expected ones; suspects are float semantics of lifted SSE code on an arm64 host (flush-to-zero/DAZ,
    conversion rounding).
    Diagnostics: `P2_PASS_TRACE=/path/trigger` now also logs per draw the blend state and every bound
    texture's format/size; `P2_UPLOAD_TRACE=/path/trigger` logs 10 s of texture uploads after the file
    appears; `P2_GL_TRACE=1` works in release builds. Chapter select stays locked (`sv_unlockedchapters`
    did not help); test maps were loaded with `map sp_a1_wakeup` from the console (discards progress — ask).

20. **Black screen forever after Home/recents, and a black border with the bottom cut off** (fixed 6 Dec).
    Resume: SDL pauses/resumes audio inside `SDL_PumpEvents` when the activity pauses, which waits for
    the audio callback, which waited for the guest lock held by the game thread polling events: deadlock.
    `runtime/sdl_input.c` now releases the guest lock around `SDL_PollEvent`/`SDL_PumpEvents` on Android.
    Border: the status/navigation bars shrank the surface to 2960x1769 while the game rendered 2960x1848.
    `P2Activity` (`tools/android_apk.py`) now hides the bars (immersive, swipe shows them) and draws under
    the camera cutout. Tested: Home at the main menu, reopen -> menu redrawn, full 2960x1848.
    Not yet tested: resume in a level.

21. **Crash when quitting** (fixed 25 Dec 2026, confirmed on the Tab S8 Ultra from the menu and from a level). After the game's main had
    returned, `rt_destroy` aborted ("cannot destroy runtime with an attached foreign thread"), at every quit;
    settings were already written. On Android the process now ends without it (`src/main.c`,
    `android/main_android.c`). To check how the app ended: `adb shell dumpsys activity exit-info
    com.p2recomp.portal2` (reason 1 = normal exit, 5 = native crash).

## Vulkan renderer (DXVK + Turnip, default since 6 Dec 2026)

The game's Vulkan renderer `shaderapivk.so` (selected by `-vulkan`) talks Direct3D 9 to the upstream
bridge (`docs/d3d9-bridge.md`). On Apple the native library behind it is libd3d9metal; on Android it is
DXVK's `libdxvk_d3d9.so` (DXVK v3.2, built with the NDK, patched), loaded by
`runtime/android/dxvk_android.c`, which provides the bridge's `d3d9metal_*` entry points (`RT_DXVK`,
`RT_D3D9METAL_STATIC`).

**At launch** (game.log lines `vulkan:` / `dxvk:` / `renderer:`):
1. Vulkan driver from `P2_VK_DRIVER` (env.txt): unset/`default`/`turnip` = the Turnip bundled in the
   APK (`libvulkan_freedreno.so`); `system` = the phone's driver; any other name = `drivers/<name>.zip` in
   the data folder, an adrenotools driver package (`meta.json` + the .so; drop it into
   `/sdcard/Portal2/drivers/`, it is moved in at launch, then unpacked once to internal storage, since
   dlopen refuses shared storage). Custom drivers load through libadrenotools (hooks in the APK).
2. The driver must expose a Vulkan 1.3 GPU (DXVK 3.2). A custom driver that fails falls back to the
   system driver; if that also fails (the stock Adreno 730 driver is **Vulkan 1.1**), the game stays on
   **OpenGL ES** and does not get `-vulkan`. `P2_RENDERER=opengl` forces OpenGL.
3. DXVK gets the driver entry point (`dxvk_android_set_vk_loader`), the game's landscape display
   modes plus 3/4, 2/3, 3/5, 1/2 of the screen (`dxvk_android_set_modes`; Options > Video), and
   `DXVK_CONFIG` with `d3d9.customVendorId = 10de` (NVIDIA, as on Metal; your own `DXVK_CONFIG` is
   appended). DXVK writes its shader cache to `<data>/.cache/dxvk`.

**How it fits the bridge**
* Lock pointers: DXVK returns pointers into its Vulkan mappings, outside guest memory. Manual
  Lock/Unlock thunks (`runtime/d3d9_lock.c`, `!manual` in `tools/gen_d3d9.py`) mirror each lock in a
  guest staging block (copied in unless `D3DLOCK_DISCARD`, written back before Unlock unless
  `D3DLOCK_READONLY`; freed blocks cached up to 64 MiB). `P2_D3D9_LOCK_LOG=1` prints counts.
  libd3d9metal pointers are already guest memory and pass through.
* Window: on Android a `-vulkan` window keeps `SDL_WINDOW_VULKAN` (`runtime/sdl_video.c`). Without a
  graphics flag SDL adds `SDL_WINDOW_OPENGL` itself and puts an EGL surface on the ANativeWindow;
  `vkCreateAndroidSurfaceKHR` then fails with `VK_ERROR_NATIVE_WINDOW_IN_USE_KHR` (black screen, audio
  playing). DXVK creates the surface from the ANativeWindow with the chosen driver and presents into
  its full size (SDL reports 640x480 for the window on Android).
* The bridge releases the guest gate around Present (DXVK waits there for the frame-latency fence and
  vsync); DXVK's device lock is forced on (`D3DCREATE_MULTITHREADED`). Most levels went 15-17 -> 30-40 FPS.

* Phones (portrait panel, landscape game): with the identity transform every present returns
  `VK_SUBOPTIMAL_KHR`, and DXVK rebuilt the swapchain 60 times a second (S24 Ultra, 26 Dec; versions 0.1 and
  0.1.1). `Presenter::filterSuboptimal` keeps the swapchain unless the window size changed. The tablet has a
  landscape panel and never showed it.

**Building it** (DXVK and friends live outside the repo, in `..\third_party`; only needed to change DXVK, the setup downloads it built):
1. DXVK v3.2 source (github.com/doitsujin/dxvk, with submodules), `git apply`
   `android/dxvk/dxvk-android.patch`. Meson (`pip install --user meson`), ninja. No glslangValidator
   needed: `android/dxvk/glslang_wrap.py` stands in with the NDK's glslc (no `-O`: glslc's optimizer
   segfaults on `dxvk_mipgen.comp`). Cross file: `android/dxvk/android-arm64.ini.in` with `<NDK>`,
   `<DEPS>`, `<THIS_DIR>` filled in. Then
   `meson setup build/dxvk dxvk --cross-file android-arm64.ini --buildtype=release -Denable_d3d8=false -Denable_d3d10=false -Denable_d3d11=false -Denable_dxgi=false -Dnative_sdl2=disabled -Dnative_sdl3=disabled -Dnative_glfw=disabled -Dnative_xcb=disabled -Dnative_wayland=disabled`
   and `ninja -C build/dxvk` (native options are off only to skip pkg-config; SDL2 WSI comes from the
   cross file's `-DDXVK_WSI_SDL2`).
2. libadrenotools (github.com/bylaws/libadrenotools, with submodules): CMake with the NDK toolchain,
   API 29, arm64-v8a.
3. A Turnip adrenotools package; in use: **Turnip v27.0.0-R3** (Mesa c5ef4bdf, Vulkan 1.4.368), release
   v40 of github.com/StevenMXZ/Adreno-Tools-Drivers.
   `tools/package_dxvk.py` packs the bundle for the Releases page (licences and patch included, build paths
   removed, Turnip left out) and records its checksum in `android/dxvk/bundle.json`; `tools/setup_android.py`
   downloads or finds it, and gets Turnip from its author's release.
4. Bundle folder `..\third_party\android-dxvk`: `include/vulkan`, `include/vk_video`,
   `include/adrenotools`; `lib/libadrenotools.a`, `lib/liblinkernsbypass.a`, `lib/libdxvk_d3d9.so`
   (stripped), the four hook libraries (`libmain_hook.so`, `libhook_impl.so`, `libfile_redirect_hook.so`,
   `libgsl_alloc_hook.so`) and optionally `lib/libvulkan_freedreno.so`. `tools/build_android.py` uses it
   when present (`--dxvk DIR` to point elsewhere); without it the build is OpenGL-only as before.

**Measured on the Tab S8 Ultra** (6 Dec)
* Stock driver: Adreno 730, Vulkan 1.1.128, `textureCompressionBC` = 1 (the "stock lacks BC" note was
  wrong for this device). Turnip R3: Vulkan 1.4.368, BC/ETC2/ASTC, geometry shaders.
* GLaDOS wake-up scene at native resolution: GPU busy 99% (`/sys/class/kgsl/kgsl-3d0/gpu_busy_percentage`),
  main game thread ~50% of a core, DXVK threads 3-7%: **GPU-bound**. The GPU runs hot (79-80 C) and is
  thermally capped: 818 MHz top, cap seen at 492-734 MHz.
* Not tested yet: the OpenGL fallback with this build, custom driver zips, Half-Life 2.

**Upscaling (GSR 1, 25 Dec)**
A back buffer smaller than the screen is enlarged by Snapdragon GSR 1 (BSD-3, edge-direction
variant, `android/dxvk/dxvk-android.patch`, `shaders/dxvk_present_frag_gsr.frag`) in DXVK's present
blit; a multisampled back buffer is resolved first. The HUD is part of the game picture, so it is
upscaled too, unless Sharp HUD (the render scale, next section) is on. game.log: `Upscaler: GSR 1, WxH (N samples) -> WxH`
(written when the filter or a size changes, not when only the sample count does).
* env.txt: `P2_UPSCALER=gsr` (default) | `bilinear` | `split` (bilinear left, GSR right);
  `P2_UPSCALER_SHARPNESS=1.0..2.0` (default 2); `P2_UPSCALER_LIVE=<file>` holding
  `<mode> [sharpness] [native|scaled]` (the last word is `P2_HUD`), re-read every second, to compare
  while playing.
* Frame rate: the "FPS limit" button in the game's menus (touch or mouse) goes through 30, 40, 60, the rate of the
  screen when higher, and Off. It sets the game's own `fps_max` and is kept in `fps_limit.txt`; 60 unless changed (up
  to 0.1.1 a 120 Hz screen ran at up to 120). `fps_max` typed in the console works until the next start.
  `P2_IOS_MAX_FPS` in env.txt sets it for each launch (0: off).
* Resolution: Options > Video. With Vulkan the saved value (`update/cfg/video.txt`) is now used at
  launch; before, the port always forced the screen size.

GLaDOS wake-up, the same scripted 36 s replayed from one save, each run started at about 55 C
(average / slowest 3 s, FPS; 2x MSAA, shader detail Medium):

| Render resolution | Bilinear | GSR 1 |
|---|---|---|
| 2960x1848 (native) | 35 / 28 | - |
| 1972x1232 (2/3) | 50 / 43 | 56 / 49 |
| 1776x1108 (3/5) | - | 58 / 54 |
| 1480x924 (1/2) | 61 / 53 | 63 / 58 |

GSR was not slower than the plain blit in these runs; the two sets were taken in separate builds
and the GPU clock varies with temperature, so read a few FPS as noise. Cost per frame at native is
about 16 M GPU cycles (60 FPS would need ~960 MHz; 818 is the top and it is not held). The GPU
starts at 791 MHz and throttles to 421-640 within seconds. At 1/2 the main thread fills the frame
(CPU-bound). Quality: GSR gives clean edges where the plain blit is blocky; it adds no detail.

**Render scale: sharp HUD over a smaller scene (25 Dec, off by default)**
Portal 2 has one resolution for everything, so below native its letters are made for the small size and
then enlarged. The render scale separates the two.

*Switch:* the "Sharp HUD" button, top right while the game shows a menu (touch or mouse; not reachable with a
controller). It applies at once, also inside a level, and is remembered in `sharp_hud.txt` (data folder,
`on 1480 924`). While it is on, the resolution chosen in Options > Video becomes the size of the scene and the
game itself goes back to the size of the screen, which is what that menu then shows; switched off, the game
returns to the scene's size. At native resolution it changes nothing until a lower one is chosen.
`P2_RENDER_SCALE=0.5` in env.txt (0.25 to 0.99) turns it on for a launch without the button. Code:
`runtime/android/display_android.c` (state; runs `mat_setvideomode` through `exec p2_sharp_hud`), button in
`P2Activity` (`tools/android_apk.py`). game.log: `sharp HUD: on, scene 1480x924, game 2960x1848`.
Checked on the tablet: on and off in the main menu and in a level, another scene size (by console
command), and both kept after a restart. Not checked: choosing the size in the Video menu itself.

*How it works:*
1. The game starts at the screen size (the saved resolution is ignored) and lays out its HUD, menus and
   fonts for it.
2. DXVK gives every render target and depth buffer of the back buffer's size a smaller image
   (`D3D9RenderScale`, `d3d9_common_texture.h`) and scales viewports, scissors, clears and copies.
3. At the first HUD draw of a frame, the scene is enlarged with GSR 1 into a screen-sized image with its
   own stencil buffer, the HUD is drawn there, and that image is presented (`D3D9NativeHud`, `d3d9_device.h`).

The HUD is recognised by its draws: back buffer bound, 36-byte vertices, blending, no depth test. VGUI
masks overlapping windows with stencil (GREATEREQUAL), hence the stencil buffer. If depth-tested draws or
copies of the back buffer follow, the frame has another shape: the HUD goes back to being enlarged with
the scene until 30 frames in a row are clean (seen on an early screen at startup).
* game.log: `render scale: 0.50`, `Native HUD: ready, back buffer 2960x1848, scene 1480x924, ...`, `Native HUD: on`.
  `Native HUD: off` or `not a HUD draw` lines say why it is not used.
* Checked by screenshot on the Tab S8 Ultra at 0.5: main menu, loading screen, pause menu, subtitles, and
  five saves. Text is clearly sharper than with GSR; the scene looks the same as at 1480x924.
* The crosshair and net_graph look smaller than at 1480x924. **Expected, not a bug** (user decision, 25 Dec): they
  have a fixed size in pixels, so this is how the game draws them at native resolution.
* **Not checked**: open portals, water, gel, videos, long play. Effects that use pixel positions (vPos) could
  be misplaced, since DXVK does not convert those. Locking or uploading to a scaled surface is refused
  (game.log: `Not supported with a render scale`); not seen so far.
* While on, video.txt holds the full resolution. After removing `P2_RENDER_SCALE` or `sharp_hud.txt` by hand,
  check Options > Video (the button restores it by itself).

`P2_HUD=native` without a render scale only does step 3. The letters are still made for the small size, and
the text is **softer** than with GSR: not recommended, off by default.

Speed (GLaDOS save, 2x MSAA, seconds 6-26):

| | FPS | GPU clock |
|---|---|---|
| `P2_RENDER_SCALE=0.5` | 66.3 / 63.4 | 678 / 687 MHz |
| 1480x924, HUD enlarged with GSR | 54.6 / 54.7 | 492 / 492 MHz |
| Same session, `P2_HUD=native` | 65.3 / 63.2 | 762 / 734 MHz |
| Same session, `P2_HUD=scaled` | 66.8 / 67.2 | 653 / 687 MHz |

The first two rows are **not a fair comparison**: the GPU stayed at 492 MHz in both 1480x924 runs, at a lower
temperature (63 against 79 C), for an unknown reason. The last two alternated within one session: the
separate HUD costs about 3 FPS there. By clock x busy / FPS (few samples, rough) the render scale needs about
5-10% more GPU work per frame than 1480x924.

Tried and dropped: the engine's own `mat_viewportscale` (needs `sv_cheats 1`) also gives a sharp HUD at
native, but enlarges the scene without GSR and measured 57-59 FPS against 68 at 1480x924 in the one
comparable pair. The interface library's screen size function has a built-in override
(`vguimatsurface.so`, 0x73650), but its drawing code ignores it.

**MSAA (25 Dec)**, 1972x1232 with GSR, same save, one run each, seconds 6-36: off 66 FPS, 2x 58, 4x 46. 2x is
the recommended setting; 4x was hard to tell from it. The first seconds after a change stutter (believed:
pipelines rebuilt for the new sample count).

**Draw log**: with `P2_DRAWLOG=<file>` in env.txt, creating that file while the game runs writes the next
frame's render target changes, copies, clears and draws to game.log (`drawlog:`) and removes the file.

**Gel (paint blobs) frame rate (25 Dec)**
Flowing gel dropped to ~10 FPS. Profiled with simpleperf: ~64% of the main thread was in one
client.so function spinning until the blob workers finished or
`r_paintblob_timeout_for_recycling_fragments` (100 ms) expired, while the 3 workers got ~0.12 s of
CPU (guest threads run one at a time). Fix, now in the packaged launch arguments:
`r_paintblob_max_number_of_threads 1` (worst second after a gel drop 10-12 -> 36 FPS at the same
detail level) and `r_paintblob_highres_cube 0.8` (the detail levels set 1.4, visibly blocky).
Tested with orange gel only. `cpu_level 0` also avoids the drop but lowers all effects.
The same pattern (main thread spinning on workers) may exist elsewhere: a fairer guest gate
(`runtime/scheduler.c`) is the general fix, not attempted.

**CPU headroom**
The tablet's cores are comparable to a desktop Core i7-4790K, on which Portal 2 runs far above
200 FPS natively; we get about 55 in the gel room. Translated code, the guest gate and running one
game thread at a time are the costs. In a no-gel profile about 15% of the main thread was port
overhead (`rt_guest_poll`, TLS descriptor resolver, PLT, `rt_lookup`, `rt_dispatch`).

**Next (ideas, not started)**
1. CPU: reduce the port overhead above, then look at the translated code.
2. A 40 FPS lock, then optionally frame generation from finished frames (40 x 3 = 120 Hz); cost on
   this GPU unknown, adds input delay.
3. Render scale: check open portals, water and gel; then perhaps on by default. AA: 2x MSAA is enough (measured above); SMAA was dropped, it softens what GSR gets.
4. Cheap GPU measurements: Turnip `TU_DEBUG=gmem` vs `sysmem`, `P2_D3D9_VENDOR_ID=5143`,
   `r_portal_stencil_depth 1`; and why the GPU sometimes stays at 492 MHz while cool.
5. FSR 1 as an option. Temporal upscalers need motion vectors the game does not produce (they could
   perhaps be rebuilt from draw calls in DXVK: a large experiment).
6. Later: a BC (DXT) decoder only for drivers without BC (not needed on this tablet).

## Your devices

Galaxy Tab S8 Ultra (Snapdragon 8 Gen 1, Adreno 730, Android 16): tested. Galaxy S24 Ultra (8 Gen 3,
Adreno 750, Android 17): tested too. Both are Adreno, hence candidates for Turnip later; both use 4 KiB pages.
The runtime targets API 29 (Android 10) as a minimum; that does not limit newer phones. The manifest
targets SDK 34 on purpose (believed: Android 16 stops honouring a locked orientation on large screens
for apps targeting it; this game needs landscape; untested).

## Portal Stories: Mel (experimental, branch `mel-android`)

A second app, `com.p2recomp.mel`, made from your own copy of Portal Stories: Mel (free on Steam for
Portal 2 owners). It installs beside Portal 2 and has its own data and saves. It uses Mel's own 2021
Linux engine, as the Mac version does ([docs/mel.md](docs/mel.md) says what differs from Portal 2).

**The one-command setup (`setup-android.cmd`) does not build Mel.** Every step is by hand.

**Tested** on the Tab S8 Ultra only: menu, New Game, and all 22 `st_` maps load and run without a
crash. Not played through. Sound and save/load were not checked specifically.

1. Have Mel installed with Steam. In the Steam console, `download_depot 317400 317404` for the Linux
   engine (about 90 MB).
2. Get two 32-bit Linux libraries from Debian and put `libstdc++.so.6` and `libgcc_s.so.1` in one folder
   (a `.deb` is an `ar` archive holding a `data.tar.xz`):
   * <http://deb.debian.org/debian/pool/main/g/gcc-10/libstdc++6_10.2.1-6_i386.deb>
   * <http://deb.debian.org/debian/pool/main/g/gcc-10/libgcc-s1_10.2.1-6_i386.deb>
3. `config/local.json`:
   ```json
   { "game": "mel", "game_root": "<.../steamapps/common/Portal Stories Mel>",
     "linux_root": "<.../depot_317404>", "system_lib_dir": "<folder from step 2>",
     "steam_appid": 317400, "depot_id": 317404 }
   ```
4. Build as above with `--game mel`: `gameprep.py`, `build_android.py --release`, `android_apk.py`,
   then `android_data.py --game mel install` and `android_data.py --game mel data` (about 9 GB).

The dependencies and the DXVK bundle are the same as for Portal 2. The app is in `build/mel/android/`.

### Profile-guided build (optional)

`build_android.py` can optimise the app with a recording of your own play.

1. `build_android.py --game mel --release --pgo-generate --profile-list <list>`: `<list>` is a clang
   `-fprofile-list` file naming the functions to measure (the ones a `simpleperf` recording shows as
   busy). Measuring every function is too big to be practical.
2. Install, play. The app writes `pgo.profraw` in its data folder every 20 s. It **appends** a full
   snapshot each time, so the last one is the whole session (`tail -c <size of one snapshot>`), and the
   file grows while the game is open.
3. `llvm-profdata merge -o mel.profdata <snapshot>`, then `build_android.py --game mel --release
   --pgo-use mel.profdata --order-file <symbols, hottest first>`.

A profile belongs to one build of the converted code: record it again after the converter or the game
files change.

Measured on the Tab S8 Ultra (27 Dec 2026), one outdoor street scene in Mel, 1480x924 with Sharp HUD,
CPU capped by the tablet at 1843 MHz: 27-28 FPS before, 35-36 FPS after. The "after" build also has a
cheaper runtime poll, so the gain is not the profile alone. Other scenes and devices were not measured.

## Repository and history

Based on source-recomp 0.4.0 (upstream commit `0301551`). The first Android commit is the port as it stood
on 5 December 2026, then one commit per fix: `git log` lists them, `git diff 0301551` shows every change.

## Not documented / not verified yet

* **Exact tool versions**: NDK 30 and API 29 are known; JDK, CMake and build-tools versions used for the
  first working build are not recorded (`android_apk.py` found build-tools 36.0.0, platform android-37).
* **Believed, not confirmed**: troubleshooting 8 (env.txt / launch.args ignored), 10 (harmless log lines),
  the targetSdk 34 orientation reason, and why Roboto is not indexed (14).
* **Untested** (the tester finished the game, but these were not checked specifically): resume inside a level (the main menu works, 20), controller reconnect mid-level,
  save/load across restarts, long sessions (heat, memory), Bluetooth audio, the Galaxy S24 Ultra. Of the
  settings, only the resolution and Sharp HUD were checked to survive a restart.
* **One menu freeze** (5 Dec, a build with extra controller logging) was seen once and not reproduced.
* **Performance** (6 Dec, in play, after fix 18): 40-60 FPS on the Tab S8 Ultra at native 2960x1848,
  with a CPU-bound hitch every 20-30 s (cause not isolated). simpleperf (needs `adb shell setprop
  security.perf_harden 0`, until reboot; `simpleperf record --app com.p2recomp.portal2 -o /data/local/tmp/x.data`)
  shows guest-lock contention with the audio thread (`rt_guest_poll` ~12%, futex) and `rt_call_import`/
  `rt_lookup` ~10%. Not rechecked since the 25 Dec builds; current plan: "Vulkan renderer" > Next. In-game `cpu_level`
  was autodetected 0 (default 3); on the device it is currently 2 from testing.
  `P2_PROFILE` produced no file on Android in one try; not investigated.
* **Crash or close when loading a save** (reported 5 Dec, log overwritten by later test runs): reproduce,
  then `python tools/android_data.py crash`.
* `README-MAC-IOS.md`, `STATUS.md` and the project `CLAUDE.md` still describe Mac/iOS only.

## Known gaps

* **No touch controls** (the iOS ones are UIKit): SDL turns touches into mouse clicks; use a gamepad or
  keyboard and mouse.
* **Resolution**: OpenGL renders at the native screen size (2960x1848 on the tablet). With DXVK,
  Options > Video also offers 3/4, 2/3, 3/5 and 1/2 of the screen, enlarged with GSR 1. For a sharp HUD
  with a smaller scene, see "Render scale".
* **Steam** is the project's offline iOS stub: no achievements, cloud or multiplayer.
* Sound was not checked specifically; audio device changes and resume inside a level: untested.

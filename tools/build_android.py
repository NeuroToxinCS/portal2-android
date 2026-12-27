#!/usr/bin/env python3
"""Build a recompiled game as an Android shared library (libmain.so, arm64-v8a).

Same generated C as the macOS and iOS builds (tools/build_game.py: generation and
the object cache are reused unchanged), compiled with the Android NDK's clang and
linked with the dependencies built by android/deps/build_deps.py (SDL2, OpenAL Soft,
FreeType, gl4es). The platform layer is runtime/android (shim headers that stand in
for Apple's, and C ports of the Objective-C files of runtime/ios) and
android/main_android.c; the Steam stub, the minimal fontconfig and the GL/sRGB
adaptations are the iOS ones (runtime/ios/*.c).

    python tools/build_android.py --release [--game portal2] [--ndk PATH] [--reuse-generated]

Produces <build_dir>/android/lib/arm64-v8a/{libmain.so,libSDL2.so,libopenal.so}
(+ libmain.debug.so, the unstripped one, for symbolization) and
<build_dir>/android/assets/launch.args; tools/android_apk.py packs them in an APK.

--reuse-generated: use the generated C already in <build_dir>/gen (a previous lift,
possibly made with another --objdump spelling, which build_game.generate would
treat as a different key and lift again for ~20 minutes) as long as its manifest
and every file it lists exist.

This build has not been run on a device by its author: see README-ANDROID.md for the
state of the port and what to expect from the first runs.
"""
import argparse
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_game
import gameprep
import games
import language
import lift
import localconfig

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_API = 29   # Android 10: native ELF TLS (API 28 compiles every _Thread_local as emulated TLS, ~9% of the main thread); iconv, aligned_alloc, getifaddrs...
# runtime/ios/*.c compiled on Android: the offline Steam stub, the GLES3 shader/sRGB
# adaptations, case-insensitive path recovery, the minimal fontconfig, the menu/game
# state detector and the game profile. (Touch controls, gyro and back taps are
# Objective-C on iOS and have no Android version yet.)
IOS_SHARED = ['case_path.c', 'essl3.c', 'fontconfig_min.c', 'game_ios.c', 'game_state.c', 'settings.c', 'srgb.c',
              'steam_stub.c', 'steam_stub_generated.c']
# Warnings stay on, but not as errors: a newer clang than the one the runtime was
# written against must not stop the port on a new diagnostic.
WARNINGS = ['-Wall', '-Wextra', '-Wno-unknown-warning-option']


def find_ndk(given):
    candidates = []
    if given:
        candidates.append(Path(given))
    for name in ('ANDROID_NDK_HOME', 'ANDROID_NDK_ROOT', 'ANDROID_NDK', 'NDK'):
        if os.environ.get(name):
            candidates.append(Path(os.environ[name]))
    sdks = [os.environ.get('ANDROID_HOME'), os.environ.get('ANDROID_SDK_ROOT')]
    if os.environ.get('LOCALAPPDATA'):
        sdks.append(Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk')
    sdks += [Path.home() / 'Android/Sdk', Path.home() / 'Library/Android/sdk']
    for sdk in sdks:
        if sdk and (Path(sdk) / 'ndk').is_dir():
            candidates += sorted((p for p in (Path(sdk) / 'ndk').iterdir() if p.is_dir()), reverse=True)
    for candidate in candidates:
        if (candidate / 'toolchains/llvm/prebuilt').is_dir():
            return candidate
    sys.exit('build_android: Android NDK not found (--ndk PATH, or ANDROID_NDK_HOME, or an SDK with ndk/<version>)')


def toolchain(ndk):
    prebuilt = sorted((ndk / 'toolchains/llvm/prebuilt').iterdir())
    if not prebuilt:
        sys.exit(f'build_android: {ndk} has no toolchains/llvm/prebuilt/<host>')
    bin_dir = prebuilt[0] / 'bin'
    exe = '.exe' if sys.platform == 'win32' else ''
    tools = {name: bin_dir / f'{name}{exe}' for name in ('clang', 'clang++', 'llvm-objdump', 'llvm-strip', 'llvm-readelf')}
    for name, path in tools.items():
        if not path.is_file():
            sys.exit(f'build_android: {path} not found')
    return tools


def plugins_use_objdump(default_objdump):
    """build_game.generate_plugins lifts the PE plugins (Miles audio) with lift.generate_pe, whose objdump
    defaults to a bare `objdump`: not on PATH on Windows. Hand it the NDK's llvm-objdump (a caller that
    passes its own objdump keeps it)."""
    original = lift.generate_pe

    def generate_pe(image, tag, objdump=None, log=print):
        return original(image, tag, objdump=objdump or default_objdump, log=log)
    lift.generate_pe = generate_pe


def record_compile_errors(path):
    """build_game.compile_units shows the first 5 failed files, 4000 characters each. Keep every failed
    compiler command's full output in `path` (it wraps subprocess.run, which compile_units uses)."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text('')
    original = subprocess.run

    def run(command, *args, **kwargs):
        result = original(command, *args, **kwargs)
        if result.returncode and isinstance(command, (list, tuple)) and '-c' in command and isinstance(result.stderr, str):
            source = command[command.index('-o') - 1] if '-o' in command else '?'
            with open(path, 'a', encoding='utf-8', errors='replace') as log:
                log.write(f'===== {source}\n{result.stderr}\n')
        return result
    subprocess.run = run


def summarize_errors(path, limit=40):
    """The distinct `error:` lines of the recorded log (a header problem repeats in every file)."""
    import re
    seen, rows = set(), []
    for line in path.read_text(encoding='utf-8', errors='replace').splitlines():
        match = re.match(r'(.*?):(\d+):(\d+): (?:fatal )?error: (.*)', line)
        if not match:
            continue
        file, number, _, message = match.groups()
        file = file.replace('\\', '/').split('/sysroot/')[-1] if '/sysroot/' in file.replace('\\', '/') else file
        key = (file, message)
        if key not in seen:
            seen.add(key)
            rows.append(f'{file}:{number}: {message}')
    return rows[:limit], len(rows)


def summarize_link(text):
    """(undefined symbols with their first referencing object, other lld errors) from the linker output."""
    import re
    undefined, seen, others = [], set(), []
    lines = text.splitlines()
    for number, line in enumerate(lines):
        match = re.search(r'undefined symbol: (.+)', line)
        if match:
            name = match.group(1).strip()
            if name not in seen:
                seen.add(name)
                where = next((l.split('referenced by', 1)[1].strip() for l in lines[number + 1:number + 4] if 'referenced by' in l), '?')
                undefined.append((name, where.split(' ')[0].replace('\\', '/').rsplit('/', 1)[-1]))
        elif 'error:' in line and 'undefined symbol' not in line:
            others.append(line.strip())
    return undefined, others


def layout_stamp(build_dir):
    """Records which prepared modules <build_dir>/gen was generated from (hash of layout.json)."""
    return build_dir / 'gen/layout.sha256'


def reused_manifest(build_dir, layout):
    stamp = layout_stamp(build_dir)
    if not stamp.is_file() or stamp.read_text().strip() != build_game.digest(layout.read_bytes()):
        sys.exit(f'build_android: --reuse-generated: {build_dir}/gen was not generated from {layout} (another game release, or '
                 'an interrupted lift). Drop --reuse-generated to lift again (~20 minutes).')
    manifest = build_game.read_manifest(build_dir / 'gen/manifest.json')
    sources = build_dir / 'gen/src'
    if not manifest or not manifest.get('shards') or not (sources / 'dispatch.c').exists() \
            or not all((sources / name).exists() for name in manifest['shards']):
        sys.exit(f'build_android: --reuse-generated: {build_dir}/gen has no complete generated C (manifest.json and every '
                 'file it lists). Drop --reuse-generated to lift again (~20 minutes).')
    print(f'generated C reused: {manifest["functions"]} functions, {manifest["instructions"]} instructions, '
          f'{len(manifest["shards"])} files')
    return manifest


def base_flags(api):
    # -Ulinux -Uunix: clang defines `linux` in GNU mode on Android, and runtime/rt.h has a
    # parameter of that name.
    return [f'--target=aarch64-linux-android{api}', '-fPIC', '-Ulinux', '-Uunix']


def runtime_units(program, deps, dxvk, api=DEFAULT_API, opt='2', fast_memory=True):
    """[(source, flags)] of the port's own C, without the game (also compiled by tools/check_android.py)."""
    # _GNU_SOURCE for the runtime only (futimes, process_vm_readv... are declared behind it in bionic)
    memory = ['-DRT_FAST_MEMORY'] if fast_memory else []
    flags = [*base_flags(api), '-D_GNU_SOURCE', f'-O{opt}', '-g', *WARNINGS, *memory, '-Iruntime/android', '-Iruntime', '-Iruntime/ios',
             f'-I{deps}/include', f'-I{deps}/include/SDL2', f'-I{deps}/include/freetype2',
             # gl4es's GL/gl.h last: the NDK's GLES3 headers must win for <GLES3/gl3.h>
             '-idirafter', f'{deps}/include/gl4es',
             '-include', 'runtime/android/compat.h']
    if dxvk:
        flags += ['-DRT_DXVK', '-DRT_D3D9METAL_STATIC', f'-I{dxvk}/include']
    units = [(str(p), flags) for p in sorted(Path('runtime').glob('*.c'))]
    units += [(f'runtime/ios/{name}', flags) for name in IOS_SHARED]
    units += [(str(p), flags) for p in sorted(Path('runtime/android').glob('*.c'))]
    units.append(('src/main.c', flags + ['-Dmain=p2_main', f'-DRT_GAME_PROGRAM="{program}"']))
    units.append(('android/main_android.c', flags))
    return units


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--opt', default='1', choices=['0', '1', '2', '3'])
    ap.add_argument('--fast-memory', action='store_true', help='-DRT_FAST_MEMORY (docs/fast-path.md)')
    ap.add_argument('--release', action='store_true', help='--opt 2 --fast-memory, like build_game.py --release')
    ap.add_argument('--ndk', type=Path, help='NDK folder (default: ANDROID_NDK_HOME, else the newest under the SDK)')
    ap.add_argument('--api', type=int, default=DEFAULT_API, help=f'Android API level (default {DEFAULT_API})')
    ap.add_argument('--deps', type=Path, help='dependency prefix (default ../work/android-deps/arm64-v8a)')
    ap.add_argument('--dxvk', type=Path, help='DXVK bundle (include/, lib/; default ../third_party/android-dxvk if present): '
                    'Direct3D 9 through DXVK/Vulkan, see README-ANDROID "Vulkan renderer"')
    ap.add_argument('--objdump', help='LLVM objdump for the lift (default: the NDK\'s)')
    ap.add_argument('--reuse-generated', action='store_true', help='see above')
    pgo = ap.add_mutually_exclusive_group()
    pgo.add_argument('--pgo-generate', action='store_true',
                     help='measuring version for profile-guided optimisation: plays slower and writes <data>/pgo.profraw every 20 s')
    pgo.add_argument('--pgo-use', type=Path, metavar='PROFDATA', help='optimise with a profile merged by llvm-profdata')
    ap.add_argument('--profile-list', type=Path, help='with --pgo-generate: clang -fprofile-list file, the functions to measure')
    ap.add_argument('--order-file', type=Path, help='linker symbol order, hottest functions first: busy code on fewer pages')
    games.add_argument(ap)
    ap.add_argument('--layout', type=Path, help='default: <build_dir>/prep/layout.json of the game')
    ap.add_argument('--jobs', type=int, default=os.cpu_count() or 1)
    args = ap.parse_args()
    if args.release:
        args.opt, args.fast_memory = '2', True
    os.chdir(ROOT)
    config = localconfig.for_game(args.game)
    game = games.profile(config)
    build_dir = Path(game['build_dir'])
    out_dir = build_dir / 'android'
    args.layout = args.layout or build_dir / 'prep/layout.json'
    deps = (args.deps or ROOT.parent / 'work/android-deps/arm64-v8a').resolve()
    for needed in ('lib/libSDL2.so', 'lib/libopenal.a', 'lib/libfreetype.a', 'lib/libgl4es.a', 'include/SDL2/SDL.h'):
        if not (deps / needed).exists():
            sys.exit(f'build_android: {deps / needed} missing: run python android/deps/build_deps.py first')
    dxvk = (args.dxvk or ROOT.parent / 'third_party/android-dxvk').resolve()
    if args.dxvk or dxvk.is_dir():
        for needed in DXVK_FILES:
            if not (dxvk / needed).exists():
                sys.exit(f'build_android: {dxvk / needed} missing (DXVK bundle, README-ANDROID "Vulkan renderer")')
        print(f'DXVK bundle: {dxvk}')
    else:
        dxvk = None
        print('no DXVK bundle: OpenGL ES only')
    ndk = find_ndk(args.ndk)
    tools = toolchain(ndk)
    build_game.CLANG = str(tools['clang'])   # compile_units runs build_game.CLANG
    started = time.time()

    import json
    if not args.layout.is_file():
        present = sorted(p.name for p in build_dir.iterdir()) if build_dir.is_dir() else []
        sys.exit(f'build_android: {args.layout} does not exist (prepared game modules). {build_dir} contains: {present or "nothing"}.\n'
                 f'  Prepare them from your Linux depot: python tools/gameprep.py --game {game["name"]}\n'
                 '  The app cannot run without that folder either (tools/android_data.py copies it to the phone).')
    problem = gameprep.prep_problem(config, args.layout.parent)
    if problem:
        sys.exit(problem.rstrip())
    if args.reuse_generated:
        manifest = reused_manifest(build_dir, args.layout)
    else:
        layout_stamp(build_dir).unlink(missing_ok=True)
        layout = json.loads(args.layout.read_text())
        manifest, _ = build_game.generate(args.layout, layout, build_game.roots(layout, game['roots']), build_dir / 'gen',
                                          jobs=args.jobs, objdump=args.objdump or str(tools['llvm-objdump']))
        layout_stamp(build_dir).write_text(build_game.digest(args.layout.read_bytes()) + '\n')

    target, *_ = base = base_flags(args.api)
    memory = ['-DRT_FAST_MEMORY'] if args.fast_memory else []
    generated_flags = [*base, f'-O{args.opt}', '-gline-tables-only', *build_game.GENERATED_TUNING, *WARNINGS, *memory,
                       '-Iruntime']
    sources = build_dir / 'gen/src'
    units = runtime_units(game['program'], deps, dxvk, args.api, args.opt, args.fast_memory)
    # Like build_game.py: the profile's content is part of the object keys.
    profile, identity_suffix = [], ''
    if args.pgo_generate:
        profile = ['-fprofile-instr-generate', '-DRT_PGO_GENERATE']
        if args.profile_list:
            profile.append(f'-fprofile-list={args.profile_list.resolve().as_posix()}')
            identity_suffix = build_game.digest(args.profile_list.read_bytes())
    elif args.pgo_use:
        # -pgso=false: code the recording never reached keeps its normal optimisation.
        profile = [f'-fprofile-instr-use={args.pgo_use.resolve().as_posix()}', '-Wno-profile-instr-unprofiled',
                   '-Wno-profile-instr-out-of-date', '-mllvm', '-pgso=false']
        identity_suffix = build_game.digest(args.pgo_use.read_bytes())
    sections = ['-ffunction-sections'] if args.order_file else []
    generated_flags += [*profile, *sections]
    units = [(source, [*flags, *profile, *sections]) for source, flags in units]
    units += [(str(sources / name), generated_flags) for name in sorted(manifest['shards'])]
    units.append((str(sources / 'dispatch.c'), generated_flags))
    plugins_use_objdump(args.objdump or str(tools['llvm-objdump']))
    plugin_sources, _ = build_game.generate_plugins(config, build_dir / 'gen/pe')
    units += [(str(p), generated_flags) for p in plugin_sources]
    identity = subprocess.run([str(tools['clang']), '--version'], capture_output=True, text=True, check=True).stdout
    identity += identity_suffix
    cache = out_dir / ('obj-pgo-generate' if args.pgo_generate else 'obj')
    error_log = out_dir / 'compile-errors.txt'
    record_compile_errors(error_log)
    try:
        objects, compiled, cpu = build_game.compile_units(units, cache, args.jobs, identity)
    except SystemExit:
        rows, total = summarize_errors(error_log)
        print(f'\nbuild_android: compilation failed. {total} distinct errors; full output of every failed file: {error_log}')
        print('distinct errors (file:line: message):')
        print('\n'.join(rows))
        sys.exit(1)
    print(f'{compiled}/{len(units)} files compiled ({cpu:.0f} s CPU)')

    lib_dir = out_dir / 'lib/arm64-v8a'
    lib_dir.mkdir(parents=True, exist_ok=True)
    response = out_dir / 'link.rsp'
    build_game.write_link_response(response, objects)
    debug_so = lib_dir.parent / 'libmain.debug.so'
    # clang++ as the linker driver: OpenAL Soft is C++, and -static-libstdc++ puts libc++ in libmain.so
    # (hidden by --exclude-libs) so the APK needs no libc++_shared.so.
    link = [str(tools['clang++']), target, '-shared', '-static-libstdc++', '-o', str(debug_so), f'@{response}',
            str(deps / 'lib/libgl4es.a'), str(deps / 'lib/libfreetype.a'), str(deps / 'lib/libopenal.a'),
            *([str(dxvk / 'lib/libadrenotools.a'), str(dxvk / 'lib/liblinkernsbypass.a')] if dxvk else []),
            f'-L{deps}/lib', '-lSDL2', '-lOpenSLES', '-llog', '-landroid', '-ldl', '-lm', '-lz',
            '-Wl,-soname,libmain.so', '-Wl,--no-undefined', '-Wl,--exclude-libs,ALL',
            # Calls between our own files go straight to the function: without this each one
            # goes through the PLT (47,000 entries, 3.3% of the main thread).
            '-Wl,-Bsymbolic-functions',
            '-Wl,-z,max-page-size=16384', '-Wl,--build-id=sha1',
            *(['-fprofile-instr-generate'] if args.pgo_generate else []),
            *([f'-Wl,--symbol-ordering-file={args.order_file.resolve().as_posix()}', '-Wl,--no-warn-symbol-ordering']
              if args.order_file else [])]
    print('linking libmain.so ...')
    linked = subprocess.run(link, capture_output=True, text=True)
    if linked.returncode:
        link_log = out_dir / 'link-errors.txt'
        link_log.write_text(linked.stdout + linked.stderr, encoding='utf-8', errors='replace')
        undefined, others = summarize_link(linked.stderr)
        print(f'\nbuild_android: link failed; full output: {link_log}')
        print(f'{len(undefined)} undefined symbols:')
        print('\n'.join(f'  {name}  <- {where}' for name, where in undefined[:80]))
        if len(undefined) > 80:
            print(f'  ... and {len(undefined) - 80} more (see the file)')
        print('\n'.join(others[:15]))
        sys.exit(1)
    # The APK carries the stripped library; the unstripped one stays for symbolization.
    subprocess.run([str(tools['llvm-strip']), '--strip-unneeded', '-o', str(lib_dir / 'libmain.so'), str(debug_so)], check=True)
    for name in ('libSDL2.so', 'libhidapi.so'):   # SDL's JNI half (and its HID helper, when it was built)
        if (deps / 'lib' / name).exists():
            shutil.copy2(deps / 'lib' / name, lib_dir / name)
    for name in DXVK_LIBS:   # loaded at run time (dlopen, adrenotools hooks), never DT_NEEDED
        if dxvk and (dxvk / 'lib' / name).exists():
            shutil.copy2(dxvk / 'lib' / name, lib_dir / name)
        elif not dxvk and (lib_dir / name).exists():
            (lib_dir / name).unlink()   # an earlier DXVK build's copy
    check_needed(tools['llvm-readelf'], lib_dir)
    assets = out_dir / 'assets'
    assets.mkdir(parents=True, exist_ok=True)
    (assets / 'launch.args').write_text(''.join(f'{word}\n' for word in launch_args(game, config)))
    size = (lib_dir / 'libmain.so').stat().st_size
    print(f'{lib_dir / "libmain.so"}: {size / 1e6:.0f} MB stripped, {time.time() - started:.0f} s in total')
    print('next: python tools/android_apk.py')


# DXVK bundle layout (README-ANDROID "Vulkan renderer"); libvulkan_freedreno.so (bundled Turnip) is optional.
DXVK_FILES = ('include/vulkan/vulkan.h', 'include/adrenotools/driver.h', 'lib/libadrenotools.a', 'lib/liblinkernsbypass.a',
              'lib/libdxvk_d3d9.so', 'lib/libmain_hook.so', 'lib/libhook_impl.so', 'lib/libfile_redirect_hook.so',
              'lib/libgsl_alloc_hook.so')
DXVK_LIBS = ('libdxvk_d3d9.so', 'libmain_hook.so', 'libhook_impl.so', 'libfile_redirect_hook.so', 'libgsl_alloc_hook.so',
             'libvulkan_freedreno.so')

SYSTEM_LIBS = {'libc.so', 'libm.so', 'libdl.so', 'liblog.so', 'libandroid.so', 'libz.so', 'libOpenSLES.so', 'libGLESv2.so',
               'libGLESv3.so', 'libEGL.so', 'libstdc++.so'}


def check_needed(readelf, lib_dir):
    """Every DT_NEEDED of libmain.so must be a system library or sit next to it in the APK: a
    library recorded under another SONAME (libfoo.so.1) would only fail when the app starts."""
    out = subprocess.run([str(readelf), '-d', str(lib_dir / 'libmain.so')], capture_output=True, text=True, check=True).stdout
    needed = [line.split('[')[1].split(']')[0] for line in out.splitlines() if '(NEEDED)' in line]
    missing = [n for n in needed if n not in SYSTEM_LIBS and not (lib_dir / n).exists()]
    print('libmain.so needs:', ', '.join(needed))
    if missing:
        sys.exit(f'build_android: libmain.so needs {", ".join(missing)}, which is neither a system library nor in {lib_dir}')


def launch_args(game, config):
    """Arguments of a launch from the launcher (android/main_android.c adds the data
    folders). The language comes from tools/language.py at build time, as on iOS."""
    words = ['-game', game['mod'], '-novid', '-fullscreen']
    if game['mod'] in ('portal2', 'portal_stories'):
        # The video config autodetection saves r_portal_stencil_depth 0 for the Adreno
        # (an unknown GPU, low preset): portals then never show the view through them.
        # A +command runs after config.cfg, so it wins at every launch.
        words += ['+r_portal_stencil_depth', '2']
        # Gel: with the default 4 blob threads the main thread spins on workers that
        # cannot run (one guest thread at a time) and gel drops to ~10 FPS. The
        # finer mesh (engine default; the detail levels set 1.4) is cheap enough.
        words += ['+r_paintblob_max_number_of_threads', '1', '+r_paintblob_highres_cube', '0.8']
    return ['--', *words, *language.language_args(config, words)]


if __name__ == '__main__':
    main()

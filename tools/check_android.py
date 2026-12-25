#!/usr/bin/env python3
"""Compile the port's own code for Android, without any game file: its C and its Java.

    python tools/check_android.py [--deps DIR] [--dxvk DIR] [--sdk DIR] [--ndk DIR]

Finds compile errors in a few minutes instead of a full build; GitHub runs it on every push
(.github/workflows/ci.yml). It does not link, so a missing function is only found by the real
build. Without --dxvk, the headers come from a published DXVK package.
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import android_apk
import build_android
import build_game
import games
import setup_android

# Only for its headers, and fixed on purpose: android/dxvk/bundle.json can name a release that is not published yet.
HEADERS = ('https://github.com/NeuroToxinCS/portal2-android/releases/download/android-0.1.2/android-dxvk-3.2-p2.zip',
           '2d75b572a8ec047f230d4f6d21168ebd8cfba99e64f93bd94ab5b63b04e9b3f7')
OUT = Path('build/check')


def check_c(deps, dxvk, ndk):
    tools = build_android.toolchain(build_android.find_ndk(ndk))
    build_game.CLANG = str(tools['clang'])
    identity = subprocess.run([build_game.CLANG, '--version'], capture_output=True, text=True, check=True).stdout
    units = build_android.runtime_units(games.GAMES['portal2']['program'], deps, dxvk)
    _, compiled, _ = build_game.compile_units(units, OUT / 'obj', os.cpu_count() or 1, identity)
    print(f'C: {len(units)} files compile for Android ({compiled} compiled now)')


def check_java(deps, sdk):
    platform = android_apk.newest(android_apk.sdk_root(sdk) / 'platforms', 'android-*')
    if not platform:
        sys.exit('check_android: no Android platform in the SDK')
    package = android_apk.PACKAGE
    source = OUT / 'java' / package.replace('.', '/')
    source.mkdir(parents=True, exist_ok=True)
    (source / 'P2Activity.java').write_text(android_apk.ACTIVITY.format(package=package, libraries='"SDL2", "main"'), encoding='utf-8')
    (source / 'ImportActivity.java').write_text(android_apk.IMPORT_ACTIVITY.replace('@PACKAGE@', package), encoding='utf-8')
    files = [*map(str, (deps / 'SDL2-java').rglob('*.java')), *map(str, source.glob('*.java'))]
    (OUT / 'classes').mkdir(exist_ok=True)
    android_apk.run([android_apk.find_java_tool('javac'), '-encoding', 'UTF-8', '--release', '11', '-Xlint:-options',
                     '-classpath', platform / 'android.jar', '-d', OUT / 'classes', *files])
    print(f'Java: {len(files)} files compile ({platform.name})')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--deps', type=Path, default=setup_android.PREFIX, help='built by android/deps/build_deps.py')
    parser.add_argument('--dxvk', type=Path)
    parser.add_argument('--sdk', type=Path)
    parser.add_argument('--ndk', type=Path)
    args = parser.parse_args()
    deps, dxvk = args.deps.resolve(), args.dxvk and args.dxvk.resolve()
    os.chdir(build_android.ROOT)
    if not dxvk:
        dxvk = (OUT / 'dxvk').resolve()
        try:
            setup_android.extract(setup_android.download(HEADERS[0], OUT / 'dxvk.zip', HEADERS[1]), dxvk)
        except setup_android.Problem as problem:
            sys.exit(f'check_android: {problem}')
    check_c(deps, dxvk, args.ndk)
    check_java(deps, args.sdk)


if __name__ == '__main__':
    main()

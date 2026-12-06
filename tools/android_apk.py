#!/usr/bin/env python3
"""Pack the libraries of tools/build_android.py into an installable APK.

    python tools/android_apk.py [--game portal2] [--sdk PATH] [--out portal2.apk]

No Gradle: it calls the Android SDK's own tools (aapt2, d8, zipalign, apksigner) and the
JDK's javac, so what it needs is what Android Studio already installed:
  - <sdk>/platforms/android-<N>/android.jar  (N >= 30 preferred)
  - <sdk>/build-tools/<version>/             (aapt2, zipalign, lib/d8.jar, lib/apksigner.jar)
  - a JDK 11+ (JAVA_HOME, PATH, or Android Studio's bundled jbr)
Signed with ~/.android/debug.keystore (created with keytool when missing): a debug build
for your own devices.

The Java half is SDL2's own (SDLActivity & co, copied by android/deps/build_deps.py into
<deps>/SDL2-java) plus a four-line subclass generated here. The manifest asks for a
fullscreen landscape activity, extracted native libraries (the Steam stub is found by
dlopen of libmain.so's path) and OpenGL ES 3.
"""
import argparse
import os
import shutil
import subprocess
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import games
import localconfig

ROOT = Path(__file__).resolve().parent.parent
PACKAGE = 'com.p2recomp.portal2'
MANIFEST = '''<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="{package}"
    android:versionCode="1" android:versionName="0.4.0" android:installLocation="auto">
    <uses-feature android:glEsVersion="0x00030000" android:required="true" />
    <uses-feature android:name="android.hardware.touchscreen" android:required="false" />
    <uses-feature android:name="android.hardware.gamepad" android:required="false" />
    <uses-permission android:name="android.permission.INTERNET" />   <!-- no INTERNET: socket() fails with EPERM, the engine exits (status 100) -->
    <uses-permission android:name="android.permission.VIBRATE" />
    <!-- Optional public data folder /sdcard/Portal2 (android/main_android.c): "all files access" on
         Android 11+, the legacy storage permissions on Android 10 -->
    <uses-permission android:name="android.permission.MANAGE_EXTERNAL_STORAGE" />
    <uses-permission android:name="android.permission.READ_EXTERNAL_STORAGE" android:maxSdkVersion="29" />
    <uses-permission android:name="android.permission.WRITE_EXTERNAL_STORAGE" android:maxSdkVersion="29" />
    <application android:label="Portal 2" android:allowBackup="false" android:hasCode="true" android:debuggable="true"
        android:extractNativeLibs="true" android:largeHeap="true" android:hardwareAccelerated="true" android:isGame="true"
        android:resizeableActivity="false" android:requestLegacyExternalStorage="true">
        <activity android:name=".P2Activity" android:label="Portal 2" android:exported="true"
            android:launchMode="singleInstance" android:screenOrientation="sensorLandscape"
            android:theme="@android:style/Theme.NoTitleBar.Fullscreen"
            android:configChanges="layoutDirection|locale|orientation|uiMode|screenLayout|screenSize|smallestScreenSize|keyboard|keyboardHidden|navigation">
            <intent-filter>
                <action android:name="android.intent.action.MAIN" />
                <category android:name="android.intent.category.LAUNCHER" />
            </intent-filter>
        </activity>
    </application>
</manifest>
'''
ACTIVITY = '''package {package};

import android.content.Intent;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import java.io.File;
import org.libsdl.app.SDLActivity;

public class P2Activity extends SDLActivity {{
    // Game data lives in the public folder /sdcard/Portal2 (copied with any file manager or adb):
    // ask once for the storage permission. Skipped only for an old install whose data is still in
    // Android/data/<package>/files and has no public folder. The native side
    // (android/main_android.c) picks the folder.
    @Override
    protected void onCreate(Bundle state) {{
        super.onCreate(state);
        File own = getExternalFilesDir(null);
        if (own != null && new File(own, "game").isDirectory() && !new File("/storage/emulated/0/Portal2").exists()) return;
        if (Build.VERSION.SDK_INT >= 30) {{
            if (!Environment.isExternalStorageManager()) {{
                try {{
                    startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                             Uri.parse("package:" + getPackageName())));
                }} catch (Exception e) {{
                    startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION));
                }}
            }}
        }} else {{
            requestPermissions(new String[] {{ "android.permission.READ_EXTERNAL_STORAGE",
                                               "android.permission.WRITE_EXTERNAL_STORAGE" }}, 1);
        }}
    }}

    @Override
    protected String[] getLibraries() {{
        return new String[] {{ {libraries} }};
    }}
}}
'''


def sdk_root(given):
    for candidate in (given, os.environ.get('ANDROID_HOME'), os.environ.get('ANDROID_SDK_ROOT'),
                      os.environ.get('LOCALAPPDATA') and Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk',
                      Path.home() / 'Android/Sdk', Path.home() / 'Library/Android/sdk'):
        if candidate and (Path(candidate) / 'build-tools').is_dir():
            return Path(candidate)
    sys.exit('android_apk: Android SDK not found (--sdk PATH or ANDROID_HOME)')


def newest(folder, pattern='*'):
    items = sorted((p for p in Path(folder).glob(pattern) if p.is_dir()), key=lambda p: [int(x) if x.isdigit() else 0 for x in
                                                                                       p.name.replace('android-', '').replace('-', '.').split('.')])
    return items[-1] if items else None


def find_java_tool(name):
    exe = '.exe' if sys.platform == 'win32' else ''
    homes = [os.environ.get('JAVA_HOME')]
    for studio in ('C:/Program Files/Android/Android Studio', '/Applications/Android Studio.app/Contents',
                   '/opt/android-studio', str(Path.home() / 'android-studio')):
        homes += [f'{studio}/jbr', f'{studio}/jre']
    for home in homes:
        if home and (Path(home) / 'bin' / f'{name}{exe}').is_file():
            return str(Path(home) / 'bin' / f'{name}{exe}')
    found = shutil.which(name)
    if found:
        return found
    sys.exit(f'android_apk: {name} not found (install a JDK, set JAVA_HOME, or install Android Studio)')


def run(command, **kwargs):
    result = subprocess.run([str(c) for c in command], capture_output=True, text=True, **kwargs)
    if result.returncode:
        sys.exit(f'android_apk: {command[0]} failed:\n{result.stdout}{result.stderr}')
    return result


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--sdk', type=Path)
    ap.add_argument('--deps', type=Path, help='default ../work/android-deps/arm64-v8a')
    ap.add_argument('--out', type=Path, help='default <build_dir>/android/portal2.apk')
    games.add_argument(ap)
    args = ap.parse_args()
    os.chdir(ROOT)
    config = localconfig.for_game(args.game)
    game = games.profile(config)
    android = Path(game['build_dir']) / 'android'
    lib_dir = android / 'lib/arm64-v8a'
    if not (lib_dir / 'libmain.so').is_file():
        sys.exit(f'android_apk: {lib_dir / "libmain.so"} missing: run tools/build_android.py first')
    deps = (args.deps or ROOT.parent / 'work/android-deps/arm64-v8a').resolve()
    java_sources = deps / 'SDL2-java'
    if not java_sources.is_dir():
        sys.exit(f'android_apk: {java_sources} missing: run android/deps/build_deps.py first')
    sdk = sdk_root(args.sdk)
    platform = newest(sdk / 'platforms', 'android-*')
    tools = newest(sdk / 'build-tools')
    if not platform or not tools:
        sys.exit(f'android_apk: no platform or build-tools in {sdk} (SDK Manager)')
    android_jar = platform / 'android.jar'
    exe = '.exe' if sys.platform == 'win32' else ''
    aapt2, zipalign = tools / f'aapt2{exe}', tools / f'zipalign{exe}'
    d8_jar, signer_jar = tools / 'lib/d8.jar', tools / 'lib/apksigner.jar'
    for needed in (android_jar, aapt2, zipalign, d8_jar, signer_jar):
        if not needed.is_file():
            sys.exit(f'android_apk: {needed} not found')
    java, javac, keytool = find_java_tool('java'), find_java_tool('javac'), find_java_tool('keytool')
    print(f'SDK {sdk}, {platform.name}, build-tools {tools.name}')

    work = android / 'apk'
    shutil.rmtree(work, ignore_errors=True)
    (work / 'src/' / PACKAGE.replace('.', '/')).mkdir(parents=True)
    (work / 'classes').mkdir()
    (work / 'dex').mkdir()
    (work / 'AndroidManifest.xml').write_text(MANIFEST.format(package=PACKAGE), encoding='utf-8')
    libraries = [name[3:-3] for name in ('libhidapi.so', 'libSDL2.so', 'libmain.so') if (lib_dir / name).exists()]
    (work / 'src' / PACKAGE.replace('.', '/') / 'P2Activity.java').write_text(
        ACTIVITY.format(package=PACKAGE, libraries=', '.join(f'"{l}"' for l in libraries)), encoding='utf-8')

    # 1. manifest + assets (launch.args) -> base.apk
    base = work / 'base.apk'
    link = [aapt2, 'link', '-o', base, '-I', android_jar, '--manifest', work / 'AndroidManifest.xml',
            '--min-sdk-version', '29', '--target-sdk-version', '34']
    if (android / 'assets').is_dir():
        link += ['-A', android / 'assets']
    run(link)
    # 2. Java -> classes.dex
    sources = [str(p) for p in java_sources.rglob('*.java')] + [str(p) for p in (work / 'src').rglob('*.java')]
    run([javac, '-encoding', 'UTF-8', '--release', '11', '-Xlint:-options', '-classpath', android_jar,
         '-d', work / 'classes', *sources])
    classes = [str(p) for p in (work / 'classes').rglob('*.class')]
    run([java, '-cp', d8_jar, 'com.android.tools.r8.D8', '--lib', android_jar, '--min-api', '28', '--output', work / 'dex', *classes])
    # 3. add classes.dex and the libraries (stored: they are extracted at install, never decompressed at run time)
    unsigned = work / 'unsigned.apk'
    with zipfile.ZipFile(base) as source, zipfile.ZipFile(unsigned, 'w', zipfile.ZIP_DEFLATED) as target:
        for item in source.infolist():
            target.writestr(item, source.read(item.filename))
        target.write(work / 'dex/classes.dex', 'classes.dex')
        for lib in sorted(lib_dir.glob('*.so')):
            target.write(lib, f'lib/arm64-v8a/{lib.name}', compress_type=zipfile.ZIP_STORED)
    # 4. align, sign
    aligned = work / 'aligned.apk'
    run([zipalign, '-f', '-p', '4', unsigned, aligned])
    keystore = Path.home() / '.android/debug.keystore'
    if not keystore.is_file():
        keystore.parent.mkdir(parents=True, exist_ok=True)
        run([keytool, '-genkeypair', '-keystore', keystore, '-storepass', 'android', '-keypass', 'android', '-alias',
             'androiddebugkey', '-keyalg', 'RSA', '-keysize', '2048', '-validity', '10000', '-dname', 'CN=Android Debug,O=Android,C=US'])
    out = args.out or android / 'portal2.apk'
    run([java, '-jar', signer_jar, 'sign', '--ks', keystore, '--ks-pass', 'pass:android', '--key-pass', 'pass:android',
         '--ks-key-alias', 'androiddebugkey', '--out', out, aligned])
    print(f'{out}: {out.stat().st_size / 1e6:.0f} MB')
    print(f'adb install -r "{out}"')


if __name__ == '__main__':
    main()

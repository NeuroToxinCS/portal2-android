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
import zlib
import struct
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import games
import localconfig

ROOT = Path(__file__).resolve().parent.parent
PACKAGE = 'com.p2recomp.portal2'
# Per game: package, app name, import folder on internal storage, mod folder, data folders listed to the user.
APPS = {
    'portal2': (PACKAGE, 'Portal 2', 'Portal2', 'portal2', 'bin, platform, update, portal2, portal2_dlc1, portal2_dlc2'),
    'mel': ('com.p2recomp.mel', 'Portal Stories Mel', 'PortalMel', 'portal_stories',
            'bin, platform, portal2, portal2_dlc2, portal_stories'),
}
MANIFEST = '''<?xml version="1.0" encoding="utf-8"?>
<manifest xmlns:android="http://schemas.android.com/apk/res/android" package="{package}"
    android:versionCode="3" android:versionName="0.1.2" android:installLocation="auto">
    <uses-feature android:glEsVersion="0x00030000" android:required="true" />
    <uses-feature android:name="android.hardware.touchscreen" android:required="false" />
    <uses-feature android:name="android.hardware.gamepad" android:required="false" />
    <uses-permission android:name="android.permission.INTERNET" />   <!-- no INTERNET: socket() fails with EPERM, the engine exits (status 100) -->
    <uses-permission android:name="android.permission.VIBRATE" />
    <!-- Import folder /sdcard/Portal2 (android/main_android.c): "all files access" on Android 11+,
         the legacy storage permissions on Android 10 -->
    <uses-permission android:name="android.permission.MANAGE_EXTERNAL_STORAGE" />
    <uses-permission android:name="android.permission.READ_EXTERNAL_STORAGE" android:maxSdkVersion="29" />
    <uses-permission android:name="android.permission.WRITE_EXTERNAL_STORAGE" android:maxSdkVersion="29" />
    <application android:label="{label}" android:allowBackup="false" android:hasCode="true" android:debuggable="true"
        android:extractNativeLibs="true" android:largeHeap="true" android:hardwareAccelerated="true" android:isGame="true"
        android:resizeableActivity="false" android:requestLegacyExternalStorage="true" android:appCategory="game">
        <!-- ImportActivity (the launcher) moves files copied into /sdcard/Portal2 with a progress
             screen, then starts the game (P2Activity) -->
        <activity android:name=".ImportActivity" android:label="{label}" android:exported="true"
            android:screenOrientation="sensorLandscape" android:theme="@android:style/Theme.NoTitleBar.Fullscreen"
            android:configChanges="orientation|screenSize|screenLayout|keyboard|keyboardHidden|navigation">
            <intent-filter>
                <action android:name="android.intent.action.MAIN" />
                <category android:name="android.intent.category.LAUNCHER" />
            </intent-filter>
        </activity>
        <activity android:name=".P2Activity" android:label="{label}" android:exported="true"
            android:launchMode="singleInstance" android:screenOrientation="sensorLandscape"
            android:theme="@android:style/Theme.NoTitleBar.Fullscreen"
            android:configChanges="layoutDirection|locale|orientation|uiMode|screenLayout|screenSize|smallestScreenSize|keyboard|keyboardHidden|navigation">
        </activity>
    </application>
</manifest>
'''
ACTIVITY = '''package {package};

import android.os.Build;
import android.os.Bundle;
import android.view.MotionEvent;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.RelativeLayout;
import android.widget.TextView;
import org.libsdl.app.SDLActivity;

public class P2Activity extends SDLActivity {{
    // Whole screen: draw under the camera cutout and hide the status and navigation bars
    // (swipe shows them briefly). Without this the surface lost 79 rows (2960x1769) once the
    // bars appeared, while the game kept rendering 2960x1848: black border, bottom cut off.
    @Override
    protected void onCreate(Bundle state) {{
        super.onCreate(state);
        WindowManager.LayoutParams attributes = getWindow().getAttributes();
        attributes.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= 30
            ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
            : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setAttributes(attributes);
        immersive();
        addMenuButtons();
    }}

    // Buttons shown while the game shows a menu (runtime/android/display_android.c): Sharp HUD and
    // the frame rate limit. Never focused: the keyboard and the controller stay with the game.
    native String sharpHud(boolean toggle);   // text of the button, null: hidden
    native String fpsLimit(boolean toggle);
    interface Switch {{ String text(boolean toggle); }}
    void addMenuButtons() {{
        if (mLayout == null) return;
        float dp = getResources().getDisplayMetrics().density;
        LinearLayout column = new LinearLayout(this);
        column.setOrientation(LinearLayout.VERTICAL);
        addMenuButton(column, dp, this::sharpHud);
        addMenuButton(column, dp, this::fpsLimit);
        RelativeLayout.LayoutParams place = new RelativeLayout.LayoutParams(
            RelativeLayout.LayoutParams.WRAP_CONTENT, RelativeLayout.LayoutParams.WRAP_CONTENT);
        place.addRule(RelativeLayout.ALIGN_PARENT_RIGHT); place.addRule(RelativeLayout.ALIGN_PARENT_TOP);
        place.setMargins(0, (int) (24 * dp), (int) (24 * dp), 0);
        mLayout.addView(column, place);
    }}
    void addMenuButton(LinearLayout column, float dp, Switch action) {{
        Switch safe = toggle -> {{
            try {{ return action.text(toggle); }} catch (UnsatisfiedLinkError e) {{ return null; }}   // game not started yet
        }};
        TextView button = new TextView(this);
        button.setTextColor(0xffffffff); button.setTextSize(20); button.setBackgroundColor(0xa0202020);
        button.setPadding((int) (20 * dp), (int) (14 * dp), (int) (20 * dp), (int) (14 * dp));
        button.setFocusable(false); button.setVisibility(View.GONE);
        // Touch and mouse only, never the keyboard or the controller.
        button.setOnTouchListener((view, event) -> {{
            if (event.getAction() == MotionEvent.ACTION_UP && event.getX() >= 0 && event.getY() >= 0
                && event.getX() < view.getWidth() && event.getY() < view.getHeight()) {{
                safe.text(true); button.setText("Switching...");
            }}
            return true;
        }});
        LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        size.setMargins(0, 0, 0, (int) (12 * dp));
        column.addView(button, size);
        button.postDelayed(new Runnable() {{
            public void run() {{
                String text = safe.text(false);
                button.setVisibility(text != null ? View.VISIBLE : View.GONE);
                if (text != null && !text.contentEquals(button.getText())) button.setText(text);
                button.postDelayed(this, 700);
            }}
        }}, 700);
    }}

    @Override
    public void onWindowFocusChanged(boolean focus) {{
        super.onWindowFocusChanged(focus);
        if (focus) immersive();
    }}

    void immersive() {{
        Window window = getWindow();
        if (Build.VERSION.SDK_INT >= 30) {{
            window.setDecorFitsSystemWindows(false);
            WindowInsetsController controller = window.getInsetsController();
            if (controller != null) {{
                controller.hide(WindowInsets.Type.systemBars() | WindowInsets.Type.displayCutout());
                controller.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
            }}
        }} else {{
            window.getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        }}
    }}

    @Override
    protected String[] getLibraries() {{
        return new String[] {{ {libraries} }};
    }}
}}
'''

# Launcher: moves what was copied into /sdcard/Portal2 (file manager, USB cable) into the app's own
# Android/data/<package>/files, with a progress screen, then starts the game. The game cannot run
# from /sdcard/Portal2 itself: through MediaProvider's FUSE layer vaudio_miles crashes (SIGBUS).
# android/main_android.c keeps the same move as a fallback (P2Activity started directly).
IMPORT_ACTIVITY = r'''package @PACKAGE@;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.Settings;
import android.view.Gravity;
import android.view.View;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;

public class ImportActivity extends Activity {
    static final File SOURCE = new File("/storage/emulated/0/Portal2");
    TextView text; ProgressBar bar; Button first, second; boolean running;
    long total, done; int count, files, failed;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL); layout.setGravity(Gravity.CENTER);
        layout.setBackgroundColor(Color.BLACK); layout.setPadding(120, 0, 120, 0);
        text = new TextView(this); text.setTextColor(Color.WHITE); text.setTextSize(20); text.setGravity(Gravity.CENTER);
        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal); bar.setMax(1000);
        LinearLayout buttons = new LinearLayout(this); buttons.setGravity(Gravity.CENTER); buttons.setPadding(0, 40, 0, 0);
        first = new Button(this); second = new Button(this);
        buttons.addView(first); buttons.addView(second);
        layout.addView(text); layout.addView(bar); layout.addView(buttons);
        setContentView(layout);
        bar.setVisibility(View.GONE);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (running) return;
        boolean portal2 = SOURCE.isDirectory();
        if (portal2 && !allowed()) {
            show("A Portal2 folder was found in internal storage.\nPortal 2 needs \"All files access\" to move the game files from it.",
                 "Allow access", this::askPermission);
            return;
        }
        if (portal2 && hasFiles(SOURCE)) { offer(); return; }
        if (dataReady()) { startGame(); return; }
        show("Game files are missing.\n\nCopy them into a folder named Portal2 at the top of internal storage:\n"
             + "Portal2/game (from your Steam install: bin, platform, update, portal2, portal2_dlc1, portal2_dlc2),\n"
             + "Portal2/linux and Portal2/prep (from the build PC).\nThen start the game again.", null, null);
    }

    boolean dataReady() {
        File own = getExternalFilesDir(null);
        return own != null && new File(own, "game/portal2").isDirectory() && new File(own, "linux").isDirectory()
            && new File(own, "prep").isDirectory();
    }
    // Message, an optional action button, and always a Quit button.
    void show(String message, String action, Runnable onAction) {
        text.setText(message);
        bar.setVisibility(View.GONE);
        first.setVisibility(action != null ? View.VISIBLE : View.GONE);
        if (action != null) { first.setText(action); first.setOnClickListener(v -> onAction.run()); }
        second.setVisibility(View.VISIBLE); second.setText("Quit");
        second.setOnClickListener(v -> finishAndRemoveTask());
    }
    void offer() {
        text.setText("Looking at the Portal2 folder...");
        first.setVisibility(View.GONE); second.setVisibility(View.GONE);
        running = true;
        new Thread(() -> {
            total = 0; count = 0; measure(SOURCE);
            runOnUiThread(() -> {
                running = false;
                show(String.format("Found %d files (%.1f GB) in the Portal2 folder.\nThey will be moved into the game's own folder "
                     + "(Android/data/@PACKAGE@), replacing files with the same names.", count, total / 1e9),
                     "Move files and start game", this::startImport);
            });
        }).start();
    }
    void startImport() {
        running = true;
        first.setVisibility(View.GONE); second.setVisibility(View.GONE);
        bar.setVisibility(View.VISIBLE); bar.setProgress(0);
        text.setText("Moving game files...");
        new Thread(this::importAll).start();
    }

    boolean allowed() {
        if (Build.VERSION.SDK_INT >= 30) return Environment.isExternalStorageManager();
        return checkSelfPermission("android.permission.WRITE_EXTERNAL_STORAGE") == 0;
    }
    void askPermission() {
        if (Build.VERSION.SDK_INT >= 30) {
            try { startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION, Uri.parse("package:" + getPackageName()))); }
            catch (Exception e) { startActivity(new Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION)); }
        } else {
            requestPermissions(new String[] { "android.permission.READ_EXTERNAL_STORAGE", "android.permission.WRITE_EXTERNAL_STORAGE" }, 1);
        }
    }
    @Override
    public void onRequestPermissionsResult(int code, String[] names, int[] results) { onResume(); }

    static boolean hasFiles(File dir) {
        File[] list = dir.listFiles();
        if (list == null) return false;
        for (File f : list) if (f.isFile() || (f.isDirectory() && hasFiles(f))) return true;
        return false;
    }
    void measure(File dir) {
        File[] list = dir.listFiles();
        if (list != null) for (File f : list) { if (f.isDirectory()) measure(f); else { total += f.length(); count++; } }
    }
    void importAll() {
        files = 0; failed = 0; done = 0;
        File target = getExternalFilesDir(null);
        long started = System.currentTimeMillis();
        if (target != null) move(SOURCE, target);
        long seconds = (System.currentTimeMillis() - started) / 1000;
        android.util.Log.i("p2", "import: " + files + " files, " + (done >> 20) + " MB, " + failed + " failed, " + seconds + " s");
        runOnUiThread(() -> {
            running = false;
            if (failed > 0)
                show(failed + " file(s) could not be moved; they stay in Portal2 and are retried at the next launch.",
                     "Start game anyway", this::startGame);
            else if (dataReady()) startGame();
            else onResume();   // still incomplete: the missing-files message
        });
    }
    void move(File from, File to) {
        to.mkdirs();
        File[] list = from.listFiles();
        if (list == null) return;
        byte[] buffer = new byte[1 << 20];
        for (File f : list) {
            File dest = new File(to, f.getName());
            if (f.isDirectory()) { move(f, dest); f.delete(); continue; }
            long size = f.length();
            boolean ok = f.renameTo(dest);
            if (!ok) {
                File part = new File(to, f.getName() + ".p2part");
                long before = done;
                try (FileInputStream in = new FileInputStream(f); FileOutputStream out = new FileOutputStream(part)) {
                    for (int got; (got = in.read(buffer)) > 0;) { out.write(buffer, 0, got); done += got; progress(f); }
                    out.getFD().sync();
                    ok = true;
                } catch (Exception e) { android.util.Log.e("p2", "import: " + f + ": " + e); }
                done = before;
                ok = ok && (!dest.exists() || dest.delete()) && part.renameTo(dest);
                if (ok) f.delete(); else part.delete();
            }
            if (ok) { files++; done += size; } else failed++;
            progress(f);
        }
    }
    long shown;
    void progress(File current) {
        long now = System.currentTimeMillis();
        if (now - shown < 200) return;
        shown = now;
        final String line = String.format("Moving game files: %.1f / %.1f GB\n%s", done / 1e9, total / 1e9, current.getName());
        final int value = total > 0 ? (int) (done * 1000 / total) : 0;
        runOnUiThread(() -> { text.setText(line); bar.setProgress(value); });
    }
    void startGame() {
        startActivity(new Intent(this, P2Activity.class));
        finish();
    }
}
'''


def icon_png(ico):
    """The largest picture of a .ico as PNG bytes, or None (no Pillow needed: a PNG entry as
    it is, else a 32-bit bitmap rewritten)."""
    try:
        data = ico.read_bytes()
        count = struct.unpack_from('<H', data, 4)[0]
        entries = [struct.unpack_from('<BBBBHHII', data, 6 + 16 * i) for i in range(count)]
        width, height, _, _, _, bits, size, start = max(entries, key=lambda e: (e[0] or 256, e[5]))
        picture = data[start:start + size]
        if picture[:4] == b'\x89PNG':
            return picture
        header, w, h = struct.unpack_from('<Iii', picture, 0)
        if bits != 32 or struct.unpack_from('<H', picture, 14)[0] != 32:
            return None
        h //= 2   # colour rows followed by the transparency mask
        rows = bytearray()
        for y in range(h - 1, -1, -1):   # bitmaps are stored bottom-up, BGRA
            row = bytearray(picture[header + 4 * w * y:header + 4 * w * (y + 1)])
            row[0::4], row[2::4] = row[2::4], row[0::4]
            rows += b'\0' + row
        chunk = lambda kind, body: struct.pack('>I', len(body)) + kind + body + struct.pack('>I', zlib.crc32(kind + body))
        return (b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 6, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(bytes(rows), 9)) + chunk(b'IEND', b''))
    except (OSError, ValueError, struct.error):
        return None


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

    if game['name'] not in APPS:
        sys.exit(f'android_apk: no Android app for {game["name"]}')
    package, label, folder, mod, folders = APPS[game['name']]
    import_activity = (IMPORT_ACTIVITY.replace('bin, platform, update, portal2, portal2_dlc1, portal2_dlc2', folders)
                       .replace('game/portal2"', f'game/{mod}"').replace('Portal2', folder).replace('Portal 2', label)
                       .replace('@PACKAGE@', package))
    work = android / 'apk'
    shutil.rmtree(work, ignore_errors=True)
    (work / 'src/' / package.replace('.', '/')).mkdir(parents=True)
    (work / 'classes').mkdir()
    (work / 'dex').mkdir()
    (work / 'AndroidManifest.xml').write_text(MANIFEST.format(package=package, label=label), encoding='utf-8')
    libraries = [name[3:-3] for name in ('libhidapi.so', 'libSDL2.so', 'libmain.so') if (lib_dir / name).exists()]
    (work / 'src' / package.replace('.', '/') / 'P2Activity.java').write_text(
        ACTIVITY.format(package=package, libraries=', '.join(f'"{l}"' for l in libraries)), encoding='utf-8')
    (work / 'src' / package.replace('.', '/') / 'ImportActivity.java').write_text(
        import_activity, encoding='utf-8')

    # 1. manifest + assets (launch.args) -> base.apk
    base = work / 'base.apk'
    # The icon comes from the user's own copy of the game, never from the repository.
    icon = icon_png(Path(config.get('game_root', '')) / 'portal2.ico')
    resources = []
    if icon:
        (work / 'res/drawable-nodpi').mkdir(parents=True)
        (work / 'res/drawable-nodpi/icon.png').write_bytes(icon)
        run([aapt2, 'compile', '--dir', work / 'res', '-o', work / 'res.zip'])
        resources = [work / 'res.zip']
        manifest = work / 'AndroidManifest.xml'
        manifest.write_text(manifest.read_text(encoding='utf-8').replace(
            '<application ', '<application android:icon="@drawable/icon" '), encoding='utf-8')
    link = [aapt2, 'link', '-o', base, '-I', android_jar, '--manifest', work / 'AndroidManifest.xml',
            '--min-sdk-version', '29', '--target-sdk-version', '34']
    if (android / 'assets').is_dir():
        link += ['-A', android / 'assets']
    run(link + resources)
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
    keystore = Path(os.environ.get('P2_KEYSTORE') or Path.home() / '.android/debug.keystore')
    if not keystore.is_file():
        keystore.parent.mkdir(parents=True, exist_ok=True)
        run([keytool, '-genkeypair', '-keystore', keystore, '-storepass', 'android', '-keypass', 'android', '-alias',
             'androiddebugkey', '-keyalg', 'RSA', '-keysize', '2048', '-validity', '10000', '-dname', 'CN=Android Debug,O=Android,C=US'])
    out = args.out or android / 'portal2.apk'
    run([java, '-jar', signer_jar, 'sign', '--ks', keystore, '--ks-pass', 'pass:android', '--key-pass', 'pass:android',
         '--ks-key-alias', 'androiddebugkey', '--out', out, aligned])
    print(f'{out}: {out.stat().st_size / 1e6:.0f} MB')
    print(f'adb install -r --user 0 "{out}"')


if __name__ == '__main__':
    main()

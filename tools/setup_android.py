#!/usr/bin/env python3
"""Set up Portal 2 on an Android device from your own copy of the game (Windows).

Double-click setup-android.cmd, or:

    python tools/setup_android.py                 everything, step by step
    python tools/setup_android.py --check         only say what is there and what is missing
    python tools/setup_android.py --no-device     build the APK, do not touch any device
    python tools/setup_android.py --game-root DIR --linux-root DIR --dxvk-zip FILE

It asks before installing anything. Run it again after a problem: finished work is kept.
Downloads and builds stay in this folder (deps/, build/), except the Android SDK, Java and
Git, which are normal installs. The APK contains Valve's game code: keep it for yourself.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.request
import xml.etree.ElementTree as ElementTree
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import android_apk
import android_data
import build_android
import gameprep
import games
import localconfig

ROOT = Path(__file__).resolve().parent.parent
DEPS = ROOT / 'deps'
PREFIX = DEPS / 'android/arm64-v8a'
DXVK = DEPS / 'android-dxvk'
DEPOT = DEPS / 'depot_661'
CACHE = DEPS / 'downloads'
APK = ROOT / 'build/game/android/portal2.apk'
NDK = '30.0.16248370'
SDK_PACKAGES = {   # sdkmanager name: file that shows it is there
    'platform-tools': 'platform-tools/adb.exe',
    'platforms;android-37.0': 'platforms/android-37.0/android.jar',
    'build-tools;36.0.0': 'build-tools/36.0.0/aapt2.exe',
    f'ndk;{NDK}': f'ndk/{NDK}/build/cmake/android.toolchain.cmake',
    'cmake;3.31.6': 'cmake/3.31.6/bin/ninja.exe',
}
SDK_INDEX = 'https://dl.google.com/android/repository/repository2-3.xml'
PLUGINS = ('mssmp3.asi', 'mssvoice.asi', 'binkawin.asi')   # voices and music
GAME_FILES = ('portal2/pak01_dir.vpk', 'portal2/gameinfo.txt', android_data.REQUIRED)
BUILD_GB, TOOLS_GB, DEVICE_GB = 10, 5, 16


class Problem(Exception):
    """Something the user has to do; shown without a traceback."""


def say(text=''):
    print(text, flush=True)


def ask(question):
    while True:
        try:
            answer = input(f'{question} [y/n] ').strip().lower()
        except EOFError:
            return False
        if answer in ('y', 'yes', 'n', 'no'):
            return answer.startswith('y')


def run(arguments, what):
    """A command whose output the user sees."""
    if subprocess.run([str(a) for a in arguments], cwd=ROOT).returncode:
        raise Problem(f'{what} failed: the reason is in the lines above. Fix it, then run the setup again.')


def tool(script, *arguments, what):
    run([sys.executable, '-u', ROOT / script, *arguments], what)


# ---------------------------------------------------------------- downloads

def digest(path, algorithm='sha256'):
    value = hashlib.new(algorithm)   # not hashlib.file_digest: the tests also run on Python 3.9
    with open(path, 'rb') as file:
        while chunk := file.read(1 << 20):
            value.update(chunk)
    return value.hexdigest()


def download(url, target, expected, algorithm='sha256'):
    """`url` into `target`, kept only when its checksum is right."""
    if target.is_file() and digest(target, algorithm) == expected:
        return target
    target.parent.mkdir(parents=True, exist_ok=True)
    part = target.with_name(target.name + '.part')
    say(f'  downloading {url}')
    try:
        request = urllib.request.Request(url, headers={'User-Agent': 'Mozilla/5.0'})
        with urllib.request.urlopen(request, timeout=60) as response, open(part, 'wb') as out:
            shutil.copyfileobj(response, out, 1 << 20)
    except (OSError, urllib.error.URLError) as error:
        part.unlink(missing_ok=True)
        raise Problem(f'download failed ({error}). Check the connection, or save the file yourself as\n  {target}') from None
    if digest(part, algorithm) != expected:
        part.unlink()
        raise Problem(f'{url} is not the expected file (its checksum differs). Nothing was kept.')
    part.replace(target)
    return target


def extract(archive, folder):
    """A zip whose entries must all stay inside `folder`."""
    with zipfile.ZipFile(archive) as source:
        base = folder.resolve()
        for name in source.namelist():
            if not (base / name).resolve().is_relative_to(base):
                raise Problem(f'{archive}: unexpected path {name}')
        source.extractall(folder)


# ---------------------------------------------------------------- the game

def steam_libraries():
    """Steam's folders: the main one first (console downloads go there), then the libraries."""
    mains = []
    if sys.platform == 'win32':
        import winreg
        for hive, key, value in ((winreg.HKEY_CURRENT_USER, r'Software\Valve\Steam', 'SteamPath'),
                                 (winreg.HKEY_LOCAL_MACHINE, r'SOFTWARE\WOW6432Node\Valve\Steam', 'InstallPath')):
            try:
                with winreg.OpenKey(hive, key) as handle:
                    mains.append(Path(winreg.QueryValueEx(handle, value)[0]))
            except OSError:
                pass
    mains.append(Path('C:/Program Files (x86)/Steam'))
    folders = []
    for main in mains:
        folders.append(main)
        for listing in ('steamapps/libraryfolders.vdf', 'config/libraryfolders.vdf'):
            if (main / listing).is_file():
                folders += library_paths((main / listing).read_text(encoding='utf-8', errors='replace'))
    unique = {}
    for folder in folders:
        if folder.is_dir():
            unique.setdefault(os.path.normcase(folder.resolve()), folder)
    return list(unique.values())


def library_paths(text):
    return [Path(path.replace('\\\\', '\\')) for path in re.findall(r'"path"\s*"([^"]+)"', text)]


def game_problem(folder):
    missing = [name for name in GAME_FILES if not (folder / name).is_file() or not (folder / name).stat().st_size]
    if missing:
        return f'missing or empty: {", ".join(missing)}'
    missing = [name for name in PLUGINS if not (folder / 'bin/linux32' / name).is_file()]
    if missing:
        return f'missing audio plugins in bin/linux32: {", ".join(missing)}'
    return None


def find_game(given, config):
    candidates = [Path(given)] if given else [Path(p) for p in [config.get('game_root')] if p] + \
        [library / 'steamapps/common/Portal 2' for library in steam_libraries()]
    problems = []
    for folder in candidates:
        if folder.is_dir():
            problem = game_problem(folder)
            if not problem:
                return folder.resolve()
            problems.append(f'{folder}: {problem}')
    if problems:
        raise Problem('Portal 2 is there but not complete:\n  ' + '\n  '.join(problems) +
                      '\nIn Steam: right-click Portal 2 > Properties > Installed Files > Verify integrity of game files.')
    raise Problem('Portal 2 was not found. Install it with Steam, or run the setup with --game-root "folder of Portal 2".')


def depot_ok(folder):
    """Is `folder` the complete Linux depot of the supported release?"""
    pinned = json.loads((ROOT / games.GAMES['portal2']['depot']).read_text())['sha256']
    for name in pinned:   # cheap test first: this runs every few seconds while Steam downloads
        if not (folder / name).is_file():
            return False
    try:
        return all(digest(folder / name) == sha for name, sha in pinned.items())
    except OSError:   # Steam is still writing it
        return False


def find_depot(given, config):
    candidates = [given, DEPOT, config.get('linux_root')]
    candidates += [library / 'steamapps/content/app_620/depot_661' for library in steam_libraries()]
    return next((Path(folder).resolve() for folder in candidates if folder and depot_ok(Path(folder))), None)


def snapshot(folder):
    return sorted((str(p), p.stat().st_size, p.stat().st_mtime_ns) for p in folder.rglob('*') if p.is_file())


def copy_settled(source, target, wait=5, attempts=120):
    """Copy `source` once Steam has stopped writing it: only some of its files have a known checksum."""
    for _ in range(attempts):
        try:
            before = snapshot(source)
            time.sleep(wait)
            if snapshot(source) == before:
                shutil.rmtree(target, ignore_errors=True)
                shutil.copytree(source, target)
                if snapshot(source) == before:
                    return
        except OSError:   # a file Steam still has open, or just renamed
            pass
    raise Problem(f'the files in {source} keep changing or cannot be read. Wait for Steam to finish, then run the setup again.')


def get_depot(given, config):
    found = find_depot(given, config)
    if given and found != Path(given).resolve():
        raise Problem(f'{given} is not the supported Linux release of Portal 2 (or not complete).')
    if not found:
        pinned = json.loads((ROOT / games.GAMES['portal2']['depot']).read_text())
        command = f'download_depot 620 {pinned["depot_id"]} {pinned["manifest"]}'
        say('Portal 2\'s Linux files are needed (about 90 MB, from Steam, with your account).')
        say('  1. The Steam console opens now (Steam must be running and signed in).')
        say('  2. Paste this in the line at the bottom and press Enter (it is already copied):\n')
        say(f'       {command}\n')
        say('  Steam shows no progress. This window goes on by itself when the files are there.')
        say('  (Ctrl+C to stop; if nothing happens for 15 minutes, look for an error in the Steam console.)')
        subprocess.run('clip', input=command, text=True, check=False)
        os.startfile('steam://open/console')
        while not found:
            time.sleep(5)
            found = find_depot(None, config)
    if found == DEPOT.resolve() or given or found == Path(config.get('linux_root') or DEPOT).resolve():
        return found
    # Steam empties its download folder: keep a copy here.
    part = DEPOT.with_name('depot_661.part')
    copy_settled(found, part)
    if DEPOT.exists():   # ours, incomplete or of another release
        shutil.rmtree(DEPOT)
    part.replace(DEPOT)
    return DEPOT.resolve()


def write_config(game_root, linux_root):
    path = localconfig.DEFAULT_PATH
    config = localconfig.load()
    wanted = dict(config, game_root=game_root.as_posix(), linux_root=linux_root.as_posix(), steam_appid=620, depot_id=661)
    if wanted != config:
        path.write_text(json.dumps(wanted, indent=2) + '\n', encoding='utf-8')


# ---------------------------------------------------------------- tools

def plain_path(path):
    """Can Google's tools use this path? Java programs get their arguments in Windows' own code page (an Arabic
    name does not exist in the Western one), and cmd cuts sdkmanager.bat's path at characters such as &."""
    try:
        str(path).encode('mbcs' if sys.platform == 'win32' else 'utf-8')
    except UnicodeEncodeError:
        return False
    return not re.search(r'[&^%!]', str(path))


def sdk_folder():
    for name in ('ANDROID_HOME', 'ANDROID_SDK_ROOT'):
        if os.environ.get(name) and Path(os.environ[name]).is_dir() and plain_path(os.environ[name]):
            return Path(os.environ[name])
    usual = Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk'   # contains the user's name
    return usual if plain_path(usual) else Path(os.environ.get('SystemDrive', 'C:') + '/Android/Sdk')


def java_version(home):
    """Major version of a JDK folder, 0 when it is not a JDK."""
    if not (home / 'bin/javac.exe').is_file() or not (home / 'bin/java.exe').is_file():
        return 0
    try:
        text = subprocess.run([str(home / 'bin/javac.exe'), '-version'], capture_output=True, text=True, timeout=30)
    except (OSError, subprocess.TimeoutExpired):
        return 0
    match = re.search(r'javac (\d+)', text.stdout + text.stderr)
    return int(match[1]) if match else 0


def find_jdk():
    program_files = Path(os.environ.get('ProgramFiles', 'C:/Program Files'))
    homes = [Path(os.environ['JAVA_HOME'])] if os.environ.get('JAVA_HOME') else []
    homes.append(program_files / 'Android/Android Studio/jbr')
    for vendor in ('Microsoft', 'Eclipse Adoptium', 'Java', 'Zulu', 'Amazon Corretto'):
        homes += sorted((program_files / vendor).glob('*'), reverse=True)
    return next((home for home in homes if java_version(home) >= 17), None)


def find_git():
    found = shutil.which('git')
    if found:
        return Path(found)
    path = Path(os.environ.get('ProgramFiles', 'C:/Program Files')) / 'Git/cmd/git.exe'
    return path if path.is_file() else None


def missing_sdk():
    on_path = shutil.which('cmake') and shutil.which('ninja')   # build_deps.py takes those first
    return [name for name, proof in SDK_PACKAGES.items() if not (sdk_folder() / proof).is_file()
            and not (name.startswith('cmake') and on_path)]


def use_tools():
    """What the build scripts look for, in this process and the ones it starts."""
    os.environ['ANDROID_HOME'] = str(sdk_folder())
    os.environ['ANDROID_NDK_HOME'] = str(sdk_folder() / 'ndk' / NDK)
    if not plain_path(Path.home()):   # the key that signs the app: kept with the SDK, later updates need the same one
        os.environ['P2_KEYSTORE'] = str(sdk_folder() / 'debug.keystore')
    folders = []
    if find_jdk():
        os.environ['JAVA_HOME'] = str(find_jdk())
        folders.append(find_jdk() / 'bin')
    if find_git():
        folders.append(find_git().parent)
    folders.append(sdk_folder() / 'cmake/3.31.6/bin')
    os.environ['PATH'] = os.pathsep.join([*map(str, folders), os.environ['PATH']])


def winget(package, name):
    if not shutil.which('winget'):
        raise Problem(f'{name} is missing and winget is not available: install {name} yourself, then run the setup again.')
    # winget shows the licence terms itself; nothing is accepted here.
    run(['winget', 'install', '--exact', '--id', package, '--source', 'winget'], f'installing {name}')


def install_sdk(packages):
    manager = next((path for path in sorted((sdk_folder() / 'cmdline-tools').glob('*/bin/sdkmanager.bat'), reverse=True)), None)
    if not manager:
        say('  Android command-line tools (Google, about 150 MB)')
        try:
            with urllib.request.urlopen(SDK_INDEX, timeout=60) as response:
                name, sha = command_line_tools(response.read())
        except (OSError, urllib.error.URLError) as error:
            raise Problem(f'cannot reach Google\'s Android repository ({error}).') from None
        archive = download(SDK_INDEX.rsplit('/', 1)[0] + '/' + name, CACHE / name, sha, 'sha1')
        stage = CACHE / 'cmdline-tools'
        shutil.rmtree(stage, ignore_errors=True)
        extract(archive, stage)
        target = sdk_folder() / 'cmdline-tools/latest'
        if target.exists():
            raise Problem(f'{target} exists but has no sdkmanager. Rename or remove that folder, then run the setup again.')
        target.parent.mkdir(parents=True, exist_ok=True)
        # The SDK can be on another drive, where a move is a slow copy: aside first, then renamed.
        part = sdk_folder() / 'cmdline-tools.part'
        shutil.rmtree(part, ignore_errors=True)
        shutil.move(stage / 'cmdline-tools', part)
        part.replace(target)
        shutil.rmtree(stage, ignore_errors=True)
        manager = target / 'bin/sdkmanager.bat'
    say('  Google asks you to accept the licences of the Android SDK: read them, then type y.')
    run([manager, f'--sdk_root={sdk_folder()}', *packages], 'installing the Android SDK packages')
    left = missing_sdk()
    if left:
        raise Problem(f'still missing from the Android SDK: {", ".join(left)} (licence not accepted?)')


def command_line_tools(index):
    """(file, SHA-1) of the current Windows command-line tools in Google's package index."""
    for package in ElementTree.fromstring(index).iter('remotePackage'):
        if package.get('path') == 'cmdline-tools;latest':
            for archive in package.iter('archive'):
                if archive.findtext('host-os') == 'windows':
                    return archive.findtext('complete/url'), archive.findtext('complete/checksum')
    raise Problem('Google\'s index no longer lists the command-line tools: install Android Studio, then run the setup again.')


def get_tools():
    wanted = []
    if not find_git():
        wanted.append('Git (winget)')
    if not find_jdk():
        wanted.append('a Java JDK 21 from Microsoft (winget)')
    packages = missing_sdk()
    if packages:
        wanted.append(f'Android SDK packages in {sdk_folder()}: {", ".join(packages)}')
    if not wanted:
        say('  all there')
        return
    say('Missing:\n  - ' + '\n  - '.join(wanted))
    if not ask('Install them now?'):
        raise Problem('The build needs these tools.')
    if not find_git():
        winget('Git.Git', 'Git')
    if not find_jdk():
        winget('Microsoft.OpenJDK.21', 'Java')
    if not find_git() or not find_jdk():
        raise Problem('Git or Java is installed but not found yet: close this window and run the setup again.')
    use_tools()
    if packages:
        install_sdk(packages)


# ---------------------------------------------------------------- libraries

def bundle_record():
    return json.loads((ROOT / 'android/dxvk/bundle.json').read_text(encoding='utf-8'))


def bundle_stamp(record):
    return f'{record["dxvk"]["sha256"]} {record["turnip"]["sha256"]}'


def bundle_ready():
    stamp = DXVK / 'bundle.txt'
    return stamp.is_file() and stamp.read_text().strip() == bundle_stamp(bundle_record()) and \
        all((DXVK / name).is_file() for name in (*build_android.DXVK_FILES, 'lib/libvulkan_freedreno.so'))


def get_dxvk(given):
    if bundle_ready():
        say('  Vulkan renderer: ready')
        return
    record = bundle_record()
    dxvk, turnip = record['dxvk'], record['turnip']
    local = next((path for path in (given, CACHE / dxvk['file'], ROOT / dxvk['file'], ROOT / 'build/release' / dxvk['file'])
                  if path and Path(path).is_file()), None)
    if local:
        if digest(local) != dxvk['sha256']:
            raise Problem(f'{local} is not the {dxvk["file"]} this version of the project needs.')
    elif dxvk['url']:
        local = download(dxvk['url'], CACHE / dxvk['file'], dxvk['sha256'])
    else:
        raise Problem(f'{dxvk["file"]} is needed: download it from this project\'s Releases page and put it in\n  {ROOT}')
    say(f'  Turnip graphics driver by StevenMXZ (Mesa): {turnip["file"]}')
    driver = download(turnip['url'], CACHE / turnip['file'], turnip['sha256'])
    part = DXVK.with_name('android-dxvk.part')
    shutil.rmtree(part, ignore_errors=True)
    extract(local, part)
    with zipfile.ZipFile(driver) as archive:
        (part / 'lib/libvulkan_freedreno.so').write_bytes(archive.read(turnip['library']))
    (part / 'bundle.txt').write_text(bundle_stamp(record) + '\n')
    shutil.rmtree(DXVK, ignore_errors=True)
    part.replace(DXVK)
    say('  Vulkan renderer: ready')


def libraries_version():
    """Changes when gl4es's patch does: an updated project must rebuild it, not keep the old library."""
    sys.path.insert(0, str(ROOT / 'android/deps'))
    import build_deps
    return 'build_deps.py finished\n' + build_deps.gl4es_version()


def libraries_ready():
    done = PREFIX / 'complete.txt'
    return done.is_file() and done.read_text(encoding='utf-8') == libraries_version()


def get_libraries():
    if libraries_ready():
        say('  SDL, OpenAL, FreeType, gl4es: ready')
        return
    say('  building SDL, OpenAL, FreeType and gl4es (their sources are downloaded, a few minutes)')
    tool('android/deps/build_deps.py', '--prefix', PREFIX, what='building the libraries')
    (PREFIX / 'complete.txt').write_text(libraries_version(), encoding='utf-8')


# ---------------------------------------------------------------- build

def memory_gb():
    import ctypes

    class Status(ctypes.Structure):
        _fields_ = [('length', ctypes.c_ulong), ('load', ctypes.c_ulong)] + \
                   [(name, ctypes.c_ulonglong) for name in ('total', 'free', 'a', 'b', 'c', 'd', 'e')]
    status = Status(length=ctypes.sizeof(Status))
    ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(status))
    return status.total / 2**30, status.free / 2**30


def build_jobs():
    """Compilers at once: at most 8, one per processor, about 0.75 GB of free memory each."""
    return max(1, min(8, os.cpu_count() or 1, int(memory_gb()[1] / 0.75)))


def prepared(linux_root):
    """Is build/game/prep the supported release, prepared from the configured folder?"""
    prep = ROOT / 'build/game/prep'
    config = localconfig.for_game('portal2')
    if gameprep.prep_problem(config, prep) or not (prep / 'layout.json').is_file():
        return False
    first = json.loads((prep / 'plan.json').read_text())[0]['path']
    return Path(first).is_relative_to(linux_root)


def build(linux_root):
    if not prepared(linux_root):
        tool('tools/gameprep.py', '--game', 'portal2', what='preparing the game files')
    say(f'Translating and compiling the game with {build_jobs()} jobs. The first time takes about 25 minutes on a fast PC, '
        'an hour or more on a slow one,\nwith long silences. Later runs are quick. Keep the PC awake.')
    tool('tools/build_android.py', '--release', '--game', 'portal2', '--jobs', str(build_jobs()), '--deps', PREFIX,
         '--dxvk', DXVK, what='the build')
    tool('tools/android_apk.py', '--deps', PREFIX, what='packing the APK')


# ---------------------------------------------------------------- the device

def adb(*arguments):
    result = subprocess.run([str(sdk_folder() / 'platform-tools/adb.exe'), *arguments], capture_output=True, text=True,
                            encoding='utf-8', errors='replace')
    return result.returncode, (result.stdout + result.stderr).strip()


def wait_for_device():
    shown = None
    while True:
        rows = android_data.parse_devices(adb('devices')[1])
        ready = [serial for serial, state in rows if state == 'device']
        wanted = os.environ.get('ADB_SERIAL')
        if wanted in ready or len(ready) == 1 and not wanted:
            os.environ['ADB_SERIAL'] = wanted or ready[0]
            return
        if len(ready) > 1:
            message = 'Several devices are connected: leave only one plugged in.'
        elif any(state == 'unauthorized' for _, state in rows):
            message = 'Unlock the device and accept "Allow USB debugging".'
        else:
            message = ('Connect the device with a USB data cable. On the device: Settings > About > tap "Build number" 7 times,\n'
                       'then Settings > Developer options > turn on "USB debugging".')
        if message != shown:
            say(message + '\nWaiting for it (Ctrl+C to stop) ...')
            shown = message
        time.sleep(2)


def shell(command):
    code, text = adb('-s', os.environ['ADB_SERIAL'], 'shell', command)
    return text if code == 0 else ''


def check_device():
    if 'arm64-v8a' not in shell('getprop ro.product.cpu.abilist'):
        raise Problem('This device is not 64-bit ARM: the game cannot run on it.')
    api = shell('getprop ro.build.version.sdk')
    if api.isdigit() and int(api) < 29:
        raise Problem('This device is older than Android 10: the game cannot run on it.')
    say(f'  {shell("getprop ro.product.manufacturer")} {shell("getprop ro.product.model")}, Android '
        f'{shell("getprop ro.build.version.release")}')
    if not shell('ls -d /dev/kgsl-3d0 2>/dev/null'):
        say('  WARNING: no Qualcomm Adreno GPU found. The fast Vulkan renderer needs one; other devices get the\n'
            '  OpenGL ES renderer, which is slower and barely tested.')
        if not ask('Go on anyway?'):
            raise Problem('Stopped before installing anything on the device.')
    installed = shell(f'ls -d {android_data.DEVICE_DIR}/game/portal2 2>/dev/null')
    free = shell('df -k /sdcard | tail -1').split()
    if not installed and len(free) >= 4 and free[3].isdigit() and int(free[3]) / 2**20 < DEVICE_GB:
        raise Problem(f'The device needs about {DEVICE_GB} GB of free space, it has {int(free[3]) / 2**20:.0f} GB.')
    if shell(f'pidof {android_data.PACKAGE}'):
        raise Problem('Portal 2 is running on the device: save, quit it from its menu, then run the setup again.')


def install():
    user = shell('am get-current-user')   # not for every user: Dual Messenger would show a second copy
    code, text = adb('-s', os.environ['ADB_SERIAL'], 'install', '-r', '--user', user if user.isdigit() else '0', str(APK))
    if code or 'Success' not in text:
        if 'UPDATE_INCOMPATIBLE' in text:
            raise Problem('The device has a Portal 2 app built on another PC. Android does not update it with this one.\n'
                          'Uninstalling the old app also deletes its saves: copy them first if you want to keep them.')
        raise Problem(f'Android refused the app:\n{text}')
    say('  app installed')
    say('  copying the game (about 14 GB the first time; only changed files later)')
    tool('tools/android_data.py', 'data', what='copying the game files')
    tool('tools/android_data.py', 'check', what='checking the game files')


# ---------------------------------------------------------------- main

def check(args, config):
    """--check: what is there, nothing changed."""
    def line(name, value):
        say(f'  {"ok     " if value else "MISSING"}  {name}' + (f': {value}' if value and value is not True else ''))
    try:
        line('Portal 2', find_game(args.game_root, config))
    except Problem as problem:
        say(f'  MISSING  Portal 2: {problem}')
    line('Linux files, release of 7 December 2026', find_depot(args.linux_root, config))
    line('Git', find_git())
    line('Java JDK 17 or newer', find_jdk())
    left = missing_sdk()
    line('Android SDK packages' + (f' ({", ".join(left)})' if left else ''), None if left else sdk_folder())
    line('Vulkan renderer package', bundle_ready())
    line('SDL, OpenAL, FreeType, gl4es', libraries_ready())
    line('APK', APK if APK.is_file() else None)
    say(f'  free disk space: {shutil.disk_usage(ROOT).free / 2**30:.0f} GB; memory: {memory_gb()[0]:.0f} GB')


def folder_gb(folder):
    return sum(p.stat().st_size for p in folder.rglob('*') if p.is_file()) / 2**30


def check_computer():
    if len(str(ROOT)) > 100:
        raise Problem(f'The folder name is too long for Windows build tools: move the project to a shorter one, e.g. C:\\portal2\n  {ROOT}')
    if not plain_path(ROOT):
        raise Problem('Google\'s tools cannot read the name of this folder. Move the project to one with plain English letters, '
                      f'e.g. C:\\portal2\n  {ROOT}')
    total, _ = memory_gb()
    if total < 7:
        raise Problem(f'This PC has {total:.0f} GB of memory; the build needs 8 GB.')
    # What an earlier run already wrote does not need its space again.
    done = sum(folder_gb(ROOT / name) for name in ('build', 'deps'))
    need = max(2, round(BUILD_GB - done))
    free = shutil.disk_usage(ROOT).free / 2**30
    if free < need:
        raise Problem(f'{ROOT.anchor} has {free:.0f} GB free; the build needs {need} GB.')
    if missing_sdk():
        drive = next(folder for folder in (sdk_folder(), *sdk_folder().parents) if folder.exists())
        same = Path(drive.anchor) == Path(ROOT.anchor)
        if shutil.disk_usage(drive).free / 2**30 < TOOLS_GB + (need if same else 0):
            raise Problem(f'{drive.anchor} needs {TOOLS_GB + (need if same else 0)} GB free for the tools' +
                          (' and the build.' if same else '.'))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--no-device', action='store_true')
    parser.add_argument('--game-root', type=Path)
    parser.add_argument('--linux-root', type=Path)
    parser.add_argument('--dxvk-zip', type=Path)
    args = parser.parse_args()
    if sys.platform != 'win32':
        sys.exit('setup_android: Windows only for now; see "Build and run" in README-ANDROID.md.')
    os.chdir(ROOT)
    config = localconfig.load()
    use_tools()
    if args.check:
        check(args, config)
        return
    say('Portal 2 for Android: builds the app from your own copy of the game.\n'
        'The app contains Valve\'s game code: keep it for yourself, do not share it.\n')
    say('[1/6] This PC and Portal 2')
    check_computer()
    game_root = find_game(args.game_root, config)
    say(f'  {game_root}')
    say('[2/6] Build tools')
    get_tools()
    use_tools()
    say('[3/6] Portal 2\'s Linux files')
    linux_root = get_depot(args.linux_root, config)
    say(f'  {linux_root}')
    write_config(game_root, linux_root)
    say('[4/6] Libraries')
    get_dxvk(args.dxvk_zip)
    get_libraries()
    say('[5/6] Build')
    build(linux_root)
    if args.no_device:
        say(f'\nThe app is ready: {APK}\nRun the setup again without --no-device to put it on your device.')
        return
    say('[6/6] Your Android device')
    wait_for_device()
    check_device()
    if not ask('Install Portal 2 on this device?'):
        raise Problem('Nothing was installed on the device.')
    install()
    say('\nDone. Connect a controller and open Portal 2 on the device.\n'
        'Do not uninstall the app to update it: that deletes your saves. Run this setup again instead.')


if __name__ == '__main__':
    try:
        main()
    except Problem as problem:
        sys.exit(f'\nSTOPPED: {problem}')
    except KeyboardInterrupt:
        sys.exit('\nStopped. Run the setup again to go on.')

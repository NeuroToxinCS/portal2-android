#!/usr/bin/env python3
"""adb helper for the Android port: install the APK, copy the game data, run, read the log.

    python tools/android_data.py install            adb install -r the APK of tools/android_apk.py
    python tools/android_data.py data               copy prep, linux and game (~11.5 GB for Portal 2)
    python tools/android_data.py prep               copy only prep again (after tools/gameprep.py: ~80 MB)
    python tools/android_data.py env KEY=VALUE ...  write env.txt (P2_RENDERER=opengl, P2_IOS_MAX_FPS=30, ...)
    python tools/android_data.py run [seconds]      start the game, wait, then show the end of game.log
    python tools/android_data.py log                fetch game.log and print its last 80 lines
    python tools/android_data.py crash              the last native crash, with libmain.so frames resolved to functions and lines
    python tools/android_data.py check              is the game data complete (portal2_dlc2/scripts/editoritems.txt) on the PC and on the phone? copies it when only the phone lacks it
    python tools/android_data.py ls game/portal2_dlc2   list a folder of the app's data on the phone
    python tools/android_data.py args -condebug     write launch.args (one extra game argument per word; none = clear it)
    python tools/android_data.py console            the engine's own console log (needs the game argument -condebug), last 120 lines
    python tools/android_data.py perms              make everything adb copied readable by the app (adb creates it as the `shell` user;
                                                    without this the app gets "Permission denied"); `data` and `prep` do it too
    python tools/android_data.py shell              adb shell in the app's data folder

The data goes to /sdcard/Android/data/com.p2recomp.portal2/files (files copied by hand into
/sdcard/Portal2 are moved there at launch, android/main_android.c): the same folders as iOS's Documents (prep, linux, game),
and the same list of game folders (tools/games.py ios_data: no soundtrack, no sdk_content).
Several devices: ADB_SERIAL=<serial from `adb devices`>. `data` resumes: files already on the
device with the same size and date are skipped (adb push --sync).
"""
import argparse
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import android_apk
import games
import localconfig

ROOT = Path(__file__).resolve().parent.parent
PACKAGE = 'com.p2recomp.portal2'
DEVICE_DIR = f'/sdcard/Android/data/{PACKAGE}/files'


def find_adb():
    exe = '.exe' if sys.platform == 'win32' else ''
    for root in (os.environ.get('ANDROID_HOME'), os.environ.get('ANDROID_SDK_ROOT'),
                 os.environ.get('LOCALAPPDATA') and Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk',
                 Path.home() / 'Android/Sdk', Path.home() / 'Library/Android/sdk'):
        if root and (Path(root) / 'platform-tools' / f'adb{exe}').is_file():
            return str(Path(root) / 'platform-tools' / f'adb{exe}')
    return shutil.which('adb') or sys.exit('android_data: adb not found (SDK platform-tools, or put it on PATH)')


ADB = None


def current_user():
    """Android user on screen. Plain `adb install` adds the app for every user: on Samsung devices a second
    copy appears in Dual Messenger (user 95) and in the Secure Folder (user 150)."""
    text = adb('shell', 'am', 'get-current-user', check=False, capture=True).stdout.strip()
    return text if text.isdigit() else '0'


def adb(*arguments, check=True, capture=False):
    command = [ADB]
    if os.environ.get('ADB_SERIAL'):
        command += ['-s', os.environ['ADB_SERIAL']]
    command += [str(a) for a in arguments]
    result = subprocess.run(command, text=True, capture_output=capture)
    if check and result.returncode:
        sys.exit(f'android_data: {" ".join(command)} failed\n{result.stdout if capture else ""}{result.stderr if capture else ""}')
    return result


def parse_devices(text):
    """[(serial, state)] from the output of `adb devices`."""
    rows, listing = [], False
    for line in text.splitlines():
        if line.startswith('List of devices'):   # adb may print "* daemon ..." lines before it
            listing = True
            continue
        parts = line.split()
        if listing and len(parts) >= 2 and not line.startswith('*'):
            rows.append((parts[0], parts[1]))
    return rows


def select_device():
    """Fail at once, with the reason, when no usable device is connected (adb would otherwise
    wait for one forever); pick the only device, or demand ADB_SERIAL when there are several."""
    rows = parse_devices(adb('devices', capture=True).stdout)
    ready = [serial for serial, state in rows if state == 'device']
    wanted = os.environ.get('ADB_SERIAL')
    if wanted:
        if wanted not in ready:
            sys.exit(f'android_data: ADB_SERIAL={wanted} is not a connected, authorized device. adb devices: {rows or "none"}')
        return
    if len(ready) == 1:
        os.environ['ADB_SERIAL'] = ready[0]
        print(f'device: {ready[0]}')
        return
    if not ready:
        problems = ', '.join(f'{serial} is {state}' for serial, state in rows)
        sys.exit('android_data: no device ready (' + (problems or 'none connected') + '). On the phone: Settings > About phone > '
                 'tap Build number 7 times; Developer options > USB debugging on; plug in, accept "Allow USB debugging" '
                 '(use a data cable, set USB mode to File transfer). Check with: adb devices')
    sys.exit('android_data: several devices connected: set $env:ADB_SERIAL to one of ' + ', '.join(ready) +
             ' (PowerShell: $env:ADB_SERIAL="serial")')


def push_folder(local, remote):
    local = Path(local)
    if not local.is_dir():
        print(f'skipped (absent): {local}')
        return
    adb('shell', 'mkdir', '-p', remote)
    print(f'{local} -> {remote}')
    # "dir/." copies the contents into remote whether or not remote already exists.
    adb('push', '--sync', str(local) + os.sep + '.', remote)


def main():
    global ADB
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('command', choices=['install', 'data', 'prep', 'env', 'args', 'console', 'run', 'log', 'crash', 'check', 'ls', 'perms', 'shell'])
    ap.add_argument('rest', nargs='*')
    games.add_argument(ap)
    args, unknown = ap.parse_known_args()
    if unknown:
        # args/env take values that start with a dash (-condebug, -novid ...): argparse calls them unknown options.
        if args.command in ('args', 'env'):
            args.rest += unknown
        else:
            ap.error('unrecognized arguments: ' + ' '.join(unknown))
    os.chdir(ROOT)
    ADB = find_adb()
    config = localconfig.for_game(args.game)
    game = games.profile(config)
    global PACKAGE, DEVICE_DIR
    if game['name'] in android_apk.APPS:   # one app per game
        PACKAGE = android_apk.APPS[game['name']][0]
        DEVICE_DIR = f'/sdcard/Android/data/{PACKAGE}/files'
    android = Path(game['build_dir']) / 'android'
    if args.command != 'data' or not args.rest or args.rest[0] != 'check':
        select_device()

    if args.command == 'install':
        apk = android / 'portal2.apk'
        if not apk.is_file():
            sys.exit(f'android_data: {apk} missing: run tools/android_apk.py')
        adb('install', '-r', '--user', current_user(), apk)
    elif args.command == 'data':
        prep = Path(game['build_dir']) / 'prep'
        if not (prep / 'layout.json').is_file():
            sys.exit(f'android_data: {prep / "layout.json"} is missing: run python tools/gameprep.py --game {game["name"]} first '
                     '(the app cannot start without the prepared modules; nothing was copied).')
        game_root, linux_root = config.get('game_root'), config.get('linux_root')
        if not game_root or not linux_root:
            sys.exit('android_data: game_root and linux_root are not both set for this game (config/local.json, read from '
                     f'{localconfig.DEFAULT_PATH}; exists: {localconfig.DEFAULT_PATH.exists()}).\n'
                     f'  found: game_root={game_root!r}, linux_root={linux_root!r}\n'
                     '  the file looks like: {"game_root": "C:\\\\Program Files (x86)\\\\Steam\\\\steamapps\\\\common\\\\Portal 2", '
                     '"linux_root": "C:\\\\Users\\\\you\\\\...\\\\app_620\\\\depot_661"}')
        start = time.time()
        push_folder(Path(game['build_dir']) / 'prep', f'{DEVICE_DIR}/prep')
        push_folder(linux_root, f'{DEVICE_DIR}/linux')
        for folder in game['ios_data']:
            push_folder(Path(game_root) / folder, f'{DEVICE_DIR}/game/{folder}')
        push_pe_plugins(config)
        fix_permissions()
        print(f'data copied in {time.time() - start:.0f} s')
    elif args.command == 'prep':
        if not (Path(game['build_dir']) / 'prep/layout.json').is_file():
            sys.exit('android_data: build/.../prep/layout.json is missing: run python tools/gameprep.py first')
        push_folder(Path(game['build_dir']) / 'prep', f'{DEVICE_DIR}/prep')
        push_pe_plugins(config)
        fix_permissions()
    elif args.command == 'env':
        text = ''.join(f'{pair}\n' for pair in args.rest)
        size = push_text(text, android / 'env.txt', 'env.txt')
        print(f'env.txt ({size} bytes on the phone): {" ".join(args.rest) or "(empty)"}')
    elif args.command == 'args':
        text = ''.join(f'{word}\n' for word in args.rest)
        size = push_text(text, android / 'launch.args', 'launch.args')
        print(f'launch.args ({size} bytes on the phone): {" ".join(args.rest) or "(empty)"}')
    elif args.command == 'console':
        show_console(android, 120)
    elif args.command == 'run':
        seconds = int(args.rest[0]) if args.rest else 60
        if PACKAGE not in adb('shell', 'pm', 'list', 'packages', PACKAGE, capture=True).stdout:
            sys.exit(f'android_data: {PACKAGE} is not installed on this device: run `android_data.py install` first '
                     '(which needs tools/android_apk.py to have produced the APK).')
        adb('logcat', '-c')
        adb('shell', 'am', 'force-stop', PACKAGE)
        adb('shell', 'am', 'start', '-n', f'{PACKAGE}/.P2Activity')
        time.sleep(seconds)
        alive = process_alive()
        print(f'\nthe app is {"still running" if alive else "NOT running any more"} after {seconds} s')
        show_log(android)
        show_console(android, 40)
        if not alive:
            crash_report(android)
            show_exit_info()
    elif args.command == 'log':
        show_log(android)
    elif args.command == 'crash':
        crash_report(android)
        show_exit_info()
    elif args.command == 'check':
        check_game_data(config)
    elif args.command == 'perms':
        fix_permissions(show=True)
    elif args.command == 'ls':
        adb('shell', 'ls', '-la', f'{DEVICE_DIR}/{args.rest[0] if args.rest else ""}'.rstrip('/'), check=False)
    elif args.command == 'shell':
        subprocess.run([ADB, *(['-s', os.environ['ADB_SERIAL']] if os.environ.get('ADB_SERIAL') else []), 'shell',
                        f'cd {DEVICE_DIR} && exec sh'])


REQUIRED = 'portal2_dlc2/scripts/editoritems.txt'   # runtime/game_data.c: the game crashes without it


def device_size(path):
    """Size in bytes of a file on the phone, or None."""
    result = adb('shell', 'stat', '-c', '%s', path, capture=True, check=False)
    text = result.stdout.strip()
    return int(text) if result.returncode == 0 and text.isdigit() else None


def push_text(text, local, name):
    """Write a small file of the app's data folder (env.txt, launch.args) and open its permissions: adb creates it
    as the `shell` user, and the app is denied it otherwise (the app then ignores it, silently in older builds)."""
    local = Path(local)
    local.parent.mkdir(parents=True, exist_ok=True)
    local.write_text(text)
    adb('shell', 'mkdir', '-p', DEVICE_DIR)
    adb('push', local, f'{DEVICE_DIR}/{name}')
    adb('shell', 'chmod', 'a+rw', f'{DEVICE_DIR}/{name}', check=False)
    return device_size(f'{DEVICE_DIR}/{name}')


def push_pe_plugins(config):
    """The Miles audio plugins (mssmp3.asi decodes the MP3 voices, mssvoice.asi, binkawin.asi, mssmixer.mix) belong in
    <data>/linux/bin/linux32, where runtime/paths.c looks for bin/ files. For Portal 2 they are in the Steam install
    (game_root/bin/linux32), not in the Linux depot, so the plain `linux` copy lacks them and the voices stay silent.
    Same list and search order as build_game.generate_plugins (game_root first)."""
    import build_game
    roots = [Path(config[key]) / 'bin/linux32' for key in ('game_root', 'linux_root') if config.get(key)]
    remote_dir = f'{DEVICE_DIR}/linux/bin/linux32'
    adb('shell', 'mkdir', '-p', remote_dir)
    for name in build_game.PE_PLUGINS:
        source = next((root / name for root in roots if (root / name).is_file()), None)
        if not source:
            print(f'plugin {name}: not found (mssmixer.mix is Half-Life 2 only; the others matter)')
        elif device_size(f'{remote_dir}/{name}') == source.stat().st_size:
            print(f'plugin {name}: already on the phone')
        else:
            print(f'plugin {source} -> {remote_dir}/{name}')
            adb('push', source, f'{remote_dir}/{name}')


def fix_permissions(show=False):
    """adb creates folders and files as the `shell` user (owner 2000, group ext_data_rw). The app runs as its own
    user and gets "Permission denied" on them although it owns the folder: open them to everyone."""
    print('opening permissions of the copied data (chmod -R a+rwX) ...')
    adb('shell', f'chmod -R a+rwX {DEVICE_DIR} 2>/dev/null; echo done', check=False)
    if show:
        walk = [DEVICE_DIR, f'{DEVICE_DIR}/game', f'{DEVICE_DIR}/game/portal2_dlc2', f'{DEVICE_DIR}/game/{REQUIRED.rsplit("/", 1)[0]}']
        print(adb('shell', 'ls', '-ldn', *walk, capture=True, check=False).stdout.strip())


def app_reads(remote):
    """Can the app itself (its Android user, through run-as: the APK is a debug build) read the file?
    adb's own shell user can see files the app cannot. Returns (True/False/None, text)."""
    probe = adb('shell', 'run-as', PACKAGE, 'sh', '-c', f'"head -c 64 {remote} | wc -c"', capture=True, check=False)
    out = (probe.stdout + probe.stderr).strip()
    if probe.returncode == 0 and out.split()[-1:] == ['64']:
        return True, 'read 64 bytes'
    if 'not debuggable' in out or 'unknown package' in out or 'is not an application' in out:
        return None, out
    return False, out or f'exit code {probe.returncode}'


def check_game_data(config):
    """Where is editoritems.txt: the Steam install (game_root), another depot next to the Linux one, the phone?
    Copies it to the phone when the phone lacks it and some folder on the PC has it."""
    roots = []
    if config.get('game_root'):
        roots.append(('game_root', Path(config['game_root'])))
    if config.get('linux_root'):
        parent = Path(config['linux_root']).parent   # .../app_620/depot_661 -> its sibling depots
        if parent.is_dir():
            roots += [(depot.name, depot) for depot in sorted(parent.glob('depot_*')) if depot != Path(config['linux_root'])]
    found = []
    for name, root in roots:
        target = root / REQUIRED
        size = target.stat().st_size if target.is_file() else None
        print(f'PC  {name:12s} {target}: ' + ('absent' if size is None else f'{size} bytes' + (' (EMPTY)' if size == 0 else '')))
        if size:
            found.append(target)
    remote = f'{DEVICE_DIR}/game/{REQUIRED}'
    on_phone = device_size(remote)
    print(f'PHONE {remote}: ' + ('absent' if on_phone is None else f'{on_phone} bytes' + (' (EMPTY)' if on_phone == 0 else '')))
    if on_phone:
        walk = [DEVICE_DIR, f'{DEVICE_DIR}/game', f'{DEVICE_DIR}/game/portal2_dlc2', f'{DEVICE_DIR}/game/portal2_dlc2/scripts', remote]
        print('      owner/mode of each folder on the way (the app is neither owner 2000 nor in group 1078 unless "others" may read):')
        for line in adb('shell', 'ls', '-ldn', *walk, capture=True, check=False).stdout.strip().splitlines():
            print('      ' + line)
        ok, detail = app_reads(remote)
        print(f'run-as {PACKAGE} reads it: ' + {True: 'yes', False: 'NO', None: 'unknown'}[ok] + f' ({detail})')
        print('(run-as is NOT the running app: it can read files the app is denied. game.log "Reason:" is the real test.)')
        if ok:
            print('If game.log still says Permission denied: python tools/android_data.py perms, then run again.')
        elif ok is False:
            print('The file is on the phone but the app cannot read it: a permission problem of the shared-storage folder, '
                  'not missing data. Send me the lines above.')
        return
    if not found:
        print('\nNo non-empty copy on the PC. The game needs the real file. In Steam: Portal 2 > Properties > Installed Files >'
              ' Verify integrity of game files; or in the Steam console: download_depot 620 621 (it lands in'
              ' steamapps/content/app_620/depot_621, next to your depot_661; this command looks there too). Then run check again.')
        return
    print(f'\ncopying {found[0]} to the phone ...')
    adb('shell', 'mkdir', '-p', remote.rsplit('/', 1)[0])
    adb('push', found[0], remote)
    print(f'now {device_size(remote)} bytes on the phone')


def find_tool(name):
    sys.path.insert(0, str(ROOT / 'tools'))
    import build_android
    ndk = build_android.find_ndk(None)
    exe = '.exe' if sys.platform == 'win32' else ''
    path = sorted((ndk / 'toolchains/llvm/prebuilt').iterdir())[0] / 'bin' / f'{name}{exe}'
    if not path.is_file():
        sys.exit(f'android_data: {path} not found')
    return str(path)


def crash_report(android):
    """The last native crash of the device's crash buffer; frames inside libmain.so are resolved with the
    unstripped build/.../android/lib/libmain.debug.so (same build id as the installed library)."""
    import re
    text = adb('logcat', '-b', 'crash', '-d', capture=True, check=False).stdout
    blocks = text.split('Build fingerprint')
    if len(blocks) < 2:
        print('no native crash in the device crash buffer (a Java exception: adb logcat -d -s AndroidRuntime)')
        return
    block = blocks[-1]
    for pattern in (r'Timestamp: .*', r'pid: .*', r'signal \d+ .*', r'Abort message: .*', r'Cause: .*', r'    x0 .*|    lr .*'):
        for match in re.findall(r'(?m)^.*?F DEBUG\s*:\s*(' + pattern + ')', block)[:1]:
            print(match.strip())
    frames = []
    for number, address, path, rest in re.findall(r'#(\d+) pc ([0-9a-f]+)\s+(\S+)(.*)', block):
        build = re.search(r'BuildId: ([0-9a-f]+)', rest)
        symbol = re.match(r'\s*\((?!BuildId)([^)]*)\)', rest)
        frames.append((number, address, path, symbol.group(1) if symbol else '', build.group(1) if build else ''))
    debug = android / 'lib/libmain.debug.so'
    ours = [(number, address) for number, address, path, _, _ in frames if path.endswith('libmain.so')]
    resolved = {}
    if ours and debug.is_file():
        installed = next((b for _, _, path, _, b in frames if path.endswith('libmain.so') and b), '')
        built = subprocess.run([find_tool('llvm-readelf'), '-n', str(debug)], capture_output=True, text=True).stdout
        match = re.search(r'Build ID: ([0-9a-f]+)', built)
        if installed and match and match.group(1) != installed:
            print(f'\nWARNING: the installed libmain.so (build id {installed[:12]}...) is not the one in {debug} '
                  f'({match.group(1)[:12]}...): rebuild, apk, install again before trusting the lines below.')
        out = subprocess.run([find_tool('llvm-addr2line'), '-a', '-f', '-C', '-i', '-e', str(debug), *[f'0x{a}' for _, a in ours]],
                             capture_output=True, text=True).stdout.splitlines()
        current = None
        for line in out:
            if line.startswith('0x'):
                current = int(line, 16)
                resolved[current] = []
            elif current is not None:
                resolved[current].append(line)
    elif ours:
        print(f'\n({debug} is missing: run tools/build_android.py to resolve libmain.so frames)')
    print('\nbacktrace:')
    for number, address, path, extra, _ in frames:
        name = path.rsplit('/', 1)[-1]
        if path.endswith('libmain.so') and int(address, 16) in resolved:
            pairs = resolved[int(address, 16)]
            detail = ' <- '.join(f'{pairs[i]} ({pairs[i + 1].rsplit(chr(92), 1)[-1].rsplit("/", 1)[-1]})' for i in range(0, len(pairs) - 1, 2))
            print(f'  #{number} libmain.so+0x{address}: {detail}')
        else:
            print(f'  #{number} {name}+0x{address} {extra}'.rstrip())


def show_console(android, tail):
    """The engine's console log: written by the game argument -condebug into the user-data overlay."""
    remote = f'{DEVICE_DIR}/portal2-userdata/portal2/console.log'
    local = android / 'console.log'
    result = adb('pull', remote, local, check=False, capture=True)
    if not local.is_file() or result.returncode:
        print('\n(no engine console.log: add the game argument with  python tools/android_data.py args -condebug)')
        return
    lines = local.read_text(encoding='utf-8', errors='replace').splitlines()
    print(f'\n--- engine console ({local}, {len(lines)} lines), last {tail}:')
    print('\n'.join(lines[-tail:]))


def show_exit_info():
    """Why Android says the last process of the app ended (ApplicationExitInfo: native crash, killed for
    memory, ANR, the app's own exit...), plus any kill record in the event log."""
    import re
    dump = adb('shell', 'dumpsys', 'activity', 'exit-info', PACKAGE, capture=True, check=False).stdout
    entries = re.split(r'(?m)^\s*ApplicationExitInfo #\d+:\s*$', dump)[1:]
    print('\nhow Android says the last process ended:')
    if not entries:
        print('  (no exit record: the app has not died since install, or this Android hides it)')
    else:
        for line in entries[0].strip().splitlines()[:8]:
            print('  ' + line.strip())
    events = adb('logcat', '-b', 'events', '-d', capture=True, check=False).stdout
    kills = [l.strip() for l in events.splitlines() if PACKAGE in l and ('am_kill' in l or 'am_proc_died' in l or 'am_crash' in l)]
    for line in kills[-3:]:
        print('  event: ' + line)


def process_alive():
    return bool(adb('shell', 'pidof', PACKAGE, capture=True, check=False).stdout.strip())


def show_log(android):
    android.mkdir(parents=True, exist_ok=True)
    local = android / 'game.log'
    adb('pull', f'{DEVICE_DIR}/game.log', local, check=False)
    if local.is_file():
        lines = local.read_text(encoding='utf-8', errors='replace').splitlines()
        print(f'--- {local} ({len(lines)} lines), last 80:')
        print('\n'.join(lines[-80:]))
    else:
        print('no game.log on the device yet (did the app start? try: adb logcat -s p2 SDL DEBUG AndroidRuntime)')
    crash = adb('logcat', '-d', '-s', 'AndroidRuntime:E', 'DEBUG:*', 'p2:*', capture=True, check=False)
    if crash.stdout.strip():
        print('--- logcat (errors, native crash, p2):')
        print('\n'.join(crash.stdout.splitlines()[-60:]))


if __name__ == '__main__':
    main()

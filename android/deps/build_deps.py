#!/usr/bin/env python3
"""Host dependencies of the Android port, built for arm64-v8a with the NDK.

    python android/deps/build_deps.py [--ndk PATH] [--api 28] [--prefix DIR]

Same pinned sources as ios/deps/build.sh: SDL2 2.30.9, FreeType 2.13.3 and gl4es at
the commit of gl4es-ios.patch (applied unchanged: it is not iOS specific), plus
OpenAL Soft 1.23.1 (Apple's OpenAL.framework has no Android counterpart).
Built into ../work/android-deps/arm64-v8a next to the repository, where
tools/build_android.py looks:

    lib/libSDL2.so (+ libhidapi.so if SDL builds it)   shared: SDLActivity's JNI lives in it
    lib/libopenal.a      static, linked into libmain.so (its SONAME would not resolve in an APK)
    lib/libfreetype.a    static
    lib/libgl4es.a       static (OpenGL 2.1 on OpenGL ES; GLES functions come from set_getprocaddress)
    include/...          headers; the SDL Java sources are copied to <prefix>/SDL2-java

Needs: python 3, git, and CMake + Ninja (Android SDK Manager > SDK Tools > CMake installs both;
found under <sdk>/cmake/<version>/bin if they are not on PATH), network access.
Per-library logs: <prefix>/../log-<name>.txt.
"""
import argparse
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tarfile
import urllib.error
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
GL4ES_COMMIT = 'a025615bc79ac43ec911dced8fe5b8eb45a0b72d'
GL4ES_URL = 'https://github.com/ptitSeb/gl4es.git'
GL4ES_PATCH = HERE.parent.parent / 'ios/deps/gl4es-ios.patch'
GL4ES_STAMP = 'p2-patch.txt'   # in gl4es's source folder: gl4es_version() of the patch applied to it
# name: (archive file name, [urls tried in order]). If every url fails, download the file by hand with a
# browser and put it in <work>/src/ under that name: the script uses it as is.
ARCHIVES = {
    'SDL2': ('SDL2-2.30.9.tar.gz', ['https://github.com/libsdl-org/SDL/releases/download/release-2.30.9/SDL2-2.30.9.tar.gz']),
    'freetype': ('freetype-2.13.3.tar.xz', [
        'https://download.savannah.gnu.org/releases/freetype/freetype-2.13.3.tar.xz',
        'https://download-mirror.savannah.gnu.org/releases/freetype/freetype-2.13.3.tar.xz',
        'https://sourceforge.net/projects/freetype/files/freetype2/2.13.3/freetype-2.13.3.tar.xz/download',
        'https://github.com/freetype/freetype/archive/refs/tags/VER-2-13-3.tar.gz']),   # same sources, from git
    'openal-soft': ('openal-soft-1.23.1.tar.gz', ['https://github.com/kcat/openal-soft/archive/refs/tags/1.23.1.tar.gz']),
}


def gl4es_version():
    """Changes with the pinned commit and with the patch (line endings aside). Also read by tools/setup_android.py."""
    return GL4ES_COMMIT + ' ' + hashlib.sha256(GL4ES_PATCH.read_bytes().replace(b'\r\n', b'\n')).hexdigest() + '\n'


def gl4es_current(gl4es):
    stamp = gl4es / GL4ES_STAMP
    return stamp.is_file() and stamp.read_text(encoding='utf-8') == gl4es_version()


def find_ndk(given):
    sys.path.insert(0, str(HERE.parent.parent / 'tools'))
    import build_android
    return build_android.find_ndk(given)


def find_tool(name, sdk_hint):
    path = shutil.which(name)
    if path:
        return path
    exe = '.exe' if sys.platform == 'win32' else ''
    roots = [os.environ.get('ANDROID_HOME'), os.environ.get('ANDROID_SDK_ROOT'),
             os.environ.get('LOCALAPPDATA') and Path(os.environ['LOCALAPPDATA']) / 'Android/Sdk',
             Path.home() / 'Android/Sdk', Path.home() / 'Library/Android/sdk', sdk_hint]
    for root in roots:
        if root and (Path(root) / 'cmake').is_dir():
            for version in sorted((Path(root) / 'cmake').iterdir(), reverse=True):
                candidate = version / 'bin' / f'{name}{exe}'
                if candidate.is_file():
                    return str(candidate)
    sys.exit(f'build_deps: {name} not found (install CMake from the Android SDK Manager or put it on PATH)')


def download(urls, target):
    """First url that answers within 30 s and gives a tar archive (not an HTML error page)."""
    part = target.with_name(target.name + '.part')
    for url in urls:
        print(f'downloading {url}')
        try:
            request = urllib.request.Request(url, headers={'User-Agent': 'Mozilla/5.0'})
            with urllib.request.urlopen(request, timeout=30) as response, open(part, 'wb') as out:
                shutil.copyfileobj(response, out)
            if not tarfile.is_tarfile(part):
                raise OSError('not a tar archive')
            part.replace(target)
            return
        except (OSError, urllib.error.URLError) as error:
            print(f'  failed: {error}')
            part.unlink(missing_ok=True)
    sys.exit(f'build_deps: could not download {target.name} from any of its addresses. Download it by hand (any of:\n  ' +
             '\n  '.join(urls) + f'\n) and save it as\n  {target}\nthen run this script again.')


def fetch(src, name, archive, urls):
    folder = src / name
    if folder.is_dir():
        return
    src.mkdir(parents=True, exist_ok=True)
    target = src / archive
    if not target.exists():
        download(urls, target)
    print(f'extracting {archive}')
    with tarfile.open(target) as tar:
        members = []
        for member in tar.getmembers():
            parts = Path(member.name).parts
            if len(parts) < 2 or member.issym() or member.islnk():
                continue   # strip the top folder; symlinks are not needed (and need privileges on Windows)
            member.name = '/'.join(parts[1:])
            members.append(member)
        # Aside, then renamed: an interrupted extraction is never taken for a complete one.
        part = src / f'{name}.part'
        remove_tree(part)
        tar.extractall(part, members=members)
        part.replace(folder)


def remove_tree(folder):
    """Delete our own unfinished folder; git makes some of its files read-only."""
    if folder.is_dir():
        for path in folder.rglob('*'):
            path.chmod(0o700 if path.is_dir() else 0o600)
        shutil.rmtree(folder)


CONSTRUCTOR = re.compile(r'__attribute__\s*\(\(\s*constructor\s*(?:\(\s*\d+\s*\))?\s*\)\)')


def strip_init_constructors(gl4es):
    """gl4es initializes itself when the library loads (initialize_gl4es is a constructor). Here the
    runtime must do it: after the GL context exists and set_getprocaddress / set_getmainfbsize have been
    called (runtime/android/gl_android.c start_gl4es). At load time it calls a null hook in
    GetHardwareExtensions and the app dies before main. Remove the marker from gl4es's source; the
    function stays and is called explicitly, as the iOS build does. Idempotent: returns what it changed."""
    changed = []
    for path in sorted((gl4es / 'src').rglob('*.c')):
        text = path.read_text(encoding='utf-8', errors='replace')
        new, count = CONSTRUCTOR.subn('', text)
        if count:
            path.write_text(new, encoding='utf-8')
            changed.append((path.relative_to(gl4es).as_posix(), count))
    return changed


def run(command, log, cwd=None):
    with open(log, 'ab') as out:
        out.write((' '.join(map(str, command)) + '\n').encode())
        result = subprocess.run(command, cwd=cwd, stdout=out, stderr=subprocess.STDOUT)
    if result.returncode:
        sys.exit(f'build_deps: failed, see {log}')


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--ndk', type=Path)
    ap.add_argument('--api', type=int, default=28)
    ap.add_argument('--prefix', type=Path, help='install prefix (default ../work/android-deps/arm64-v8a)')
    args = ap.parse_args()
    root = HERE.parent.parent.parent / 'work/android-deps'
    prefix = (args.prefix or root / 'arm64-v8a').resolve()
    work = prefix.parent
    src = work / 'src'
    build = work / 'build-arm64-v8a'
    ndk = find_ndk(args.ndk)
    cmake = find_tool('cmake', None)
    ninja = find_tool('ninja', None)
    toolchain = ndk / 'build/cmake/android.toolchain.cmake'
    if not toolchain.is_file():
        sys.exit(f'build_deps: {toolchain} not found')
    common = ['-G', 'Ninja', f'-DCMAKE_MAKE_PROGRAM={ninja}', f'-DCMAKE_TOOLCHAIN_FILE={toolchain}', '-DANDROID_ABI=arm64-v8a',
              f'-DANDROID_PLATFORM=android-{args.api}', '-DANDROID_STL=c++_static', '-DCMAKE_BUILD_TYPE=Release',
              f'-DCMAKE_INSTALL_PREFIX={prefix}', '-DCMAKE_POLICY_VERSION_MINIMUM=3.5']
    for name, (archive, urls) in ARCHIVES.items():
        fetch(src, name, archive, urls)

    # gl4es: pinned commit + the project's patch. core.autocrlf=false keeps the LF the patch expects on Windows.
    gl4es = src / 'gl4es'
    if gl4es.is_dir() and not gl4es_current(gl4es):
        print('gl4es: its patch has changed, fetching it again')
        remove_tree(gl4es)
    if not gl4es.is_dir():
        part = src / 'gl4es.part'   # renamed once cloned, checked out and patched
        remove_tree(part)
        run(['git', 'clone', '-c', 'core.autocrlf=false', GL4ES_URL, str(part)], work / 'log-gl4es.txt')
        run(['git', '-C', str(part), 'checkout', '-q', GL4ES_COMMIT], work / 'log-gl4es.txt')
        run(['git', '-C', str(part), 'apply', '--ignore-whitespace', str(GL4ES_PATCH)],
            work / 'log-gl4es.txt')
        (part / GL4ES_STAMP).write_text(gl4es_version(), encoding='utf-8')
        part.replace(gl4es)

    removed = strip_init_constructors(gl4es)
    if removed:
        print('gl4es: removed the run-at-load marker from ' + ', '.join(f'{name} ({count})' for name, count in removed))

    def build_one(name, source, *options, installed=True):
        log = work / f'log-{name}.txt'
        print(f'== {name}')
        log.unlink(missing_ok=True)
        run([cmake, '-S', str(source), '-B', str(build / name), *common, *options], log)
        run([cmake, '--build', str(build / name)], log)
        if installed:
            run([cmake, '--install', str(build / name)], log)

    build_one('freetype', src / 'freetype', '-DBUILD_SHARED_LIBS=OFF', '-DFT_DISABLE_ZLIB=ON', '-DFT_DISABLE_BZIP2=ON',
              '-DFT_DISABLE_PNG=ON', '-DFT_DISABLE_HARFBUZZ=ON', '-DFT_DISABLE_BROTLI=ON')
    build_one('SDL2', src / 'SDL2', '-DSDL_SHARED=ON', '-DSDL_STATIC=OFF', '-DSDL_TEST=OFF')
    # OpenAL Soft static: linked into libmain.so (an APK cannot resolve a libopenal.so.1 SONAME).
    build_one('openal-soft', src / 'openal-soft', '-DLIBTYPE=STATIC', '-DALSOFT_UTILS=OFF', '-DALSOFT_EXAMPLES=OFF',
              '-DALSOFT_TESTS=OFF', '-DALSOFT_INSTALL_EXAMPLES=OFF', '-DALSOFT_INSTALL_UTILS=OFF', '-DALSOFT_NO_CONFIG_UTIL=ON')
    build_one('gl4es', gl4es, '-DSTATICLIB=ON', '-DNOX11=ON', '-DNOEGL=ON', '-DNO_LOADER=ON', '-DNO_GBM=ON', '-DDEFAULT_ES=2',
              installed=False)

    (prefix / 'lib').mkdir(parents=True, exist_ok=True)
    (prefix / 'include/gl4es').mkdir(parents=True, exist_ok=True)
    # gl4es writes its library into its own source tree (lib/libGL.a).
    shutil.copy2(gl4es / 'lib/libGL.a', prefix / 'lib/libgl4es.a')
    shutil.copytree(gl4es / 'include', prefix / 'include/gl4es', dirs_exist_ok=True)
    # SDLActivity and friends: the Java half of SDL, compiled into the APK by tools/android_apk.py.
    shutil.copytree(src / 'SDL2/android-project/app/src/main/java/org/libsdl/app', prefix / 'SDL2-java/org/libsdl/app',
                    dirs_exist_ok=True)
    # openal-soft installs libopenal.a (static) and include/AL; make sure the name the build script expects exists.
    for candidate in ('lib/libopenal.a', 'lib/libopenal-static.a', 'lib/libOpenAL32.a'):
        if (prefix / candidate).exists():
            if candidate != 'lib/libopenal.a':
                shutil.copy2(prefix / candidate, prefix / 'lib/libopenal.a')
            break
    print('\ninstalled in', prefix)
    for path in sorted((prefix / 'lib').iterdir()):
        print(f'  {path.name}  {path.stat().st_size / 1e6:.1f} MB')


if __name__ == '__main__':
    main()

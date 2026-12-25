#!/usr/bin/env python3
"""Pack the DXVK bundle (../third_party/android-dxvk) for a release download.

    python tools/package_dxvk.py [--third-party DIR] [--ndk PATH] [--version 3.2-p2]

Writes build/release/android-dxvk-<version>.zip and records its name and SHA-256 in
android/dxvk/bundle.json, where tools/setup_android.py looks. Nothing is uploaded.

- Only what tools/build_android.py uses: the C headers and the libraries.
- Debug information is stripped, and the packing stops if a library still names a
  folder of the computer it was built on.
- LICENSES/ and NOTICE.txt are included. Turnip (libvulkan_freedreno.so) is left out:
  setup_android.py downloads it from its author's release (bundle.json "turnip").
- Same input, same zip (fixed dates and order).
"""
import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import build_android

ROOT = Path(__file__).resolve().parent.parent
RECORD = ROOT / 'android/dxvk/bundle.json'
LIBRARIES = [Path(name).name for name in build_android.DXVK_FILES if name.startswith('lib/')]
HEADERS = ['include/vulkan/vulkan.h', 'include/vulkan/vulkan_core.h', 'include/vulkan/vulkan_android.h',
           'include/vulkan/vk_platform.h', 'include/adrenotools/*.h', 'include/vk_video/*.h']
# licence file in the package: (folder of --third-party, or of the repository or the NDK; path)
LICENSES = {
    'DXVK.txt': ('third_party', 'dxvk/LICENSE'),
    'dxbc-spirv.txt': ('third_party', 'dxvk/subprojects/dxbc-spirv/LICENSE'),
    'libdisplay-info.txt': ('third_party', 'dxvk/subprojects/libdisplay-info/LICENSE'),
    'SPIRV-Headers.txt': ('third_party', 'dxvk/include/spirv/LICENSE'),
    'mingw-w64-directx-headers.txt': ('third_party', 'dxvk/include/native/directx/COPYING.MinGW-w64.txt'),
    'Vulkan-Headers.md': ('third_party', 'dxvk/include/vulkan/LICENSE.md'),
    'Vulkan-Headers-Apache-2.0.txt': ('third_party', 'dxvk/include/vulkan/LICENSES/Apache-2.0.txt'),
    'Vulkan-Headers-MIT.txt': ('third_party', 'dxvk/include/vulkan/LICENSES/MIT.txt'),
    'libadrenotools.txt': ('third_party', 'libadrenotools/LICENSE'),
    'linkernsbypass.txt': ('third_party', 'libadrenotools/lib/linkernsbypass/LICENSE'),
    'snapdragon-gsr.txt': ('repository', 'android/dxvk/LICENSE.snapdragon-gsr'),
    'NDK-toolchain-NOTICE.txt': ('ndk', 'NOTICE.toolchain'),   # libc++, compiler-rt (static)
}
NOTICE = '''DXVK for the Android port of source-recomp, version {version}

libdxvk_d3d9.so is a MODIFIED version of DXVK {dxvk} (github.com/doitsujin/dxvk), not the
original software. The changes are android/dxvk/dxvk-android.patch in the port's repository,
also included here. They contain Snapdragon Game Super Resolution 1 (Qualcomm, BSD-3-Clause).
Built with the submodules:
{submodules}
libadrenotools.a, liblinkernsbypass.a and the four hook libraries are built unmodified from
github.com/bylaws/libadrenotools {adrenotools}, debug information removed.
The C++ runtime of Android NDK {ndk} is linked in statically.

Licences are in LICENSES/. No warranty. Not affiliated with the authors of these projects,
Valve, Qualcomm or Khronos.
'''
# A folder of the build computer: C:/Users/..., /home/..., /Users/...
PERSONAL = re.compile(rb'(?:[A-Za-z]:)?[\\/](?:Users|home)[\\/][^\x00]{2,80}', re.I)


def git(folder, *arguments):
    return subprocess.run(['git', '-C', str(folder), *arguments], capture_output=True, text=True, check=True).stdout.strip()


def personal_paths(path):
    found = {match.group().decode(errors='replace') for match in PERSONAL.finditer(path.read_bytes())}
    home = str(Path.home())
    data = path.read_bytes().lower()
    found.update(spelling for spelling in (home, home.replace('\\', '/')) if spelling.lower().encode() in data)
    return sorted(found)


def pack(folder, target):
    """Deterministic zip of `folder`."""
    with zipfile.ZipFile(target, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for path in sorted(p for p in folder.rglob('*') if p.is_file()):
            info = zipfile.ZipInfo(path.relative_to(folder).as_posix(), (2026, 1, 1, 0, 0, 0))
            info.compress_type, info.external_attr, info.create_system = zipfile.ZIP_DEFLATED, 0o644 << 16, 3
            archive.writestr(info, path.read_bytes())


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--third-party', type=Path, default=ROOT.parent / 'third_party')
    parser.add_argument('--ndk', type=Path)
    parser.add_argument('--version', default='3.2-p2', help='DXVK version, then our package number')
    args = parser.parse_args()
    third = args.third_party.resolve()
    ndk = build_android.find_ndk(args.ndk)
    strip = build_android.toolchain(ndk)['llvm-strip']
    bundle = third / 'android-dxvk'
    patch = ROOT / 'android/dxvk/dxvk-android.patch'
    if patch.read_bytes().replace(b'\r\n', b'\n') != (third / 'patches/dxvk-android.patch').read_bytes().replace(b'\r\n', b'\n'):
        sys.exit('package_dxvk: android/dxvk/dxvk-android.patch is not the patch in third_party/patches: '
                 'the published source would not match the library')
    folders = {'third_party': third, 'repository': ROOT, 'ndk': ndk}
    with tempfile.TemporaryDirectory() as directory:
        stage = Path(directory)
        for pattern in HEADERS:
            found = sorted(bundle.glob(pattern))
            if not found:
                sys.exit(f'package_dxvk: nothing matches {bundle / pattern}')
            for path in found:
                target = stage / path.relative_to(bundle)
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(path, target)
        (stage / 'lib').mkdir()
        for name in LIBRARIES:
            mode = '--strip-debug' if name.endswith('.a') else '--strip-unneeded'
            subprocess.run([str(strip), mode, '-o', str(stage / 'lib' / name), str(bundle / 'lib' / name)], check=True)
            leaks = personal_paths(stage / 'lib' / name)
            if leaks:
                sys.exit(f'package_dxvk: {name} still names folders of this computer, nothing written:\n  ' + '\n  '.join(leaks))
        (stage / 'LICENSES').mkdir()
        for name, (where, path) in LICENSES.items():
            shutil.copyfile(folders[where] / path, stage / 'LICENSES' / name)
        shutil.copyfile(patch, stage / 'dxvk-android.patch')
        submodules = ''.join(f'  {line.split()[1]} {line.split()[0].lstrip("+-")}\n'
                             for line in git(third / 'dxvk', 'submodule', 'status').splitlines())
        (stage / 'NOTICE.txt').write_text(NOTICE.format(
            version=args.version, dxvk=git(third / 'dxvk', 'describe', '--tags', '--always'), submodules=submodules,
            adrenotools=git(third / 'libadrenotools', 'rev-parse', 'HEAD'), ndk=ndk.name), encoding='utf-8', newline='\n')
        out = ROOT / 'build/release' / f'android-dxvk-{args.version}.zip'
        out.parent.mkdir(parents=True, exist_ok=True)
        pack(stage, out)
    record = json.loads(RECORD.read_text(encoding='utf-8'))
    sha = hashlib.sha256(out.read_bytes()).hexdigest()
    if record['dxvk'].get('sha256') != sha:   # another file: its download address is not known yet
        record['dxvk'] = {'file': out.name, 'sha256': sha, 'url': ''}
        RECORD.write_text(json.dumps(record, indent=2) + '\n', encoding='utf-8', newline='\n')
    print(f'{out}: {out.stat().st_size / 1e6:.1f} MB\nsha256 {sha}')
    if not record['dxvk']['url']:
        print(f'After uploading it, put its address in {RECORD.relative_to(ROOT).as_posix()} ("dxvk", "url").')


if __name__ == '__main__':
    main()

import hashlib
import http.server
import json
from pathlib import Path
import sys
import tempfile
import threading
import unittest
from unittest import mock
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import package_dxvk  # noqa: E402
import setup_android as setup  # noqa: E402


class SetupAndroidTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()

    def game(self, name='game'):
        folder = self.root / name
        for file in (*setup.GAME_FILES, *(f'bin/linux32/{p}' for p in setup.PLUGINS)):
            (folder / file).parent.mkdir(parents=True, exist_ok=True)
            (folder / file).write_text('x')
        return folder

    def test_steam_library_paths(self):
        text = '"libraryfolders" { "0" { "path"  "C:\\\\Steam" } "1" { "path" "D:\\\\Games\\\\Steam" } }'
        self.assertEqual(setup.library_paths(text), [Path('C:\\Steam'), Path('D:\\Games\\Steam')])

    def test_game_must_be_complete(self):
        folder = self.game()
        self.assertEqual(setup.find_game(folder, {}), folder)
        (folder / 'bin/linux32/mssmp3.asi').unlink()
        with self.assertRaisesRegex(setup.Problem, 'mssmp3.asi'):
            setup.find_game(folder, {})
        (folder / 'portal2_dlc2/scripts/editoritems.txt').write_text('')
        with self.assertRaisesRegex(setup.Problem, 'editoritems.txt'):
            setup.find_game(folder, {})

    def test_only_the_pinned_depot_is_accepted(self):
        pinned = self.root / 'pinned.json'
        pinned.write_text(json.dumps({'depot_id': 661, 'manifest': '1',
                                      'sha256': {'bin/engine.so': hashlib.sha256(b'december').hexdigest()}}))
        depot = self.root / 'depot'
        with mock.patch.dict(setup.games.GAMES['portal2'], depot=str(pinned)), \
                mock.patch.object(setup, 'DEPOT', self.root / 'none'), \
                mock.patch.object(setup, 'steam_libraries', return_value=[]):
            self.assertFalse(setup.depot_ok(depot))
            (depot / 'bin').mkdir(parents=True)
            (depot / 'bin/engine.so').write_bytes(b'decem')   # Steam still downloading
            self.assertIsNone(setup.find_depot(None, {'linux_root': str(depot)}))
            with self.assertRaises(setup.Problem):
                setup.get_depot(depot, {})
            (depot / 'bin/engine.so').write_bytes(b'december')
            self.assertEqual(setup.get_depot(None, {'linux_root': str(depot)}), depot)

    def test_steam_download_is_copied_and_replaces_an_older_copy(self):
        pinned = self.root / 'pinned.json'
        pinned.write_text(json.dumps({'depot_id': 661, 'manifest': '1',
                                      'sha256': {'engine.so': hashlib.sha256(b'new').hexdigest()}}))
        steam = self.root / 'Steam/steamapps/content/app_620/depot_661'
        steam.mkdir(parents=True)
        (steam / 'engine.so').write_bytes(b'new')
        ours = self.root / 'deps/depot_661'
        ours.mkdir(parents=True)
        (ours / 'engine.so').write_bytes(b'old')
        with mock.patch.dict(setup.games.GAMES['portal2'], depot=str(pinned)), mock.patch.object(setup, 'DEPOT', ours), \
                mock.patch.object(setup.time, 'sleep'), \
                mock.patch.object(setup, 'steam_libraries', return_value=[self.root / 'Steam']):
            self.assertEqual(setup.get_depot(None, {}), ours)
        self.assertEqual((ours / 'engine.so').read_bytes(), b'new')
        self.assertTrue((steam / 'engine.so').exists())

    def test_download_keeps_only_the_expected_file(self):
        served = self.root / 'served'
        served.mkdir()
        (served / 'a.zip').write_bytes(b'content')

        class Handler(http.server.SimpleHTTPRequestHandler):
            def __init__(self, *args):
                super().__init__(*args, directory=str(served))

            def log_message(self, *_):
                pass
        server = http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler)
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        threading.Thread(target=server.serve_forever, daemon=True).start()
        url = f'http://127.0.0.1:{server.server_port}/'
        target = self.root / 'cache/a.zip'
        with mock.patch.object(setup, 'say'):
            with self.assertRaisesRegex(setup.Problem, 'checksum'):
                setup.download(url + 'a.zip', target, '0' * 64)
            self.assertEqual(list(target.parent.iterdir()), [])
            with self.assertRaisesRegex(setup.Problem, 'download failed'):
                setup.download(url + 'missing.zip', target, '0' * 64)
            sha = hashlib.sha256(b'content').hexdigest()
            self.assertEqual(setup.download(url + 'a.zip', target, sha).read_bytes(), b'content')
            setup.download('http://127.0.0.1:1/', target, sha)   # already there: not downloaded again

    def test_copy_waits_until_steam_stops_writing(self):
        source = self.root / 'source'
        source.mkdir()
        (source / 'other.so').write_bytes(b'')
        writes = [b'half', b'all of it']

        def steam(_):
            if writes:
                (source / 'other.so').write_bytes(writes.pop(0))
        with mock.patch.object(setup.time, 'sleep', side_effect=steam):
            setup.copy_settled(source, self.root / 'copy')
        self.assertEqual((self.root / 'copy/other.so').read_bytes(), b'all of it')
        growing = iter(range(1, 99))
        with mock.patch.object(setup.time, 'sleep', side_effect=lambda _: (source / 'other.so').write_bytes(b'x' * next(growing))):
            with self.assertRaisesRegex(setup.Problem, 'keep changing'):
                setup.copy_settled(source, self.root / 'copy', attempts=5)

    def test_resuming_needs_only_the_space_that_is_left(self):
        usage = mock.Mock(free=5 * 2**30)
        with mock.patch.object(setup, 'memory_gb', return_value=(16, 8)), mock.patch.object(setup, 'missing_sdk', return_value=[]), \
                mock.patch.object(setup, 'ROOT', self.root), mock.patch.object(setup.shutil, 'disk_usage', return_value=usage):
            with mock.patch.object(setup, 'folder_gb', return_value=0), self.assertRaisesRegex(setup.Problem, 'needs 10 GB'):
                setup.check_computer()
            with mock.patch.object(setup, 'folder_gb', return_value=3):
                setup.check_computer()

    def sdk(self, existing=()):
        archive = self.root / 'tools.zip'
        with zipfile.ZipFile(archive, 'w') as target:
            target.writestr('cmdline-tools/bin/sdkmanager.bat', 'x')
        sdk = self.root / 'Sdk'
        for name in existing:
            (sdk / name).parent.mkdir(parents=True, exist_ok=True)
            (sdk / name).write_text('partial')
        for patch in (mock.patch.object(setup, 'sdk_folder', return_value=sdk), mock.patch.object(setup, 'say'),
                      mock.patch.object(setup.urllib.request, 'urlopen'), mock.patch.object(setup, 'CACHE', self.root / 'cache'),
                      mock.patch.object(setup, 'command_line_tools', return_value=('tools.zip', 'aa')),
                      mock.patch.object(setup, 'download', return_value=archive), mock.patch.object(setup, 'missing_sdk', return_value=[])):
            patch.start()
            self.addCleanup(patch.stop)
        return sdk

    def test_sdk_tools_after_an_interrupted_move(self):
        sdk = self.sdk(['cmdline-tools.part/lib/half.jar'])
        with mock.patch.object(setup, 'run') as run:
            setup.install_sdk(['platform-tools'])
        self.assertEqual(run.call_args[0][0][0], sdk / 'cmdline-tools/latest/bin/sdkmanager.bat')
        self.assertEqual([p.name for p in sdk.iterdir()], ['cmdline-tools'])
        self.assertFalse((sdk / 'cmdline-tools/latest/lib').exists())

    def test_sdk_folder_of_someone_else_is_not_touched(self):
        sdk = self.sdk(['cmdline-tools/latest/lib/other.jar'])
        with self.assertRaisesRegex(setup.Problem, 'no sdkmanager'):
            setup.install_sdk([])
        self.assertTrue((sdk / 'cmdline-tools/latest/lib/other.jar').is_file())

    def test_user_names_that_googles_tools_cannot_read(self):
        def folder(user):
            with mock.patch.dict(setup.os.environ, {'LOCALAPPDATA': f'C:/Users/{user}/AppData/Local', 'SystemDrive': 'C:',
                                                    'ANDROID_HOME': '', 'ANDROID_SDK_ROOT': ''}):
                return setup.sdk_folder()
        self.assertEqual(folder('Dr Ali'), Path('C:/Users/Dr Ali/AppData/Local/Android/Sdk'))
        self.assertEqual(folder('Tom&Jerry'), Path('C:/Android/Sdk'))
        with mock.patch.object(setup, 'plain_path', return_value=False):   # an Arabic name on a Western Windows
            self.assertEqual(folder('x'), Path('C:/Android/Sdk'))

    def test_app_is_installed_for_one_user_only(self):
        for answer, user in (('0', '0'), ('10', '10'), ('error: unknown', '0')):
            with mock.patch.dict(setup.os.environ, ADB_SERIAL='x'), mock.patch.object(setup, 'shell', return_value=answer), \
                    mock.patch.object(setup, 'say'), mock.patch.object(setup, 'tool'), \
                    mock.patch.object(setup, 'adb', return_value=(0, 'Success')) as adb:
                setup.install()
            command = adb.call_args[0]
            self.assertEqual(command[command.index('--user') + 1], user)

    def test_extract_refuses_paths_outside_the_folder(self):
        archive = self.root / 'bad.zip'
        with zipfile.ZipFile(archive, 'w') as target:
            target.writestr('../outside.txt', 'x')
        with self.assertRaises(setup.Problem):
            setup.extract(archive, self.root / 'inside')
        self.assertFalse((self.root / 'outside.txt').exists())

    def test_command_line_tools_from_the_index(self):
        index = b'''<r><remotePackage path="cmdline-tools;latest"><archives>
          <archive><complete><checksum type="sha1">aa</checksum><url>mac.zip</url></complete><host-os>macosx</host-os></archive>
          <archive><complete><checksum type="sha1">bb</checksum><url>win.zip</url></complete><host-os>windows</host-os></archive>
          </archives></remotePackage></r>'''
        self.assertEqual(setup.command_line_tools(index), ('win.zip', 'bb'))

    def test_config_keeps_other_settings(self):
        path = self.root / 'local.json'
        path.write_text('{"language": "french", "game_root": "old"}')
        with mock.patch.object(setup.localconfig, 'DEFAULT_PATH', path):
            setup.write_config(self.root / 'g', self.root / 'l')
        config = json.loads(path.read_text())
        self.assertEqual((config['language'], config['game_root']), ('french', (self.root / 'g').as_posix()))

    def test_bundle_record_is_usable(self):
        record = setup.bundle_record()
        for part in ('dxvk', 'turnip'):
            self.assertRegex(record[part]['sha256'], '^[0-9a-f]{64}$')
        self.assertTrue(record['turnip']['url'].startswith('https://'))

    def test_libraries_are_rebuilt_when_the_gl4es_patch_changes(self):
        version = setup.libraries_version()
        import build_deps
        patch = self.root / 'gl4es.patch'
        original = build_deps.GL4ES_PATCH.read_bytes().replace(b'\r\n', b'\n')
        with mock.patch.object(setup, 'PREFIX', self.root), mock.patch.object(build_deps, 'GL4ES_PATCH', patch):
            patch.write_bytes(original)
            self.assertFalse(setup.libraries_ready())
            (self.root / 'complete.txt').write_text('build_deps.py finished\n')   # versions up to 0.1.2
            self.assertFalse(setup.libraries_ready())
            (self.root / 'complete.txt').write_text(version, encoding='utf-8')
            self.assertTrue(setup.libraries_ready())
            patch.write_bytes(original.replace(b'\n', b'\r\n'))   # git's line endings on Windows
            self.assertTrue(setup.libraries_ready())
            patch.write_bytes(original + b'x')
            self.assertFalse(setup.libraries_ready())

    def test_package_finds_personal_paths(self):
        library = self.root / 'lib.so'
        for text in (b'\0C:/Users/someone/project/a.cpp\0', b'\0C:\\Users\\someone\\a.cpp\0', b'\0/home/someone/a.cpp\0'):
            library.write_bytes(text)
            self.assertTrue(package_dxvk.personal_paths(library), text)
        library.write_bytes(b'\0/proc/self/maps\0https://android.googlesource.com/x\0')
        self.assertEqual(package_dxvk.personal_paths(library), [])


if __name__ == '__main__':
    unittest.main()

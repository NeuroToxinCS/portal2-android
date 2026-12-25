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

    def test_package_finds_personal_paths(self):
        library = self.root / 'lib.so'
        for text in (b'\0C:/Users/someone/project/a.cpp\0', b'\0C:\\Users\\someone\\a.cpp\0', b'\0/home/someone/a.cpp\0'):
            library.write_bytes(text)
            self.assertTrue(package_dxvk.personal_paths(library), text)
        library.write_bytes(b'\0/proc/self/maps\0https://android.googlesource.com/x\0')
        self.assertEqual(package_dxvk.personal_paths(library), [])


if __name__ == '__main__':
    unittest.main()

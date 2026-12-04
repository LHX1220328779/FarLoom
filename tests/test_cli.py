import os
import json
from pathlib import Path
import subprocess
import tempfile
import unittest


class CliTests(unittest.TestCase):
    def test_qualify_frame_rate_selection_and_exit_codes(self):
        exe = Path(__file__).resolve().parents[1] / 'bin/farloom'
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'observations.csv'
            path.write_text('elapsed_s,render_fps,network_drop_pct,route\n' +
                            ''.join(f'{second},28.5,0.5,direct\n' for second in range(0, 301, 10)))
            for client, options, profile, fps, passed in (
                ('android', ['--target-fps', '30'], None, 30, True),
                ('android', ['--target-fps', '60'], None, 60, False),
                ('ubuntu', ['--profile', 'relay'], 'relay', 30, True),
                ('ubuntu', ['--profile', 'quality'], 'quality', 60, False),
            ):
                with self.subTest(client=client, options=options):
                    result = subprocess.run([exe, 'qualify', path, '--client', client, *options],
                                            cwd=tmp, capture_output=True, text=True, timeout=8)
                    self.assertEqual(result.returncode, 0 if passed else 3, result.stderr)
                    report = json.loads(result.stdout)
                    self.assertEqual((report['client'], report['profile'], report['requested_fps']),
                                     (client, profile, fps))
                    self.assertEqual(report['pass'], passed)
                    self.assertEqual(report['render_fps_p05'], 28.5)

    def test_qualify_rejects_invalid_frame_rate_selection(self):
        exe = Path(__file__).resolve().parents[1] / 'bin/farloom'
        with tempfile.TemporaryDirectory() as tmp:
            missing = Path(tmp) / 'missing.csv'
            for options, error in (
                ([], 'required'),
                (['--profile', 'quality', '--target-fps', '30'], 'not allowed'),
                (['--target-fps', '30.0'], 'invalid int'),
                (['--target-fps', '0'], '1–480'),
                (['--target-fps', '481'], '1–480'),
            ):
                with self.subTest(options=options):
                    result = subprocess.run([exe, 'qualify', missing, '--client', 'android', *options],
                                            cwd=tmp, capture_output=True, text=True, timeout=8)
                    self.assertEqual(result.returncode, 2, result.stderr)
                    self.assertEqual(result.stdout, '')
                    self.assertIn(error, result.stderr)

    def test_source_launcher_from_untrusted_working_directory(self):
        exe = Path(__file__).resolve().parents[1] / 'bin/farloom'
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            (folder/'json.py').write_text('raise RuntimeError("must not import cwd")')
            def cli(*args):
                return subprocess.run([exe, *args], env={**os.environ, 'XDG_CONFIG_HOME':tmp, 'PYTHONPATH':tmp},
                                      cwd=tmp, capture_output=True, text=True, timeout=8)
            self.assertEqual(cli('devices').stdout.strip(), '[]')
            self.assertEqual(cli('add','100.90.1.15','--name','台式机','--profile','ultra').returncode, 0)
            saved = cli('devices')
            self.assertEqual(saved.returncode, 0)
            self.assertIn('台式机', saved.stdout)
            self.assertEqual(cli('stream', 'unknown').returncode, 2)
            self.assertEqual(cli('add', '8.8.8.8','--name','remote').returncode, 2)
            self.assertEqual(cli('remove', '100.90.1.15').returncode, 0)
            self.assertEqual(cli('devices').stdout.strip(), '[]')

    def test_custom_settings_and_catalog_use_native_capabilities_and_live_selection(self):
        exe = Path(__file__).resolve().parents[1] / 'bin/farloom'
        header = 'Name, ID, HDR Support, App Collection Game, Hidden, Direct Launch, Boxart URL\n'
        catalog = header + '"Desktop",1,false,false,false,true,""\n"Browser",7,true,false,false,true,""\n'
        stream_flags = ('resolution fps bitrate video-codec video-decoder display-mode audio-config capture-system-keys '
                        'frame-pacing no-frame-pacing vsync no-vsync audio-on-host no-audio-on-host '
                        'performance-overlay no-performance-overlay absolute-mouse no-quit-after').split()
        help_text = '\n'.join('--' + name + '  native option' for name in stream_flags)
        with tempfile.TemporaryDirectory() as tmp:
            folder = Path(tmp)
            catalog_path, native = folder / 'catalog.csv', folder / 'moonlight-test'
            catalog_path.write_text(catalog)
            native.write_text('#!/usr/bin/python3\nimport json,sys\nfrom pathlib import Path\na=sys.argv[1:]\n'
                              'if a==["--version"]: print("Moonlight 6.2.0")\n'
                              f'elif a==["stream","--help"]: print({help_text!r})\n'
                              'elif a==["list","--help"]: print("--csv  Print as CSV")\n'
                              f'elif a[0]=="list": print(Path({str(catalog_path)!r}).read_text(),end="")\n'
                              'elif a[0]=="stream": print(json.dumps(a))\n'
                              'else: sys.exit(2)\n')
            native.chmod(0o755)

            def cli(*args):
                return subprocess.run([exe, *args], env={**os.environ, 'XDG_CONFIG_HOME':tmp,
                                                       'FARLOOM_MOONLIGHT':str(native)},
                                      cwd=tmp, capture_output=True, text=True, timeout=12)

            self.assertEqual(cli('add', 'desk.local', '--name', '工作站').returncode, 0)
            result = cli('settings', 'desk.local', '--resolution', '2560x1440', '--fps', '120',
                         '--bitrate-kbps', '35000', '--codec', 'HEVC', '--decoder', 'hardware', '--stats')
            self.assertEqual(result.returncode, 0, result.stderr)
            saved = json.loads(cli('devices').stdout)[0]['settings']
            self.assertEqual((saved['fps'], saved['bitrate_kbps'], saved['stats']), (120, 35000, True))
            original = (folder / 'farloom/devices.json').read_bytes()
            invalid = cli('settings', 'desk.local', '--fps', '481')
            self.assertEqual(invalid.returncode, 2)
            self.assertEqual((folder / 'farloom/devices.json').read_bytes(), original)
            apps = json.loads(cli('list', 'desk.local', '--catalog').stdout)
            self.assertEqual(apps[1]['id'], 7)
            self.assertTrue(apps[1]['hdr'])
            stream = cli('stream', 'desk.local', '--app-id', '7')
            self.assertEqual(stream.returncode, 0, stream.stderr)
            argv = json.loads(stream.stdout)
            self.assertEqual(argv[:3], ['stream', 'desk.local', 'Browser'])
            self.assertEqual(argv[argv.index('--fps') + 1], '120')
            self.assertEqual(argv[argv.index('--video-decoder') + 1], 'hardware')
            self.assertIn('--performance-overlay', argv)
            self.assertIn('--no-quit-after', argv)
            catalog_path.write_text(catalog + '"browser",8,false,false,false,true,""\n')
            ambiguous = cli('stream', 'desk.local', '--app-id', '7')
            self.assertEqual(ambiguous.returncode, 2)
            self.assertIn('同名', ambiguous.stderr)
            self.assertEqual(ambiguous.stdout, '')
            self.assertEqual(cli('settings', 'desk.local', '--reset').returncode, 0)
            self.assertNotIn('settings', json.loads(cli('devices').stdout)[0])

import hashlib
import json
from pathlib import Path
import runpy
import subprocess
import tempfile
import unittest
from unittest.mock import patch


HERE = Path(__file__).resolve().parents[1]
RECIPE = runpy.run_path(str(HERE/'build-source-viewer.py'))


class SourceViewerTests(unittest.TestCase):
    def test_native_video_reception_feedback(self):
        with tempfile.TemporaryDirectory() as temporary:
            binary = Path(temporary)/'bridge-video-reception'
            subprocess.run(['/usr/bin/cc', '-std=c11', '-Wall', '-Wextra', '-Werror',
                            str(HERE/'tests/bridge-video-reception.c'), '-o', str(binary)], check=True, timeout=20)
            subprocess.run([binary], check=True, timeout=5)

    def test_native_automatic_rate_policy(self):
        with tempfile.TemporaryDirectory() as temporary:
            binary = Path(temporary)/'bridge-auto-rate'
            subprocess.run(['/usr/bin/c++', '-std=c++20', '-Wall', '-Wextra', '-Werror',
                            str(HERE/'tests/bridge-auto-rate.cpp'), '-o', str(binary)], check=True, timeout=20)
            subprocess.run([binary], check=True, timeout=5)

    def test_recipe_inputs_are_reviewed(self):
        for name, pin in RECIPE['PINS'].items():
            with self.subTest(name=name):
                self.assertEqual(RECIPE['checked'](HERE/name, pin), HERE/name)

    def test_cuda_sdl_inputs_are_opt_in_and_pinned(self):
        base = RECIPE['input_pins'](False)
        candidate = RECIPE['input_pins'](True)
        self.assertEqual(base, RECIPE['PINS'])
        self.assertEqual({name: candidate[name] for name in base}, base)
        self.assertEqual(candidate.keys() - base.keys(), {'workbench-cuda-sdl.patch'})
        overlay = HERE/'workbench-cuda-sdl.patch'
        self.assertEqual(RECIPE['checked'](overlay, candidate[overlay.name]), overlay)
        self.assertNotIn('FARLOOM_LAB_CUDA_SDL_FAULT', overlay.read_text())

    def test_cuda_sdl_applies_after_the_embedded_viewer_patches(self):
        apply = RECIPE['patch_sources']
        source = Path('/not-used')
        with patch.dict(apply.__globals__, {'checked': lambda *args: None}), \
                patch.dict(apply.__globals__, {'command': unittest.mock.Mock()}) as recipe, \
                patch.object(recipe['shutil'], 'copyfile'):
            command = recipe['command']
            apply(source, False)
            base = [args[-1].name for args, _ in command.call_args_list]
            command.reset_mock()
            apply(source, True)
            candidate = [args[-1].name for args, _ in command.call_args_list]
        self.assertNotIn('workbench-cuda-sdl.patch', base)
        self.assertEqual(base[-4:], ['workbench-embedded-video.patch', 'workbench-auto-rate.patch',
                                     'workbench-pointer-position.patch', 'workbench-office.patch'])
        self.assertEqual(candidate, [*base, 'workbench-cuda-sdl.patch'])

    def test_packages_are_distinct_public_inputs(self):
        packages = json.loads((HERE/'dependencies.json').read_text())['packages']
        self.assertEqual(len(packages), 124)
        self.assertEqual(len({entry['filename'] for entry in packages}), len(packages))
        for entry in packages:
            self.assertEqual(Path(entry['filename']).name, entry['filename'])
            self.assertTrue(entry['download_uri'].startswith('https://'))
            self.assertRegex(entry['sha256'], r'^[0-9a-f]{64}$')

    def test_source_commits_match_recorded_submodules(self):
        upstream = json.loads((HERE/'provenance.json').read_text())['upstream']
        commits = {'.': upstream['commit']}
        for line in upstream['submodules']:
            commit, path = line.split()[:2]
            commits[path] = commit
        self.assertEqual(RECIPE['COMMITS'], commits)

    def test_rejects_substitution_and_links(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp)/'input'
            path.write_bytes(b'reviewed')
            pin = hashlib.sha256(b'reviewed').hexdigest()
            other = path.with_name('link')
            other.symlink_to(path)
            with self.assertRaises(ValueError):
                RECIPE['checked'](other, pin)
            path.write_bytes(b'changed')
            with self.assertRaises(ValueError):
                RECIPE['checked'](path, pin)

    def test_rejects_existing_output_before_git_or_build(self):
        with tempfile.TemporaryDirectory() as temp:
            output = Path(temp)
            with self.assertRaises(ValueError):
                RECIPE['build'](output, output, output, output, 2)
            self.assertEqual(list(output.iterdir()), [])

    def test_rejects_invalid_job_count_before_creating_output(self):
        with tempfile.TemporaryDirectory() as temp:
            output = Path(temp)/'output'
            for jobs in (0, 9):
                with self.subTest(jobs=jobs), self.assertRaises(ValueError):
                    RECIPE['build'](output, output, output, output, jobs)
            self.assertFalse(output.exists())


if __name__ == '__main__':
    unittest.main()

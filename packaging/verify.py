"""Build twice, inspect package metadata, extract and execute without installing."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
NAME = 'farloom_0.1.0-1_all.deb'


def run(args, **kw):
    return subprocess.run(args, check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, timeout=45, **kw).stdout


def verify(existing):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        packs = []
        for rel in ('one', 'two'):
            out = work / rel
            run(['bash', ROOT / 'packaging/build-deb.sh', out], cwd=work)
            packs.append(out / NAME)
        if existing:
            packs.append(existing)
        hashes = {hashlib.sha256(p.read_bytes()).hexdigest() for p in packs}
        if len(hashes) != 1:
            raise ValueError('Rebuilds or staged artifact differ')
        deb = packs[0]
        metadata = run(['dpkg-deb', '--field', deb, 'Package', 'Version', 'Architecture'])
        if metadata.splitlines() != ['Package: farloom', 'Version: 0.1.0-1', 'Architecture: all']:
            raise ValueError(metadata)
        files, control = work / 'files', work / 'control'
        run(['dpkg-deb', '--extract', deb, files]); run(['dpkg-deb', '--control', deb, control])
        if any(p.suffix in {'.apk','.keystore','.jks'} or p.name in {'adb','emulator','probe.jks'}
               for p in files.rglob('*')):
            raise ValueError('Android tooling or private signing material in Ubuntu package')
        if any(p.name in {'postinst','preinst','prerm','postrm','triggers'} for p in control.iterdir()):
            raise ValueError('Unexpected install-time actions')
        run(['desktop-file-validate', files/'usr/share/applications/farloom.desktop'])
        exe = files/'usr/bin/farloom'
        env = {**os.environ, 'XDG_CONFIG_HOME': str(work/'cfg'), 'HOME': str(work)}
        def cli(*args):
            return run([exe, *args], env=env, cwd=work)
        cli('add','100.65.0.1','--name','Sample','--profile','ultra')
        if json.loads(cli('devices')) != [{'name':'Sample','address':'100.65.0.1','profile':'ultra'}]:
            raise ValueError('Installed-prefix registry smoke failed')
        cli('remove','100.65.0.1')
        if json.loads(cli('devices')):
            raise ValueError('Installed-prefix registry not empty')
        return {'package':NAME, 'sha256':hashes.pop(), 'reproducible_two_builds':True, 'officially_installed':False,
                'installed_layout_cli':True, 'desktop_file_valid':True, 'no_maintainer_scripts':True}


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--compare', type=Path, help='also require this shipped Debian file to match')
    print(json.dumps(verify(p.parse_args().compare), indent=2))

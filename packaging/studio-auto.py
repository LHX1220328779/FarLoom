"""Build a co-installable, opt-in Jammy Studio decoder development add-on. Never install."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT/'build'
NAME = 'farloom-studio-auto'
VERSION = '0.1.0~auto1'
FROZEN = BUILD/f'studio-auto-package-01/{NAME}_{VERSION}_amd64.deb'
FROZEN_SHA = 'a401f27c2a7b283c89df1dfbfe690c06c20989d066511866558d1b867cf4d9bf'
BASE = BUILD/'frame-ref/rc7/farloom_0.1.0-3~rc7_amd64.deb'
BASE_SHA = 'f1b03cc4b1e30b722ea8897fd7e54bfb2827786a4685741dffea57cebbd91ed1'
VIEWER = '80185b6129b74a3e0af3382b0a70c8fcdc91d559f6ce044dfd4a4f81d6873090'
STUDIO = 'b9a8662bb4289961060cea8263c92d356ded68aa41713ea3d3c26e19a91f9e97'
EPOCH = 1795046400


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def package(candidate, out, *, system_cjk=False):
    app = candidate/'app/farloom-studio'
    viewer = candidate/'moonlight'
    if (candidate != candidate.resolve() or candidate.parent != BUILD or out != out.resolve() or out.parent != BUILD
            or not out.name.startswith('studio-auto-package-') or sha(app) != STUDIO or sha(viewer) != VIEWER
            or sha(BASE) != BASE_SHA):
        raise ValueError('Unexpected candidate, package base or destination')
    out.mkdir(mode=0o700)
    version = '0.1.0~auto2' if system_cjk else VERSION
    depends = 'farloom (= 0.1.0-3~rc7)' + (', fonts-wqy-microhei | fonts-noto-cjk' if system_cjk else '')
    with tempfile.TemporaryDirectory(dir=out) as temporary:
        stage = Path(temporary)/'root'
        control = stage/'DEBIAN/control'
        control.parent.mkdir(parents=True)
        control.write_text(f'Package: {NAME}\nVersion: {version}\nArchitecture: amd64\nSection: net\nPriority: optional\n'
                           f'Maintainer: FarLoom project <maintainers@farloom.invalid>\nDepends: {depends}\n'
                           'Description: Opt-in FarLoom development Studio with guarded Jammy CUVID selection\n')
        base = BUILD/'frame-ref/rc7/unpacked'
        for src, target, mode in [
                (app, 'opt/farloom/bin/farloom-studio-auto', 0o755), (viewer, 'opt/farloom/bin/moonlight-studio-auto', 0o755),
                (ROOT/'packaging/studio-auto-launch', 'usr/bin/farloom-studio-auto', 0o755),
                (ROOT/'packaging/farloom-studio-auto.desktop', 'usr/share/applications/farloom-studio-auto.desktop', 0o644),
                (ROOT/'LICENSE', 'usr/share/doc/farloom-studio-auto/copyright', 0o644),
                (ROOT/'NOTICE.md', 'usr/share/doc/farloom-studio-auto/NOTICE.md', 0o644)]:
            if os.path.lexists(base/target):
                raise ValueError('Would overwrite RC7: ' + target)
            dest = stage/target
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(src, dest)
            dest.chmod(mode)
        subprocess.run(['desktop-file-validate', stage/'usr/share/applications/farloom-studio-auto.desktop'], check=True)
        for item in (stage, *stage.rglob('*')):
            if item.is_dir():
                item.chmod(0o755)
            os.utime(item, (EPOCH, EPOCH))
        packages = [Path(temporary)/name for name in ('first.deb', 'second.deb')]
        for archive in packages:
            subprocess.run(['dpkg-deb','--build','--root-owner-group','-Zxz','-z3',stage,archive],
                           check=True, env={**os.environ,'SOURCE_DATE_EPOCH':str(EPOCH)})
        if sha(packages[0]) != sha(packages[1]):
            raise ValueError('Package did not reproduce')
        if system_cjk:
            def data(archive):
                return hashlib.sha256(subprocess.check_output(['ar', 'p', archive, 'data.tar.xz'])).hexdigest()
            if sha(FROZEN) != FROZEN_SHA or data(packages[0]) != data(FROZEN):
                raise ValueError('Font dependency revision changed the frozen data archive')
        extracted = out/'extracted'
        subprocess.run(['dpkg-deb','-x',packages[0],extracted], check=True)
        if any(sha(src) != sha(extracted/src.relative_to(stage)) for src in stage.rglob('*')
               if src.is_file() and not src.is_relative_to(control.parent)):
            raise ValueError('Extracted package differs')
        archive = out/f'{NAME}_{version}_amd64.deb'
        packages[0].rename(archive)
        receipt = {'base_sha256':BASE_SHA, 'package':archive.name, 'package_sha256':sha(archive),
                   'app_sha256':STUDIO, 'viewer_sha256':VIEWER, 'launcher_sha256':sha(extracted/'usr/bin/farloom-studio-auto'),
                   'bytes':archive.stat().st_size, 'assembled_twice':True, 'installed':False, 'release':False}
        if system_cjk:
            receipt.update(previous_sha256=FROZEN_SHA, data_tar_xz_sha256=data(FROZEN), depends=depends)
        (out/'assembly.json').write_text(json.dumps(receipt, indent=2)+'\n')
        print(archive, receipt['package_sha256'])


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('candidate',type=Path)
    parser.add_argument('output',type=Path)
    parser.add_argument('--system-cjk',action='store_true',help='build the separate auto2 system font dependency revision')
    args = parser.parse_args()
    with runpy.run_path(str(ROOT/'lab/measurement_slot.py'))['slot'](BUILD, exclusive=False):
        package(args.candidate.absolute(), args.output.absolute(), system_cjk=args.system_cjk)

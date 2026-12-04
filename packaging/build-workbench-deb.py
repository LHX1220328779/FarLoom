"""Assemble the current Workbench and native host into one installable development deb."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess as sp
import tempfile
from urllib.parse import urlparse

ROOT = Path(__file__).resolve().parents[1]
BASE_SHA = 'f1b03cc4b1e30b722ea8897fd7e54bfb2827786a4685741dffea57cebbd91ed1'
FEED = 'https://github.com/LHX1220328779/FarLoom/releases/latest/download/desktop-update.json'


def sha(path):
    digest = hashlib.sha256()
    with path.open('rb') as file:
        for block in iter(lambda: file.read(1024 * 1024), b''):
            digest.update(block)
    return digest.hexdigest()


def copy(source, target, mode=0o644):
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
    target.chmod(mode)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def build(args):
    require(re.fullmatch(r'[0-9][A-Za-z0-9.+~\-]{0,95}', args.version), 'Invalid Debian version')
    for url in (args.manifest_url, args.download_base):
        parsed = urlparse(url)
        require(parsed.scheme == 'https' and parsed.hostname and not parsed.username and not parsed.fragment,
                'Update endpoints must use HTTPS')
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    name = f'farloom_{args.version}_amd64.deb'
    require(not (output / name).exists(), 'Use a new output or version; existing packages are not overwritten')
    base = ROOT / 'build/frame-ref/rc7/farloom_0.1.0-3~rc7_amd64.deb'
    require(sha(base) == BASE_SHA, 'Bundled runtime does not match the frozen dependency input')
    host = args.host_build.resolve()
    host_record = json.loads((host / 'provenance.json').read_text())
    patches = {p.name: sha(p) for p in sorted((ROOT / 'host/native').glob('*.patch'))}
    require(sha(host / 'sunshine') == host_record['sunshine_sha256'] and patches == host_record['patches'] and
            sha(ROOT / 'host/native/build.py') == host_record['build_recipe_sha256'] and
            sha(ROOT / 'host/native/dependencies.json') == host_record['dependencies_sha256'] and
            (not host_record['cuda_compute'] or host_record['cuda_runtime'] == 'static'),
            'Host must match current source and provenance, without a Toolkit runtime dependency')
    require(host_record.get('assets_dir') == '/usr/share/farloom/sunshine', 'Build the host with FarLoom private assets')
    app = ROOT / 'build/workbench/app'
    record = json.loads((app / 'provenance.json').read_text())
    viewer_record = app / 'viewer-provenance.json'
    viewer = json.loads(viewer_record.read_text())
    require(sha(app / 'farloom-workbench') == record['binary_sha256'] and sha(app / 'farloom-service') == record['service_sha256'] and
            sha(app / 'moonlight-workbench') == record['viewer_sha256'] and
            sha(app / 'runtime-pins.h') == record['runtime_pins_sha256'] and
            sha(viewer_record) == record['viewer_provenance_sha256'] and viewer['viewer_sha256'] == record['viewer_sha256'] and
            viewer.get('variant', 'baseline') == record['viewer_variant'] and record['viewer_variant'] in ('baseline', 'cuda-sdl') and
            all(sha(ROOT / path) == digest for path, digest in record['sources'].items()),
            'Workbench must be rebuilt from the current sources')
    for binary in (host / 'sunshine', app / 'farloom-workbench', app / 'farloom-service', app / 'moonlight-workbench'):
        require(not re.search(r'\((RPATH|RUNPATH)\)', sp.check_output(['readelf', '-dW', binary], text=True)),
                f'Unexpected build search path in {binary.name}')
    with tempfile.TemporaryDirectory(prefix='workbench-package-', dir=ROOT / 'build') as scratch:
        stage = Path(scratch) / 'root'
        sp.run(['dpkg-deb', '--raw-extract', base, stage], check=True)
        private = stage / 'opt/farloom'
        assets = stage / 'usr/share/farloom/sunshine'
        assets.parent.mkdir(parents=True, exist_ok=True)
        (stage / 'usr/share/sunshine').rename(assets)
        copy(host / 'sunshine', private / 'bin/sunshine', 0o755)
        copy(app / 'farloom-workbench', private / 'bin/farloom-workbench', 0o755)
        copy(app / 'farloom-service', private / 'bin/farloom-service', 0o755)
        copy(app / 'moonlight-workbench', private / 'bin/moonlight-workbench', 0o755)
        # Keep the exact guarded compatibility runtime; the installed entry opens Workbench.
        for key, executable in [('FARLOOM_CLIENT_SHA', 'client'), ('FARLOOM_CONSOLE_SHA', 'farloom-console')]:
            require(f'#define {key} "{sha(private / "bin" / executable)}"' in (app / 'runtime-pins.h').read_text(),
                    'Workbench runtime pins differ from packaged components')
        launcher = stage / 'usr/bin/farloom'
        source = (ROOT / 'desktop/console/launcher.cpp').read_text().replace('root + "/bin/farloom-console"', 'root + "/bin/farloom-workbench"')
        generated = Path(scratch) / 'launcher.cpp'
        generated.write_text(source)
        sp.run(['c++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', '-D_FORTIFY_SOURCE=2',
                '-fstack-protector-strong', '-fPIE', '-pie', '-Wl,-z,relro,-z,now', generated, '-o', launcher], check=True)
        sp.run(['strip', '--strip-unneeded', launcher], check=True)
        release = dict(schema=1, package='farloom', version=args.version, architecture='amd64',
                       channel='development', manifestUrl=args.manifest_url)
        if args.ca:
            release['caCertificate'] = args.ca.read_text()
        (private / 'release.json').write_text(json.dumps(release, indent=2) + '\n')
        manifest = json.loads((private / 'manifest.json').read_text())
        manifest.update(version=args.version, public_release=False, desktop_runtime='Tauri 2 + React + Tailwind CSS', service_sha256=record['service_sha256'],
                        sunshine_sha256=host_record['sunshine_sha256'], sunshine_patches=patches,
                        sunshine_cuda_compute=host_record['cuda_compute'],
                        sunshine_assets=host_record['assets_dir'],
                        sunshine_provenance_sha256=sha(host / 'provenance.json'),
                        workbench_sha256=record['binary_sha256'], workbench_viewer_sha256=record['viewer_sha256'],
                        workbench_viewer_variant=record['viewer_variant'],
                        workbench_ui_sha256=record['embedded_ui_sha256'], desktop_launcher_sha256=sha(launcher),
                        runtime_base_sha256=BASE_SHA)
        (private / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
        docs = stage / 'usr/share/doc/farloom'
        copy(host / 'provenance.json', docs / 'sunshine/provenance.json')
        if host_record['cuda_compute']:
            copy(ROOT / 'build/cuda-toolchain-12.8/toolkit/LICENSE', docs / 'libraries/cuda/LICENSE')
        for path in (ROOT / 'host/native').iterdir():
            if path.is_file():
                copy(path, docs / 'sunshine/native' / path.name)
        copy(app / 'provenance.json', docs / 'workbench-provenance.json')
        copy(viewer_record, docs / 'workbench-viewer-provenance.json')
        copy(ROOT / 'frontend/workbench/dist/host/workbench/THIRD-PARTY-NOTICES.txt', docs / 'workbench-licenses.txt')
        copy(ROOT / 'docs/DESKTOP-UPDATES.md', docs / 'DESKTOP-UPDATES.md')
        desktop = stage / 'usr/share/applications/farloom.desktop'
        desktop.write_text(desktop.read_text().replace('连接已保存的 Sunshine 桌面', '连接电脑与管理本机远控').replace('StartupWMClass=farloom', 'StartupWMClass=farloom-workbench'))
        sp.run(['desktop-file-validate', desktop], check=True)
        control = stage / 'DEBIAN/control'
        fields = control.read_text()
        fields = re.sub(r'^Version: .*$', 'Version: ' + args.version, fields, flags=re.M)
        fields = re.sub(r'^(Conflicts|Replaces): sunshine\n', '', fields, flags=re.M)
        # These exact runtime libraries already ship privately; requesting the system
        # copies duplicates downloads and pulls unrelated driver recommendations.
        bundled = {'libqt6gui6': 'libQt6Gui.so.6', 'libqt6quickcontrols2-6': 'libQt6QuickControls2.so.6',
                   'libsdl2-ttf-2.0-0': 'libSDL2_ttf-2.0.so.0', 'libavcodec58': 'libavcodec.so.58',
                   'libswscale5': 'libswscale.so.5', 'libva-wayland2': 'libva-wayland.so.2', 'libvdpau1': 'libvdpau.so.1'}
        require(all((private / 'lib' / library).is_file() for library in bundled.values()), 'Bundled media libraries are missing')
        dependencies = re.search(r'^Depends: (.*)$', fields, re.M)[1].split(', ')
        dependencies = [item for item in dependencies if item.split(' ')[0] not in bundled]
        # The private Qt and FFmpeg libraries still load these Jammy libraries.
        # Removing the system Qt and FFmpeg packages also removes their dependency closure.
        dependencies += [
            'libdouble-conversion3', 'libgomp1', 'libinput10', 'libmtdev1', 'libopenjp2-7', 'libsoxr0',
            'libxcb-icccm4', 'libxcb-image0', 'libxcb-keysyms1', 'libxcb-render-util0', 'libxcb-shape0', 'libxcb-xinput0',
            'libwebkit2gtk-4.1-0', 'libgtk-3-0', 'packagekit', 'polkitd | policykit-1', 'fonts-noto-cjk | fonts-wqy-microhei',
        ]
        fields = re.sub(r'^Depends: .*$', 'Depends: ' + ', '.join(dependencies), fields, flags=re.M)
        control.write_text(fields)
        md5sums = stage / 'DEBIAN/md5sums'
        if md5sums.exists():
            md5sums.write_text(''.join(hashlib.md5(p.read_bytes()).hexdigest() + '  ' + str(p.relative_to(stage)) + '\n'
                                      for p in sorted(stage.rglob('*')) if p.is_file() and not p.is_symlink()
                                      and 'DEBIAN' not in p.relative_to(stage).parts))
        epoch = int(os.environ.get('SOURCE_DATE_EPOCH', '1795968000'))
        for path in [stage, *stage.rglob('*')]:
            os.utime(path, (epoch, epoch), follow_symlinks=False)
        artifact = output / name
        sp.run(['dpkg-deb', '--root-owner-group', '-Zxz', '-z3', '--build', stage, artifact],
               env={**os.environ, 'SOURCE_DATE_EPOCH': str(epoch)}, check=True)
        feed = dict(schema=1, package='farloom', version=args.version, architecture='amd64', channel='development',
                    url=args.download_base.rstrip('/') + '/' + name, bytes=artifact.stat().st_size, sha256=sha(artifact),
                    notes=args.notes)
        (output / 'desktop-update.json').write_text(json.dumps(feed, ensure_ascii=False, indent=2) + '\n')
        (output / 'SHA256SUMS').write_text(f'{feed["sha256"]}  {name}\n')
        (output / 'build.json').write_text(json.dumps(dict(package=feed, inputs=manifest, installed=False), indent=2) + '\n')
        print(artifact)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--version', default='0.1.0-4~dev342')
    parser.add_argument('--host-build', type=Path, default=ROOT / 'build/host-deb-341')
    parser.add_argument('--manifest-url', default=FEED)
    parser.add_argument('--download-base', default='https://github.com/LHX1220328779/FarLoom/releases/download/desktop-dev342')
    parser.add_argument('--notes', default='重排我的设备、远程协助和本机访问；增加微信扫码账号入口，修复加速解码时视频与屏幕标签分离。')
    parser.add_argument('--ca', type=Path)
    build(parser.parse_args())

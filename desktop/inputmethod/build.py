#!/usr/bin/env python3
"""Build the pinned Qt6 input module privately; never install to the system."""
import gzip
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import urllib.request

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
WORK = ROOT / 'build/inputmethod'
NATIVE = ROOT / 'build/native-deps'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def checked_hash(path, expected):
    if digest(path) != expected:
        raise RuntimeError('Pinned content differs: ' + str(path))


def run(command, **kwargs):
    return subprocess.run(command, check=True, **kwargs)


def main():
    os.umask(0o022)
    spec = json.loads((HERE / 'dependencies.json').read_text())
    upstream = spec['upstream']
    WORK.mkdir(parents=True, exist_ok=True)
    source = WORK / 'source'
    if not source.exists():
        run(['git', '-c', 'core.hooksPath=/dev/null', 'clone', '--depth', '1', '--branch', upstream['tag'],
             '--no-recurse-submodules', upstream['repository'], str(source)])
    git = lambda *args: subprocess.check_output(['git', '-C', str(source), *args], text=True).strip()
    if git('rev-parse', 'HEAD') != upstream['commit'] or git('rev-parse', 'refs/tags/' + upstream['tag']) != upstream['tag_object']:
        raise RuntimeError('Unexpected upstream commit or tag')
    if git('status', '--porcelain', '--untracked-files=all'):
        raise RuntimeError('Pinned upstream has local changes')
    run(['git', '-C', str(source), 'fsck', '--no-reflogs', '--no-dangling'])
    checked_hash(NATIVE / 'dependencies.json', spec['qt']['native_dependencies_manifest_sha256'])
    for name, expected in spec['qt']['libraries'].items():
        checked_hash(NATIVE / 'sysroot' / name, expected)
    sysroot = WORK / 'sysroot'
    if not sysroot.exists():
        shutil.copytree(NATIVE / 'sysroot', sysroot, symlinks=True)
    for name, expected in spec['qt']['libraries'].items():
        checked_hash(sysroot / name, expected)
    packages = WORK / 'packages'
    packages.mkdir(exist_ok=True)
    for item in spec['packages']:
        path = packages / item['filename']
        if not path.exists():
            temporary = path.with_suffix('.download')
            with urllib.request.urlopen(item['url'], timeout=30) as response:
                data = response.read(4 * 1024 * 1024 + 1)
            if len(data) > 4 * 1024 * 1024:
                raise RuntimeError('Unexpected dependency size')
            temporary.write_bytes(data)
            checked_hash(temporary, item['sha256'])
            temporary.replace(path)
        checked_hash(path, item['sha256'])
        run(['dpkg-deb', '-x', str(path), str(sysroot)])
    env = dict(os.environ, LD_LIBRARY_PATH=str(sysroot / 'usr/lib/x86_64-linux-gnu'),
               PKG_CONFIG_PATH=str(NATIVE / 'pkgconfig'))
    build = WORK / 'cmake'
    install = WORK / 'install'
    flags = dict(BUILD_ONLY_PLUGIN='ON', ENABLE_QT4='OFF', ENABLE_QT5='OFF', ENABLE_QT6='ON',
                 ENABLE_X11='ON', ENABLE_QT6_WAYLAND_WORKAROUND='OFF', WITH_FCITX_PLUGIN_NAME='ON',
                 CMAKE_SKIP_RPATH='ON')
    configure = ['cmake', '-S', str(source), '-B', str(build), '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
                 '-DCMAKE_PREFIX_PATH=' + str(sysroot / 'usr'), '-DCMAKE_INSTALL_PREFIX=' + str(install),
                 '-DCMAKE_INSTALL_QT6PLUGINDIR=' + str(install / 'plugins')]
    with (WORK / 'configure.log').open('w') as log:
        run(configure + ['-D' + k + '=' + v for k, v in flags.items()], env=env, stdout=log, stderr=subprocess.STDOUT)
    with (WORK / 'build.log').open('w') as log:
        run(['cmake', '--build', str(build), '-j4'], env=env, stdout=log, stderr=subprocess.STDOUT)
        run(['cmake', '--install', str(build)], env=env, stdout=log, stderr=subprocess.STDOUT)
    plugin = install / 'plugins/platforminputcontexts/libfcitx5platforminputcontextplugin.so'
    run(['strip', '--strip-unneeded', str(plugin)])
    dynamic = subprocess.check_output(['readelf', '-d', str(plugin)], text=True)
    if '(RPATH)' in dynamic or '(RUNPATH)' in dynamic:
        raise RuntimeError('Input module must not contain a build-path RPATH')
    archive = WORK / ('fcitx5-qt-' + upstream['tag'] + '.tar.gz')
    tree = subprocess.check_output(['git', '-C', str(source), 'archive', '--format=tar',
                                    '--prefix=fcitx5-qt-' + upstream['tag'] + '/', 'HEAD'])
    archive.write_bytes(gzip.compress(tree, mtime=0))
    checked_hash(archive, upstream['source_archive_sha256'])
    licenses = install / 'licenses/fcitx5-qt'
    licenses.mkdir(parents=True, exist_ok=True)
    for path in (source / 'LICENSES').iterdir():
        shutil.copyfile(path, licenses / path.name)
    record = dict(scope='Qt6 X11 input-context plugin; build does not prove Chinese-input behavior',
                  recipe_sha256=digest(Path(__file__).resolve()), dependencies_sha256=digest(HERE / 'dependencies.json'),
                  source=dict(upstream, tree=git('rev-parse', 'HEAD^{tree}'), archive=archive.name,
                              archive_sha256=digest(archive), modifications=[]),
                  plugin=dict(path=str(plugin.relative_to(WORK)), sha256=digest(plugin), bytes=plugin.stat().st_size,
                              qt_version=spec['qt']['version'], input_module_keys=['fcitx', 'fcitx5']),
                  build=flags, dependencies=dict(reused='build/native-deps/sysroot',
                                                 manifest_sha256=digest(NATIVE / 'dependencies.json'),
                                                 additional_packages=spec['packages']),
                  licenses=[dict(path=str(p.relative_to(WORK)), sha256=digest(p)) for p in sorted(licenses.iterdir())],
                  readelf_dynamic=dynamic, validation=dict(build=True, chinese_input='see separate test-results.json'))
    (WORK / 'provenance.json').write_text(json.dumps(record, indent=2) + '\n')
    print(json.dumps(record['plugin']))


if __name__ == '__main__':
    main()

"""Build the Jammy Studio viewer from Git objects and pinned DEBs, offline."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
PINS = {
    'dependencies.json': '32a5a8b7f6ec2e23aa580c0fdc09e6e13094f346d11c190ee0fa08cc04ccda0c',
    'farloom-native.patch': 'dc67d817d826aa1f578a7576642f76adb89f7ad8a222e91f3679819f50485b74',
    'jammy-cuvid.patch': 'fcfdef8dfd1a2f855e75de7e58a082307159be1e8c5ccac67a26faf7e946b6de',
    'workbench-window.patch': '50082ad5263d0fa3d27d939cb2a2adee53505c2b33742cfa9caeb6674e821790',
    'workbench-tabs.patch': '78862c4f99ef9e49c57ce335d13b116cf04e111b34a57c79274de43eaeb0b558',
    'workbench-session-tools.patch': 'fe22f732c1fbe5c97645b7de76c9c9ed1247d7e391ba16160695aa88d86a81fb',
    'workbench-account-pair.patch': '2ae07b50e12686d63426e1e0fd7872a8aeda0d2b3316e20cbeae910a6885fb7b',
    'workbench-embedded-video.patch': 'b281f8dd25b63839b75e5db2a0c5cf6e441e82c79d8847fd9068dfc72cdae2db',
    'workbench-auto-rate.patch': '561f456ee67a39da6230d878ee6a11fd7bc1c406f5d04ead21a95b85a2bb29f0',
    'workbench-pointer-position.patch': 'a59b7648132dbd63f25b9d3c6060d688f1f864c0513bcdc2548e51134048008e',
    'workbench-office.patch': '653aa8e773dbf4aec6e0badd095990752e07ac7800dea3ba0060ecb9783b7c4c',
    'bridge-auto-rate.h': '0cbe308aa73c195f0f0d567ca5b84a635351073a2103be9d428bb4c1e12e82f8',
    'bridge-video-reception.h': '6812d6e763349b2e6ccb9fded7c5872864fa2e542f9386154e02fde3a236c89a',
    'jammy-cuvid.h': '4941c58be816d1ae71ef6e10427c7d305379b511882b82b0543bb1c066327974',
    'build.py': '9c0d5dfe0ae6a2a297423d640dfffd636f19c48290c15c8419dd0adca56e1b27',
}
CUDA_SDL_PINS = {
    'workbench-cuda-sdl.patch': 'bc4f53c3173eeddd8a5a0f16fff15845eb1b2730ee591658ea74345e0e9c3418',
}
COMMITS = {
    '.': 'de2467e433821664cdd2224aad8c89a625be1ad9',
    'app/SDL_GameControllerDB': '8d9fefd7b810f2541f78cc7a8ccbd185bc84c7a5',
    'moonlight-common-c/moonlight-common-c': 'f900dd4767759c7b9d0e93bcea666b55c69ea62f',
    'moonlight-common-c/moonlight-common-c/enet': 'aca87840b57f045a1f7f9299e4b1b9b8e2a5e2f1',
    'moonlight-common-c/moonlight-common-c/nanors': 'b1e3c22ca0cdc0bb83e3cd6ed1a2fc77869ed99a',
    'qmdnsengine/qmdnsengine': '920c097ffa742e2968290f15d4dde6693aec02e5',
}
NVENC_SHA = 'd342c8dd4f730c3f39ed30717b66e05644cfd3cb83e4da854c00ab7a255df79b'
FEATURES = set('HAS_WAYLAND HAS_X11 HAVE_DRM HAVE_DRM_MASTER_HOOKS HAVE_EGL HAVE_FFMPEG HAVE_LIBVA '
               'HAVE_LIBVA_DRM HAVE_LIBVA_WAYLAND HAVE_LIBVA_X11 HAVE_LIBVDPAU'.split())


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def checked(path, pin):
    if not path.is_file() or path.is_symlink() or digest(path) != pin:
        raise ValueError(f'Wrong input: {path.name}')
    return path


def command(*args, **kwargs):
    return subprocess.run(args, check=True, **kwargs)


def unpack_sources(work):
    source = work/'source'
    bare = work/'bare'
    command('git', 'init', '--bare', '--template=', str(bare))
    found = {}
    for index, (name, commit) in enumerate(COMMITS.items()):
        env = {**os.environ, 'GIT_OBJECT_DIRECTORY': f'/objects/{index}'}
        git = ['git', '--git-dir', str(bare)]
        for entry in subprocess.check_output([*git, 'ls-tree', '-rz', commit], env=env).split(b'\0'):
            if entry.startswith(b'160000 '):
                metadata, relative = entry.decode().split('\t', 1)
                found[str(Path(name)/relative)] = metadata.split()[2]
        dest = source/name
        dest.mkdir(parents=True, exist_ok=True)
        archive = work/'source.tar'
        command(*git, 'archive', '--format=tar', '-o', archive, commit, env=env)
        command('tar', '--no-same-owner', '-xf', archive, '-C', dest)
        archive.unlink()
    if found != {name: commit for name, commit in COMMITS.items() if name != '.'}:
        raise ValueError('Upstream gitlink inventory changed')
    return source


def input_pins(cuda_sdl):
    return {**PINS, **CUDA_SDL_PINS} if cuda_sdl else PINS


def patch_sources(source, cuda_sdl):
    command('git', 'apply', HERE/'farloom-native.patch', cwd=source)
    ffmpeg = source/'app/streaming/video/ffmpeg.cpp'
    checked(ffmpeg, '5847d064a9f8044727faffd1608d3cea33e38c9b249da22b400084908412a1ed')
    command('patch', '-p1', '--batch', '--fuzz=0', '-i', HERE/'jammy-cuvid.patch', cwd=source)
    command('git', 'apply', HERE/'workbench-window.patch', cwd=source)
    command('git', 'apply', HERE/'workbench-tabs.patch', cwd=source)
    command('git', 'apply', HERE/'workbench-session-tools.patch', cwd=source)
    command('git', 'apply', HERE/'workbench-account-pair.patch', cwd=source)
    command('git', 'apply', HERE/'workbench-embedded-video.patch', cwd=source)
    command('git', 'apply', HERE/'workbench-auto-rate.patch', cwd=source)
    command('git', 'apply', HERE/'workbench-pointer-position.patch', cwd=source)
    command('git', 'apply', HERE/'workbench-office.patch', cwd=source)
    if cuda_sdl:
        command('git', 'apply', HERE/'workbench-cuda-sdl.patch', cwd=source)
    shutil.copyfile(HERE/'jammy-cuvid.h', ffmpeg.with_name('jammy-cuvid.h'))
    shutil.copyfile(HERE/'bridge-auto-rate.h', source/'app/cli/bridge-auto-rate.h')
    shutil.copyfile(HERE/'bridge-video-reception.h', source/'moonlight-common-c/moonlight-common-c/src/bridge-video-reception.h')
    return ffmpeg


def compile_viewer(jobs, cuda_sdl=False):
    work = Path('/w')
    pins = input_pins(cuda_sdl)
    for name, pin in pins.items():
        checked(HERE/name, pin)
    source = unpack_sources(work)
    ffmpeg = patch_sources(source, cuda_sdl)
    deps = work/'deps'
    (deps/'sysroot').mkdir(parents=True)
    packages = json.loads((HERE/'dependencies.json').read_text())['packages']
    for package in packages:
        archive = checked(Path('/archives')/package['filename'], package['sha256'])
        command('dpkg-deb', '-x', archive, deps/'sysroot')
    command('dpkg-deb', '-x', checked(Path('/nvenc.deb'), NVENC_SHA), work/'headers')
    stage = Path('/tmp/toolchain')
    stage.mkdir()
    (stage/'deps').symlink_to(deps)
    (deps/'ascii-stage.txt').write_text(str(stage))
    prefix = runpy.run_path(str(HERE/'build.py'))['relocate'](deps)
    env = {**os.environ, 'LD_LIBRARY_PATH': str(prefix/'lib/x86_64-linux-gnu'),
           'PKG_CONFIG_PATH': str(deps/'pkgconfig'), 'CPLUS_INCLUDE_PATH': '/w/headers/usr/include'}
    build = work/'out'
    build.mkdir()
    (build/'app').mkdir()
    qmake = prefix/'lib/qt6/bin/qmake6'
    command(qmake, source/'moonlight-qt.pro', 'CONFIG+=release', '-nocache', cwd=build, env=env)
    command(qmake, source/'app/app.pro', 'CONFIG+=release', cwd=build/'app', env=env)
    command('make', f'-j{jobs}', 'release', cwd=build, env=env)
    features = set(re.findall(r'-D(HAS_[A-Z0-9_]+|HAVE_[A-Z0-9_]+)', (build/'app/Makefile.Release').read_text()))
    if features != FEATURES:
        raise ValueError(f'Unexpected feature selection: {sorted(features)}')
    output = work/'viewer'
    command('strip', '--strip-unneeded', '-o', output, build/'app/moonlight')
    record = dict(commits=COMMITS, inputs=pins, dependency_count=len(packages), headers_sha256=NVENC_SHA,
                  compile_jobs=jobs, ffmpeg_source_sha256=digest(ffmpeg), features=sorted(features),
                  compiler=subprocess.check_output(['c++','-dumpfullversion'],text=True).strip(),
                  qt=subprocess.check_output([qmake,'-query','QT_VERSION'],text=True,env=env).strip(),
                  objects_built=len(list(build.rglob('*.o'))), viewer_sha256=digest(output),
                  viewer_bytes=output.stat().st_size, runtime_tested=False)
    if cuda_sdl:
        record['variant'] = 'cuda-sdl'
    (work/'result.json').write_text(json.dumps(record, indent=2)+'\n')


def build(upstream, archives, headers, output, jobs, cuda_sdl=False):
    if output != output.resolve() or not output.parent.is_dir() or output.exists() or not 1 <= jobs <= 8:
        raise ValueError('Use a new output under an existing real directory and 1..8 jobs')
    env = {'PATH':'/usr/bin:/bin', 'HOME':'/nonexistent', 'GIT_CONFIG_NOSYSTEM':'1',
           'GIT_CONFIG_GLOBAL':'/dev/null', 'GIT_ALLOW_PROTOCOL':'', 'GIT_OPTIONAL_LOCKS':'0'}
    stores = []
    for name in COMMITS:
        directory = (upstream/name).resolve(strict=True)
        git = ['git','-C',str(directory),'rev-parse','--path-format=absolute']
        if Path(subprocess.check_output([*git,'--show-toplevel'],env=env,text=True).strip()) != directory:
            raise ValueError(f'Submodule is not initialized: {name}')
        stores.append(Path(subprocess.check_output([*git,'--git-path','objects'],env=env,text=True).strip()).resolve(strict=True))
    output.mkdir(mode=0o700)
    with tempfile.TemporaryDirectory(dir=output) as temporary:
        args = ['bwrap','--unshare-all','--clearenv','--die-with-parent','--new-session','--cap-drop','ALL',
                '--ro-bind','/usr','/usr','--symlink','usr/lib','/lib','--symlink','usr/lib64','/lib64',
                '--symlink','usr/bin','/bin','--ro-bind','/etc/alternatives','/etc/alternatives',
                '--ro-bind','/etc/ld.so.cache','/etc/ld.so.cache','--proc','/proc','--dev','/dev','--tmpfs','/tmp',
                '--setenv','PATH','/usr/bin:/bin','--setenv','HOME','/tmp','--setenv','LC_ALL','C.UTF-8',
                '--setenv','SOURCE_DATE_EPOCH','1795046400','--bind',temporary,'/w','--chdir','/w',
                '--ro-bind',str(headers.resolve(strict=True)),'/nvenc.deb']
        for index, store in enumerate(stores):
            args += ['--ro-bind',str(store),f'/objects/{index}']
        for name in [Path(__file__).name, *input_pins(cuda_sdl)]:
            args += ['--ro-bind',str(HERE/name),'/recipe/'+name]
        for package in json.loads(checked(HERE/'dependencies.json',PINS['dependencies.json']).read_text())['packages']:
            name = package['filename']
            path = archives/name
            if path.is_symlink() or not path.is_file():
                raise ValueError(f'Missing archive: {name}')
            args += ['--ro-bind',str(path.resolve()),'/archives/'+name]
        with (output/'build.log').open('xb') as log:
            build_arguments = f'{jobs}, {cuda_sdl!r}'
            command(*args,'/usr/bin/python3','-IB','-c',
                    "import runpy; runpy.run_path('/recipe/build-source-viewer.py')['compile_viewer']("+build_arguments+")",
                    stdout=log, stderr=subprocess.STDOUT)
        temporary = Path(temporary)
        record = json.loads((temporary/'result.json').read_text())
        checked(temporary/'viewer', record['viewer_sha256']).rename(output/'moonlight')
        record.update(recipe_sha256=digest(Path(__file__)), build_log_sha256=digest(output/'build.log'))
        (output/'provenance.json').write_text(json.dumps(record,indent=2)+'\n')
        print(record['viewer_sha256'], output/'moonlight')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('upstream','archives','headers','output'):
        parser.add_argument(name,type=Path)
    parser.add_argument('--jobs',type=int,default=2)
    parser.add_argument('--cuda-sdl',action='store_true',help='build a separate opt-in CUDA-to-SDL lab viewer')
    options = parser.parse_args()
    build(options.upstream, options.archives, options.headers, options.output.absolute(), options.jobs, options.cuda_sdl)

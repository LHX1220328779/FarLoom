"""Assemble private bundles. --h1 uses the current Workbench on both ends."""
from pathlib import Path
import argparse,json,hashlib,os,shutil,subprocess as sp,tempfile
here=Path(__file__).resolve().parent
repo=here.parents[1];build=repo/'build'
runtime_build=Path(os.environ.get('FARLOOM_RUNTIME_BUILD_DIR',str(repo/'farloom-office-preview/build')))
if not runtime_build.is_dir():runtime_build=build
h1_build=Path(os.environ.get('FARLOOM_BUILD_DIR',str(build/'office-h1')))
workspace=repo if (repo/'farloom-office-lab').exists() else repo.parent
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('output',type=Path)
parser.add_argument('--h1',action='store_true',help='Package the native Workbench and Viewer built by build-h1.sh')
parser.add_argument('--version',help='Candidate revision recorded in both role bundles')
args=parser.parse_args()
version=args.version or ('dev418-office-h1-r2' if args.h1 else 'dev418-office-g5-r2')
if not version or any(c not in 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-._' for c in version):
    raise SystemExit('Use a simple candidate version without path separators')
controller=runtime_build/'office-native/office-preview'
host=runtime_build/'gtwall-ubuntu-20261214-r2'
root=args.output.resolve();os.umask(0o077)
if not __debug__ or not root.is_relative_to(build) or root==build:raise SystemExit('Use a private subdirectory of build')
root.mkdir(mode=0o700,parents=True,exist_ok=True)
if any(root.iterdir()):raise SystemExit('Use an empty output directory. Existing trials are preserved.')

def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def dump(path,data):path.write_text(json.dumps(data,indent=2,ensure_ascii=False)+'\n')
def copy(src,dst):
    if src.is_dir():shutil.copytree(src,dst)
    else:shutil.copy2(src,dst)

src=controller/'opt/farloom'
if args.h1:
    # Reuse the Fcitx4-enabled SDL and Jammy libraries, never the old shell.
    host=controller
    workbench=h1_build/'target/release/farloom-workbench'
    viewer=h1_build/'viewer/farloom-noqt-viewer'
    sdl=h1_build/'sdl2/libSDL2-2.0.so.0'
    if not sdl.is_file():raise SystemExit('Build the patched SDL with build-h1.sh before packaging H1')
else:
    g3=repo.parent/'farloom-session-baseline/evidence/physical-20261215-g/native1/verified.sha256'
    sp.run(['sha256sum','--quiet','-c',g3],cwd=src,check=True)
    sp.run(['sha256sum','--quiet','-c',repo/'frontend/workbench/src-tauri/src/gtwall/ui.sha256'],cwd=src/'gtwall/ui',check=True)
    workbench=host/'opt/farloom/bin/farloom-workbench'
    assert sha(workbench)=='25db14bfb50052e6aeb7fcbc1e93b21c0f739496f42c6a2bd8f1dd52847a40d5'
    assert sha(host/'opt/farloom/bin/sunshine')==sha(src/'bin/sunshine')
g5=runtime_build/'office-wheel-g5/sunshine'
assert sha(g5)=='60f225540876a543432c4c77a4c9221e7b3d6d4c8f7bbc878ef233adb3ff332e'
sample_paths=[workspace/'farloom-office-lab/runs'/('wifi-udp-20261215T'+stamp+'Z')/'sample.json' for stamp in ('154904','154956')]
samples=[json.loads(p.read_text()) for p in sample_paths] if all(p.is_file() for p in sample_paths) else []
wifi={key:sum(s[side][field] for s in samples) for key,side,field in [('forward','host','received'),('reverse','client','received'),('replies','client','ack_received'),('sent','client','sent')]}
wifi['observations_utc']=[s['utc'] for s in samples]
artifacts=[]
for role,base in [('host',host),('controller',controller)]:
    name='FarLoom-'+version+'-'+role
    folder=root/name;folder.mkdir(mode=0o700)
    runtime=folder/'opt/farloom';runtime.mkdir(parents=True)
    origin=base/'opt/farloom'
    for part in ['lib','libexec','release.json']:
        copy(origin/part,runtime/part)
    if args.h1:
        copy(sdl,runtime/'lib/libSDL2-2.0.so.0')
    (runtime/'bin').mkdir()
    if role=='controller' or args.h1:
        copy(src/'SDL2-LICENSE.txt',runtime/'SDL2-LICENSE.txt')
    if role=='controller' and not args.h1:
        copy(src/'gtwall',runtime/'gtwall')
        copy(src/'bin/farloom-gtwall',runtime/'bin/farloom-gtwall')
    copy(origin/'bin/farloom-update-install',runtime/'bin/farloom-update-install')
    copy(viewer if args.h1 else origin/'bin/farloom-noqt-viewer',runtime/'bin/farloom-noqt-viewer')
    copy(workbench,runtime/'bin/farloom-workbench')
    copy(g5,runtime/'bin/sunshine')
    for sub in ('doc/farloom','farloom/sunshine'):
        copy(base/'usr/share'/sub,folder/'usr/share'/sub)
    for sub in ('LICENSE','NOTICE.md'):copy(repo/sub,folder/sub)
    copy(here/'launch.py',folder/'launch.py')
    copy(here/('H1.md' if args.h1 else 'README.md'),folder/'README.md')
    for item in (runtime/'bin').iterdir():item.chmod(0o755)
    m=json.loads((origin/'manifest.json').read_text())
    m['components']={p.name:dict(path='/opt/farloom/bin/'+p.name,bytes=p.stat().st_size,sha256=sha(p)) for p in sorted((runtime/'bin').iterdir())}
    m['component_modes']={k:'0755' for k in m['components']}
    m['private_libraries']={p.name:dict(base_path='opt/farloom/lib/'+p.name,after_sha256=sha(p),bytes=p.stat().st_size) for p in sorted((runtime/'lib').iterdir())}
    m.update(provenance_note='Private trial. Upstream records describe the base release only.',public_release=False,physical_validated=False,trial_revision=version,desktop_runtime='Tauri 2 + native FarLoom')
    dump(runtime/'manifest.json',m)
    dump(folder/'trial.json',dict(version=version,role=role,wifi=wifi,baseline='ef9470e155511b3b88eaf0db02b21e50c76f3406',signature='local development build, unsigned',
         desktop='workbench' if args.h1 else 'g5'))
    entry=folder/role
    entry.write_text('#!/bin/sh\nset -eu\nunset LD_PRELOAD LD_LIBRARY_PATH LD_AUDIT PYTHONHOME PYTHONPATH\nexec /usr/bin/python3 -IB "$(dirname "$(readlink -f "$0")")/launch.py" '+role+' "$@"\n')
    entry.chmod(0o755)
    files=sorted(p for p in folder.rglob('*') if p.is_file())
    assert not any(p.is_symlink() or p.name in ('account-provider.json','account-identity.json','device-provider.json') or p.suffix in ('.pem','.key','.sqlite','.log') for p in files)
    (folder/'SHA256SUMS').write_text(''.join(f'{sha(p)}  {p.relative_to(folder)}\n' for p in files))
    sp.run([entry,'--check'],check=True)
    archive=root/(name+'.tar.gz')
    sp.run(['tar','--sort=name','--mtime=@0','--owner=0','--group=0','--numeric-owner','-czf',archive,'-C',root,name],check=True)
    with tempfile.TemporaryDirectory(dir=root) as tmp:
        sp.run(['tar','--no-same-owner','-xzf',archive,'-C',tmp],check=True)
        sp.run([Path(tmp)/name/role,'--check'],check=True)
    artifacts.append(f'{sha(archive)}  {archive.name}\n')
(root/'SHA256SUMS').write_text(''.join(artifacts))
print(''.join(artifacts))

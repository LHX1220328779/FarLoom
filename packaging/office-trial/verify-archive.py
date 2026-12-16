"""Recheck private G5 archives on disk without connecting to either device."""
import hashlib,json,subprocess as sp,sys,tempfile
from pathlib import Path
root=Path(sys.argv[1]).resolve()
assert __debug__
sp.run(['sha256sum','-c','SHA256SUMS'],cwd=root,check=True)
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
with tempfile.TemporaryDirectory(dir=root) as d:
    for role in ('controller','host'):
        name='FarLoom-dev418-office-g5-r2-'+role
        sp.run(['tar','--no-same-owner','-xzf',root/(name+'.tar.gz'),'-C',d],check=True)
        folder=Path(d)/name; exe=folder/role; r=folder/'opt/farloom'
        meta=json.loads((r/'manifest.json').read_text()); trial=json.loads((folder/'trial.json').read_text())
        assert trial['version']==meta['trial_revision']=='dev418-office-g5-r2' and trial['role']==role
        for sub,key,field in [('bin','components','sha256'),('lib','private_libraries','after_sha256')]:
            assert set(meta[key])=={p.name for p in (r/sub).iterdir()}
            for k,v in meta[key].items():
                p=r/sub/k
                assert p.stat().st_size==v['bytes'] and sha(p)==v[field]
        assert sha(r/'bin/sunshine')=='60f225540876a543432c4c77a4c9221e7b3d6d4c8f7bbc878ef233adb3ff332e'
        assert sha(r/'bin/farloom-workbench')=='25db14bfb50052e6aeb7fcbc1e93b21c0f739496f42c6a2bd8f1dd52847a40d5'
        if role=='controller':
            assert sha(r/'bin/farloom-gtwall')=='b7f980eeee65c0a847e8acc6ed7783abb79f842999404c860a69163ee84df55f'
            assert sha(r/'bin/farloom-noqt-viewer')=='4fe9764213480d552edbbbc5de14577838fca49cde27cdd619dbf1df82b53265'
        sp.run([exe,'--check'],check=True)
        fail=sp.run([exe,'--path','wifi'],capture_output=True,text=True,timeout=10)
        assert fail.returncode==1 and '单向到达' in fail.stderr and '10/10' in fail.stderr
        print(role,sha(r/'bin/sunshine'),fail.stderr.strip(),flush=True)
    sp.run(['/usr/bin/python3','-IB',Path(__file__).with_name('check.py'),d],check=True)

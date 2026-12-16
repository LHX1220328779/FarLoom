"""Exercise packaged route selection and handshake handling without network or GUI."""
from pathlib import Path
from unittest.mock import patch
import json,runpy,sys,os,tempfile,contextlib,io
root=Path(sys.argv[1]).resolve()
for role in ['host','controller']:
    folder=root/('FarLoom-dev418-office-g5-r2-'+role)
    opts=json.loads((folder/'trial.json').read_text());assert opts['wifi']['forward']==opts['wifi']['sent']==10
    g=runpy.run_path(str(folder/'launch.py'))['main'].__globals__
    with tempfile.TemporaryDirectory(dir=root) as td, patch.dict(os.environ,{'HOME':td,'DISPLAY':':0','XDG_SESSION_TYPE':'x11','FARLOOM_ACCOUNT_PROVIDER_CONFIG':str(Path(td)/'provider.json')}):
        provider=Path(td)/'provider.json';provider.write_text(json.dumps({'origin':'https://directory.invalid','providerKind':'device'}));provider.chmod(0o600)
        with patch.object(g['http'].client,'HTTPSConnection') as net,patch.object(g['sp'] if 'sp' in g else g['subprocess'],'check_output',return_value=json.dumps([{'ifname':'tailscale0','addr_info':[{'local':'100.64.0.1'}]}]).encode()),patch.object(g['os'],'execve') as launch,patch.object(g['subprocess'],'run') as runner,contextlib.redirect_stdout(io.StringIO()):
            runner.return_value.returncode=0;runner.return_value.stdout=''
            sys.argv=['launch.py',role,'--path','wifi']
            try:g['main']()
            except SystemExit as e:assert '单向' in str(e)
            else:raise AssertionError('one-way path did not exit')
            net.assert_not_called();launch.assert_not_called()
            sys.argv=['launch.py',role]
            conn=net.return_value;conn.request.side_effect=TimeoutError
            try:g['main']()
            except SystemExit as e:assert '双向握手未完成' in str(e)
            else:raise AssertionError('timeout did not exit')
            launch.assert_not_called();conn.close.assert_called_once()
            conn.request.side_effect=None;response=conn.getresponse.return_value;response.status=200
            response.read.return_value=b'{"protocol":"farloom-account-v1","devicePairing":true,"loginProvider":"device"}'
            g['main']();launch.assert_called_once();cmd,argv,env=launch.call_args.args
            assert cmd.name==g['ROLES'][role] and argv==[str(cmd)] and 'FARLOOM_HOST_LAN_IPV4' not in env
            assert env['FARLOOM_ACCOUNT_PROVIDER_CONFIG']==str(provider)
            if role=='host':assert (Path(env['XDG_CONFIG_HOME'])/'farloom/host/access-network').read_text().strip()=='tailnet'
    print(role,'PASS offline one-way exit, no directory response, retry to launch boundary, isolated profile')

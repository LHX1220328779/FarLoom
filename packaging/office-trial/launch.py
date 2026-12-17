#!/usr/bin/python3 -IB
"""Private Ubuntu trial. No network access in --check or --check-provider."""
import argparse, hashlib, http.client, ipaddress, json, os, platform, ssl, stat, subprocess, sys, time
from pathlib import Path
from urllib.parse import urlsplit

ROOT = Path(__file__).resolve().parent
RUNTIME = ROOT/'opt/farloom'
ROLES = ('controller', 'host')
def wifi_status(record):
    forward, reverse, replies = (record[k] for k in ('forward','reverse','replies'))
    if forward and not reverse and not replies:
        return f'双 Wi-Fi 上次测试仅单向到达，正向 {forward}/{record["sent"]}，反向与回执均为零。已退出，请使用双方已授权的组网，或待双向复验通过后重试。'
    return '没有本次双 Wi-Fi 媒体准入记录，请使用已授权的组网。'


def require(ok, message):
    if not ok:
        raise SystemExit(message)


def verify(role):
    require(platform.machine() == 'x86_64', '需要 Ubuntu amd64。')
    manifest = json.loads((ROOT/'trial.json').read_text())
    require(manifest['role'] == role, '请使用本包对应的启动入口。')
    native = manifest.get('desktop') == 'workbench'
    entry = 'farloom-workbench' if native or role == 'host' else 'farloom-gtwall'
    for line in (ROOT/'SHA256SUMS').read_text().splitlines():
        digest, rel = line.split('  ', 1)
        path = ROOT/rel
        require(path.resolve() == path and path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == digest,
                '组件校验未通过，请重新解压完整试用包。')
    for name in (entry, 'sunshine' if role == 'host' else 'farloom-noqt-viewer'):
        binary = RUNTIME/'bin'/name
        require(os.access(binary,os.X_OK) and not binary.stat().st_mode & 0o022, '请在本机 Linux 文件系统以普通用户解压。')
        env = {'PATH':'/usr/bin:/bin','LC_ALL':'C'}
        if name != entry:
            env['LD_LIBRARY_PATH'] = str(RUNTIME/'lib')
        r = subprocess.run(['/usr/bin/ldd',binary],capture_output=True,text=True,env=env,timeout=12)
        missing = [line.strip().split()[0] for line in r.stdout.splitlines() if 'not found' in line]
        require(not r.returncode and not missing, name+' 动态库不完整，请检查 '+', '.join(missing))
    print(manifest['version'],role,entry,'文件和动态库已核对。',flush=True)
    return RUNTIME/'bin'/entry, native


def provider_file():
    explicit = os.getenv('FARLOOM_ACCOUNT_PROVIDER_CONFIG')
    cfg = Path(os.getenv('XDG_CONFIG_HOME') or Path.home()/'.config')
    choices = [Path(explicit)] if explicit else [cfg/'farloom/account-provider.json', Path('/etc/farloom/account.json')]
    path = next((p for p in choices if p.is_file()),None)
    require(path, '未找到设备目录配置。请按试用说明在两端指定同一份设备服务公开配置。')
    m = path.lstat()
    require(stat.S_ISREG(m.st_mode) and m.st_nlink==1 and m.st_size<=32768 and m.st_uid in (0,os.getuid()) and
            not m.st_mode & (0o022 if m.st_uid==0 else 0o077), '请核对设备目录配置文件的所有者与私有权限。')
    data = json.loads(path.read_bytes())
    require(isinstance(data,dict) and set(data)<= {'providerKind','origin','caCertificate'} and data.get('providerKind')=='device',
            '需要 FarLoom 设备目录的公开配置。')
    url = urlsplit(data['origin'])
    require(url.scheme=='https' and url.hostname and url.username is None and not url.path and not url.query and not url.fragment,
            '设备目录必须使用不带路径的 HTTPS 源。')
    cert=data.get('caCertificate')
    require(cert is None or isinstance(cert,str) and cert.startswith('-----BEGIN CERTIFICATE-----') and 'PRIVATE KEY' not in cert,
            '设备目录证书格式错误。')
    ctx=ssl.create_default_context(cadata=cert)
    print('设备目录配置指纹',hashlib.sha256(json.dumps(data,sort_keys=True).encode()).hexdigest()[:16],flush=True)
    return path.absolute(),url,ctx


def handshake(url,ctx):
    # Same unauthenticated capabilities request as Account::initialize. Never sign in here.
    conn=http.client.HTTPSConnection(url.hostname,url.port or 443,context=ctx,timeout=6)
    try:
        conn.request('POST','/v1/capabilities',body=b'{}',headers={'Content-Type':'application/json'})
        response=conn.getresponse()
        require(response.status==200,'设备目录没有确认请求，请检查服务再启动。')
        reply=json.loads(response.read(32769))
        require(reply.get('protocol')=='farloom-account-v1' and reply.get('devicePairing') is True and
                reply.get('loginProvider') in ('device','wechat'),'设备目录未启用设备码授权。')
    except ssl.SSLError:
        raise SystemExit('设备目录 TLS 验证失败，请核对两端服务配置和时钟。')
    except (OSError,http.client.HTTPException,ValueError,AttributeError):
        raise SystemExit('设备目录双向握手未完成。请检查服务和回程，恢复后重新启动。')
    finally:
        conn.close()


def network(role,route,env):
    env.pop('FARLOOM_HOST_LAN_IPV4',None)
    if route=='tailnet':
        rows=json.loads(subprocess.check_output(['/usr/bin/ip','-j','-4','addr','show','up'],timeout=4))
        addresses=[i['local'] for row in rows if row['ifname'].startswith('tailscale') for i in row['addr_info']
                   if ipaddress.ip_address(i['local']) in ipaddress.ip_network('100.64.0.0/10')]
        require(len(addresses)==1,'缺少唯一启用的 Tailscale 地址。请恢复已有组网后重试，未切换到 Wi-Fi。')
        print('使用已有 Tailscale 私网，实际外层可能经网线。请在两端选择同一路径。',flush=True)
        return 'tailnet'
    src,peer,dev=('192.168.253.250','192.168.253.249','eno1') if role=='host' else ('192.168.253.249','192.168.253.250','enx000ec682220b')
    selected=json.loads(subprocess.check_output(['/usr/bin/ip','-j','route','get',peer],timeout=4))[0]
    require(selected.get('dev')==dev and selected.get('prefsrc')==src and not selected.get('gateway'),'缺少已验证的有线直连路径，已退出。')
    if role=='host':
        lease=Path('/run/farloom-wired-253-250.json')
        message='当前没有有效的临时有线试用窗口，未开放远控。请退出或使用已授权的组网路径。'
        require(lease.is_file() and not lease.is_symlink() and lease.stat().st_uid==0 and not lease.stat().st_mode&0o022,message)
        d=json.loads(lease.read_text())
        require((d.get('host_ip'),d.get('client_ip'),d.get('host_interface'))==(src,peer,dev) and
                d.get('deadline',0)-time.clock_gettime(time.CLOCK_BOOTTIME)>485,message)
        env['FARLOOM_HOST_LAN_IPV4']=src
        print('临时有线试用，请在窗口关闭前停止远控并退出。',flush=True)
    return 'lan'


def main():
    os.umask(0o077)
    p=argparse.ArgumentParser(description='FarLoom 双机办公试用')
    p.add_argument('role',choices=ROLES);p.add_argument('--path',choices=['tailnet','wired','wifi'],default='tailnet')
    mode=p.add_mutually_exclusive_group();mode.add_argument('--check',action='store_true');mode.add_argument('--check-provider',action='store_true')
    args=p.parse_args();role=args.role
    binary,native=verify(role)
    if args.check:return
    if args.path=='wifi':raise SystemExit(wifi_status(json.loads((ROOT/'trial.json').read_text())['wifi']))
    file,url,ctx=provider_file()
    if args.check_provider:return
    require(os.geteuid()!=0 and os.getenv('DISPLAY') and os.getenv('XDG_SESSION_TYPE','x11')=='x11','请在普通用户登录的 X11 桌面运行。')
    env=dict(os.environ)
    selected=network(role,args.path,env)
    handshake(url,ctx)
    for key in ('LD_LIBRARY_PATH','LD_PRELOAD','LD_AUDIT','FARLOOM_TRIAL_DIR','FARLOOM_VIDEO_TRACE_DIR','FARLOOM_BITRATE_TRACE','FARLOOM_TRANSPORT_TRACE','FARLOOM_GTWALL_AUTO_BITRATE'):
        env.pop(key,None)
    env.update(FARLOOM_ACCOUNT_PROVIDER_CONFIG=str(file),GDK_BACKEND='x11',SDL_VIDEODRIVER='x11')
    profile_name='farloom-office-h1' if native else 'farloom-office-g3'
    base=Path.home()/'.local/share'/profile_name/role/selected
    for key in ('CONFIG','DATA','CACHE','STATE'):
        folder=base/key.lower();folder.mkdir(mode=0o700,parents=True,exist_ok=True)
        env['XDG_'+key+'_HOME']=str(folder)
    if role=='host':
        profile=base/'config/farloom/host';profile.mkdir(parents=True,mode=0o700,exist_ok=True)
        setting=profile/'access-network'
        if not setting.exists():
            with setting.open('x') as f:f.write(selected+'\n')
        require(setting.read_text().strip()==selected,'本试用配置的接入网络已改变，请核对被控端设置后重试。')
        if not os.access('/dev/uinput',os.W_OK):print('本用户无法写入 /dev/uinput，请核对原有键鼠权限。',flush=True)
    print('设备目录已应答。请在界面完成设备码授权。短断后仅在原授权有效时恢复，主动停止后需重新授权。',flush=True)
    os.execve(binary,[str(binary)],env)

if __name__=='__main__':
    try:main()
    except (OSError,ValueError,KeyError,TypeError,subprocess.SubprocessError) as error:
        raise SystemExit('启动检查未通过，请核对组件、服务配置与所选网络后重试。('+type(error).__name__+')')

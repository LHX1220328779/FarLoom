"""Discover only known diagnostic configuration, without exporting credentials."""
import json
import os
from pathlib import Path
import shutil
import ssl
import time
from urllib.parse import urlsplit


class ConfigurationError(Exception):
    def __init__(self, code):
        super().__init__(code)
        self.code = code


def config_root():
    return Path(os.environ.get('XDG_CONFIG_HOME') or Path.home()/'.config')/'farloom'


def default_path():
    return config_root()/'diagnostics/config.json'


def discover(explicit=None):
    if explicit is not None:
        path=Path(explicit)
        if not path.is_file():raise ConfigurationError('needs_configuration')
        return path.resolve(),'explicit'
    path=default_path()
    if path.is_file():return path.resolve(),'software_configuration'
    paths=set()
    for proc in Path('/proc').iterdir():
        if not proc.name.isdigit() or int(proc.name)==os.getpid():continue
        try:
            if proc.stat().st_uid!=os.getuid():continue
            argv=[v.decode() for v in (proc/'cmdline').read_bytes().split(b'\0') if v]
            if not argv or not Path(argv[0]).name.startswith('python'):continue
            scripts=[v for v in argv[1:4] if Path(v).name=='collect.py']
            if not scripts or '--config' not in argv:continue
            candidate=Path(argv[argv.index('--config')+1])
            if not candidate.is_absolute():candidate=Path(os.readlink(proc/'cwd'))/candidate
            if candidate.is_file() and candidate.stat().st_uid==os.getuid():paths.add(candidate.resolve())
        except (OSError,ValueError,UnicodeError,IndexError):continue
    if not paths:raise ConfigurationError('needs_configuration')
    if len(paths)!=1:raise ConfigurationError('configuration_ambiguous')
    return paths.pop(),'existing_collector'


def read(path):
    try:
        cfg=json.loads(Path(path).read_text())
        if not isinstance(cfg,dict):raise ValueError()
        for key in ('endpoint','run','role','token'):
            if not isinstance(cfg.get(key),str) or not cfg[key]:raise ValueError()
        endpoint=urlsplit(cfg['endpoint'])
        if endpoint.scheme!='https' or not endpoint.hostname or endpoint.username or endpoint.password or endpoint.query or endpoint.fragment:raise ValueError()
        if cfg['role'] not in ('controller','host','receiver','local-check'):raise ValueError()
        if cfg.get('expires_utc') is not None and time.time()>=float(cfg['expires_utc']):
            raise ConfigurationError('configuration_expired')
        if cfg.get('ca'):
            ca=Path(cfg['ca'])
            cfg['ca']=str(ca if ca.is_absolute() else Path(path).resolve().parent/ca)
            if not Path(cfg['ca']).is_file():raise ValueError()
        else:
            provider=next((p for p in (config_root()/'account-provider.json',Path('/etc/farloom/account.json')) if p.is_file()),None)
            if provider:
                public=json.loads(provider.read_text())
                if isinstance(public.get('caCertificate'),str):cfg['_ca_data']=public['caCertificate']
        cfg['endpoint']=cfg['endpoint'].rstrip('/')
        return cfg
    except ConfigurationError:raise
    except (OSError,ValueError,TypeError):raise ConfigurationError('configuration_error')


def tls_context(cfg):
    try:
        context=ssl.create_default_context(cafile=cfg.get('ca'),cadata=cfg.get('_ca_data'))
        context.minimum_version=ssl.TLSVersion.TLSv1_2
        return context
    except (OSError,ValueError,ssl.SSLError):raise ConfigurationError('configuration_error')


def migrate(path,cfg,destination=None):
    target=Path(destination) if destination else default_path()
    if target.resolve()==Path(path).resolve():return target
    if target.exists():raise ConfigurationError('configuration_already_exists')
    target.parent.mkdir(parents=True,exist_ok=True,mode=0o700)
    target.parent.chmod(0o700)
    # Copy the collector's role authorization, never product account credentials.
    clean={k:cfg[k] for k in ('endpoint','run','role','token','expires_utc') if k in cfg}
    if cfg.get('ca') or cfg.get('_ca_data'):
        ca=target.parent/'diagnostics-ca.pem'
        if cfg.get('ca'):shutil.copyfile(cfg['ca'],ca)
        else:ca.write_text(cfg['_ca_data'])
        ca.chmod(0o600);clean['ca']=ca.name
    with target.open('x') as stream:json.dump(clean,stream,separators=(',',':'))
    target.chmod(0o600)
    return target


def prepare(explicit=None,migrate_existing=False,destination=None):
    path,source=discover(explicit)
    cfg=read(path)
    tls_context(cfg)
    if migrate_existing:
        path=migrate(path,cfg,destination);cfg=read(path);source='migrated_existing'
    return cfg,source

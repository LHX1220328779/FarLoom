#!/usr/bin/env python3
"""Read only input-method metadata from the native Workbench diagnostic action."""
import configparser
import datetime
import json
import os
from pathlib import Path
import shutil
import subprocess

NAMES = ('XDG_CURRENT_DESKTOP', 'XDG_SESSION_TYPE', 'LANG', 'LC_CTYPE',
         'GTK_IM_MODULE', 'QT_IM_MODULE', 'XMODIFIERS', 'SDL_IM_MODULE',
         'SDL_VIDEODRIVER', 'SDL_IME_INTERNAL_EDITING')
result = {'observed_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(),
          'scope': 'Read-only IME metadata; no input text, clipboard, passwords or app content',
          'workbench_environment': {k: os.environ[k] for k in NAMES if k in os.environ},
          'processes': [], 'queries': {}, 'preferences': {}}
services = set()
for path in Path('/proc').iterdir():
    if not path.name.isdigit():
        continue
    try:
        if path.stat().st_uid != os.getuid():
            continue
        name = (path / 'comm').read_text().strip()
        executable = Path(os.readlink(path / 'exe')).name
        if name in ('fcitx', 'fcitx5', 'ibus-daemon'):
            services.add(name)
            result['processes'].append({'pid': int(path.name), 'process': name})
        elif executable in ('farloom-workbench', 'farloom-noqt-viewer'):
            environment = {}
            for entry in (path / 'environ').read_bytes().split(b'\0'):
                key, _, value = entry.partition(b'=')
                key = key.decode(errors='replace')
                if key in NAMES:
                    environment[key] = value.decode(errors='replace')
            result['processes'].append({'pid': int(path.name), 'process': executable,
                                        'startup_environment': environment})
    except (OSError, ValueError):
        continue


def query(label, argv):
    if not shutil.which(argv[0]):
        result['queries'][label] = {'available': False}
        return
    try:
        value = subprocess.run(argv, capture_output=True, text=True, timeout=3)
        result['queries'][label] = {'exit': value.returncode,
                                    'value': value.stdout.strip()[:2048] if value.returncode == 0 else None}
    except subprocess.TimeoutExpired:
        result['queries'][label] = {'timed_out': True}


if any(word in os.environ.get('XDG_CURRENT_DESKTOP', '').lower() for word in ('gnome', 'ubuntu', 'unity')):
    query('gnome_configured_sources', ['gsettings', 'get', 'org.gnome.desktop.input-sources', 'sources'])
    query('gnome_recent_sources', ['gsettings', 'get', 'org.gnome.desktop.input-sources', 'mru-sources'])
    # The GNOME "current" key is deprecated/ignored, so do not report it as live state.
if 'ibus-daemon' in services:
    query('ibus_current_engine', ['ibus', 'engine'])
for name in ('fcitx', 'fcitx5'):
    if name not in services:
        continue
    query(name + '_state', [name + '-remote'])
    profile = Path(os.environ.get('XDG_CONFIG_HOME', str(Path.home() / '.config'))) / name / 'profile'
    if profile.is_file() and profile.stat().st_size < 65536:
        parser = configparser.ConfigParser(interpolation=None, strict=False)
        try:
            parser.read(profile)
            selected = {}
            for section in parser.sections():
                for key in ('IMName', 'EnabledIMList', 'DefaultIM', 'Name'):
                    if parser.has_option(section, key):
                        selected[section + '/' + key] = parser.get(section, key)[:1024]
            result['preferences'][name] = selected
        except (OSError, configparser.Error):
            result['preferences'][name] = {'readable': False}
result['limitations'] = ['fcitx state is queried while the Workbench diagnostic panel is active, not a capture of Viewer key events',
                         'Configured/recent input sources and saved profiles are not proof of successful composition']
print(json.dumps(result, ensure_ascii=False, indent=2))

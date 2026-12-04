#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
root=$(cd -- "$here/../.." && pwd -P)
output="$root/build/native-console"
deps="$root/build/native-deps/sysroot/usr"
mkdir -p -- "$output"
# qmake must see ASCII paths while the user's checkout may contain Chinese.
stage=$(mktemp -d /tmp/farloom-console.XXXXXXXX)
trap 'rm -rf -- "$stage"' EXIT
ln -s -- "$here" "$stage/source"
ln -s -- "$output" "$stage/output"
ln -s -- "$deps" "$stage/deps"
export LD_LIBRARY_PATH="$deps/lib/x86_64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
qmake="$deps/lib/qt6/bin/qmake6"
mkdir -p -- "$output/app" "$output/tests" "$output/discovery-tests" "$output/ui-tests" "$output/hostapi-tests" "$output/hostmanager-tests" "$output/avahi-tests" "$output/host-integration" "$output/hostpanel-ui-tests" "$output/advancedsettings-tests"
(cd -- "$stage/output/app" && "$qmake" "$stage/source/console.pro" && make -j4)
(cd -- "$stage/output/tests" && "$qmake" "$stage/source/tests.pro" && make -j4)
(cd -- "$stage/output/discovery-tests" && "$qmake" "$stage/source/discovery-tests.pro" && make -j4)
(cd -- "$stage/output/ui-tests" && "$qmake" "$stage/source/ui-tests.pro" && make -j4)
(cd -- "$stage/output/hostapi-tests" && "$qmake" "$stage/source/hostapi-tests.pro" && make -j4)
(cd -- "$stage/output/hostmanager-tests" && "$qmake" "$stage/source/hostmanager-tests.pro" && make -j4)
(cd -- "$stage/output/avahi-tests" && "$qmake" "$stage/source/avahi-tests.pro" && make -j4)
(cd -- "$stage/output/host-integration" && "$qmake" "$stage/source/host-integration.pro" && make -j4)
(cd -- "$stage/output/hostpanel-ui-tests" && "$qmake" "$stage/source/hostpanel-ui-tests.pro" && make -j4)
(cd -- "$stage/output/advancedsettings-tests" && "$qmake" "$stage/source/advancedsettings-tests.pro" && make -j4)
chmod 0755 "$output/app/farloom-console" "$output/tests/console-tests"
env QT_QPA_PLATFORM=offscreen QT_PLUGIN_PATH="$deps/lib/x86_64-linux-gnu/qt6/plugins" "$output/tests/console-tests"
env QT_QPA_PLATFORM=offscreen QT_PLUGIN_PATH="$deps/lib/x86_64-linux-gnu/qt6/plugins" "$output/discovery-tests/discovery-tests"
env QT_QPA_PLATFORM=offscreen QT_PLUGIN_PATH="$deps/lib/x86_64-linux-gnu/qt6/plugins" FARLOOM_UI_PREVIEW="$output/add-device-large.png" "$output/ui-tests/console-ui-tests"
env QT_QPA_PLATFORM=offscreen QT_PLUGIN_PATH="$deps/lib/x86_64-linux-gnu/qt6/plugins" "$output/hostapi-tests/hostapi-tests"
env QT_QPA_PLATFORM=offscreen QT_PLUGIN_PATH="$deps/lib/x86_64-linux-gnu/qt6/plugins" "$output/hostmanager-tests/hostmanager-tests"
env QT_QPA_PLATFORM=offscreen QT_PLUGIN_PATH="$deps/lib/x86_64-linux-gnu/qt6/plugins" "$output/avahi-tests/avahi-tests"
env QT_QPA_PLATFORM=offscreen QT_PLUGIN_PATH="$deps/lib/x86_64-linux-gnu/qt6/plugins" "$output/hostpanel-ui-tests/hostpanel-ui-tests"
env QT_QPA_PLATFORM=offscreen QT_PLUGIN_PATH="$deps/lib/x86_64-linux-gnu/qt6/plugins" FARLOOM_ADVANCED_PREVIEW="$output/advanced-settings-large.png" "$output/advancedsettings-tests/advancedsettings-tests"
python3 -I - "$here" "$output" <<'PY'
import hashlib
import json
from pathlib import Path
import subprocess
import sys
source, output = map(Path, sys.argv[1:])
digest = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
record = {
    'scope': 'native desktop development build; isolated tests are not physical or WAN acceptance',
    'binary_sha256': digest(output / 'app/farloom-console'),
    'sources': {path.name: digest(path) for path in sorted(source.iterdir())
                if path.is_file() and path.suffix in ('.cpp', '.h', '.pro', '.sh')},
    'compiler': subprocess.check_output(['c++', '--version'], text=True).splitlines()[0],
    'qt': subprocess.check_output([str(source.parents[1] / 'build/native-deps/sysroot/usr/lib/qt6/bin/qmake6'),
                                   '-query', 'QT_VERSION'], text=True).strip(),
}
(output / 'provenance.json').write_text(json.dumps(record, indent=2) + '\n')
PY
printf 'Native console built: %s/app/farloom-console\n' "$output"

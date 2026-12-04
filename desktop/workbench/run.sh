#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/../.." && pwd -P)
lib="$root/build/native-deps/sysroot/usr/lib/x86_64-linux-gnu"
if [[ -f $lib/libQt6Core.so.6 ]]; then
    export LD_LIBRARY_PATH="$lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    export QT_PLUGIN_PATH="$root/build/native-deps/sysroot/usr/lib/x86_64-linux-gnu/qt6/plugins"
fi
test -x "$root/build/workbench/app/farloom-workbench" || { printf '%s\n' 'Build the workbench first: bash desktop/workbench/build.sh' >&2; exit 1; }
exec "$root/build/workbench/app/farloom-workbench" "$@"

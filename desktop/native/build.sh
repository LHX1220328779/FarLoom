#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/../.." && pwd -P)
src=$root/build/moonlight-qt-native
out=$root/build/moonlight-qt-native-build
pin=de2467e433821664cdd2224aad8c89a625be1ad9
patch=$root/desktop/native/farloom-native.patch
jobs=${JOBS:-4}
[[ $jobs =~ ^[1-9][0-9]?$ ]] || { echo 'JOBS must be 1..99' >&2; exit 2; }
command -v qmake6 >/dev/null || { echo 'Install the Qt 6 Linux build dependencies first (qmake6).' >&2; exit 2; }
mkdir -p -- "$root/build"
export GIT_ALLOW_PROTOCOL=https
if [[ ! -e $src ]]; then
    git -c core.hooksPath=/dev/null clone --branch v6.2.0 --depth 1 --no-recurse-submodules \
        https://github.com/moonlight-stream/moonlight-qt.git "$src"
fi
[[ $(git -C "$src" rev-parse HEAD) == "$pin" ]] || { echo 'Unexpected Moonlight Qt revision' >&2; exit 1; }
git -C "$src" -c core.hooksPath=/dev/null submodule update --init --recursive --checkout
modules=$(git -C "$src" submodule status --recursive)
if [[ -z $modules ]] || grep -Eq '^[+U-]' <<<"$modules"; then
    echo 'Native submodule revision mismatch' >&2; exit 1
fi
if ! git -C "$src" apply --reverse --check "$patch" 2>/dev/null; then
    git -C "$src" apply --check "$patch"
    git -C "$src" apply "$patch"
fi
mkdir -p -- "$out"
cd -- "$out"
qmake6 "$src/moonlight-qt.pro" CONFIG+=release -nocache
make -j"$jobs" release
test -x "$out/app/moonlight"
printf 'Native client: %s/app/moonlight\n' "$out"

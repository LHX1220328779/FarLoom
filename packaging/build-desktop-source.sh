#!/bin/bash
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
jobs=${JOBS:-2}
[[ "$jobs" =~ ^[1-8]$ ]] || exit 2
export CARGO_TARGET_DIR="$root/build/noqt-target"
export RUSTFLAGS="${RUSTFLAGS:-} --remap-path-prefix=$root=farloom-source"
npm ci --prefix "$root/frontend/workbench"
npm --prefix "$root/frontend/workbench" run build
cargo build --locked --release -j "$jobs" --manifest-path "$root/frontend/workbench/src-tauri/Cargo.toml"
if [ -d "$root/desktop/updater-rust" ]; then
  cargo build --locked --release -p farloom-updater --bin farloom-update-install -j "$jobs" --manifest-path "$root/frontend/workbench/src-tauri/Cargo.toml"
fi
cmake -S "$root/desktop/viewer" -B "$root/build/noqt-viewer" -DCMAKE_BUILD_TYPE=Release \
  -DMOONLIGHT_COMMON_DIR="$root/vendor/moonlight-common-c" \
  -DJSON_INCLUDE_DIR="$root/vendor/nlohmann-json/single_include" \
  -DVIEWER_BUILD_TESTS=OFF -DCMAKE_BUILD_RPATH_USE_ORIGIN=ON
cmake --build "$root/build/noqt-viewer" --parallel "$jobs"
printf '%s\n' 'Built the native shell and viewer. Use the signed Release package for complete Sunshine assets and installation.'

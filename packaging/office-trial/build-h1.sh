#!/bin/bash
# Rebuild this workspace's private Ubuntu candidate using the local dependency caches.
cd "$(dirname "$0")/../.." || exit 1
set -euo pipefail
umask 077
build=${FARLOOM_BUILD_DIR:-"$PWD/build/office-h1"}
deps=${FARLOOM_DEPS_DIR:-"$PWD/farloom-dev411-pairing/deps"}
if [[ ! -d "$deps" && -d ../farloom-dev411-pairing/deps ]]; then
  deps="$PWD/../farloom-dev411-pairing/deps"
fi
runtime=${FARLOOM_RUNTIME_BUILD_DIR:-"$PWD/farloom-office-preview/build"}
if [[ ! -d "$runtime" ]]; then runtime="$PWD/build"; fi
export FARLOOM_BUILD_DIR="$build" FARLOOM_RUNTIME_BUILD_DIR="$runtime"
export CARGO_TARGET_DIR="$build/target" CARGO_HOME="$build/cargo" TMPDIR="$build/tmp"
export PATH="$deps/rustup/toolchains/stable-x86_64-unknown-linux-gnu/bin:$PATH"
export PKG_CONFIG_PATH="$deps/sysroot/usr/lib/x86_64-linux-gnu/pkgconfig:$deps/sysroot/usr/share/pkgconfig" LIBRARY_PATH="$deps/sysroot/usr/lib/x86_64-linux-gnu"
out=${1:-"$PWD/build/office-trial-h1-$(date -u +%Y%m%dT%H%M%SZ)"}
mkdir -p "$TMPDIR" "$build/pc"
if [[ ! -d frontend/workbench/node_modules ]]; then npm ci --prefix frontend/workbench; fi
(cd frontend/workbench && npm run build) >"$build/frontend-rebuild.log" 2>&1 || { tail -30 "$build/frontend-rebuild.log"; exit 1; }
cargo build --manifest-path frontend/workbench/src-tauri/Cargo.toml --release --locked --offline --bin farloom-workbench -j 4 2>&1 | tee "$build/workbench-rebuild.log"
sed "s|^prefix=.*|prefix=$build/toolchain/usr|" "$build/toolchain/usr/lib/x86_64-linux-gnu/pkgconfig/opus.pc" >"$build/pc/opus.pc"
export PKG_CONFIG_PATH="$build/pc:$PKG_CONFIG_PATH"
cmake -S desktop/viewer -B "$build/viewer" -DCMAKE_BUILD_TYPE=Release -DCMAKE_SKIP_RPATH=ON -DVIEWER_BUILD_TESTS=OFF \
  -DMOONLIGHT_COMMON_DIR="$PWD/vendor/moonlight-common-c" -DJSON_INCLUDE_DIR="$PWD/vendor/nlohmann-json/single_include"
cmake --build "$build/viewer" --target farloom-noqt-viewer --parallel 4
/usr/bin/python3 -IB packaging/office-trial/build.py --h1 --version "${FARLOOM_TRIAL_VERSION:-dev418-office-h1-root-r2}" "$out"
printf 'H1 %s\n' "$out"

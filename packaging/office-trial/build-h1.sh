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
mkdir -p "$build/sdl2-source"
sdl_archive="$build/SDL2-2.32.10.tar.gz"
if [[ ! -f "$sdl_archive" ]]; then
  if [[ -f "$runtime/physical-20261215-c/SDL2-2.32.10.tar.gz" ]]; then
    cp "$runtime/physical-20261215-c/SDL2-2.32.10.tar.gz" "$sdl_archive"
  else
    curl --fail --location --output "$sdl_archive" https://www.libsdl.org/release/SDL2-2.32.10.tar.gz
  fi
fi
tar -xzf "$sdl_archive" --strip-components=1 -C "$build/sdl2-source"
patch -d "$build/sdl2-source" -p1 < desktop/viewer/sdl2-2.32.10-fcitx4.patch
cmake -S "$build/sdl2-source" -B "$build/sdl2" -DCMAKE_BUILD_TYPE=Release -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TEST=OFF -DSDL_TESTS=OFF >"$build/sdl2-configure.log" 2>&1
cmake --build "$build/sdl2" --target SDL2 --parallel 4 >"$build/sdl2-rebuild.log" 2>&1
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
/usr/bin/python3 -IB packaging/office-trial/build.py --h1 --version "${FARLOOM_TRIAL_VERSION:-dev418-office-h1-r7a-candidate}" "$out"
printf 'H1 %s\n' "$out"

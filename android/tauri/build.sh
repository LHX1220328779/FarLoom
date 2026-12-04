#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/../.." && pwd -P)
source "$root/desktop/workbench/tauri-env.sh"
kind=${1:-build}
state="$root/build/android-env"
out="$root/build/tauri-android"
export ANDROID_HOME="${ANDROID_HOME:-$state/sdk}"
ndk="$ANDROID_HOME/ndk/29.0.14206865/toolchains/llvm/prebuilt/linux-x86_64/bin"
export WRY_ANDROID_PACKAGE=dev.farloom.android WRY_ANDROID_LIBRARY=farloom_shell
export WRY_ANDROID_KOTLIN_FILES_OUT_DIR="$out/kotlin/dev/farloom/android"
mkdir -p "$WRY_ANDROID_KOTLIN_FILES_OUT_DIR" "$out/jniLibs"
manifest="$root/frontend/workbench/src-tauri/Cargo.toml"
tauri_platform=$(cargo metadata --locked --format-version 1 --manifest-path "$manifest" --filter-platform aarch64-linux-android |
    python3 -c 'import json,sys,pathlib;print(next(pathlib.Path(p["manifest_path"]).parent/"mobile/android" for p in json.load(sys.stdin)["packages"] if p["name"]=="tauri"))')
sed 's/\$PACKAGE/dev.farloom.android/g' "$tauri_platform/../proguard-tauri.pro" > "$out/proguard-tauri.pro"
export ORG_GRADLE_PROJECT_farloomTauriPlatform="$tauri_platform" ORG_GRADLE_PROJECT_farloomTauriGlue="$root/android/tauri"
export ORG_GRADLE_PROJECT_farloomTauriBuild="$out"
for pair in aarch64-linux-android:arm64-v8a armv7-linux-androideabi:armeabi-v7a i686-linux-android:x86 x86_64-linux-android:x86_64; do
    target=${pair%:*}; abi=${pair#*:}; clang=${target/armv7-linux/armv7a-linux}24-clang
    key=${target^^}; key=${key//-/_}
    env "CARGO_TARGET_${key}_LINKER=$ndk/$clang" "CC_${target//-/_}=$ndk/$clang" "AR_${target//-/_}=$ndk/llvm-ar" \
        cargo build --locked --release --lib -j 4 --manifest-path "$manifest" --target "$target"
    mkdir -p "$out/jniLibs/$abi"
    install -m 644 "$CARGO_TARGET_DIR/$target/release/libfarloom_shell.so" "$out/jniLibs/$abi/"
done
test -s "$WRY_ANDROID_KOTLIN_FILES_OUT_DIR/proguard-wry.pro"
export FARLOOM_ANDROID_WORKBENCH_ASSETS="$root/frontend/workbench/dist/host"
exec bash "$root/tools/android-env/run.sh" "$kind"

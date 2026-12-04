# Source from a build script; installed Rust and pkg-config work without this workspace cache.
tauri_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd -P)
if ! command -v cargo >/dev/null && [[ -x $tauri_root/build/tauri-tools/cargo/bin/cargo ]]; then
    export CARGO_HOME="$tauri_root/build/tauri-tools/cargo" RUSTUP_HOME="$tauri_root/build/tauri-tools/rustup"
    export PATH="$CARGO_HOME/bin:$PATH"
fi
export CARGO_TARGET_DIR="${CARGO_TARGET_DIR:-$tauri_root/build/tauri-target}"
if ! pkg-config --exists webkit2gtk-4.1; then
    tauri_lib="$tauri_root/build/glass-dev-deps/sysroot/usr/lib/x86_64-linux-gnu"
    export PKG_CONFIG_PATH="$tauri_lib/pkgconfig:$tauri_root/build/tauri-tools/devdeps/sysroot/usr/lib/x86_64-linux-gnu/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
    # The workspace carries the development symlinks; Ubuntu supplies the runtime libraries.
    mkdir -p "$tauri_root/build/tauri-tools/link"
    for soname in javascriptcoregtk-4.1 webkit2gtk-4.1 soup-3.0; do
        ln -sf "/usr/lib/x86_64-linux-gnu/lib$soname.so.0" "$tauri_root/build/tauri-tools/link/lib$soname.so"
    done
    export LIBRARY_PATH="$tauri_root/build/tauri-tools/link${LIBRARY_PATH:+:$LIBRARY_PATH}"
fi

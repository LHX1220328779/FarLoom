#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/../.." && pwd -P)
out="$root/build/workbench/app"
qt="$root/build/native-deps/sysroot/usr"
lib="$qt/lib/x86_64-linux-gnu"
source "$root/desktop/workbench/tauri-env.sh"
viewer_recipe="$root/desktop/native/build-source-viewer.py"
viewer_hash=$(sha256sum -- "$viewer_recipe")
viewer_cache="$root/build/workbench-viewer-${viewer_hash:0:16}"
case "${1:-}" in
    '') variant=baseline; viewer_flags=() ;;
    --cuda-sdl) variant=cuda-sdl; viewer_flags=(--cuda-sdl) ;;
    *) printf 'Usage: %s [--cuda-sdl]\n' "$0" >&2; exit 2 ;;
esac
[[ $# -le 1 ]]
viewer="$viewer_cache/$variant/moonlight"
if [[ ! -x $viewer ]]; then
    mkdir -p -- "$viewer_cache"
    python3 "$viewer_recipe" "$root/build/moonlight-qt-native" \
        "$root/build/native-deps/archives" "$root/build/studio-codec-inputs-01/libffmpeg-nvenc-dev_11.1.5.1-1_all.deb" \
        "${viewer%/moonlight}" --jobs "${FARLOOM_VIEWER_BUILD_JOBS:-${FARLOOM_BUILD_JOBS:-4}}" "${viewer_flags[@]}"
fi
test -x "$viewer"

if [[ -x $qt/lib/qt6/bin/qmake6 ]]; then
    qmake="$qt/lib/qt6/bin/qmake6"
    export LD_LIBRARY_PATH="$lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
else
    qmake=$(command -v qmake6)
fi
npm --prefix "$root/frontend/workbench" run build
mkdir -p -- "$out"
python3 - "$root" "$out" "$viewer" "$variant" <<'PY'
import hashlib, json, runpy
from pathlib import Path
import sys
root, output, viewer = map(Path, sys.argv[1:4])
variant = sys.argv[4]
runtime = root / 'build/frame-ref/rc7/unpacked/opt/farloom/bin'
pins = {'FARLOOM_CLIENT_SHA': runtime/'client', 'FARLOOM_CONSOLE_SHA': runtime/'farloom-console',
        'FARLOOM_VIEWER_SHA': viewer}
record = json.loads(viewer.with_name('provenance.json').read_text())
digest = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
recipe = runpy.run_path(str(root/'desktop/native/build-source-viewer.py'))
inputs = recipe['input_pins'](variant == 'cuda-sdl')
if (viewer.is_symlink() or digest(viewer) != record['viewer_sha256'] or record.get('variant', 'baseline') != variant or
        record['inputs'] != inputs or record['commits'] != recipe['COMMITS'] or record['headers_sha256'] != recipe['NVENC_SHA'] or
        any(digest(root/'desktop/native'/name) != checksum for name, checksum in inputs.items())):
    raise SystemExit('Viewer digest or pinned inputs do not match the selected variant')
content = '\n'.join('#define %s "%s"' % (key, digest(path)) for key, path in pins.items()) + '\n'
content += f'#define FARLOOM_VIEWER_CUDA_SDL {int(variant == "cuda-sdl")}\n'
header = output / 'runtime-pins.h'
if not header.exists() or header.read_text() != content:
    header.write_text(content)
PY
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
ln -s -- "$root/desktop" "$stage/desktop"
ln -s -- "$root/frontend" "$stage/frontend"
ln -s -- "$out" "$stage/out"
(cd "$stage/out"
 "$qmake" "$stage/desktop/workbench/workbench.pro"
 make -j"${FARLOOM_BUILD_JOBS:-2}")
install -m 0555 -- "$viewer" "$out/moonlight-workbench"
install -m 0444 -- "${viewer%/moonlight}/provenance.json" "$out/viewer-provenance.json"
cargo build --locked --release -j "${FARLOOM_BUILD_JOBS:-4}" --manifest-path "$root/frontend/workbench/src-tauri/Cargo.toml"
install -m 0555 "$CARGO_TARGET_DIR/release/farloom-workbench" "$out/farloom-workbench"
printf 'Workbench: %s/farloom-workbench\n' "$out"
python3 - "$root" "$out" <<'PY'
import hashlib, json
from pathlib import Path
import sys
root, output = map(Path, sys.argv[1:])
sha = lambda path: hashlib.sha256(path.read_bytes()).hexdigest()
sources = [p for directory in ['desktop/workbench', 'desktop/studio', 'desktop/console', 'frontend/workbench/src']
           for p in (root / directory).glob('*') if p.is_file()]
shell = root/'frontend/workbench/src-tauri'
sources += [p for pat in ['*.toml','Cargo.lock','*.rs','*.json','src/*.rs','capabilities/*.json','icons/icon.png'] for p in shell.glob(pat)]
sources += [root/'frontend/workbench'/name for name in ['package.json','package-lock.json','pack.mjs','vite.config.js','index.html']]
viewer_record = output/'viewer-provenance.json'
viewer = json.loads(viewer_record.read_text())
sources += [root/'desktop/native'/name for name in ['build-source-viewer.py', *viewer['inputs']]]
assets = {str(p.relative_to(root/'frontend/workbench/dist/app')): sha(p) for p in sorted((root/'frontend/workbench/dist/app').rglob('*')) if p.is_file()}
record = {'binary_sha256': sha(output / 'farloom-workbench'), 'viewer_sha256': sha(output / 'moonlight-workbench'),
          'viewer_provenance_sha256': sha(viewer_record), 'viewer_variant': viewer.get('variant', 'baseline'),
          'service_sha256': sha(output/'farloom-service'), 'assets':assets,
          'embedded_ui_sha256': hashlib.sha256(json.dumps(assets,sort_keys=True).encode()).hexdigest(),
          'runtime_pins_sha256': sha(output / 'runtime-pins.h'),
          'sources': {str(p.relative_to(root)): sha(p) for p in sources}}
(output / 'provenance.json').write_text(json.dumps(record, indent=2) + '\n')
PY

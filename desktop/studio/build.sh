#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
root=$(cd -- "$here/../.." && pwd -P)
output="$root/build/desktop-studio"
deps="$root/build/native-deps/sysroot/usr"
library="$deps/lib/x86_64-linux-gnu"
modules="$root/build/bundle-deps/sysroot/usr/lib/x86_64-linux-gnu/qt6/qml"
qmake="$deps/lib/qt6/bin/qmake6"
for input in "$qmake" "$modules/QtQuick/libqtquick2plugin.so" "$library/qt6/plugins/imageformats/libqsvg.so"; do
    test -f "$input" || { printf 'Missing local dependency: %s\n' "$input" >&2; exit 1; }
done
printf '%s  %s\n' \
    e28fb0f71cd13c984db3e73bcfbc5d1ae1861ffe1f7468b359d3dabc95273265 "$qmake" \
    6e65e15a137f84cad52a189a5aaaa30982bddf0de44fd6814240f41181c44a84 "$modules/QtQuick/libqtquick2plugin.so" \
    3817c71d97a94060cad1b80feae470a45a89ba1b4b0cbb2723a47c67b4908de2 "$library/qt6/plugins/imageformats/libqsvg.so" | sha256sum -c --quiet
export LD_LIBRARY_PATH="$library"
test "$("$qmake" -query QT_VERSION)" = 6.2.4
stage=$(mktemp -d /tmp/farloom-studio-build.XXXXXXXX)
trap 'rm -rf -- "$stage"' EXIT
mkdir -p -- "$output/app" "$output/review" "$output/model-tests" "$output/session-tests"
ln -s -- "$root/desktop" "$stage/desktop"
ln -s -- "$output" "$stage/out"
build_target() {
    local folder=$1 project=$2
    shift 2
    (cd "$stage/out/$folder"
     "$qmake" "$stage/desktop/studio/$project" "$@"
     if [[ $project == studio.pro ]]; then
         "$deps/lib/qt6/libexec/rcc" -name studio "$here/studio.qrc" -o "$stage/qrc_studio.cpp"
         if ! cmp -s "$stage/qrc_studio.cpp" qrc_studio.cpp; then
             cp -- "$stage/qrc_studio.cpp" qrc_studio.cpp
         fi
     fi
     make -j1)
}
case "${1:-all}" in
    app) build_target app studio.pro ;;
    review) build_target review studio.pro CONFIG+=studio_review ;;
    model-tests) build_target model-tests studiomodel-tests.pro ;;
    session-tests) build_target session-tests session-tests.pro ;;
    all) build_target app studio.pro; build_target review studio.pro CONFIG+=studio_review; build_target model-tests studiomodel-tests.pro; build_target session-tests session-tests.pro ;;
    *) printf 'Usage: bash build.sh [all|app|review|model-tests|session-tests]\n' >&2; exit 2 ;;
esac

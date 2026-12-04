#!/usr/bin/env bash
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
dist=${1:-"$root/dist"}
mkdir -p -- "$dist"
stage=$(mktemp -d)
trap 'rm -rf -- "$stage"' EXIT
pkg=$stage/pkg
install -Dm644 "$root/packaging/control" "$pkg/DEBIAN/control"
install -Dm755 "$root/bin/farloom" "$pkg/usr/bin/farloom"
install -d "$pkg/usr/lib/farloom/farloom" "$pkg/usr/share/doc/farloom"
install -m644 "$root"/farloom/*.py "$pkg/usr/lib/farloom/farloom/"
install -Dm644 "$root/desktop/farloom.desktop" "$pkg/usr/share/applications/farloom.desktop"
install -Dm644 "$root/desktop/farloom.svg" "$pkg/usr/share/icons/hicolor/scalable/apps/farloom.svg"
install -Dm644 "$root/packaging/farloom-host.service" "$pkg/usr/lib/systemd/user/farloom-host.service"
install -m644 "$root/NOTICE.md" "$pkg/usr/share/doc/farloom/copyright"
install -m644 "$root/LICENSE" "$root/README.md" "$pkg/usr/share/doc/farloom/"
export SOURCE_DATE_EPOCH=${SOURCE_DATE_EPOCH:-1795046400} LC_ALL=C TZ=UTC
find "$pkg" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
name=farloom_0.1.0-1_all.deb
dpkg-deb --root-owner-group --build "$pkg" "$stage/$name"
install -m644 "$stage/$name" "$dist/$name"
(cd -- "$dist" && sha256sum "$name" >"$name.sha256")
printf 'FarLoom: %s/%s\n' "$dist" "$name"

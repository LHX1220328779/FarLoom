#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
if [[ $# -gt 1 ]]; then printf 'Usage: %s [SOURCE_DIRECTORY]\n' "$0" >&2; exit 2; fi
root=${1:-"$here/source"}
# GNU tar canonicalizes timestamps, owners and permissions but preserves executable bits,
# relative paths and file content. Git metadata is deliberately not part of the export.
actual=$(LC_ALL=C tar -C "$root" --format=gnu --sort=name --mtime=@0 --owner=0 --group=0 \
    --numeric-owner --mode='u=rwX,go=rX' --exclude=.git -cf - . | sha256sum)
read -r expected < "$here/source-tree.sha256"
if [[ ! $expected =~ ^[a-f0-9]{64}$ || ${actual%% *} != "$expected" ]]; then
    printf 'Source tree differs from the pinned FarLoom export: %s\n' "$root" >&2; exit 1
fi
printf 'Source SHA-256 verified: %s\n' "$expected"

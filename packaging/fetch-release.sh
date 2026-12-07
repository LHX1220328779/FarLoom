#!/bin/bash
set -euo pipefail
tag=${1:-desktop-dev411}
destination=${2:-"$PWD/$tag"}
case "$tag" in desktop-dev[0-9]*) ;; *) printf '%s\n' 'Expected desktop-devNNN tag.' >&2; exit 2;; esac
[[ "$tag" =~ ^desktop-dev[0-9]+$ ]] || exit 2
root=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
public="$root/packaging/release/desktop-update.pub.pem"
if [ ! -f "$public" ]; then
  public="$(dirname -- "$0")/desktop-update.pub.pem"
fi
[ -r "$public" ] || { printf '%s\n' 'Use this script from the reviewed repository or beside the trusted public key.' >&2; exit 1; }
mkdir -m 700 -- "$destination"
base="https://github.com/LHX1220328779/FarLoom/releases/download/$tag"
for name in SHA256SUMS SHA256SUMS.sig; do
  curl --fail --location --proto '=https' --proto-redir '=https' --output "$destination/$name" "$base/$name"
done
openssl pkeyutl -verify -rawin -pubin -inkey "$public" -in "$destination/SHA256SUMS" -sigfile "$destination/SHA256SUMS.sig"
while IFS= read -r line; do
  name=${line:66}
  [[ "$line" =~ ^[0-9a-f]{64}\ \ [A-Za-z0-9._~+-]+$ ]] || exit 2
  case "$name" in *-source.tar.xz) continue;; esac
  curl --fail --location --proto '=https' --proto-redir '=https' --output "$destination/$name" "$base/$name"
  printf '%s\n' "$line" | (cd -- "$destination" && sha256sum -c -)
done < "$destination/SHA256SUMS"
cmp -- "$public" "$destination/desktop-update.pub.pem"
openssl pkeyutl -verify -rawin -pubin -inkey "$public" -in "$destination/desktop-update.json" -sigfile "$destination/desktop-update.json.sig"
chmod 700 -- "$destination/deploy.sh"
printf 'Verified release files in %s\nRead RELEASE-NOTES.md, then prepare a local rollback backup before installation.\n' "$destination"

#!/bin/bash
# Saved and checksum-verified entry for an ordinary desktop user.
set -euo pipefail
umask 077
[ "$(id -u)" -ne 0 ] || { printf '%s\n' 'Run as the desktop user; only system operations request sudo.' >&2; exit 2; }
[ "$#" -eq 2 ] || { printf '%s\n' 'Usage: first-install.sh EXPECTED_INSTALLED_VERSION NEW_PRIVATE_DIRECTORY' >&2; exit 2; }
expected=$1
private=$2
case "$private" in /*) ;; *) printf '%s\n' 'Use an absolute new private directory.' >&2; exit 2;; esac
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
version=$(dpkg-query -W -f='${Version}' farloom)
architecture=$(dpkg-query -W -f='${Architecture}' farloom)
status=$(dpkg-query -W -f='${Status}' farloom)
[ "$version" = "$expected" ] && [ "$architecture" = amd64 ] && [ "$status" = 'install ok installed' ]
[ -x /usr/bin/farloom ] && [ -x /opt/farloom/bin/farloom-workbench ]
(cd -- "$here" && sha256sum --status --ignore-missing -c SHA256SUMS)
openssl pkeyutl -verify -rawin -pubin -inkey "$here/desktop-update.pub.pem" -in "$here/SHA256SUMS" -sigfile "$here/SHA256SUMS.sig"
printf '%s\n' 'FarLoom and its owned sessions must be closed before continuing.'
mkdir -m 700 -- "$private"
dpkg-query -W -f='${Package}\n${Version}\n${Architecture}\n${Status}\n' farloom > "$private/installed-metadata.txt"
if ! dpkg --verify farloom > "$private/dpkg-verify.txt" 2>&1; then
  printf '%s\n' 'Package verification failed. Evidence is retained in the private directory; installation stopped.' >&2
  exit 1
fi
if [ -s "$private/dpkg-verify.txt" ]; then
  printf '%s\n' 'Installed package differs. Review the retained verification report before upgrading; nothing installed.' >&2
  exit 1
fi
if ! command -v dpkg-repack >/dev/null; then
  sudo apt-get install --no-remove --no-install-recommends dpkg-repack
fi
mkdir -m 700 -- "$private/repacked"
(cd -- "$private/repacked" && sudo dpkg-repack farloom > "$private/repack.log" 2>&1)
previous="$private/repacked/farloom_${version}_amd64.deb"
[ -f "$previous" ] && [ ! -L "$previous" ]
sudo chown "$(id -u):$(id -g)" -- "$previous"
chmod 600 -- "$previous"
[ "$(dpkg-deb -f "$previous" Package)" = farloom ]
[ "$(dpkg-deb -f "$previous" Version)" = "$expected" ]
[ "$(dpkg-deb -f "$previous" Architecture)" = amd64 ]
dpkg-deb --contents "$previous" > "$private/repacked-contents.txt"
dpkg-deb --extract "$previous" "$private/repacked-check"
[ -x "$private/repacked-check/usr/bin/farloom" ]
[ -x "$private/repacked-check/opt/farloom/bin/farloom-workbench" ]
sha256sum "$previous" > "$private/repacked.sha256"
# prepare also snapshots this user's FarLoom config/data/state under the same
# XDG environment. Repacking the system package does not back up user identity.
bash "$here/deploy.sh" prepare "$previous" "$private/backup"
printf '%s\n' 'Local recovery package and separate user data backup prepared. This repack is not the original published archive.'
bash "$here/deploy.sh" install "$private/backup"
printf 'Installed candidate; start farloom normally. Explicit rollback: bash %q rollback %q\n' "$here/deploy.sh" "$private/backup"

#!/bin/bash
set -euo pipefail
umask 077
here=$(cd -- "$(dirname -- "$0")" && pwd -P)
new_package="$here/farloom_0.1.0-4~dev411_amd64.deb"
new_version='0.1.0-4~dev411'
action=${1-}

require_user() {
  if [ "$(id -u)" -eq 0 ]; then
    printf '%s\n' 'Run as the desktop user; apt alone requests sudo.' >&2
    exit 1
  fi
}
require_backup() {
  [ -d "$backup" ] && [ ! -L "$backup" ] && [ -O "$backup" ]
  [ "$(stat -c %a -- "$backup")" = 700 ]
  (cd -- "$backup" && sha256sum --status -c packages.sha256)
}
require_user
case "$action" in
  prepare)
    [ "$#" -eq 3 ] || exit 2
    previous=$(readlink -f -- "$2")
    backup=$3
    case "$backup" in /*) ;; *) printf '%s\n' 'Backup path must be absolute.' >&2; exit 2;; esac
    installed=$(dpkg-query -W -f='${Version}' farloom)
    [ "$(dpkg-deb -f "$previous" Package)" = farloom ]
    [ "$(dpkg-deb -f "$previous" Version)" = "$installed" ]
    [ "$(dpkg-deb -f "$new_package" Package)" = farloom ]
    [ "$(dpkg-deb -f "$new_package" Version)" = "$new_version" ]
    [ "$installed" != "$new_version" ]
    (cd -- "$here" && sha256sum --status --ignore-missing -c SHA256SUMS)
    config_root=${XDG_CONFIG_HOME:-"$HOME/.config"}/farloom
    data_root=${XDG_DATA_HOME:-"$HOME/.local/share"}/farloom
    state_root=${XDG_STATE_HOME:-"$HOME/.local/state"}/farloom
    for source in "$config_root" "$data_root" "$state_root"; do
      case "$source" in /*) ;; *) printf '%s\n' 'XDG roots must be absolute.' >&2; exit 2;; esac
      case "$backup/" in "$source/"*) printf '%s\n' 'Backup must be outside the FarLoom data directories.' >&2; exit 2;; esac
      if [ -L "$source" ]; then
        printf '%s\n' 'A FarLoom data root is a symlink. Back up its real target before installation.' >&2
        exit 2
      fi
    done
    mkdir -m 700 -- "$backup"
    cp -- "$previous" "$backup/previous.deb"
    cp -- "$new_package" "$backup/candidate.deb"
    printf '%s\n' "$installed" > "$backup/previous-version"
    printf '%s\n' "$new_version" > "$backup/candidate-version"
    index=0
    for source in "$config_root" "$data_root" "$state_root"; do
      printf '%s\n' "$source" > "$backup/path-$index"
      if [ -e "$source" ] || [ -L "$source" ]; then
        tar -cpf "$backup/data-$index.tar" -C "$(dirname -- "$source")" -- "$(basename -- "$source")"
      fi
      index=$((index + 1))
    done
    (cd -- "$backup" && sha256sum previous.deb candidate.deb > packages.sha256)
    printf '%s\n' 'Private backup prepared. No package installed and no product started.'
    ;;
  install)
    [ "$#" -eq 2 ] || exit 2
    backup=$2
    require_backup
    [ "$(dpkg-query -W -f='${Version}' farloom)" = "$(cat -- "$backup/previous-version")" ]
    sudo apt-get install --no-remove --no-install-recommends "$backup/candidate.deb"
    [ "$(dpkg-query -W -f='${Version}' farloom)" = "$(cat -- "$backup/candidate-version")" ]
    printf '%s\n' 'Candidate installed. Start farloom from the ordinary desktop session.'
    ;;
  rollback)
    [ "$#" -eq 2 ] || exit 2
    backup=$2
    require_backup
    [ ! -e "$backup/after-trial" ]
    sudo apt-get install --allow-downgrades --no-remove --no-install-recommends "$backup/previous.deb"
    [ "$(dpkg-query -W -f='${Version}' farloom)" = "$(cat -- "$backup/previous-version")" ]
    mkdir -m 700 -- "$backup/after-trial"
    for index in 0 1 2; do
      IFS= read -r destination < "$backup/path-$index"
      case "$destination" in /*/farloom) ;; *) exit 2;; esac
      if [ -e "$destination" ] || [ -L "$destination" ]; then
        mv -- "$destination" "$backup/after-trial/data-$index"
      fi
      if [ -f "$backup/data-$index.tar" ]; then
        mkdir -p -- "$(dirname -- "$destination")"
        tar -xpf "$backup/data-$index.tar" -C "$(dirname -- "$destination")"
      fi
    done
    printf '%s\n' 'Previous package and data restored. Trial data retained under after-trial.'
    ;;
  *)
    printf '%s\n' 'Usage: deploy.sh prepare PREVIOUS_DEB NEW_PRIVATE_BACKUP | install BACKUP | rollback BACKUP' >&2
    exit 2
    ;;
esac

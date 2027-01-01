#!/usr/bin/env bash
# Only run in the disposable Arch build containers.
set -euo pipefail

install_snapshot() {
  local refresh=-Syuw install=-Su attempt
  if [[ $1 == --allow-downgrade ]]; then
    refresh=-Syyuuw
    install=-Suu
    shift
  fi

  # Keep pacman's cache and signature policy. Never retry a transaction
  # that may already have modified the installed system.
  for attempt in 1 2 3; do
    if pacman "$refresh" --noconfirm --needed "$@"; then
      pacman "$install" --noconfirm --needed "$@"
      return $?
    fi
    if (( attempt == 3 )); then
      echo "Failed to fetch the signed Arch snapshot after $attempt attempts" >&2
      return 1
    fi
    sleep "$((attempt * 10))"
  done
}

if [[ ${BASH_SOURCE[0]} == "$0" ]]; then
  echo 'Server = https://archive.archlinux.org/repos/2026/12/22/$repo/os/$arch' > /etc/pacman.d/mirrorlist
  install_snapshot "$@"
fi

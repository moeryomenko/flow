#!/usr/bin/env bash
set -euo pipefail
source .github/ci/arch-packages.sh

# Exercise the real retry loop without touching the host mirror list.
pacman() {
  [[ $2 == --noconfirm && $3 == --needed && $4 == gcc && $5 == clang && $# == 5 ]] || exit 2
  if [[ $1 == "$download_flag" ]]; then
    ((++downloads))
    (( downloads >= success ))
  else
    [[ $1 == "$install_flag" ]] || exit 2
    ((++installs))
    return "$install_status"
  fi
}
sleep() { delays+=" $1"; }

for mode in normal downgrade; do
  options=()
  download_flag=-Syuw install_flag=-Su
  if [[ $mode == downgrade ]]; then
    options=(--allow-downgrade)
    download_flag=-Syyuuw install_flag=-Suu
  fi
  for success in 1 3 4; do
    for install_status in 0 42; do
      downloads=0 installs=0 delays="" status=0
      install_snapshot "${options[@]}" gcc clang || status=$?
      if (( success == 4 )); then
        (( status == 1 && downloads == 3 && installs == 0 ))
      else
        (( status == install_status && downloads == success && installs == 1 ))
      fi
      if (( success == 1 )); then
        [[ -z $delays ]]
      else
        [[ $delays == " 10 20" ]]
      fi
    done
  done
done

#!/usr/bin/env bash
# Bootstrap only inside the disposable Arch container used by public-routes.yml.
set -euo pipefail
echo "Server = https://archive.archlinux.org/repos/2026/12/22/\$repo/os/\$arch" > /etc/pacman.d/mirrorlist
packages=(gcc git ninja curl pkgconf liburing tar gzip make python nlohmann-json pugixml)
case "$FAMILY" in
  gcc) ;;
  clang) packages+=(clang compiler-rt) ;;
  *) exit 2 ;;
esac
# Retry just the download phase. Keep the same snapshot and signature checks.
for attempt in 1 2 3; do
  if pacman -Syuw --noconfirm --needed "${packages[@]}"; then
    break
  fi
  if (( attempt == 3 )); then
    echo "Failed to fetch the signed Arch snapshot after $attempt attempts" >&2
    exit 1
  fi
  sleep "$((attempt * 10))"
done
pacman -Su --noconfirm --needed "${packages[@]}"
git config --global --add safe.directory "$PWD"

archive=cmake-4.4.5-linux-x86_64.tar.gz
curl -fsSL --retry 3 "https://github.com/Kitware/CMake/releases/download/v4.4.5/$archive" -o "/tmp/$archive"
echo "ed85135c5a5135b45e50423cb406dea04ca3338da0b8ef3c9ede963559680be0  /tmp/$archive" | sha256sum -c
tar -xzf "/tmp/$archive" -C /tmp
export PATH="/tmp/${archive%.tar.gz}/bin:$PATH"

export FLOW_UT_INCLUDE=/tmp/verified-ut
mkdir -p /tmp/ut/boost
curl -fsSL --retry 3 https://raw.githubusercontent.com/boost-ext/ut/f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c/include/boost/ut.hpp -o /tmp/ut/boost/ut.hpp
cmake -S tools/native-format/ci-ut -B /tmp/ut-verify -G Ninja \
  -DFLOW_UT_HINT=/tmp/ut -DFLOW_UT_OUTPUT="$FLOW_UT_INCLUDE"

export FLOW_VES_POLICY=auto
export CMAKE_BUILD_PARALLEL_LEVEL=2
exec bash .github/ci/execution-routing.sh

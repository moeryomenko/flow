#!/usr/bin/env bash
# Provision only the disposable Arch container used in flow-linkers.yml.
set -euo pipefail

if [[ ! -f /.dockerenv || ! -f /etc/arch-release || $EUID -ne 0 ]]; then
  echo "Run inside the disposable Arch Linux Docker job" >&2
  exit 2
fi
if [[ $# -ne 2 || ! $1 =~ ^(gcc|clang)-(bfd|mold|wild)$ ]]; then
  echo "Expected a compiler-linker pair and a profile" >&2
  exit 2
fi
pair=$1
profile=$2
jobs=2
if [[ $profile =~ ^(base|asan|ubsan|tsan)$ ]]; then
  if [[ $profile == tsan ]]; then jobs=1; fi
elif [[ ${pair%%-*}:$profile =~ ^(gcc:lto|clang:(thin|full)-lto)(-(asan|ubsan|tsan))?$ ]]; then
  # The linker can start its own LTO workers. Serialize Ninja for these rows.
  jobs=1
else
  echo "Invalid profile $profile for $pair" >&2
  exit 2
fi
export CMAKE_GENERATOR=Ninja CMAKE_BUILD_PARALLEL_LEVEL="$jobs"
export LC_ALL=C CTEST_PARALLEL_LEVEL=1
printf 'pair=%s profile=%s jobs=%s\n' "$pair" "$profile" "$jobs"

# Match the signed snapshot and CMake release used by Flow CI.
echo 'Server = https://archive.archlinux.org/repos/2026/12/22/$repo/os/$arch' > /etc/pacman.d/mirrorlist
# LLVMgold is in llvm-libs. llvm adds llvm-ar, llvm-ranlib and llvm-symbolizer.
packages=(gcc clang binutils llvm llvm-libs compiler-rt mold wild python python-yaml util-linux
          git ninja curl pkgconf tar gzip nlohmann-json pugixml)
pacman -Syu --noconfirm --needed "${packages[@]}"
pacman -Q "${packages[@]}"
python3 -I -c 'import yaml'
if [[ $profile == *san ]]; then objdump --version; fi
if [[ $profile == *-lto* ]]; then llvm-bcanalyzer --version; fi
clang++ -print-resource-dir
for lib in liblto_plugin.so libasan.so libubsan.so libtsan.so; do
  g++ -print-file-name="$lib"
done
if [[ -f /usr/lib/LLVMgold.so ]]; then
  pacman -Qo /usr/lib/LLVMgold.so
fi
git config --global --add safe.directory "$PWD"
git rev-parse HEAD

archive=cmake-4.4.5-linux-x86_64.tar.gz
curl -fsSL --retry 3 "https://github.com/Kitware/CMake/releases/download/v4.4.5/$archive" -o "/tmp/$archive"
echo "ed85135c5a5135b45e50423cb406dea04ca3338da0b8ef3c9ede963559680be0  /tmp/$archive" | sha256sum -c
tar -xzf "/tmp/$archive" -C /tmp
export PATH="/tmp/${archive%.tar.gz}/bin:$PATH"
cmake --version
cmake --list-presets=all

# The project checks the Boost.UT header digest before copying it into the build.
ut="$PWD/build/boost-ut/include"
mkdir -p "$ut/boost"
curl -fsSL --retry 3 https://raw.githubusercontent.com/boost-ext/ut/f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c/include/boost/ut.hpp -o "$ut/boost/ut.hpp"
cmake -S tools/native-format/ci-ut -B build/native-format-ut -G Ninja \
  -DFLOW_UT_HINT="$ut" -DFLOW_UT_OUTPUT="$PWD/build/format-ut/include"

# Match the checkout owner so mkdtemp trees are readable to upload-artifact.
uid=$(stat -c %u "$PWD")
gid=$(stat -c %g "$PWD")
export HOME=/tmp/flow-ci-home
install -d -m 700 -o "$uid" -g "$gid" "$HOME"
as_runner=(setpriv --reuid="$uid" --regid="$gid" --clear-groups --no-new-privs)
# No timings or performance thresholds from hosted runners.
echo unit-tests > build/linker-stage.txt
"${as_runner[@]}" python3 -B -m unittest discover -s tools/linkers -p 'test_*.py'
failed=()
for mode in probe core full; do
  echo "$mode" > build/linker-stage.txt
  extra=()
  if [[ $mode == full ]]; then
    extra+=(--ut-include "$PWD/build/format-ut/include")
  fi
  if ! "${as_runner[@]}" python3 -B tools/linkers/verify.py "$pair" "$mode" \
      --profile "$profile" -j "$jobs" "${extra[@]}"; then
    failed+=("$mode")
  fi
done
if (( ${#failed[@]} )); then
  echo modes-failed > build/linker-stage.txt
  printf 'Unsuccessful modes for %s / %s: %s\n' "$pair" "$profile" "${failed[*]}" >&2
  exit 1
fi
echo complete > build/linker-stage.txt

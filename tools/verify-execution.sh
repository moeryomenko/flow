#!/usr/bin/env bash
# Run from a patched checkout or pass its path. Every row has independent logs.
set -euo pipefail
src=$(realpath "${1:-.}")
root=$(mktemp -d)
echo "Evidence: $root"
source_archive=$root/source.tar
git -C "$src" ls-files -z --cached --others --exclude-standard |
  tar -C "$src" --null --no-recursion -T - -cf "$source_archive"
sha256sum "$source_archive"
row() (
  set -e
  cxx=$1
  dialect=$2
  compat=$3
  flags=$4
  b=$root/$5
  p=$b/prefix
  row_src=$b/source
  mkdir -p "$row_src"
  sha256sum "$source_archive"
  tar -xf "$source_archive" -C "$row_src"
  profile=portable
  if [[ $dialect = 26 ]]; then
    if [[ $compat = ON ]]; then profile=clang-compat; else profile=strict; fi
  fi
  "$cxx" --version
  cmake --version
  ninja --version
  cmake -G Ninja -S "$row_src" -B "$b/build" -DCMAKE_CXX_COMPILER="$cxx" \
    -DCMAKE_CXX_FLAGS="$flags" -DCMAKE_CXX_STANDARD="$dialect" \
    -DCMAKE_CXX_STANDARD_REQUIRED=ON -DCMAKE_CXX_EXTENSIONS=OFF \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
    -DSCHED_FLOW_ENABLE_EXECUTION=ON -DSCHED_FLOW_EXECUTION_PROFILE="$profile" \
    -DSCHED_FLOW_ENABLE_CLANG_EXECUTION_COMPAT="$compat" -DBUILD_TESTING=ON
  cmake --build "$b/build" --parallel "${JOBS:-2}" --target sched-flow-execution-profile
  ctest --test-dir "$b/build" -R '^sched-flow[.]execution[.]profile$' --no-tests=error --output-on-failure
  cmake --build "$b/build" --parallel "${JOBS:-2}"
  ctest --test-dir "$b/build" --no-tests=error --output-on-failure
  cmake --install "$b/build" --prefix "$p"
  cpack --config "$b/build/CPackConfig.cmake" -G TGZ -B "$b/packages"
  mv "$p" "$b/relocated"
  config=$(find "$b/relocated" -name sched-flow-config.cmake -print -quit)
  test -n "$config"
  for mode in "$dialect" 26; do
    dest=$b/consumer-$mode
    cmake -G Ninja -S "$row_src/tests/execution-v2/cxx23-consumer" -B "$dest" \
      -DCMAKE_CXX_COMPILER="$cxx" -DCMAKE_CXX_FLAGS="$flags" \
      -DCMAKE_CXX_STANDARD="$mode" -DCMAKE_BUILD_TYPE=Release \
      -Dsched-flow_DIR="$(dirname "$config")" -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
    cmake --build "$dest" --verbose
    ctest --test-dir "$dest" --output-on-failure --no-tests=error
    if [[ $dialect = 26 ]]; then break; fi
  done
)
status=0
for mode in 23 26; do
  for family in gcc clang clang-libcxx; do
    case "$family" in
      gcc) cxx=${GXX:-g++}; compat=OFF; flags="" ;;
      clang) cxx=${CLANGXX:-clang++}; compat=OFF; flags="-stdlib=libstdc++" ;;
      clang-libcxx) cxx=${CLANGXX:-clang++}; compat=ON; flags="-stdlib=libc++" ;;
    esac
    name=$family-$mode
    set +e
    row "$cxx" "$mode" "$compat" "$flags" "$name" >"$root/$name.log" 2>&1
    rc=$?
    set -e
    if (( rc )); then echo "FAIL $name ($rc)"; status=1; else echo "PASS $name"; fi
  done
done
exit "$status"

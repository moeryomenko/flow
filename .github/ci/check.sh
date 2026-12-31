#!/usr/bin/env bash
set -euo pipefail
export CMAKE_GENERATOR=Ninja
export CMAKE_BUILD_PARALLEL_LEVEL=2

if [[ $1 != clang ]]; then
  # Keep the signed package set in sync with tools/format-toolchain.json.
  echo "Server = https://archive.archlinux.org/repos/2026/12/22/\$repo/os/\$arch" > /etc/pacman.d/mirrorlist
  pacman -Syu --noconfirm --needed gcc clang git ninja curl pkgconf tar gzip
  if [[ $1 == format ]]; then
    pacman -S --noconfirm --needed bubblewrap jq gnupg llvm libedit liburing \
      libmnl c-ares highway onetbb openssl zlib python wild
  else
    pacman -S --noconfirm --needed nlohmann-json pugixml
  fi
  git config --global --add safe.directory "$PWD"
fi

archive=cmake-4.4.5-linux-x86_64.tar.gz
curl -fsSL --retry 3 "https://github.com/Kitware/CMake/releases/download/v4.4.5/$archive" -o "/tmp/$archive"
echo "ed85135c5a5135b45e50423cb406dea04ca3338da0b8ef3c9ede963559680be0  /tmp/$archive" | sha256sum -c
tar -xzf "/tmp/$archive" -C /tmp
export PATH="/tmp/${archive%.tar.gz}/bin:$PATH"

ut=build/boost-ut/include
mkdir -p "$ut/boost"
curl -fsSL --retry 3 https://raw.githubusercontent.com/boost-ext/ut/f923e6fe4b7542d75e0c4ee54ad0af6a5382a87c/include/boost/ut.hpp -o "$ut/boost/ut.hpp"
cmake -S tools/native-format/ci-ut -B build/native-format-ut -G Ninja \
  -DFLOW_UT_HINT="$PWD/$ut" -DFLOW_UT_OUTPUT="$PWD/build/format-ut/include"

if [[ $1 != format ]]; then
  cmake --preset "$1" -DFLOW_UT_INCLUDE="$PWD/build/format-ut/include" \
    -DFLOW_REPORTER_FETCH_JSON=ON -DFLOW_TEST_FETCH_PUGIXML=ON
  cmake --build --preset "$1"
  build="$PWD/build/$1"
  ctest --preset "$1" --show-only=json-v1 > "$build/registered.json"
  cmake "-Dcatalog=$build/registered.json" -P .github/ci/check-packages.cmake
  if ! ctest --preset "$1" --output-junit "$build/results.xml"; then
    if [[ -d $build/test-evidence ]]; then
      find "$build/test-evidence" -name phases.tsv -exec tail -n 12 {} +
      find "$build/test-evidence" -name build.log -exec tail -n 40 {} +
    fi
    exit 1
  fi
  cpack --preset "$1"
  exit
fi

manifest=tools/format-toolchain.json
commit=$(jq -er .source_commit "$manifest")
signer=$(jq -er .source_signer "$manifest")
export GNUPGHOME
GNUPGHOME=$(mktemp -d)
curl -fsSL --retry 3 https://github.com/moeryomenko.gpg | gpg --import
git init -q /tmp/clang-wsl
git -C /tmp/clang-wsl fetch --depth 1 https://github.com/moeryomenko/clang-wsl.git "$commit"
git -C /tmp/clang-wsl verify-commit --raw "$commit" 2> /tmp/signature
grep -Fq "[GNUPG:] VALIDSIG $signer " /tmp/signature
git -C /tmp/clang-wsl checkout -q --detach "$commit"
# The pinned formatter was linked with Wild 0.11.0.
LDFLAGS=-fuse-ld=wild cmake -S /tmp/clang-wsl -B /tmp/formatter -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DLLVM_DIR=/usr/lib/cmake/llvm -DClang_DIR=/usr/lib/cmake/clang
cmake --build /tmp/formatter --target clang-wsl-format --parallel 2
FLOW_TEST_FORMATTER=/tmp/formatter/clang-wsl-format
echo "$(jq -er .formatter_sha256 "$manifest")  $FLOW_TEST_FORMATTER" | sha256sum -c

mkdir -p build/format-system/include
cp -R /usr/include/openssl /usr/include/hwy build/format-system/include/
cp /usr/include/zlib.h /usr/include/zconf.h build/format-system/include/
cmake -S tools/native-format -B build/native-format-fetch -G Ninja \
  -DCMAKE_CXX_COMPILER=clang++ -DBUILD_TESTING=OFF \
  -DFLOW_REPORTER_FETCH_JSON=ON -DCMAKE_DISABLE_FIND_PACKAGE_nlohmann_json=ON
cmake -S build/native-format-fetch/_deps/nlohmann_json-src -B build/format-json -G Ninja \
  -DJSON_BuildTests=OFF -DJSON_Install=ON
cmake --install build/format-json --prefix "$PWD/build/format-json-install"

# Build and test native formatter
cmake -S tools/native-format -B build/native-format -G Ninja \
  -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
  -DBUILD_TESTING=ON -DFLOW_FORMAT_REQUIRE_EXECUTABLE=ON \
  -DCMAKE_PREFIX_PATH="$PWD/build/format-json-install" \
  -DOPENSSL_INCLUDE_DIR="$PWD/build/format-system/include" \
  -DZLIB_INCLUDE_DIR="$PWD/build/format-system/include" \
  -DFLOW_UT_INCLUDE_DIR="$PWD/build/format-ut/include" \
  -DFLOW_FORMATTER_TEST_EXECUTABLE="$FLOW_TEST_FORMATTER"
cmake --build build/native-format --parallel 2
ctest --test-dir build/native-format --output-on-failure --no-tests=error

# Configure and prepare format inputs
cmake --preset format -DClang_DIR=/usr/lib/cmake/clang \
  -DCMAKE_CXX_SCAN_FOR_MODULES=OFF \
  -DCMAKE_PREFIX_PATH="$PWD/build/format-json-install" \
  -DFLOW_UT_INCLUDE="$PWD/build/format-ut/include" \
  -DFLOW_REPORTER_FETCH_JSON=ON -DFLOW_TEST_FETCH_PUGIXML=ON \
  -DCMAKE_DISABLE_FIND_PACKAGE_pugixml=ON \
  -DFLOW_BUILD_QUEUE_TESTS=ON -DFLOW_BUILD_QUEUE_BENCHMARKS=ON \
  -DFLOW_BUILD_BENCHMARKS=ON -DFLOW_BUILD_SATURATED_SMT=ON
build/native-format/flow-native-format prepare --clang-dir /usr/lib/cmake/clang

tools/native-format/ci-ut/contexts.sh
python3 tests/format/queue-contexts.py --database build/format-main-context/compile_commands.json

contexts=(
  --build-dir build/format-main-context
  --build-dir build/format-standalone-context
  --build-dir build/format-special
  --build-dir build/native-format-context
  --build-dir build/format-routing
)
python3 tests/format/routing-contexts.py --prepared "${contexts[@]}"

build/native-format/flow-native-format check \
  --formatter "$FLOW_TEST_FORMATTER" \
  --header-tu tests/queue-protocol/probes.hpp=tests/queue-protocol/queue-ut.cpp \
  --header-tu tests/execution-v2/contracts/vector-test.hpp=tests/execution-v2/contracts/vector-dispatch.cpp \
  --header-tu tests/execution-v2/contracts/completion-fixture.hpp=tests/execution-v2/contracts/undeclared-arity.cpp \
  --header-tu tests/execution-v2/contracts/route-fixture.hpp=tests/execution-v2/contracts/effect-routing.cpp \
  "${contexts[@]}"

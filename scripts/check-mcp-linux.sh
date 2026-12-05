#!/usr/bin/env bash
# Local Linux/WSL verification. Builds on the native filesystem, without touching
# existing build directories. Requires the host's FFmpeg development packages.
set -euo pipefail
project=$(cd "$(dirname "$0")/.." && pwd)
sdk=${1:?Usage: check-mcp-linux.sh SDK_SOURCE CYDSP_SOURCE QUICKJS_SOURCE JSON_INCLUDE}
cydsp=${2:?CyDSP source is required}
quickjs=${3:?Pinned QuickJS-NG source is required}
json=${4:?Directory containing nlohmann/json.hpp is required}
work=${5:-$(mktemp -d /tmp/cyaudiolab-mcp-XXXXXXXX)}
reports="$project/build/mcp-audit"
mkdir -p "$reports" "$work/project" "$work/sdk" "$work/cydsp" "$work/json"
printf '%s\n' "$work" > "$reports/linux-native-root.txt"
for name in CMakeLists.txt LICENSE cmake include src tests examples mcp tools docs Documentation README.md; do
    cp -a "$project/$name" "$work/project/"
done
for name in CMakeLists.txt LICENSE cmake include src; do
    cp -a "$sdk/$name" "$work/sdk/"
done
mkdir -p "$work/sdk/third_party/nlohmann" "$work/sdk/third_party/picosha2" "$work/sdk/third_party/cyinsightlib"
cp -a "$sdk/third_party/nlohmann/json.hpp" "$sdk/third_party/nlohmann/LICENSE.MIT" "$work/sdk/third_party/nlohmann/"
cp -a "$sdk/third_party/picosha2/picosha2.h" "$work/sdk/third_party/picosha2/"
cp -a "$sdk/third_party/picosha2/LICENSE" "$work/sdk/third_party/picosha2/"
cp -a "$sdk/third_party/picosha2/LICENSE" "$work/sdk/third_party/picosha2/"
cp -a "$sdk/third_party/cyinsightlib/LICENSE" "$work/sdk/third_party/cyinsightlib/"
for name in CMakeLists.txt LICENSE cmake include src; do
    if test -e "$cydsp/$name"; then cp -a "$cydsp/$name" "$work/cydsp/"; fi
done
mkdir -p "$work/quickjs"
# The embedded engine uses root C sources/headers only. Do not copy upstream's
# large test262 suite: it is not part of this application or its runtime.
cp -a "$quickjs/"*.c "$quickjs/"*.h "$quickjs/LICENSE" "$work/quickjs/"
cp -a "$json/nlohmann" "$work/json/"
for mode in OFF ON; do
    out="$work/build-$mode"
    cmake -S "$work/project" -B "$out" -G Ninja -DCMAKE_BUILD_TYPE=Release \
        -DCYAUDIOLAB_BUILD_MCP_SERVER=ON -DCYAUDIOLAB_CYMCP_SOURCE_DIR="$work/sdk" \
        -DCYAUDIOLAB_JSON_INCLUDE_DIR="$work/json" -DCYMCP_BUILD_CODE_MODE="$mode" \
        -DCYMCP_QUICKJS_SOURCE_DIR="$work/quickjs" -DCYAUDIOLAB_BUILD_TOOLS=ON \
        -DCYAUDIOLAB_CYDSP_SOURCE_DIR="$work/cydsp" -DCYAUDIOLAB_ENABLE_MODEL_DOWNLOADS=OFF \
        > "$reports/linux-$mode-config.log" 2>&1
    cmake --build "$out" --parallel 3 > "$reports/linux-$mode-build.log" 2>&1
    ctest --test-dir "$out" --parallel 4 --output-on-failure \
        --output-junit "$reports/linux-$mode-tests.xml" > "$reports/linux-$mode-tests.log" 2>&1
done
printf 'Linux OFF/ON verification passed; builds retained at %s\n' "$work"

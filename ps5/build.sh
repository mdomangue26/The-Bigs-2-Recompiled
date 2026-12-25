#!/usr/bin/env bash
# The Bigs 2 - build the PS5 homebrew title (docs/PS5.md).
#
#   ps5/build.sh [--sdk DIR] [--vulkan DIR] [--rexsdk DIR] [--rexglue FILE] [--title-id PPSAxxxxx]
#
# Needs your own game/default.xex, the PS5 payload SDK, PS5_Vulkan with its RADV release archive,
# the ReXGlue SDK tree with the PS5 changes, and a rexglue built from that tree for this machine.
# Writes out/build/ps5/dist/<TITLE_ID>/.
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
parent=$(dirname "$root")
sdk=${PS5_PAYLOAD_SDK:-$parent/PS5_VulkanTemplate/.deps/native/ps5-payload-sdk}
vulkan=${PS5_VULKAN_DIR:-$parent/PS5_Vulkan}
rexsdk=${REXSDK_DIR:-$parent/rexglue-sdk-PS5}
rexglue=${REXGLUE_HOST_TOOL:-}
title_id=PPSA99262
while (($#)); do
    case $1 in
        --sdk) sdk=$2; shift 2 ;;
        --vulkan) vulkan=$2; shift 2 ;;
        --rexsdk) rexsdk=$2; shift 2 ;;
        --rexglue) rexglue=$2; shift 2 ;;
        --title-id) title_id=$2; shift 2 ;;
        *) sed -n '4p' "$0" >&2; exit 2 ;;
    esac
done
rexglue=${rexglue:-$rexsdk/out/linux-amd64/Release/rexglue}
need() { [[ -e $1 ]] || { echo "missing $1 ($2)" >&2; exit 2; }; }
need "$sdk/toolchain/prospero.cmake" "PS5 payload SDK"
need "$vulkan/.deps/native/radv-release/lib/libvulkan_radeon.ps5.a" "PS5_Vulkan: tools/build-radv.sh release"
need "$rexsdk/cmake/rex_ps5.cmake" "ReXGlue SDK with the PS5 changes"
need "$rexglue" "build the SDK's linux-amd64 preset first"
need "$root/game/default.xex" "your own copy of the game"

# SDL and FFmpeg point at upstream; their PS5 changes are patches, each applied once.
apply_patch() { # repo-dir patch
    git -C "$1" apply --check -R "$2" 2> /dev/null && return
    git -C "$1" apply --whitespace=nowarn "$2"
}
apply_patch "$rexsdk/thirdparty/sdl3" "$rexsdk/tools/patches/sdl-ps5.patch"
apply_patch "$rexsdk/thirdparty/FFmpeg" "$rexsdk/tools/patches/ffmpeg-ps5.patch"

build=$root/out/build/ps5
configure() {
    cmake -S "$root" -B "$build" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$sdk/toolchain/prospero.cmake" -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" \
        -DREXSDK_DIR="$rexsdk" -DREXGLUE_HOST_TOOL="$rexglue" -DREXGLUE_ENABLE_TRACY=OFF \
        -DREXGLUE_ENABLE_PERF_COUNTERS=ON \
        -DTB2_PS5_VULKAN_DIR="$vulkan" -DTB2_PS5_TITLE_ID="$title_id"
}
configure
cmake --build "$build" --target thebigs2_codegen
configure  # compiles the sources codegen listed
cmake --build "$build" --target thebigs2 ${BUILD_JOBS:+-j "$BUILD_JOBS"}
echo "title folder: $build/dist/$title_id (copy it to /data/homebrew/$title_id)"

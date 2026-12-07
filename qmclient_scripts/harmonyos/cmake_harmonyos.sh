#!/bin/bash
set -euo pipefail

# 用法: cmake_harmonyos.sh <ohos-native-sdk-dir> <build-dir> [Release|Debug]
# <ohos-native-sdk-dir> 是 OpenHarmony SDK 的 native 目录，必须包含
# build/cmake/ohos.toolchain.cmake、llvm/ 与 sysroot/。CI 与本地共用同一入口。

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" &> /dev/null && pwd)"
REPO_ROOT="$(cd -- "${SCRIPT_DIR}/../.." &> /dev/null && pwd)"

OHOS_NATIVE="${1:-}"
BUILD_DIR="${2:-}"
BUILD_TYPE="${3:-Release}"

if [ -z "${OHOS_NATIVE}" ] || [ -z "${BUILD_DIR}" ]; then
	echo "Usage: $0 <ohos-native-sdk-dir> <build-dir> [Release|Debug]" >&2
	exit 1
fi

OHOS_TOOLCHAIN="${OHOS_NATIVE}/build/cmake/ohos.toolchain.cmake"
if [ ! -f "${OHOS_TOOLCHAIN}" ]; then
	echo "Missing OpenHarmony toolchain: ${OHOS_TOOLCHAIN}" >&2
	exit 1
fi

JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || nproc)}"

if command -v ccache >/dev/null 2>&1; then
	LAUNCHER=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache)
else
	LAUNCHER=()
fi

cmake -S "${REPO_ROOT}" -B "${BUILD_DIR}" -G Ninja \
	"${LAUNCHER[@]}" \
	-DCMAKE_TOOLCHAIN_FILE="${OHOS_TOOLCHAIN}" \
	-DOHOS_ARCH=arm64-v8a \
	-DOHOS_STL=c++_shared \
	-DOHOS_COMPATIBLE_SDK_VERSION="${OHOS_COMPATIBLE_SDK_VERSION:-16}" \
	-DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
	-DPREFER_BUNDLED_LIBS=ON \
	-DCLIENT=ON \
	-DSERVER=OFF \
	-DTOOLS=OFF \
	-DVULKAN=ON \
	-DVIDEORECORDER=OFF \
	-DWEBSOCKETS=OFF \
	-DIPO=OFF \
	-DDOWNLOAD_GTEST=OFF

cmake --build "${BUILD_DIR}" --target game-client harmony-stage-client -j "${JOBS}"

#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
#
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Build FreeRDP 3.22.0 for Android (arm64-v8a and armeabi-v7a) with the
# MediaCodec H.264 backend and the static client channels (rdpdr is mandatory:
# FreeRDP forces DeviceRedirection on because NetworkAutoDetect defaults to
# true), then optionally vendor the result into :modules:freerdp.
#
# The build is intentionally reproducible: a clean rebuild with the same
# source tree, NDK, OpenSSL prebuilts and build root produces byte-identical
# libraries (use --verify-reproducible to assert it).
#
# Requirements:
#   * Android SDK with NDK 27.0.11902837 and CMake 3.22.1
#   * Prebuilt OpenSSL 1.1 for Android under
#     "$ANDROID_HOME/android_openssl/ssl_1.1" (shipped by the SDK manager)
#   * FreeRDP 3.22.0 source tree
#
# Usage:
#   FREERDP_SRC=/path/to/FreeRDP-3.22.0 \
#       android/scripts/build-freerdp-android.sh --clean --vendor
#
#   android/scripts/build-freerdp-android.sh --verify-reproducible
#
# Environment:
#   FREERDP_SRC     FreeRDP 3.22.0 source tree (default: ~/tmp/dde-cooperation/rq2/FreeRDP-3.22.0)
#   ANDROID_HOME    Android SDK root (default: ~/android-sdk)
#   ANDROID_NDK_HOME NDK root (default: $ANDROID_HOME/ndk/27.0.11902837)
#   OPENSSL_ROOT    OpenSSL prebuilt root (default: $ANDROID_HOME/android_openssl/ssl_1.1)
#   BUILD_ROOT      Build/install workspace (default: ~/tmp/dde-cooperation/rq2)
#   ANDROID_API     Target API level (default: 26)

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ANDROID_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
MODULE_DIR="${ANDROID_DIR}/modules/freerdp/src/main"

FREERDP_SRC="${FREERDP_SRC:-${HOME}/tmp/dde-cooperation/rq2/FreeRDP-3.22.0}"
ANDROID_HOME="${ANDROID_HOME:-${HOME}/android-sdk}"
ANDROID_NDK_HOME="${ANDROID_NDK_HOME:-${ANDROID_HOME}/ndk/27.0.11902837}"
OPENSSL_ROOT="${OPENSSL_ROOT:-${ANDROID_HOME}/android_openssl/ssl_1.1}"
BUILD_ROOT="${BUILD_ROOT:-${HOME}/tmp/dde-cooperation/rq2}"
ANDROID_API="${ANDROID_API:-26}"

CMAKE="${ANDROID_HOME}/cmake/3.22.1/bin/cmake"
NINJA="${ANDROID_HOME}/cmake/3.22.1/bin/ninja"
STRIP="${ANDROID_NDK_HOME}/toolchains/llvm/prebuilt/linux-x86_64/bin/llvm-strip"

ABIS="arm64-v8a armeabi-v7a"
JOBS="$(nproc)"
CLEAN=0
VENDOR=0
VERIFY=0

usage() {
    sed -n '2,45p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
    exit 0
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --clean) CLEAN=1 ;;
        --vendor) VENDOR=1 ;;
        --verify-reproducible) VERIFY=1 ;;
        --abis) shift; ABIS="$1" ;;
        --jobs) shift; JOBS="$1" ;;
        -h|--help) usage ;;
        *) echo "Unknown option: $1" >&2; exit 2 ;;
    esac
    shift
done

die() {
    echo "error: $*" >&2
    exit 1
}

# --- Environment checks -----------------------------------------------------

[[ -f "${FREERDP_SRC}/CMakeLists.txt" ]] || \
    die "FreeRDP source not found at ${FREERDP_SRC} (set FREERDP_SRC)"
[[ -x "${CMAKE}" ]] || die "CMake 3.22.1 not found at ${CMAKE}"
[[ -x "${STRIP}" ]] || die "llvm-strip not found at ${STRIP} (set ANDROID_NDK_HOME)"
[[ -d "${OPENSSL_ROOT}/include" ]] || \
    die "OpenSSL prebuilt not found at ${OPENSSL_ROOT} (set OPENSSL_ROOT)"

version="$(sed -n 's/.*set(RAW_VERSION_STRING "\([0-9][0-9.]*\)").*/\1/p' \
    "${FREERDP_SRC}/cmake/GetProjectVersion.cmake" | head -1)"
[[ "${version}" == 3.* ]] || die "expected FreeRDP 3.x source, got '${version}'"

# --- Build ------------------------------------------------------------------

configure() {
    local abi="$1" build_dir="$2" install_dir="$3"
    local ssl_dir="${OPENSSL_ROOT}/${abi}"

    [[ -f "${ssl_dir}/libssl_1_1.so" ]] || \
        die "missing ${ssl_dir}/libssl_1_1.so"
    [[ -f "${ssl_dir}/libcrypto_1_1.so" ]] || \
        die "missing ${ssl_dir}/libcrypto_1_1.so"

    "${CMAKE}" -S "${FREERDP_SRC}" -B "${build_dir}" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="${ANDROID_NDK_HOME}/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI="${abi}" \
        -DANDROID_PLATFORM="android-${ANDROID_API}" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX=/usr/local \
        -DBUILD_SHARED_LIBS=ON \
        -DBUILD_TESTING=OFF \
        -DBUILD_BENCHMARK=OFF \
        -DBUILD_FUZZERS=OFF \
        -DWITH_CLIENT=ON \
        -DWITH_CLIENT_COMMON=ON \
        -DWITH_CLIENT_INTERFACE=OFF \
        -DWITH_CLIENT_SDL=OFF \
        -DWITH_SERVER=OFF \
        -DWITH_SERVER_INTERFACE=ON \
        -DWITH_CHANNELS=ON \
        -DWITH_MEDIACODEC=ON \
        -DWITH_OPENH264=OFF \
        -DWITH_FFMPEG=OFF \
        -DWITH_VIDEO_FFMPEG=OFF \
        -DWITH_SWSCALE=OFF \
        -DWITH_JPEG=OFF \
        -DWITH_OPENSSL=ON \
        -DOPENSSL_ROOT_DIR="${ssl_dir}" \
        -DOPENSSL_INCLUDE_DIR="${OPENSSL_ROOT}/include" \
        -DOPENSSL_SSL_LIBRARY="${ssl_dir}/libssl_1_1.so" \
        -DOPENSSL_CRYPTO_LIBRARY="${ssl_dir}/libcrypto_1_1.so" \
        -DWITH_MBEDTLS=OFF \
        -DWITH_LIBRESSL=OFF \
        -DWITH_ALSA=OFF \
        -DWITH_PULSE=OFF \
        -DWITH_OSS=OFF \
        -DWITH_SNDIO=OFF \
        -DWITH_OPENSLES=ON \
        -DWITH_SAMPLE=OFF \
        -DWITH_FUSE=OFF \
        -DWITH_CUPS=OFF \
        -DWITH_PCSC=OFF \
        -DWITH_SMARTCARD_PCSC=ON \
        -DWITH_KRB5=OFF \
        -DWITH_X11=OFF \
        -DWITH_WAYLAND=OFF \
        -DWITH_WINPR_TOOLS=OFF \
        -DWITH_DEBUG_ALL=OFF \
        -DWITH_DOCUMENTATION=OFF \
        -DWITH_MANPAGES=OFF \
        -DWITH_FREERDP_DEPRECATED=OFF \
        -DWITH_WINPR_DEPRECATED=OFF \
        -DCMAKE_C_FLAGS="-ffile-prefix-map=${FREERDP_SRC}=." \
        -DCMAKE_CXX_FLAGS="-ffile-prefix-map=${FREERDP_SRC}=." \
        > "${BUILD_ROOT}/configure-${abi}.log"
}

build_abi() {
    local abi="$1" tag="${2:-}"
    local build_dir="${BUILD_ROOT}/build-${abi}${tag}"
    local install_dir="${BUILD_ROOT}/install-${abi}${tag}"

    if [[ ${CLEAN} -eq 1 ]]; then
        rm -rf "${build_dir}" "${install_dir}"
    fi

    echo "==> configuring ${abi}${tag:+, ${tag}}"
    configure "${abi}" "${build_dir}" "${install_dir}"

    echo "==> building ${abi}${tag:+, ${tag}} (jobs: ${JOBS})"
    "${CMAKE}" --build "${build_dir}" --parallel "${JOBS}" \
        > "${BUILD_ROOT}/build-${abi}${tag}.log"

    # The install prefix is baked into libwinpr3 (config paths), so keep the
    # configured prefix fixed and redirect the install step instead.
    "${CMAKE}" --install "${build_dir}" --prefix "${install_dir}" \
        > "${BUILD_ROOT}/install-${abi}${tag}.log"

    for lib in libfreerdp3.so libfreerdp-client3.so libwinpr3.so; do
        [[ -f "${install_dir}/lib/${lib}" ]] || die "${abi}: ${lib} was not built"
        "${STRIP}" --strip-unneeded "${install_dir}/lib/${lib}"
    done

    echo "==> ${abi}${tag:+, ${tag}} artifacts"
    (cd "${install_dir}/lib" && sha256sum lib*.so | sed 's/^/    /')
}

# --- Vendoring --------------------------------------------------------------

vendor() {
    echo "==> vendoring into ${MODULE_DIR}"

    # Headers are ABI independent; copy them once from the first ABI.
    local first_abi="${ABIS%% *}"
    local include_dst="${MODULE_DIR}/cpp/include"
    local include_src="${BUILD_ROOT}/install-${first_abi}/include"

    rm -rf "${include_dst}/freerdp3" "${include_dst}/winpr3"
    mkdir -p "${include_dst}"
    cp -a "${include_src}/freerdp3" "${include_dst}/freerdp3"
    cp -a "${include_src}/winpr3" "${include_dst}/winpr3"

    for abi in ${ABIS}; do
        local jni_dir="${MODULE_DIR}/jniLibs/${abi}"
        rm -rf "${jni_dir}"
        mkdir -p "${jni_dir}"
        cp -a "${BUILD_ROOT}/install-${abi}"/lib/lib*.so "${jni_dir}/"
        echo "    ${abi}: $(du -sh "${jni_dir}" | cut -f1)"
    done

    echo "==> module headers: $(du -sh "${include_dst}" | cut -f1)"
}

# --- Reproducibility --------------------------------------------------------

sha_of() {
    sha256sum "$1" | cut -d' ' -f1
}

verify_reproducible() {
    local failed=0
    for abi in ${ABIS}; do
        echo "==> reproducibility check: ${abi}"
        build_abi "${abi}" "-repro"

        for lib in libfreerdp3.so libfreerdp-client3.so libwinpr3.so; do
            local first="${BUILD_ROOT}/install-${abi}/lib/${lib}"
            local second="${BUILD_ROOT}/install-${abi}-repro/lib/${lib}"
            [[ -f "${first}" ]] || die "missing reference artifact ${first}"

            local a b
            a="$(sha_of "${first}")"
            b="$(sha_of "${second}")"
            if [[ "${a}" == "${b}" ]]; then
                echo "    OK   ${lib}  ${a}"
            else
                echo "    FAIL ${lib}  ${a} != ${b}" >&2
                failed=1
            fi
        done
    done
    [[ ${failed} -eq 0 ]] || die "build is not reproducible"
}

# --- Main -------------------------------------------------------------------

echo "FreeRDP source : ${FREERDP_SRC}"
echo "NDK            : ${ANDROID_NDK_HOME}"
echo "OpenSSL        : ${OPENSSL_ROOT}"
echo "ABIs           : ${ABIS}"
echo "Build root     : ${BUILD_ROOT}"

mkdir -p "${BUILD_ROOT}"

for abi in ${ABIS}; do
    build_abi "${abi}"
done

if [[ ${VERIFY} -eq 1 ]]; then
    verify_reproducible
fi

if [[ ${VENDOR} -eq 1 ]]; then
    vendor
fi

echo "==> done"

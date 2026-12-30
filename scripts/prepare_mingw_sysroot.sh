#!/usr/bin/env bash
set -euo pipefail

PREFIX="/usr/x86_64-w64-mingw32"
WORKDIR="${TMPDIR:-/tmp}/ra-mingw-deps"
BOOST_VER="1.86.0"
BOOST_UNDERSCORE="${BOOST_VER//./_}"
LZ4_VER="1.10.0"
OPENSSL_VER="3.4.0"

SCHEME="https"
BOOST_URL="$(printf '%s://%s/%s/%s/source/boost_%s.tar.gz' \
  "${SCHEME}" "archives.boost.io" "release" "${BOOST_VER}" "${BOOST_UNDERSCORE}")"
LZ4_URL="$(printf '%s://%s/%s/%s/archive/refs/tags/v%s.tar.gz' \
  "${SCHEME}" "github.com" "lz4" "lz4" "${LZ4_VER}")"
OPENSSL_URL="$(printf '%s://%s/%s/%s/releases/download/openssl-%s/openssl-%s.tar.gz' \
  "${SCHEME}" "github.com" "openssl" "openssl" "${OPENSSL_VER}" "${OPENSSL_VER}")"

sudo apt update
sudo apt install -y gcc-mingw-w64-x86-64 g++-mingw-w64-x86-64 binutils-mingw-w64-x86-64 \
  make perl curl tar pkg-config

mkdir -p "${WORKDIR}"
cd "${WORKDIR}"

# 1. Boost (header-only + CMake config для find_package(Boost 1.74 REQUIRED CONFIG))
if [[ ! -d "${PREFIX}/include/boost" ]]; then
  curl -fL -o "boost_${BOOST_UNDERSCORE}.tar.gz" "${BOOST_URL}"
  tar -xf "boost_${BOOST_UNDERSCORE}.tar.gz"
  cd "boost_${BOOST_UNDERSCORE}"
  ./bootstrap.sh --prefix="${PREFIX}"
  sudo ./b2 headers install --prefix="${PREFIX}"
  cd "${WORKDIR}"
fi

# 2. LZ4 (shared DLL + import lib + liblz4.pc в ${PREFIX}/lib/pkgconfig)
if [[ ! -f "${PREFIX}/lib/pkgconfig/liblz4.pc" ]]; then
  curl -fL -o "lz4-${LZ4_VER}.tar.gz" "${LZ4_URL}"
  tar -xf "lz4-${LZ4_VER}.tar.gz"
  cd "lz4-${LZ4_VER}"
  make -j"$(nproc)" \
    CC=x86_64-w64-mingw32-gcc-posix \
    AR=x86_64-w64-mingw32-ar \
    WINDRES=x86_64-w64-mingw32-windres \
    TARGET_OS=Windows_NT \
    PREFIX="${PREFIX}" \
    lib
  sudo make \
    CC=x86_64-w64-mingw32-gcc-posix \
    AR=x86_64-w64-mingw32-ar \
    WINDRES=x86_64-w64-mingw32-windres \
    TARGET_OS=Windows_NT \
    PREFIX="${PREFIX}" \
    install
  cd "${WORKDIR}"
fi

# 3. OpenSSL (mingw64 shared DLL + OpenSSLConfig.cmake)
if [[ ! -f "${PREFIX}/lib/libssl.dll.a" ]]; then
  curl -fL -o "openssl-${OPENSSL_VER}.tar.gz" "${OPENSSL_URL}"
  tar -xf "openssl-${OPENSSL_VER}.tar.gz"
  cd "openssl-${OPENSSL_VER}"
  ./Configure mingw64 shared no-tests \
    --cross-compile-prefix=x86_64-w64-mingw32- \
    --prefix="${PREFIX}" \
    --openssldir="${PREFIX}/ssl"
  make -j"$(nproc)"
  sudo make install_sw
  cd "${WORKDIR}"
fi

JPEGTURBO_VER="3.0.4"
JPEGTURBO_URL="$(printf '%s://%s/%s/%s/releases/download/%s/libjpeg-turbo-%s.tar.gz' \
  "${SCHEME}" "github.com" "libjpeg-turbo" "libjpeg-turbo" "${JPEGTURBO_VER}" "${JPEGTURBO_VER}")"


if [[ ! -f "${PREFIX}/lib/pkgconfig/libturbojpeg.pc" ]]; then
  curl -fL -o "libjpeg-turbo-${JPEGTURBO_VER}.tar.gz" "${JPEGTURBO_URL}"
  tar -xf "libjpeg-turbo-${JPEGTURBO_VER}.tar.gz"
  cmake -S "libjpeg-turbo-${JPEGTURBO_VER}" -B "${WORKDIR}/build-jpegturbo" \
    -DCMAKE_SYSTEM_NAME=Windows \
    -DCMAKE_SYSTEM_PROCESSOR=x86_64 \
    -DCMAKE_C_COMPILER=x86_64-w64-mingw32-gcc-posix \
    -DCMAKE_INSTALL_PREFIX="${PREFIX}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DENABLE_STATIC=ON \
    -DENABLE_SHARED=OFF \
    -DWITH_TURBOJPEG=ON
  cmake --build "${WORKDIR}/build-jpegturbo" -j"$(nproc)"
  sudo cmake --install "${WORKDIR}/build-jpegturbo"
fi

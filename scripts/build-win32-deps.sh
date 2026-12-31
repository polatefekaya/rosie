#!/usr/bin/env bash
# Cross-compile static MinGW-w64 mbedTLS 3.x + libopus into .deps/win32/
# Cached outside build/ so `make clean` NEVER strips TLS or Opus from Windows builds!
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PREFIX="${WIN32_DEPS_DIR:-$ROOT/.deps/win32}"
WORK="$PREFIX/.src"
JOBS="$(nproc 2>/dev/null || echo 4)"

MBEDTLS_VER="3.6.3"
MBEDTLS_URL="https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-${MBEDTLS_VER}/mbedtls-${MBEDTLS_VER}.tar.bz2"
OPUS_VER="1.5.2"
OPUS_URL="https://downloads.xiph.org/releases/opus/opus-${OPUS_VER}.tar.gz"

mkdir -p "$PREFIX/include" "$PREFIX/lib" "$WORK"

TC_FILE="$WORK/mingw64-toolchain.cmake"
cat > "$TC_FILE" <<'EOF'
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)
set(CMAKE_AR x86_64-w64-mingw32-ar)
set(CMAKE_RANLIB x86_64-w64-mingw32-ranlib)
set(CMAKE_FIND_ROOT_PATH /usr/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
EOF

if [ ! -f "$PREFIX/lib/libmbedtls.a" ] || [ ! -f "$PREFIX/include/mbedtls/ssl.h" ]; then
    echo "==> Building static MinGW mbedTLS ${MBEDTLS_VER} into $PREFIX..."
    TAR="$WORK/mbedtls-${MBEDTLS_VER}.tar.bz2"
    [ -f "$TAR" ] || curl -fSL --retry 3 -o "$TAR" "$MBEDTLS_URL"
    rm -rf "$WORK/mbedtls-${MBEDTLS_VER}" "$WORK/mbedtls-build"
    tar -xjf "$TAR" -C "$WORK"
    cmake -S "$WORK/mbedtls-${MBEDTLS_VER}" -B "$WORK/mbedtls-build" \
        -DCMAKE_TOOLCHAIN_FILE="$TC_FILE" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$PREFIX" \
        -DENABLE_PROGRAMS=OFF \
        -DENABLE_TESTING=OFF \
        -DUSE_SHARED_MBEDTLS_LIBRARY=OFF \
        -DUSE_STATIC_MBEDTLS_LIBRARY=ON \
        -DMBEDTLS_FATAL_WARNINGS=OFF
    cmake --build "$WORK/mbedtls-build" -j"$JOBS"
    cmake --install "$WORK/mbedtls-build"
    rm -rf "$WORK/mbedtls-${MBEDTLS_VER}" "$WORK/mbedtls-build"
else
    echo "==> Static MinGW mbedTLS already cached in $PREFIX"
fi

if [ ! -f "$PREFIX/lib/libopus.a" ] || [ ! -f "$PREFIX/include/opus/opus.h" ]; then
    echo "==> Building static MinGW libopus ${OPUS_VER} into $PREFIX..."
    TAR="$WORK/opus-${OPUS_VER}.tar.gz"
    [ -f "$TAR" ] || curl -fSL --retry 3 -o "$TAR" "$OPUS_URL"
    rm -rf "$WORK/opus-${OPUS_VER}" "$WORK/opus-build"
    tar -xzf "$TAR" -C "$WORK"
    cmake -S "$WORK/opus-${OPUS_VER}" -B "$WORK/opus-build" \
        -DCMAKE_TOOLCHAIN_FILE="$TC_FILE" \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX="$PREFIX" \
        -DBUILD_SHARED_LIBS=OFF \
        -DOPUS_BUILD_PROGRAMS=OFF \
        -DOPUS_BUILD_TESTING=OFF \
        -DOPUS_INSTALL_PKG_CONFIG_MODULE=OFF \
        -DOPUS_INSTALL_CMAKE_CONFIG_MODULE=OFF
    cmake --build "$WORK/opus-build" -j"$JOBS"
    cmake --install "$WORK/opus-build"
    rm -rf "$WORK/opus-${OPUS_VER}" "$WORK/opus-build"
else
    echo "==> Static MinGW libopus already cached in $PREFIX"
fi

ls -lh "$PREFIX/lib/libmbedtls.a" "$PREFIX/lib/libmbedx509.a" "$PREFIX/lib/libmbedcrypto.a" "$PREFIX/lib/libopus.a"

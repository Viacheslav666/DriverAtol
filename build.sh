#!/bin/bash
# Build proxy v3 (arm64-v8a, Android 21+) with the ATOL original 10.10.8.0 embedded.
# Usage: ./build.sh [variant]   variant=nofd -> disables fd+offset path (test of extraction fallback)
set -euo pipefail
cd "$(dirname "$0")"
NDK="${NDK:-${ANDROID_NDK_HOME:-android-ndk-r27c}}"
BIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
OUT=libru_atol_drivers_fptr1c_v10_x.so; EXTRA=""
if [ "${1:-}" = nofd ]; then OUT=test-nofd/libru_atol_drivers_fptr1c_v10_x.so; EXTRA=-DNO_FD_LOAD; mkdir -p test-nofd; fi
echo "6e8c75d531c79f0495da3ada12e1896510a1d2ac676bf07acb8c6025a79cf5b0  orig_10.10.8.0.so" | sha256sum -c -
"$BIN/clang++" --target=aarch64-linux-android21 -std=c++17 -O2 -fPIC -shared \
  -fno-exceptions -fno-rtti -nostdlib++ -fvisibility=hidden -Wall -Wextra \
  -DEMBED_ORIG="\"$PWD/orig_10.10.8.0.so\"" $EXTRA \
  -Wl,--no-undefined -Wl,--version-script=exports.map -Wl,-z,max-page-size=4096 -Wl,-soname,libru_atol_drivers_fptr1c_v10_x.so \
  -o "$OUT" atol_jni_frame_proxy.cpp -ldl -llog
"$BIN/llvm-strip" --strip-unneeded "$OUT"
sha256sum "$OUT"; ls -l "$OUT"

#!/bin/bash
# Build DriverAtol proxy v5 "safe frames" (arm64-v8a, Android 21+) with the ATOL original 10.10.8.0 embedded.
# Usage: ./build.sh [variant]
#   (none) -> libru_atol_drivers_fptr1c_v10_x.so            production drop-in
#   nofd   -> test-nofd/...  disables fd+offset load (test of the extraction fallback)
#   diag   -> test-diag/...  adds the opt-in JNI table dump (setprop debug.atol.irtdump 1)
set -euo pipefail
cd "$(dirname "$0")"
NDK="${NDK:-${ANDROID_NDK_HOME:-android-ndk-r27c}}"
BIN="$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin"
OUT=libru_atol_drivers_fptr1c_v10_x.so; EXTRA=""
case "${1:-}" in
  nofd) OUT=test-nofd/libru_atol_drivers_fptr1c_v10_x.so; EXTRA=-DNO_FD_LOAD; mkdir -p test-nofd ;;
  diag) OUT=test-diag/libru_atol_drivers_fptr1c_v10_x.so; EXTRA=-DWITH_IRT_DUMP; mkdir -p test-diag ;;
esac
echo "6e8c75d531c79f0495da3ada12e1896510a1d2ac676bf07acb8c6025a79cf5b0  orig_10.10.8.0.so" | sha256sum -c -
"$BIN/clang++" --target=aarch64-linux-android21 -std=c++17 -O2 -fPIC -shared \
  -fno-exceptions -fno-rtti -nostdlib++ -fvisibility=hidden -Wall -Wextra \
  -DEMBED_ORIG="\"$PWD/orig_10.10.8.0.so\"" $EXTRA \
  -Wl,--no-undefined -Wl,--version-script=exports.map -Wl,-z,max-page-size=4096 -Wl,-soname,libru_atol_drivers_fptr1c_v10_x.so \
  -o "$OUT" atol_jni_frame_proxy.cpp -ldl -llog
"$BIN/llvm-strip" --strip-unneeded "$OUT"
# self-check: no libc++ / exceptions runtime, only the 1C Native API exports
"$BIN/llvm-readelf" -d "$OUT" | grep NEEDED
if "$BIN/llvm-readelf" -d "$OUT" | grep -q 'c++'; then echo "ERROR: libc++ dependency" >&2; exit 1; fi
sha256sum "$OUT"; ls -l "$OUT"

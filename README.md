# DriverAtol (proxy v3)

Drop-in JNI local-frame proxy for 1C Native API add-in `ru_atol_drivers_fptr1c_v10_x` (ATOL DTO10 10.10.8.x, Android `arm64-v8a`).

## What it solves
Every `libfptr_create()` inside the original ATOL 10.10.8.0 component leaks ~16 JNI local references (`OSUtils::getAppInfo`, `OSUtils::listFiles`). Because 1C Mobile calls the Native API component from a native thread (`pool-1-thread-1`) that does not return to Java, Android 7.x ART aborts with `JNI ERROR: local reference table overflow (max=512)` after ~30–38 reconnects.

This proxy wraps all exported 1C Native API entry points and `IComponentBase` virtual calls in `JNIEnv::PushLocalFrame` / `PopLocalFrame(nullptr)` and embeds the original ATOL library into a single drop-in `.so` with no `libc++`, RTTI, or exceptions.

## Build
1. Place the original ATOL `arm64-v8a` library as `orig_10.10.8.0.so` in the repository root.
2. Point `NDK` to Android NDK r27c (or compatible clang toolchain) and run:

```bash
NDK=/path/to/android-ndk-r27c ./build.sh
```

Output: `libru_atol_drivers_fptr1c_v10_x.so`.

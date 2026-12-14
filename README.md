# DriverAtol — proxy v5 "safe frames"

Drop-in JNI local-frame proxy for the 1C Native API add-in `ru_atol_drivers_fptr1c_v10_x` (ATOL DTO10 **10.10.8.0**, Android `arm64-v8a`).
The original ATOL library is embedded into a single `.so` (drop-in replacement for `libru_atol_drivers_fptr1c_v10_x.so`), no `libc++`, `-fno-exceptions -fno-rtti`.
All functionality of the original is kept, including the **ДККТ / remote server** connection (`RemoteServerAddr`, `RemoteServerConnectionTimeout`, `libfptr_get_remote_server_info`, `RPCFiscalPrinter`): the proxy only forwards calls.

## Problem
Every `libfptr_create()` in ATOL 10.10.8.0 leaks ~16 JNI local references (`OSUtils::getAppInfo`, `OSUtils::listFiles`).
1C Mobile calls the add-in from `pool-1-thread-1`, which never returns to Java, so on Android 7.x ART the process aborts with
`JNI ERROR (app bug): local reference table overflow (max=512)` after ~30 reconnects.

## v3 (previous, kept)
Every exported entry point and every `IComponentBase` virtual runs inside `PushLocalFrame` / `PopLocalFrame(nullptr)`.

## v5 — fixes for the crash at "Отрадный 1" (11.12.2026, v3 in production)
Tombstone: `SIGABRT` in `JNI::PushLocalFrame -> EnsureLocalCapacity -> ThrowOutOfMemoryError("PushLocalFrame")`.
The table of the 1C thread already held **503 `java.lang.String`** and only 7 ATOL class refs (the ATOL leak pattern is ~50% `Class<AppHelpers>`),
i.e. the table was filled **outside the driver**; ~200 `PushLocalFrame failed` warnings preceded the crash, and v3 then ran ATOL calls unframed.

1. `FRAME_CAPACITY` 16 -> 1. ART 7.x throws OOM from `PushLocalFrame(n)` when `512 - top < n`; that throw itself needs free slots (guaranteed abort at top 511). The capacity is only a hint, the frame is free.
2. **Headroom guard** (ART 5.0–7.1, SDK ≤ 25): before every outer call the proxy measures the caller thread's local table. If fewer than `RESCUE_MIN_FREE` (128) slots are left, the call is executed synchronously on a dedicated JNI-attached worker thread `ATOL_FRAME_RESCUE` with a clean table. A call is never run unframed on a nearly full caller table.
3. Pending Java exceptions at entry (left by the host) or at exit (left by ATOL) are cleared, so a stale exception can no longer disable framing.
4. Diagnostics: warning when the caller table crosses 256/384 used (`ATOL_FRAME_PROXY` tag); `./build.sh diag` + `setprop debug.atol.irtdump 1` dumps the table; `setprop debug.atol.proxy.rescue 1` forces the rescue path (test mode).

Note: if the host app (1C) itself keeps leaking on that thread, it will eventually hit 512 in its own code — v5 makes sure the driver neither adds to it nor is the place that crashes. Both 1C layouts (`ДрайверАТОЛККТ54ФЗ107X` and `…10107X`) must carry the proxy.

## Build
```bash
# put the original ATOL arm64 library as orig_10.10.8.0.so (sha256 6e8c75d5…cf5b0) next to build.sh
NDK=/path/to/android-ndk-r27c ./build.sh          # -> libru_atol_drivers_fptr1c_v10_x.so
python3 repack.py <layout.bin> libru_atol_drivers_fptr1c_v10_x.so <out.bin>   # 1C БПО layout
```

## Tests (Android 7.1.1 arm64 emulator, harness `test/`, mock ДККТ server on 10.0.2.2:19524, iptables-isolated, no real KKT/OFD)
All runs: Android 7.1.1 (API 25) arm64 emulator `emulator-5560` under TCG, harness `test/` (Fake1cCli + libaddin_host, one native thread like 1C `pool-1-thread-1`),
mock ATOL remote server `rpc_mock.py` at 10.0.2.2:19524, emulator output firewalled to that port only. Full cycle = `GetClassObject` -> 24x `SetParameter` (incl. `RemoteServerAddr`) -> `Open` -> `GetParameters` -> `GetLineLength` -> `GetDescription` -> KM session/`RequestKM`/`GetProcessingKMResult`/`ConfirmKM` -> `ProcessCheck` -> `GetLastError` -> `Close` -> `DestroyObject`.

| Test | Build | Cycles | used_refs start -> end (max) | Crashes | DKKT |
|---|---|---|---|---|---|
| full3 | v5 | 3 | 12 -> 12 (12) | 0 | Open 3/3 |
| full600 | v5 | **537** of 600 (stopped by the 9000 s harness timeout at ~03:00 device time, no crash) | 12 -> 12 (12) | 0 | Open/GetParameters/RequestKM/ConfirmKM/Close 537/537 |
| otradny (440 external refs) | v5 | 120 | 452 -> 452 (452) | 0 | Open 120/120, rescue thread used |
| otradny (440 external refs), control | v3 | 120 | 452 -> 452 (452) | 0 | Open 120/120 |
| rescue100 (forced rescue path) | v5 | 100 | 12 -> 12 (12) | 0 | Open 100/100 |
| otradny500 (488 external refs), control | v3 | 0 — crashed during the first `GetClassObject` | 500 -> 501 | **SIGABRT** `local reference table overflow (max=512)`, 109x `PushLocalFrame failed` | — |
| otradny500 (488 external refs) | v5 | 60 | 500 -> 500 (500) | 0 | Open 60/60, rescue thread used |

`ProcessCheck` returned `false` with `GetLastError` = 143 ("ККТ не зарегистрирована с указанной СНО") in every cycle on **both** v3 and v5:
this is the canned response of the mock (its taxation-system registration data), not a proxy defect. The harness counts these as "fails", which is why
`LOOP_END fails` equals the number of cycles.

Limitation: the 600-cycle target run stopped at 537 cycles because of the harness timeout. 537 is still above the required 500, and the
table showed no growth. The live 1C diagnostic build (`v3diag`) was not captured inside real 1C; the root cause above comes from the "Отрадный 1" tombstone.

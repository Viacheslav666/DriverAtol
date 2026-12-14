// Diagnostic: dump the CURRENT THREAD's JNI local reference table on ART 7.x (arm64) by locating the
// IndirectReferenceTable inside JNIEnvExt empirically (no private headers), then forging VALID local refs
// (serial taken from the table itself) so ordinary JNI calls can describe the entries. Read-only.
#pragma once
#include <jni.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <android/log.h>
#ifndef IRT_TAG
#define IRT_TAG "ATOL_IRT"
#endif
#define IRTLOG(...) __android_log_print(ANDROID_LOG_INFO, IRT_TAG, __VA_ARGS__)

static bool irt_readable(const void* p, size_t n) {
    int fds[2]; if (pipe(fds) != 0) return false;
    bool ok = write(fds[1], p, n) == (ssize_t)n;   // EFAULT if unmapped
    close(fds[0]); close(fds[1]); return ok;
}
struct IrtInfo { const uint8_t* table; size_t esz; bool ok; };
static IrtInfo irt_locate(JNIEnv* env) {
    IrtInfo r = {nullptr, 0, false};
    jstring a = env->NewStringUTF("irtprobeA"); jstring a2 = (jstring)env->NewLocalRef(a); jstring b = env->NewStringUTF("irtprobeB");
    uintptr_t va = (uintptr_t)a, va2 = (uintptr_t)a2, vb = (uintptr_t)b;
    auto idx = [](uintptr_t v) { return (size_t)((v >> 2) & 0xffff); };
    auto ser = [](uintptr_t v) { return (size_t)((v >> 20) & 3); };
    size_t ia = idx(va), ia2 = idx(va2), ib = idx(vb);
    static const size_t esz_c[] = {20, 16, 24, 32, 12, 8};
    for (size_t off = 8; off < 512 && !r.ok; off += 8) {
        uintptr_t W = *(uintptr_t*)((uint8_t*)env + off);
        if (W < 0x10000 || (W & 3)) continue;
        for (size_t e : esz_c) {
            const uint8_t* T = (const uint8_t*)W;
            size_t maxi = ib > ia2 ? ib : ia2; if (!irt_readable(T, (maxi + 1) * e)) continue;
            uint32_t ra = *(uint32_t*)(T + ia * e + 4 + 4 * ser(va));
            uint32_t ra2 = *(uint32_t*)(T + ia2 * e + 4 + 4 * ser(va2));
            uint32_t rb = *(uint32_t*)(T + ib * e + 4 + 4 * ser(vb));
            uint32_t sa = *(uint32_t*)(T + ia * e);
            if (ra && ra == ra2 && rb && rb != ra && sa == ser(va)) { r.table = T; r.esz = e; r.ok = true; break; }
        }
    }
    if (r.ok) IRTLOG("IRT located: env+? table=%p esz=%zu probe idx a=%zu a2=%zu b=%zu (top=%zu)", r.table, r.esz, ia, ia2, ib, ib + 1);
    else IRTLOG("IRT locate FAILED (a=%p a2=%p b=%p)", (void*)va, (void*)va2, (void*)vb);
    env->DeleteLocalRef(b); env->DeleteLocalRef(a2); env->DeleteLocalRef(a);
    return r;
}
// number of used slots on this thread (== index the next NewLocalRef gets)
static size_t irt_top(JNIEnv* env) { jstring a = env->NewStringUTF("t"); size_t i = (size_t)(((uintptr_t)a >> 2) & 0xffff); env->DeleteLocalRef(a); return i; }
// dump entries [from, top); at most maxlines lines; returns top
static size_t irt_dump_range(JNIEnv* env, const char* tag, size_t from, size_t top, size_t maxlines) {
    IrtInfo t = irt_locate(env);
    IRTLOG("IRT_DUMP %s range=[%zu,%zu)", tag, from, top);
    if (!t.ok) return top;
    jclass clsCls = env->FindClass("java/lang/Class"), strCls = env->FindClass("java/lang/String");
    jmethodID getName = env->GetMethodID(clsCls, "getName", "()Ljava/lang/String;");
    size_t lines = 0, holes = 0;
    for (size_t i = from; i < top; i++) {
        uint32_t serial = *(const uint32_t*)(t.table + i * t.esz);
        if (serial > 3) { IRTLOG("IRT[%zu] bad serial %u", i, serial); continue; }
        uint32_t raw = *(const uint32_t*)(t.table + i * t.esz + 4 + 4 * serial);
        if (!raw) { holes++; continue; }
        if (lines >= maxlines) continue;
        jobject r = (jobject)(((uintptr_t)serial << 20) | ((uintptr_t)i << 2) | 1);
        jclass c = env->GetObjectClass(r);
        jstring cn = (jstring)env->CallObjectMethod(c, getName);
        const char* cs = env->GetStringUTFChars(cn, nullptr);
        char val[96] = "";
        if (env->IsInstanceOf(r, clsCls)) { jstring nn = (jstring)env->CallObjectMethod(r, getName); const char* u = nn ? env->GetStringUTFChars(nn, nullptr) : nullptr; snprintf(val, sizeof val, "%.80s", u ? u : ""); if (u) env->ReleaseStringUTFChars(nn, u); if (nn) env->DeleteLocalRef(nn); }
        else if (env->IsInstanceOf(r, strCls)) { const char* u = env->GetStringUTFChars((jstring)r, nullptr); snprintf(val, sizeof val, "%.60s", u ? u : ""); if (u) env->ReleaseStringUTFChars((jstring)r, u); }
        IRTLOG("IRT[%zu] %s '%s'", i, cs, val);
        env->ReleaseStringUTFChars(cn, cs); env->DeleteLocalRef(cn); env->DeleteLocalRef(c); lines++;
    }
    IRTLOG("IRT_DUMP_END %s lines=%zu holes=%zu", tag, lines, holes);
    env->DeleteLocalRef(clsCls); env->DeleteLocalRef(strCls);
    return top;
}

static size_t irt_dump(JNIEnv* env, const char* tag, size_t from, size_t maxlines) { return irt_dump_range(env, tag, from, irt_top(env), maxlines); }

// atol_jni_frame_proxy.cpp  -  DriverAtol proxy v5 ("safe frames"), based on the field-proven proxy v3.
// Drop-in replacement for the 1C Native API add-in "ru_atol_drivers_fptr1c_v10_x" (ATOL DTO10 10.10.8.0, arm64-v8a),
// shipped under the ORIGINAL file name libru_atol_drivers_fptr1c_v10_x.so with the original ATOL library EMBEDDED.
// The original keeps 100% of its functionality (incl. the DKKT / remote-server connection: RemoteServerAddr,
// RemoteServerConnectionTimeout, libfptr_get_remote_server_info, RPCFiscalPrinter) - the proxy only forwards calls.
//
// Root cause it works around: every libfptr_create() inside ATOL 10.10.8.0 leaks ~16 JNI local references
// (OSUtils::getAppInfo / listFiles: java.lang.Class<AppHelpers>, java.lang.String "logs"/"tables"/"cache"...).
// 1C calls the component from a native thread that never returns to Java (pool-1-thread-1), so the refs are never
// freed; Android 7.x ART aborts at 512 ("local reference table overflow (max=512)").
//
// v3 (kept): every call into the component (GetClassObject/DestroyObject and all IComponentBase virtuals) runs inside
//   JNIEnv::PushLocalFrame / PopLocalFrame(nullptr). Original embedded, no libc++/exceptions/RTTI.
// v5 (new), fixes for the "Otradny 1" crash of 11.12.2026 (v3 in production, SIGABRT inside PushLocalFrame):
//   1) PushLocalFrame(16) on a nearly full table (top > 496) makes ART 7.x throw OutOfMemoryError("PushLocalFrame"),
//      which itself needs free slots -> at top 511 a guaranteed SIGABRT inside PushLocalFrame; and every failed push
//      made v3 run the ATOL call WITHOUT a frame, so ATOL's own leaks went straight into the 1C thread table.
//      -> capacity hint is now 1 (ART 7.x only checks 512 - top >= capacity; the frame itself costs nothing), and a
//         call is never executed unframed on a nearly full caller table.
//   2) Headroom guard: before each outer call the proxy measures the caller thread's table (ART 7.x, SDK <= 25).
//      If fewer than RESCUE_MIN_FREE slots are left (filled by code OUTSIDE the driver - the Otradny dump had
//      503 java.lang.String and only 7 ATOL refs), the call runs on a dedicated JNI-attached worker thread
//      "ATOL_FRAME_RESCUE" with its own clean table (synchronously, the caller just waits).
//   3) Pending Java exceptions: a pending exception at entry (left by the host) or at exit (left by ATOL) is
//      cleared, so a stale exception can no longer disable framing for all following calls.
// Debug knobs (system properties, read at load): debug.atol.proxy.rescue=1 forces every call through the rescue
//   thread (test mode); debug.atol.irtdump=1 (diag build only) dumps the caller table once at 256/384 used.
#include <jni.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <pthread.h>
#include <sys/system_properties.h>
#include <android/log.h>

#define TAG "ATOL_FRAME_PROXY"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

#ifndef ORIG_SONAME
#define ORIG_SONAME "libru_atol_drivers_fptr1c_v10_x_orig.so"
#endif
#ifndef FRAME_CAPACITY
#define FRAME_CAPACITY 1      // hint only. ART 7.x: PushLocalFrame(n) throws OOM when 512 - top < n
#endif
#ifndef RESCUE_MIN_FREE
#define RESCUE_MIN_FREE 128   // ATOL needs up to ~40 refs inside one call (Open/GetParameters); keep a wide margin
#endif
#define IRT_LOCAL_MAX 512
#define PROXY_VERSION "v5-safe-frames"

typedef uint16_t WCHAR_T;
struct tVariant;   // opaque, only passed through

// ---- 1C Native API interfaces (layout verified against vtable of Atol::Component1C::FiscalPrinter::Fptr1C
//      @0xf1ea00 in libru_atol_drivers_fptr1c_v10_x.so: IInitDoneBase @+0, ILanguageExtenderBase @+8, LocaleBase @+16)
class IInitDoneBase {
public:
    virtual ~IInitDoneBase() {}
    virtual bool Init(void* disp) = 0;
    virtual bool setMemManager(void* mem) = 0;
    virtual long GetInfo() = 0;
    virtual void Done() = 0;
};
class ILanguageExtenderBase {
public:
    virtual ~ILanguageExtenderBase() {}
    virtual bool RegisterExtensionAs(WCHAR_T** wsExtensionName) = 0;
    virtual long GetNProps() = 0;
    virtual long FindProp(const WCHAR_T* wsPropName) = 0;
    virtual const WCHAR_T* GetPropName(long lPropNum, long lPropAlias) = 0;
    virtual bool GetPropVal(const long lPropNum, tVariant* pvarPropVal) = 0;
    virtual bool SetPropVal(const long lPropNum, tVariant* varPropVal) = 0;
    virtual bool IsPropReadable(const long lPropNum) = 0;
    virtual bool IsPropWritable(const long lPropNum) = 0;
    virtual long GetNMethods() = 0;
    virtual long FindMethod(const WCHAR_T* wsMethodName) = 0;
    virtual const WCHAR_T* GetMethodName(const long lMethodNum, const long lMethodAlias) = 0;
    virtual long GetNParams(const long lMethodNum) = 0;
    virtual bool GetParamDefValue(const long lMethodNum, const long lParamNum, tVariant* pvarParamDefValue) = 0;
    virtual bool HasRetVal(const long lMethodNum) = 0;
    virtual bool CallAsProc(const long lMethodNum, tVariant* paParams, const long lSizeArray) = 0;
    virtual bool CallAsFunc(const long lMethodNum, tVariant* pvarRetValue, tVariant* paParams, const long lSizeArray) = 0;
};
class LocaleBase {
public:
    virtual ~LocaleBase() {}
    virtual void SetLocale(const WCHAR_T* loc) = 0;
};
class IComponentBase : public IInitDoneBase, public ILanguageExtenderBase, public LocaleBase {
public:
    virtual ~IComponentBase() {}
};

// ---- no libc++: minimal operator new/delete
void* operator new(size_t n) { void* p = malloc(n ? n : 1); if (!p) abort(); return p; }
void operator delete(void* p) noexcept { free(p); }
void operator delete(void* p, size_t) noexcept { free(p); }
extern "C" void __cxa_pure_virtual() { abort(); }

// ---- original library
typedef jint (*PFN_JNI_OnLoad)(JavaVM*, void*);
typedef void (*PFN_JNI_OnUnload)(JavaVM*, void*);
typedef long (*PFN_GetClassObject)(const WCHAR_T*, IComponentBase**);
typedef long (*PFN_DestroyObject)(IComponentBase**);
typedef const WCHAR_T* (*PFN_GetClassNames)();
typedef int (*PFN_SetPlatformCapabilities)(int);

static void* g_orig = nullptr;
static JavaVM* g_vm = nullptr;
static PFN_JNI_OnLoad o_JNI_OnLoad;
static PFN_JNI_OnUnload o_JNI_OnUnload;
static PFN_GetClassObject o_GetClassObject;
static PFN_DestroyObject o_DestroyObject;
static PFN_GetClassNames o_GetClassNames;
static PFN_SetPlatformCapabilities o_SetPlatformCapabilities;
static volatile long g_calls = 0, g_frames = 0, g_frame_fail = 0;

// ---- v3: the original ATOL library is EMBEDDED into this proxy (page-aligned blob), because the 1C mobile
//      app builder packs into assets/ExtCompT only the file declared in MANIFEST.XML (renamed to lib<name>.so);
//      a second file "_orig.so" placed in the layout is not guaranteed to reach the device.
#ifdef EMBED_ORIG
extern "C" const unsigned char atol_orig_blob[];
extern "C" const unsigned char atol_orig_blob_end[];
__asm__(
    ".section .rodata.atol_orig,\"a\",%progbits\n"
    ".balign 4096\n"
    ".global atol_orig_blob\n.hidden atol_orig_blob\n"
    "atol_orig_blob:\n"
    ".incbin \"" EMBED_ORIG "\"\n"
    ".global atol_orig_blob_end\n.hidden atol_orig_blob_end\n"
    "atol_orig_blob_end:\n"
    ".balign 4096\n"
    ".previous\n");
#endif

#include <android/dlext.h>
#include <link.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>

static bool self_path(char* out, size_t cap) {
    Dl_info di;
    if (!dladdr((void*)&self_path, &di) || !di.dli_fname || strlen(di.dli_fname) + 1 > cap) return false;
    strcpy(out, di.dli_fname);
    return true;
}
static bool neighbor_path(char* out, size_t cap) {
    char self[1024];
    if (!self_path(self, sizeof(self))) return false;
    const char* slash = strrchr(self, '/');
    if (!slash) return false;
    size_t n = (size_t)(slash - self) + 1;
    if (n + strlen(ORIG_SONAME) + 1 > cap) return false;
    memcpy(out, self, n);
    strcpy(out + n, ORIG_SONAME);
    return true;
}

#ifdef EMBED_ORIG
struct FindOff { uintptr_t addr; off64_t off; bool found; };
static int phdr_cb(struct dl_phdr_info* info, size_t, void* data) {
    FindOff* f = (FindOff*)data;
    for (int i = 0; i < info->dlpi_phnum; i++) {
        const ElfW(Phdr)* ph = &info->dlpi_phdr[i];
        if (ph->p_type != PT_LOAD) continue;
        uintptr_t lo = info->dlpi_addr + ph->p_vaddr;
        if (f->addr >= lo && f->addr < lo + ph->p_filesz) {
            f->off = (off64_t)(ph->p_offset + (f->addr - lo));
            f->found = true;
            return 1;
        }
    }
    return 0;
}
static size_t blob_size() { return (size_t)(atol_orig_blob_end - atol_orig_blob); }

// (a) load the embedded original straight from this proxy file (fd + page-aligned offset), no disk writes
static void* load_embedded_fd() {
#ifdef NO_FD_LOAD
    return nullptr;
#else
    char self[1024], vname[1024];
    if (!self_path(self, sizeof(self)) || !neighbor_path(vname, sizeof(vname))) return nullptr;
    FindOff f = {(uintptr_t)atol_orig_blob, 0, false};
    dl_iterate_phdr(phdr_cb, &f);
    if (!f.found || (f.off & 4095)) { LOGW("embedded blob offset not found/unaligned"); return nullptr; }
    int fd = open(self, O_RDONLY | O_CLOEXEC);
    if (fd < 0) { LOGW("open(%s) failed: errno=%d", self, errno); return nullptr; }
    android_dlextinfo ext;
    memset(&ext, 0, sizeof(ext));
    ext.flags = ANDROID_DLEXT_USE_LIBRARY_FD | ANDROID_DLEXT_USE_LIBRARY_FD_OFFSET;
    ext.library_fd = fd;
    ext.library_fd_offset = f.off;
    void* h = android_dlopen_ext(vname, RTLD_NOW | RTLD_LOCAL, &ext);
    if (h) LOGI("loaded original: embedded %zu bytes @%s+0x%llx", blob_size(), self, (unsigned long long)f.off);
    else LOGW("android_dlopen_ext(embedded) failed: %s", dlerror());
    close(fd);   // the linker keeps its own mappings
    return h;
#endif
}

// (b) make sure ORIG_SONAME next to the proxy is byte-identical to the embedded copy (write it if not)
static bool ensure_neighbor_file(const char* path) {
    const size_t sz = blob_size();
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
        struct stat st;
        bool same = false;
        if (fstat(fd, &st) == 0 && (size_t)st.st_size == sz) {
            same = true;
            static unsigned char buf[65536];
            size_t pos = 0;
            while (pos < sz) {
                ssize_t r = read(fd, buf, sizeof(buf));
                if (r <= 0 || memcmp(buf, atol_orig_blob + pos, (size_t)r) != 0) { same = false; break; }
                pos += (size_t)r;
            }
        }
        close(fd);
        if (same) return true;
    }
    char tmp[1100];
    if (strlen(path) + 5 > sizeof(tmp)) return false;
    strcpy(tmp, path); strcat(tmp, ".tmp");
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0755);
    if (fd < 0) { LOGW("create %s failed: errno=%d", tmp, errno); return false; }
    size_t pos = 0;
    while (pos < sz) {
        ssize_t w = write(fd, atol_orig_blob + pos, sz - pos);
        if (w <= 0) { if (w < 0 && errno == EINTR) continue; LOGW("write %s failed: errno=%d", tmp, errno); close(fd); unlink(tmp); return false; }
        pos += (size_t)w;
    }
    fsync(fd); close(fd);
    chmod(tmp, 0755);
    if (rename(tmp, path) != 0) { LOGW("rename -> %s failed: errno=%d", path, errno); unlink(tmp); return false; }
    LOGI("extracted embedded original (%zu bytes) to %s", sz, path);
    return true;
}
#endif

static bool load_orig() {
    if (g_orig) return true;
    char path[1024];
    bool have_path = neighbor_path(path, sizeof(path));
#ifdef EMBED_ORIG
    // (a) embedded, fd+offset
    g_orig = load_embedded_fd();
    // (b) embedded, extracted next to the proxy
    if (!g_orig && have_path && ensure_neighbor_file(path)) {
        g_orig = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (g_orig) LOGI("loaded original: %s", path);
        else LOGW("dlopen(%s) failed: %s", path, dlerror());
    }
#else
    // 1) same directory as this proxy (1C extracts assets/ExtCompT/* to files/1C/1cem/<uuid>/ExtCompT/)
    if (have_path) {
        g_orig = dlopen(path, RTLD_NOW | RTLD_LOCAL);
        if (g_orig) LOGI("loaded original: %s", path);
        else LOGW("dlopen(%s) failed: %s", path, dlerror());
    }
#endif
    // last resort: by soname (APK lib/arm64-v8a, app namespace search path)
    if (!g_orig) {
        g_orig = dlopen(ORIG_SONAME, RTLD_NOW | RTLD_LOCAL);
        if (g_orig) LOGI("loaded original by soname: %s", ORIG_SONAME);
        else LOGE("dlopen(%s) failed: %s", ORIG_SONAME, dlerror());
    }
    if (!g_orig) return false;
    o_JNI_OnLoad = (PFN_JNI_OnLoad)dlsym(g_orig, "JNI_OnLoad");
    o_JNI_OnUnload = (PFN_JNI_OnUnload)dlsym(g_orig, "JNI_OnUnload");
    o_GetClassObject = (PFN_GetClassObject)dlsym(g_orig, "GetClassObject");
    o_DestroyObject = (PFN_DestroyObject)dlsym(g_orig, "DestroyObject");
    o_GetClassNames = (PFN_GetClassNames)dlsym(g_orig, "GetClassNames");
    o_SetPlatformCapabilities = (PFN_SetPlatformCapabilities)dlsym(g_orig, "SetPlatformCapabilities");
    if (!o_GetClassObject || !o_DestroyObject || !o_GetClassNames) {
        LOGE("original library lacks 1C Native API exports");
        return false;
    }
    return true;
}


// ---------------------------------------------------------------- JNI table guard
static int g_sdk = 0;
static bool g_probe_ok = false;          // ART 7.x local-ref encoding verified -> headroom measurable
static jobject g_probe_obj = nullptr;    // global ref used for the headroom probe
static bool g_force_rescue = false, g_irtdump = false;
static volatile long g_exc_entry = 0, g_exc_exit = 0, g_rescued = 0, g_rescue_fail = 0, g_low_events = 0;
static volatile long g_max_used = 0;
static __thread bool t_rescue_thread = false;
static __thread int t_depth = 0;

static int prop_int(const char* k, int def) {
    char v[PROP_VALUE_MAX];
    memset(v, 0, sizeof(v));
    if (__system_property_get(k, v) > 0) return atoi(v);
    return def;
}
// used slots of the current thread's local table (= index the next local ref gets); -1 if not measurable
static long irt_used(JNIEnv* e) {
    if (!g_probe_ok) return -1;
    jobject r = e->NewLocalRef(g_probe_obj);
    if (!r) return -1;
    long i = (long)(((uintptr_t)r >> 2) & 0xffff);
    e->DeleteLocalRef(r);
    return i;
}
static void probe_init(JNIEnv* env) {
    g_sdk = prop_int("ro.build.version.sdk", 0);
    g_force_rescue = prop_int("debug.atol.proxy.rescue", 0) == 1;
    g_irtdump = prop_int("debug.atol.irtdump", 0) == 1;
    if (!env || g_probe_obj) return;
    jstring s = env->NewStringUTF("atol-proxy-probe");
    if (!s) { env->ExceptionClear(); return; }
    g_probe_obj = env->NewGlobalRef(s);
    env->DeleteLocalRef(s);
    if (!g_probe_obj || g_sdk <= 0 || g_sdk > 25) return;   // fixed 512-slot table only on ART 5.0 .. 7.1
    jobject a = env->NewLocalRef(g_probe_obj), b = env->NewLocalRef(g_probe_obj);
    uintptr_t va = (uintptr_t)a, vb = (uintptr_t)b;
    g_probe_ok = a && b && (va & 3) == 1 && (vb & 3) == 1 && ((vb >> 2) & 0xffff) == ((va >> 2) & 0xffff) + 1;
    if (b) env->DeleteLocalRef(b);
    if (a) env->DeleteLocalRef(a);
}

#ifdef WITH_IRT_DUMP
#include "irt_dump.h"
#endif

// ---------------------------------------------------------------- rescue worker (clean JNI table)
struct RJob { void (*fn)(void*); void* arg; };
static pthread_mutex_t g_rmx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_rcv = PTHREAD_COND_INITIALIZER;
static pthread_mutex_t g_rserial = PTHREAD_MUTEX_INITIALIZER;
static RJob* g_rjob = nullptr;
static bool g_rdone = false;
static int g_rstate = 0;   // 0 not started, 1 running, -1 failed

static void run_framed(JNIEnv* env, void (*fn)(void*), void* arg) {
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        long n = __sync_add_and_fetch(&g_exc_entry, 1);
        if (n <= 20 || n % 1000 == 0) LOGW("pending Java exception before ATOL call cleared (count=%ld)", n);
    }
    bool pushed = env->PushLocalFrame(FRAME_CAPACITY) == 0;
    if (pushed) {
        long n = __sync_add_and_fetch(&g_frames, 1);
        if (n == 1 || n % 5000 == 0)
            LOGI("local frames pushed=%ld (calls=%ld fail=%ld rescued=%ld exc=%ld/%ld max_used=%ld)", n, g_calls, g_frame_fail,
                 g_rescued, g_exc_entry, g_exc_exit, g_max_used);
    } else {
        env->ExceptionClear();
        __sync_fetch_and_add(&g_frame_fail, 1);
        LOGW("PushLocalFrame(%d) failed on %s thread", FRAME_CAPACITY, t_rescue_thread ? "rescue" : "caller");
    }
    fn(arg);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        long n = __sync_add_and_fetch(&g_exc_exit, 1);
        if (n <= 20 || n % 1000 == 0) LOGW("Java exception left pending by ATOL cleared (count=%ld)", n);
    }
    if (pushed) env->PopLocalFrame(nullptr);
}
static void* rescue_main(void*) {
    JNIEnv* env = nullptr;
    JavaVMAttachArgs aa;
    aa.version = JNI_VERSION_1_6; aa.name = (char*)"ATOL_FRAME_RESCUE"; aa.group = nullptr;
    bool ok = g_vm->AttachCurrentThreadAsDaemon(&env, &aa) == JNI_OK && env;
    pthread_mutex_lock(&g_rmx);
    g_rstate = ok ? 1 : -1;
    pthread_cond_broadcast(&g_rcv);
    if (!ok) { pthread_mutex_unlock(&g_rmx); LOGE("rescue thread: AttachCurrentThread failed"); return nullptr; }
    t_rescue_thread = true;
    LOGI("rescue thread started (clean JNI local table)");
    for (;;) {
        while (!g_rjob) pthread_cond_wait(&g_rcv, &g_rmx);
        RJob* j = g_rjob;
        pthread_mutex_unlock(&g_rmx);
        run_framed(env, j->fn, j->arg);
        pthread_mutex_lock(&g_rmx);
        g_rjob = nullptr; g_rdone = true;
        pthread_cond_broadcast(&g_rcv);
    }
    return nullptr;
}
static bool rescue_start() {
    pthread_mutex_lock(&g_rmx);
    if (g_rstate == 0) {
        pthread_attr_t at; pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, 4u << 20);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        pthread_t th;
        if (pthread_create(&th, &at, rescue_main, nullptr) != 0) g_rstate = -1;
        pthread_attr_destroy(&at);
        while (g_rstate == 0) pthread_cond_wait(&g_rcv, &g_rmx);
    }
    bool ok = g_rstate == 1;
    pthread_mutex_unlock(&g_rmx);
    return ok;
}
static bool rescue_run(void (*fn)(void*), void* arg) {
    if (!g_vm || !rescue_start()) return false;
    pthread_mutex_lock(&g_rserial);
    pthread_mutex_lock(&g_rmx);
    RJob j = {fn, arg};
    g_rdone = false; g_rjob = &j;
    pthread_cond_broadcast(&g_rcv);
    while (!g_rdone) pthread_cond_wait(&g_rcv, &g_rmx);
    pthread_mutex_unlock(&g_rmx);
    pthread_mutex_unlock(&g_rserial);
    return true;
}

// ---------------------------------------------------------------- dispatcher
static void dispatch(void (*fn)(void*), void* arg) {
    __sync_fetch_and_add(&g_calls, 1);
    JNIEnv* env = nullptr;
    if (!g_vm || g_vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK || !env) { fn(arg); return; }   // no VM: pass-through
    if (t_rescue_thread || t_depth > 0) { run_framed(env, fn, arg); return; }   // nested call (host callback re-entered us)
    t_depth++;
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        long n = __sync_add_and_fetch(&g_exc_entry, 1);
        if (n <= 20 || n % 1000 == 0) LOGW("pending Java exception at entry cleared (count=%ld)", n);
    }
    long used = irt_used(env);
    if (used > g_max_used) {
        long prev = g_max_used; g_max_used = used;
        if ((prev < 256 && used >= 256) || (prev < 384 && used >= 384)) {
            LOGW("caller thread JNI local table: %ld/%d used OUTSIDE the driver (leak in the host app)", used, IRT_LOCAL_MAX);
#ifdef WITH_IRT_DUMP
            if (g_irtdump) irt_dump_range(env, "caller-table", 0, (size_t)used, 520);
#endif
        }
    }
    bool low = used >= 0 && IRT_LOCAL_MAX - used < RESCUE_MIN_FREE;
    if (low || g_force_rescue) {
        if (low) {
            long n = __sync_add_and_fetch(&g_low_events, 1);
            if (n <= 20 || n % 500 == 0) LOGW("caller JNI table nearly full (%ld/%d used) -> ATOL call runs on rescue thread (n=%ld)", used, IRT_LOCAL_MAX, n);
        }
        if (rescue_run(fn, arg)) { __sync_fetch_and_add(&g_rescued, 1); t_depth--; return; }
        __sync_fetch_and_add(&g_rescue_fail, 1);
        LOGE("rescue thread unavailable, running on caller thread");
    }
    run_framed(env, fn, arg);
    t_depth--;
}
template <class F> static void tramp(void* p) { (*(F*)p)(); }
template <class F> static void guarded(F& f) { dispatch(&tramp<F>, &f); }

// The original is intentionally NOT dlclose'd (ATOL worker threads may still run; 1C never unloads add-ins on Android).
__attribute__((destructor)) static void proxy_fini() {
    if (g_orig) LOGI("proxy unloading (calls=%ld frames=%ld fail=%ld rescued=%ld exc=%ld/%ld max_used=%ld), original kept resident",
                     g_calls, g_frames, g_frame_fail, g_rescued, g_exc_entry, g_exc_exit, g_max_used);
}

// ---------------------------------------------------------------- wrapper object
class ProxyComponent : public IComponentBase {
public:
    IComponentBase* inner;
    explicit ProxyComponent(IComponentBase* p) : inner(p) {}
    ~ProxyComponent() override {}
#define FWD(expr) do { decltype(inner->expr) _r = decltype(inner->expr)(); auto _l = [&]() { _r = inner->expr; }; guarded(_l); return _r; } while (0)
#define FWDV(expr) do { auto _l = [&]() { inner->expr; }; guarded(_l); } while (0)
    bool Init(void* d) override { FWD(Init(d)); }
    bool setMemManager(void* m) override { FWD(setMemManager(m)); }
    long GetInfo() override { FWD(GetInfo()); }
    void Done() override { FWDV(Done()); }
    bool RegisterExtensionAs(WCHAR_T** n) override { FWD(RegisterExtensionAs(n)); }
    long GetNProps() override { FWD(GetNProps()); }
    long FindProp(const WCHAR_T* n) override { FWD(FindProp(n)); }
    const WCHAR_T* GetPropName(long a, long b) override { FWD(GetPropName(a, b)); }
    bool GetPropVal(const long a, tVariant* v) override { FWD(GetPropVal(a, v)); }
    bool SetPropVal(const long a, tVariant* v) override { FWD(SetPropVal(a, v)); }
    bool IsPropReadable(const long a) override { FWD(IsPropReadable(a)); }
    bool IsPropWritable(const long a) override { FWD(IsPropWritable(a)); }
    long GetNMethods() override { FWD(GetNMethods()); }
    long FindMethod(const WCHAR_T* n) override { FWD(FindMethod(n)); }
    const WCHAR_T* GetMethodName(const long a, const long b) override { FWD(GetMethodName(a, b)); }
    long GetNParams(const long a) override { FWD(GetNParams(a)); }
    bool GetParamDefValue(const long a, const long b, tVariant* v) override { FWD(GetParamDefValue(a, b, v)); }
    bool HasRetVal(const long a) override { FWD(HasRetVal(a)); }
    bool CallAsProc(const long m, tVariant* p, const long n) override { FWD(CallAsProc(m, p, n)); }
    bool CallAsFunc(const long m, tVariant* r, tVariant* p, const long n) override { FWD(CallAsFunc(m, r, p, n)); }
    void SetLocale(const WCHAR_T* l) override { FWDV(SetLocale(l)); }
#undef FWD
#undef FWDV
};

// ---------------------------------------------------------------- exported 1C Native API
extern "C" {
__attribute__((visibility("default"))) jint JNI_OnLoad(JavaVM* vm, void* reserved) {
    g_vm = vm;
    if (!load_orig()) return JNI_VERSION_1_6;
    JNIEnv* env = nullptr;
    if (vm->GetEnv((void**)&env, JNI_VERSION_1_6) != JNI_OK) env = nullptr;
    probe_init(env);
    LOGI("JNI_OnLoad: proxy %s active, sdk=%d frame capacity=%d headroom guard=%s (min free %d) force_rescue=%d",
         PROXY_VERSION, g_sdk, FRAME_CAPACITY, g_probe_ok ? "on" : "off", RESCUE_MIN_FREE, g_force_rescue ? 1 : 0);
    return o_JNI_OnLoad ? o_JNI_OnLoad(vm, reserved) : JNI_VERSION_1_6;
}
__attribute__((visibility("default"))) void JNI_OnUnload(JavaVM* vm, void* reserved) {
    if (o_JNI_OnUnload) o_JNI_OnUnload(vm, reserved);   // original only clears its cached JavaVM*
}
__attribute__((visibility("default"))) const WCHAR_T* GetClassNames() {
    if (!load_orig()) { static const WCHAR_T empty[1] = {0}; return empty; }
    return o_GetClassNames();
}
__attribute__((visibility("default"))) long GetClassObject(const WCHAR_T* wsName, IComponentBase** pIntf) {
    if (!pIntf || !load_orig()) return 0;
    IComponentBase* inner = nullptr;
    long rc = 0;
    if (!g_vm) LOGW("GetClassObject before JNI_OnLoad: no JavaVM, frames disabled (pass-through)");
    auto l = [&]() { rc = o_GetClassObject(wsName, &inner); };   // Fptr1C ctor -> libfptr_create (leaks ~16 refs)
    guarded(l);
    if (!rc || !inner) { *pIntf = nullptr; return rc; }
    *pIntf = new ProxyComponent(inner);
    return rc;
}
__attribute__((visibility("default"))) long DestroyObject(IComponentBase** pIntf) {
    if (!pIntf || !*pIntf) return -1;
    ProxyComponent* p = static_cast<ProxyComponent*>(*pIntf);
    IComponentBase* inner = p->inner;
    long rc = -1;
    if (o_DestroyObject) { auto l = [&]() { rc = o_DestroyObject(&inner); }; guarded(l); }
    delete p;
    *pIntf = nullptr;
    return rc;
}
__attribute__((visibility("default"))) int SetPlatformCapabilities(int cap) {
    if (!load_orig() || !o_SetPlatformCapabilities) return cap;
    return o_SetPlatformCapabilities(cap);
}
}  // extern "C"

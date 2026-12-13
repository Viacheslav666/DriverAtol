// atol_jni_frame_proxy.cpp
// Drop-in proxy for the 1C Native API add-in "ru_atol_drivers_fptr1c_v10_x" (ATOL DTO10 10.10.8.x),
// to be shipped under the ORIGINAL file name  libru_atol_drivers_fptr1c_v10_x.so  while the original
// ATOL library is shipped as  libru_atol_drivers_fptr1c_v10_x_orig.so  (next to it, or in lib/arm64-v8a).
//
// Root cause it works around (see report): every libfptr_create() inside the ATOL component leaks
// ~16 JNI local references (OSUtils::getAppInfo x7, OSUtils::listFiles x3 via isCertification/DriverPolicy),
// 1C calls the component from a thread that never returns to Java (pool-1-thread-1), so the refs are
// never freed; Android 7.x ART aborts at 512 ("local reference table overflow (max=512)").
//
// Fix: wrap EVERY call into the component (GetClassObject/DestroyObject and all IComponentBase virtuals)
// into JNIEnv::PushLocalFrame / PopLocalFrame(nullptr). The ATOL code never keeps local refs across calls
// (all cached Java objects/classes are NewGlobalRef'ed: ClassLoader map, ObjectWrapper, androidContext),
// so releasing everything created inside a call is safe.
//
// v3: original embedded (see load_orig). No libc++ / exceptions / RTTI. Depends only on libc, libdl, liblog.
#include <jni.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <android/log.h>

#define TAG "ATOL_FRAME_PROXY"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

#ifndef ORIG_SONAME
#define ORIG_SONAME "libru_atol_drivers_fptr1c_v10_x_orig.so"
#endif
#ifndef FRAME_CAPACITY
#define FRAME_CAPACITY 16   // hint only; ART N does not cap a frame, it only checks 512 - used >= capacity
#endif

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

// v2: the original is intentionally NOT dlclose'd. Unmapping 16 MB of ATOL code from a destructor (proxy unload or
// process exit) while ATOL worker threads may still run would turn a clean exit into SIGSEGV. Keeping it resident
// is what the stock setup effectively does (1C never unloads add-ins on Android).
__attribute__((destructor)) static void proxy_fini() {
    if (g_orig) LOGI("proxy unloading (calls=%ld frames=%ld fail=%ld), original kept resident", g_calls, g_frames, g_frame_fail);
}

// ---- RAII local frame
class LocalFrame {
    JNIEnv* env_ = nullptr;
    bool pushed_ = false;
public:
    LocalFrame() {
        __sync_fetch_and_add(&g_calls, 1);
        if (!g_vm) return;
        if (g_vm->GetEnv((void**)&env_, JNI_VERSION_1_6) != JNI_OK || !env_) { env_ = nullptr; return; }
        // Do not push while a Java exception is pending (keep semantics identical to the unwrapped call).
        if (env_->ExceptionCheck()) return;
        if (env_->PushLocalFrame(FRAME_CAPACITY) == 0) {
            pushed_ = true;
            long n = __sync_add_and_fetch(&g_frames, 1);
            if (n == 1 || n % 1000 == 0)   // pilot diagnostics: proves frames are really being pushed on the device
                LOGI("local frames pushed=%ld (calls=%ld fail=%ld)", n, g_calls, g_frame_fail);
        }
        else { env_->ExceptionClear(); __sync_fetch_and_add(&g_frame_fail, 1); LOGW("PushLocalFrame failed (table nearly full?)"); }
    }
    ~LocalFrame() { if (pushed_) env_->PopLocalFrame(nullptr); }   // PopLocalFrame is legal with a pending exception
};

// ---- wrapper object
class ProxyComponent : public IComponentBase {
public:
    IComponentBase* inner;
    explicit ProxyComponent(IComponentBase* p) : inner(p) {}
    ~ProxyComponent() override {}
#define FWD(expr) do { LocalFrame _f; return inner->expr; } while (0)
    bool Init(void* d) override { FWD(Init(d)); }
    bool setMemManager(void* m) override { FWD(setMemManager(m)); }
    long GetInfo() override { FWD(GetInfo()); }
    void Done() override { LocalFrame _f; inner->Done(); }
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
    void SetLocale(const WCHAR_T* l) override { LocalFrame _f; inner->SetLocale(l); }
#undef FWD
};

// ---- exported 1C Native API
extern "C" {
__attribute__((visibility("default"))) jint JNI_OnLoad(JavaVM* vm, void* reserved) {
    g_vm = vm;
    if (!load_orig()) return JNI_VERSION_1_6;
    LOGI("JNI_OnLoad: proxy active, frame capacity=%d", FRAME_CAPACITY);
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
    long rc;
    if (!g_vm) LOGW("GetClassObject before JNI_OnLoad: no JavaVM, frames disabled (pass-through)");
    { LocalFrame f; rc = o_GetClassObject(wsName, &inner); }   // Fptr1C ctor -> setDefaultSettings -> libfptr_create (leaks)
    if (!rc || !inner) { *pIntf = nullptr; return rc; }
    *pIntf = new ProxyComponent(inner);
    return rc;
}
__attribute__((visibility("default"))) long DestroyObject(IComponentBase** pIntf) {
    if (!pIntf || !*pIntf) return -1;
    ProxyComponent* p = static_cast<ProxyComponent*>(*pIntf);
    IComponentBase* inner = p->inner;
    long rc = -1;
    if (o_DestroyObject) { LocalFrame f; rc = o_DestroyObject(&inner); }
    delete p;
    *pIntf = nullptr;
    return rc;
}
__attribute__((visibility("default"))) int SetPlatformCapabilities(int cap) {
    if (!load_orig() || !o_SetPlatformCapabilities) return cap;
    return o_SetPlatformCapabilities(cap);
}
}  // extern "C"

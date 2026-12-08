#include "spoof.h"
#include "hook.h"
#include "procspoof.h"
#include <android/log.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <unistd.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/system_properties.h>

#define TAG "UniGL"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)

namespace {

Profile g_p;

typedef int (*prop_get_fn)(const char *, char *);
typedef const unsigned char *(*gl_get_string_fn)(unsigned);
typedef void *(*egl_gpa_fn)(const char *);
typedef void *(*dlsym_fn)(void *, const char *);
typedef void *(*dlopen_fn)(const char *, int);
typedef void *(*dlopen_ext_fn)(const char *, int, const void *);
typedef void *(*ldr_dlopen_fn)(const char *, int, const void *caller);
typedef void *(*ldr_dlopen_ext_fn)(const char *, int, const void *, const void *caller);
typedef void *(*ldr_dlsym_fn)(void *, const char *, const void *caller);
typedef void *(*vk_gipa_fn)(void *, const char *);
typedef void (*vk_props_fn)(void *, void *);

dlsym_fn real_dlsym = (dlsym_fn)&dlsym;
dlopen_fn real_dlopen = (dlopen_fn)&dlopen;

dlopen_ext_fn real_dlopen_ext;
ldr_dlopen_fn l_dlopen;
ldr_dlopen_ext_fn l_dlopen_ext;
ldr_dlsym_fn l_dlsym;

prop_get_fn o_prop;
gl_get_string_fn o_gl;
egl_gpa_fn o_egl_gpa;
vk_gipa_fn o_vk_gipa;
vk_props_fn o_vk_props, o_vk_props2, o_vk_props2khr;

const char *nz(const char *s) { return s[0] ? s : nullptr; }

const char *prop_override(const char *name) {
    if (!name) return nullptr;
    if (!strncmp(name, "ro.product.", 11)) {
        const char *last = strrchr(name, '.') + 1;
        if (!strcmp(last, "model")) return nz(g_p.b_model);
        if (!strcmp(last, "brand")) return nz(g_p.b_brand);
        if (!strcmp(last, "manufacturer")) return nz(g_p.b_manufacturer);
        if (!strcmp(last, "device")) return nz(g_p.b_device);
        if (!strcmp(last, "name")) return nz(g_p.b_product);
        if (!strcmp(last, "board")) return nz(g_p.b_board);
        return nullptr;
    }
    if (!strcmp(name, "ro.hardware")) return nz(g_p.b_hardware);
    if (!strcmp(name, "ro.board.platform")) return nz(g_p.b_board);
    if (!strcmp(name, "ro.soc.model")) return nz(g_p.b_soc_model);
    if (!strcmp(name, "ro.soc.manufacturer")) return nz(g_p.b_soc_manufacturer);
    return nullptr;
}

int h_prop_get(const char *name, char *value) {
    if (const char *ov = prop_override(name)) {
        size_t n = strlen(ov);
        if (n >= PROP_VALUE_MAX) n = PROP_VALUE_MAX - 1;
        memcpy(value, ov, n);
        value[n] = 0;
        return (int)n;
    }
    return o_prop ? o_prop(name, value) : 0;
}

void resolve_gl() {
    if (void *h = real_dlopen("libGLESv2.so", RTLD_NOW))
        o_gl = (gl_get_string_fn)real_dlsym(h, "glGetString");
}

const unsigned char *ext_with_append(const unsigned char *orig) {
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER;
    static const unsigned char *last = nullptr;
    static char *buf = nullptr;
    pthread_mutex_lock(&m);
    if (orig != last) {
        size_t a = strlen((const char *)orig), b = strlen(g_p.gl_ext_append);
        buf = (char *)malloc(a + b + 2);
        memcpy(buf, orig, a);
        buf[a] = ' ';
        memcpy(buf + a + 1, g_p.gl_ext_append, b + 1);
        last = orig;
    }
    const unsigned char *r = (const unsigned char *)buf;
    pthread_mutex_unlock(&m);
    return r;
}

const unsigned char *h_gl_get_string(unsigned name) {
    if (!o_gl) resolve_gl();
    const unsigned char *r = o_gl ? o_gl(name) : nullptr;
    if (!r) return r;
    switch (name) {
        case 0x1F00: if (g_p.gl_vendor[0]) return (const unsigned char *)g_p.gl_vendor; break;
        case 0x1F01: if (g_p.gl_renderer[0]) return (const unsigned char *)g_p.gl_renderer; break;
        case 0x1F02: if (g_p.gl_version[0]) return (const unsigned char *)g_p.gl_version; break;
        case 0x1F03: if (g_p.gl_ext_append[0]) return ext_with_append(r); break;
        default: break;
    }
    return r;
}

void *h_egl_gpa(const char *name) {
    if (name && !strcmp(name, "glGetString")) return (void *)h_gl_get_string;
    return o_egl_gpa ? o_egl_gpa(name) : nullptr;
}

struct VkPropsHead {
    uint32_t apiVersion, driverVersion, vendorID, deviceID;
    int32_t deviceType;
    char deviceName[256];
};
struct VkProps2Head {
    int32_t sType;
    void *pNext;
    VkPropsHead properties;
};

void apply_vk(VkPropsHead *p) {
    if (g_p.vk_device_name[0]) {
        strncpy(p->deviceName, g_p.vk_device_name, sizeof(p->deviceName) - 1);
        p->deviceName[sizeof(p->deviceName) - 1] = 0;
    }
    if (g_p.has_vk_vendor) p->vendorID = g_p.vk_vendor_id;
    if (g_p.has_vk_device) p->deviceID = g_p.vk_device_id;
    if (g_p.has_vk_driver) p->driverVersion = g_p.vk_driver_version;
}

void resolve_vk() {
    void *h = real_dlopen("libvulkan.so", RTLD_NOW);
    if (!h) return;
    if (!o_vk_props) o_vk_props = (vk_props_fn)real_dlsym(h, "vkGetPhysicalDeviceProperties");
    if (!o_vk_props2) o_vk_props2 = (vk_props_fn)real_dlsym(h, "vkGetPhysicalDeviceProperties2");
    if (!o_vk_props2khr) o_vk_props2khr = (vk_props_fn)real_dlsym(h, "vkGetPhysicalDeviceProperties2KHR");
}

void h_vk_props(void *dev, void *out) {
    if (!o_vk_props) resolve_vk();
    if (!o_vk_props) return;
    o_vk_props(dev, out);
    if (out) apply_vk((VkPropsHead *)out);
}
void h_vk_props2(void *dev, void *out) {
    if (!o_vk_props2) resolve_vk();
    if (!o_vk_props2) return;
    o_vk_props2(dev, out);
    if (out) apply_vk(&((VkProps2Head *)out)->properties);
}
void h_vk_props2khr(void *dev, void *out) {
    if (!o_vk_props2khr) resolve_vk();
    if (!o_vk_props2khr) return;
    o_vk_props2khr(dev, out);
    if (out) apply_vk(&((VkProps2Head *)out)->properties);
}

void *h_vk_gipa(void *inst, const char *name) {
    void *r = o_vk_gipa ? o_vk_gipa(inst, name) : nullptr;
    if (!r || !name) return r;
    if (!strcmp(name, "vkGetPhysicalDeviceProperties")) { o_vk_props = (vk_props_fn)r; return (void *)h_vk_props; }
    if (!strcmp(name, "vkGetPhysicalDeviceProperties2")) { o_vk_props2 = (vk_props_fn)r; return (void *)h_vk_props2; }
    if (!strcmp(name, "vkGetPhysicalDeviceProperties2KHR")) { o_vk_props2khr = (vk_props_fn)r; return (void *)h_vk_props2khr; }
    if (!strcmp(name, "vkGetInstanceProcAddr")) return (void *)h_vk_gipa;
    return r;
}

__attribute__((noinline)) void *h_dlopen(const char *file, int flags) {
    const void *caller = __builtin_return_address(0);
    void *r = l_dlopen ? l_dlopen(file, flags, caller) : real_dlopen(file, flags);
    if (r) got_hook_apply();
    return r;
}

__attribute__((noinline)) void *h_dlopen_ext(const char *file, int flags, const void *ext) {
    const void *caller = __builtin_return_address(0);
    void *r = l_dlopen_ext ? l_dlopen_ext(file, flags, ext, caller)
                           : (real_dlopen_ext ? real_dlopen_ext(file, flags, ext) : nullptr);
    if (r) got_hook_apply();
    return r;
}

thread_local bool t_in_dlsym = false;

__attribute__((noinline)) void *h_dlsym(void *handle, const char *sym) {
    const void *caller = __builtin_return_address(0);
    if (t_in_dlsym) return l_dlsym ? l_dlsym(handle, sym, caller) : real_dlsym(handle, sym);
    t_in_dlsym = true;
    void *r = l_dlsym ? l_dlsym(handle, sym, caller) : real_dlsym(handle, sym);
    struct Reset { ~Reset() { t_in_dlsym = false; } } reset;
    if (!r || !sym) return r;
    if (!strcmp(sym, "glGetString")) { if (!o_gl) o_gl = (gl_get_string_fn)r; return (void *)h_gl_get_string; }
    if (!strcmp(sym, "eglGetProcAddress")) { if (!o_egl_gpa) o_egl_gpa = (egl_gpa_fn)r; return (void *)h_egl_gpa; }
    if (!strcmp(sym, "vkGetInstanceProcAddr")) { if (!o_vk_gipa) o_vk_gipa = (vk_gipa_fn)r; return (void *)h_vk_gipa; }
    if (!strcmp(sym, "vkGetPhysicalDeviceProperties")) { if (!o_vk_props) o_vk_props = (vk_props_fn)r; return (void *)h_vk_props; }
    if (!strcmp(sym, "vkGetPhysicalDeviceProperties2")) { if (!o_vk_props2) o_vk_props2 = (vk_props_fn)r; return (void *)h_vk_props2; }
    if (!strcmp(sym, "vkGetPhysicalDeviceProperties2KHR")) { if (!o_vk_props2khr) o_vk_props2khr = (vk_props_fn)r; return (void *)h_vk_props2khr; }
    return r;
}

typedef int (*open_fn)(const char *, int, mode_t);
typedef int (*openat_fn)(int, const char *, int, mode_t);
typedef int (*open2_fn)(const char *, int);
typedef int (*openat2_fn)(int, const char *, int);
typedef FILE *(*fopen_fn)(const char *, const char *);
typedef int (*sysinfo_fn)(struct sysinfo *);
typedef long (*sysconf_fn)(int);

open_fn o_open, o_open64;
openat_fn o_openat, o_openat64;
open2_fn o_open2;
openat2_fn o_openat2;
fopen_fn o_fopen, o_fopen64;
sysinfo_fn o_sysinfo;
sysconf_fn o_sysconf;

bool ends_with(const char *s, const char *suffix) {
    size_t a = strlen(s), b = strlen(suffix);
    return a >= b && !strcmp(s + a - b, suffix);
}

enum FileKind { kNone, kCpuInfo, kMemInfo, kCpuFreq };

FileKind classify(const char *path) {
    if (!path || path[0] != '/') return kNone;
    if (g_p.cpu_hardware[0] && !strcmp(path, "/proc/cpuinfo")) return kCpuInfo;
    if (g_p.has_mem && !strcmp(path, "/proc/meminfo")) return kMemInfo;
    if (g_p.has_cpu_freq && !strncmp(path, "/sys/devices/system/cpu/", 24) &&
        (ends_with(path, "/cpuinfo_max_freq") || ends_with(path, "/scaling_max_freq")))
        return kCpuFreq;
    return kNone;
}

char *read_all_fd(int fd, size_t *len) {
    size_t cap = 16384, n = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) return nullptr;
    for (;;) {
        if (n + 4096 > cap) {
            if (cap >= (1u << 20)) break;
            cap *= 2;
            char *nb = (char *)realloc(buf, cap);
            if (!nb) { free(buf); return nullptr; }
            buf = nb;
        }
        ssize_t r = read(fd, buf + n, cap - n - 1);
        if (r <= 0) break;
        n += (size_t)r;
    }
    buf[n] = 0;
    *len = n;
    return buf;
}

int memfd_with(const char *data, size_t len, int flags) {
    int m = (int)syscall(__NR_memfd_create, "unigl", (flags & O_CLOEXEC) ? 1 : 0);
    if (m < 0) return -1;
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(m, data + off, len - off);
        if (w <= 0) { close(m); return -1; }
        off += (size_t)w;
    }
    lseek(m, 0, SEEK_SET);
    return m;
}

int spoof_fd(const char *path, int flags) {
    if ((flags & O_ACCMODE) != O_RDONLY) return -1;
    FileKind kind = classify(path);
    if (kind == kNone || !o_open) return -1;
    int real = o_open(path, O_RDONLY | O_CLOEXEC, 0);
    if (real < 0) return -1;
    int out = -1;
    if (kind == kCpuFreq) {
        char buf[32];
        int n = snprintf(buf, sizeof(buf), "%u\n", g_p.cpu_max_freq_mhz * 1000u);
        out = memfd_with(buf, (size_t)n, flags);
    } else {
        size_t len = 0, olen = 0;
        char *src = read_all_fd(real, &len);
        if (src) {
            char *patched = kind == kCpuInfo ? patch_cpuinfo(src, len, g_p.cpu_hardware, &olen)
                                             : patch_meminfo(src, len, g_p.mem_total_kb, &olen);
            if (patched) {
                out = memfd_with(patched, olen, flags);
                free(patched);
            }
            free(src);
        }
    }
    close(real);
    return out;
}

int h_open(const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    int fd = spoof_fd(path, flags);
    return fd >= 0 ? fd : o_open(path, flags, mode);
}

int h_open64(const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    int fd = spoof_fd(path, flags);
    return fd >= 0 ? fd : (o_open64 ? o_open64(path, flags, mode) : o_open(path, flags, mode));
}

int h_openat(int dirfd, const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    int fd = spoof_fd(path, flags);
    return fd >= 0 ? fd : o_openat(dirfd, path, flags, mode);
}

int h_openat64(int dirfd, const char *path, int flags, ...) {
    mode_t mode = 0;
    if (flags & O_CREAT) {
        va_list ap;
        va_start(ap, flags);
        mode = (mode_t)va_arg(ap, int);
        va_end(ap);
    }
    int fd = spoof_fd(path, flags);
    return fd >= 0 ? fd : (o_openat64 ? o_openat64(dirfd, path, flags, mode) : o_openat(dirfd, path, flags, mode));
}

int h_open2(const char *path, int flags) {
    int fd = spoof_fd(path, flags);
    return fd >= 0 ? fd : o_open2(path, flags);
}

int h_openat2(int dirfd, const char *path, int flags) {
    int fd = spoof_fd(path, flags);
    return fd >= 0 ? fd : o_openat2(dirfd, path, flags);
}

FILE *open_stream(const char *path, const char *mode, fopen_fn orig) {
    if (mode && mode[0] == 'r' && !strchr(mode, '+')) {
        int fd = spoof_fd(path, O_RDONLY | (strchr(mode, 'e') ? O_CLOEXEC : 0));
        if (fd >= 0) {
            if (FILE *f = fdopen(fd, "r")) return f;
            close(fd);
        }
    }
    return orig(path, mode);
}

FILE *h_fopen(const char *path, const char *mode) { return open_stream(path, mode, o_fopen); }
FILE *h_fopen64(const char *path, const char *mode) { return open_stream(path, mode, o_fopen64 ? o_fopen64 : o_fopen); }

int h_sysinfo(struct sysinfo *si) {
    int r = o_sysinfo(si);
    if (r == 0 && si && g_p.has_mem) {
        unsigned long unit = si->mem_unit ? si->mem_unit : 1;
        si->totalram = (unsigned long)((uint64_t)g_p.mem_total_kb * 1024 / unit);
    }
    return r;
}

long h_sysconf(int name) {
    if (g_p.has_mem && name == _SC_PHYS_PAGES) {
        long page = o_sysconf(_SC_PAGESIZE);
        if (page > 0) return (long)((uint64_t)g_p.mem_total_kb * 1024 / (uint64_t)page);
    }
    return o_sysconf(name);
}

void set_static_string(JNIEnv *env, jclass cls, const char *field, const char *value) {
    if (!value || !value[0]) return;
    jfieldID f = env->GetStaticFieldID(cls, field, "Ljava/lang/String;");
    if (!f) { env->ExceptionClear(); return; }
    jstring s = env->NewStringUTF(value);
    if (!s) { env->ExceptionClear(); return; }
    env->SetStaticObjectField(cls, f, s);
    env->DeleteLocalRef(s);
}

void spoof_java(JNIEnv *env) {
    if (!env) return;
    jclass c = env->FindClass("android/os/Build");
    if (!c) { env->ExceptionClear(); return; }
    set_static_string(env, c, "MODEL", g_p.b_model);
    set_static_string(env, c, "BRAND", g_p.b_brand);
    set_static_string(env, c, "MANUFACTURER", g_p.b_manufacturer);
    set_static_string(env, c, "DEVICE", g_p.b_device);
    set_static_string(env, c, "PRODUCT", g_p.b_product);
    set_static_string(env, c, "BOARD", g_p.b_board);
    set_static_string(env, c, "HARDWARE", g_p.b_hardware);
    set_static_string(env, c, "SOC_MODEL", g_p.b_soc_model);
    set_static_string(env, c, "SOC_MANUFACTURER", g_p.b_soc_manufacturer);
    env->DeleteLocalRef(c);
}

GotHook g_table[40];
size_t g_table_n = 0;
void add(const char *name, void *fn, int scope = 0) { g_table[g_table_n++] = {name, fn, scope}; }

}

void spoof_install(const Profile &p, JNIEnv *env) {
    g_p = p;
    const bool want_prop = g_p.b_model[0] || g_p.b_brand[0] || g_p.b_manufacturer[0] || g_p.b_device[0] ||
                           g_p.b_product[0] || g_p.b_board[0] || g_p.b_hardware[0] || g_p.b_soc_model[0] ||
                           g_p.b_soc_manufacturer[0];
    const bool want_gl = g_p.gl_vendor[0] || g_p.gl_renderer[0] || g_p.gl_version[0] || g_p.gl_ext_append[0];
    const bool want_vk = g_p.vk_device_name[0] || g_p.has_vk_vendor || g_p.has_vk_device || g_p.has_vk_driver;

    if (want_prop) spoof_java(env);
    const bool want_file = g_p.cpu_hardware[0] || g_p.has_mem || g_p.has_cpu_freq;
    if (!want_prop && !want_gl && !want_vk && !want_file) return;

    o_prop = (prop_get_fn)real_dlsym(RTLD_DEFAULT, "__system_property_get");
    real_dlopen_ext = (dlopen_ext_fn)real_dlsym(RTLD_DEFAULT, "android_dlopen_ext");
    l_dlopen = (ldr_dlopen_fn)real_dlsym(RTLD_DEFAULT, "__loader_dlopen");
    l_dlopen_ext = (ldr_dlopen_ext_fn)real_dlsym(RTLD_DEFAULT, "__loader_android_dlopen_ext");
    l_dlsym = (ldr_dlsym_fn)real_dlsym(RTLD_DEFAULT, "__loader_dlsym");
    if (void *egl = real_dlopen("libEGL.so", RTLD_NOW)) o_egl_gpa = (egl_gpa_fn)real_dlsym(egl, "eglGetProcAddress");
    if (void *vk = real_dlopen("libvulkan.so", RTLD_NOW)) o_vk_gipa = (vk_gipa_fn)real_dlsym(vk, "vkGetInstanceProcAddr");

    if (want_file) {
        o_open = (open_fn)real_dlsym(RTLD_DEFAULT, "open");
        o_open64 = (open_fn)real_dlsym(RTLD_DEFAULT, "open64");
        o_openat = (openat_fn)real_dlsym(RTLD_DEFAULT, "openat");
        o_openat64 = (openat_fn)real_dlsym(RTLD_DEFAULT, "openat64");
        o_open2 = (open2_fn)real_dlsym(RTLD_DEFAULT, "__open_2");
        o_openat2 = (openat2_fn)real_dlsym(RTLD_DEFAULT, "__openat_2");
        o_fopen = (fopen_fn)real_dlsym(RTLD_DEFAULT, "fopen");
        o_fopen64 = (fopen_fn)real_dlsym(RTLD_DEFAULT, "fopen64");
        o_sysinfo = (sysinfo_fn)real_dlsym(RTLD_DEFAULT, "sysinfo");
        o_sysconf = (sysconf_fn)real_dlsym(RTLD_DEFAULT, "sysconf");
    }

    g_table_n = 0;
    if (want_prop && o_prop) add("__system_property_get", (void *)h_prop_get);
    if (want_gl) {
        add("glGetString", (void *)h_gl_get_string);
        if (o_egl_gpa) add("eglGetProcAddress", (void *)h_egl_gpa);
    }
    if (want_vk) {
        add("vkGetPhysicalDeviceProperties", (void *)h_vk_props);
        add("vkGetPhysicalDeviceProperties2", (void *)h_vk_props2);
        add("vkGetPhysicalDeviceProperties2KHR", (void *)h_vk_props2khr);
        if (o_vk_gipa) add("vkGetInstanceProcAddr", (void *)h_vk_gipa);
    }
    if (want_file && o_open && o_openat && o_fopen) {
        add("open", (void *)h_open);
        add("openat", (void *)h_openat);
        add("fopen", (void *)h_fopen);
        if (o_open64) add("open64", (void *)h_open64);
        if (o_openat64) add("openat64", (void *)h_openat64);
        if (o_open2) add("__open_2", (void *)h_open2);
        if (o_openat2) add("__openat_2", (void *)h_openat2);
        if (o_fopen64) add("fopen64", (void *)h_fopen64);
    }
    if (g_p.has_mem && o_sysinfo && o_sysconf) {
        add("sysinfo", (void *)h_sysinfo);
        add("sysconf", (void *)h_sysconf);
    }
    add("dlsym", (void *)h_dlsym);
    add("dlopen", (void *)h_dlopen, 1);
    add("android_dlopen_ext", (void *)h_dlopen_ext, 1);

    if (real_dlsym == (dlsym_fn)h_dlsym || real_dlopen == (dlopen_fn)h_dlopen) {
        LOGI("self-hook detected, aborting install");
        return;
    }
    got_hook_init(g_table, g_table_n, (void *)&spoof_install);
    got_hook_apply();
    LOGI("installed: prop=%d gl=%d vk=%d file=%d hooks=%zu", want_prop, want_gl, want_vk, want_file, g_table_n);
}

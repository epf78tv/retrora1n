#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

extern void *dispatch_queue_create(const char *label, void *attr);
extern void dispatch_set_target_queue(void *object, void *queue);
extern void *MGCopyAnswer(void *property);
extern void *CFStringCreateWithCString(void *alloc, const char *cStr, uint32_t encoding);
extern void CFRelease(void *cf);
extern bool CFBooleanGetValue(void *boolean);
extern void *CFBooleanGetTypeID(void);
extern void *CFGetTypeID(void *cf);
extern void *CFDictionaryCreate(void *alloc, const void **keys, const void **values,
                                long numValues, const void *keyCallBacks, const void *valueCallBacks);

uint64_t _os_log_default = 0;
uint64_t _os_activity_current = 0;

bool os_log_type_enabled(void *oslog, uint8_t type) {
    (void)oslog;
    (void)type;
    return false;
}

void _os_log_impl(void *dso, void *log, uint8_t type, const char *format, uint8_t *buf, uint32_t size) {
    (void)dso; (void)log; (void)type; (void)format; (void)buf; (void)size;
}

void *_os_activity_create(void *dso, const char *description, void *activity, uint32_t flags) {
    (void)dso; (void)description; (void)activity; (void)flags;
    return (void *)0;
}

void os_activity_scope_enter(void *activity, void *state) {
    (void)activity; (void)state;
}

void os_activity_scope_leave(void *state) {
    (void)state;
}

uint64_t kdebug_trace_string(uint32_t debugid, uint64_t str_id, const char *str) {
    (void)debugid; (void)str_id; (void)str;
    return 0;
}

int kdebug_trace(uint32_t code, uintptr_t a1, uintptr_t a2, uintptr_t a3, uintptr_t a4) {
    (void)code; (void)a1; (void)a2; (void)a3; (void)a4;
    return 0;
}

void _os_nospin_lock_lock(volatile uint32_t *lock) {
    while (__sync_lock_test_and_set(lock, 1U) != 0U) {
        __asm__ volatile("yield");
    }
}

void _os_nospin_lock_unlock(volatile uint32_t *lock) {
    __sync_lock_release(lock);
}

void *__NSDictionary0__ = (void *)0;

__attribute__((constructor))
static void skeuse_compat_init(void) {
    if (!__NSDictionary0__) {
        __NSDictionary0__ = CFDictionaryCreate((void *)0, (const void **)0, (const void **)0,
                                               0, (const void *)0, (const void *)0);
    }
}

void *dispatch_queue_attr_make_with_qos_class(void *attr, uint32_t qos_class, int relative_priority) {
    (void)qos_class; (void)relative_priority;
    return attr;
}

void *dispatch_queue_create_with_target_v2(const char *label, void *attr, void *target)
    __asm__("_dispatch_queue_create_with_target$V2");
void *dispatch_queue_create_with_target_v2(const char *label, void *attr, void *target) {
    void *q = dispatch_queue_create(label, attr);
    if (q && target) {
        dispatch_set_target_queue(q, target);
    }
    return q;
}

void *dispatch_pthread_root_queue_copy_current(void) {
    return (void *)0;
}

bool MGGetBoolAnswer(void *property) {
    if (!property) return false;
    void *ans = MGCopyAnswer(property);
    if (!ans) return false;
    bool res = false;
    if (CFGetTypeID(ans) == CFBooleanGetTypeID()) {
        res = CFBooleanGetValue(ans);
    }
    CFRelease(ans);
    return res;
}

bool IOSurfaceAllowsPixelSizeCasting(void *surface) {
    (void)surface;
    return false;
}

int fscache_open_with_key(void *cache, const void *key, size_t key_len, void *out_elem) {
    (void)cache; (void)key; (void)key_len; (void)out_elem;
    return -1;
}

int fscache_get_cache_keys(void *cache, void *callback, void *ctx) {
    (void)cache; (void)callback; (void)ctx;
    return 0;
}

extern void *dlopen(const char *path, int mode);
extern void *dlsym(void *handle, const char *symbol);
extern void *malloc(size_t size);
extern void free(void *ptr);
extern int pthread_once(void *once_control, void (*init_routine)(void));

typedef struct {
    long version;
    void *info;
    const void *(*retain)(const void *info);
    void (*release)(const void *info);
    void *(*copyDescription)(const void *info);
    void *(*allocate)(long allocSize, unsigned long hint, void *info);
    void *(*reallocate)(void *ptr, long newsize, unsigned long hint, void *info);
    void (*deallocate)(void *ptr, void *info);
    long (*preferredSize)(long size, unsigned long hint, void *info);
} skeuse_CFAllocatorContext;

static void *(*g_real_CFRuntimeCreateInstance)(void *, unsigned long, long, unsigned char *) = 0;
static void *g_aligned_cf_alloc = 0;
static struct { long sig; char opaque[4]; } g_cf_alloc_once = { 0x30B1BCBA, {0} };

static void *aligned_cf_allocate(long allocSize, unsigned long hint, void *info) {
    (void)hint; (void)info;
    uint8_t *raw = (uint8_t *)malloc((size_t)allocSize + 32);
    if (!raw) return (void *)0;
    uintptr_t cf_addr = ((uintptr_t)(raw + 12) + 15U) & ~(uintptr_t)15U;
    uint8_t *ret = (uint8_t *)(cf_addr - 4);
    *(void **)(ret - 4) = raw;
    return ret;
}

static void aligned_cf_deallocate(void *ptr, void *info) {
    (void)info;
    if (!ptr) return;
    void *raw = *(void **)((uint8_t *)ptr - 4);
    free(raw);
}

static void init_aligned_cf_alloc(void) {
    void *hCF = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", 1);
    if (!hCF) return;
    g_real_CFRuntimeCreateInstance = dlsym(hCF, "_CFRuntimeCreateInstance");
    void *(*pCreate)(void *, skeuse_CFAllocatorContext *) = dlsym(hCF, "CFAllocatorCreate");
    void **pUseCtx = dlsym(hCF, "kCFAllocatorUseContext");
    if (pCreate && pUseCtx) {
        skeuse_CFAllocatorContext ctx;
        ctx.version = 0;
        ctx.info = (void *)0;
        ctx.retain = 0;
        ctx.release = 0;
        ctx.copyDescription = 0;
        ctx.allocate = aligned_cf_allocate;
        ctx.reallocate = 0;
        ctx.deallocate = aligned_cf_deallocate;
        ctx.preferredSize = 0;
        g_aligned_cf_alloc = pCreate(*pUseCtx, &ctx);
    }
}

void *_CFRuntimeCreateInstance(void *allocator, unsigned long typeID, long extraBytes, unsigned char *category) {
    pthread_once(&g_cf_alloc_once, init_aligned_cf_alloc);
    if (!g_real_CFRuntimeCreateInstance) return (void *)0;
    void *use_alloc = g_aligned_cf_alloc ? g_aligned_cf_alloc : allocator;
    return g_real_CFRuntimeCreateInstance(use_alloc, typeID, extraBytes, category);
}

extern size_t strlcpy(char *dst, const char *src, size_t size);
extern size_t strlcat(char *dst, const char *src, size_t size);
extern float sinf(float x);
extern float cosf(float x);

size_t __strlcpy_chk(char *dst, const char *src, size_t len, size_t dstlen) {
    if (len > dstlen) __builtin_trap();
    return strlcpy(dst, src, len);
}

size_t __strlcat_chk(char *dst, const char *src, size_t len, size_t dstlen) {
    if (len > dstlen) __builtin_trap();
    return strlcat(dst, src, len);
}

typedef struct { float sinval; float cosval; } skeuse_sincosf_t;
skeuse_sincosf_t __sincosf_stret(float x) {
    skeuse_sincosf_t r;
    r.sinval = sinf(x);
    r.cosval = cosf(x);
    return r;
}

#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <mach-o/loader.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define DISABLE_FILE "/private/var/tmp/skeuse_no_iosurface_align"
#define RENDERER_PATH "/System/Library/Extensions/AppleMetalGLRenderer.bundle/AppleMetalGLRenderer"
#define BACKGROUND_BIND_RETURN 0x79e8u
#define MTLPixelFormatRGBA8Unorm 70u

typedef const void *Surface;
typedef void *(*BindTexture)(void *, void *, void *, Surface, unsigned);
typedef unsigned (*GetProperty)(void *, void *);

extern const void *CFDictionaryCreate(const void *, const void **, const void **, long,
                                      const void *, const void *);
extern void CFRelease(const void *);

static struct {
    Surface (*create)(const void *);
    void *(*base)(Surface);
    size_t (*width)(Surface), (*height)(Surface), (*stride)(Surface);
    size_t (*element)(Surface), (*planes)(Surface), (*allocation)(Surface);
    uint32_t (*format)(Surface);
    int (*lock)(Surface, uint32_t, uint32_t *), (*unlock)(Surface, uint32_t, uint32_t *);
    const void *keys[5];
    const void *key_callbacks, *value_callbacks;
    const void *(*number)(const void *, long, const void *);
} surface_api;

static BindTexture original_bind;
static GetProperty property;
static void *usage_selector, *format_selector;
static int (*dl_address)(const void *, Dl_info *);

static bool has_uuid(const struct mach_header *header, const uint8_t expected[16])
{
    if (!header || header->magic != MH_MAGIC) return false;
    const struct load_command *command = (const struct load_command *)(header + 1);
    for (uint32_t index = 0; index < header->ncmds; ++index) {
        if (command->cmd == LC_UUID) {
            const struct uuid_command *uuid = (const struct uuid_command *)command;
            return !memcmp(uuid->uuid, expected, sizeof(uuid->uuid));
        }
        command = (const struct load_command *)((const char *)command + command->cmdsize);
    }
    return false;
}

static bool background_bind(uintptr_t caller)
{

    static const uint8_t renderer_uuid[16] = {
        0x31, 0x7f, 0x2f, 0x84, 0xbd, 0x34, 0x3d, 0xe1,
        0xac, 0xa4, 0xf4, 0x2f, 0xeb, 0x61, 0x40, 0xd5
    };
    Dl_info image;
    return dl_address((const void *)caller, &image) && image.dli_fname &&
           !strcmp(image.dli_fname, RENDERER_PATH) &&
           caller - (uintptr_t)image.dli_fbase == BACKGROUND_BIND_RETURN &&
           has_uuid(image.dli_fbase, renderer_uuid);
}

static Surface create_aligned(size_t width, size_t height, size_t stride)
{

    int32_t dimensions[] = { (int32_t)width, (int32_t)height, 4, (int32_t)stride,
                             (int32_t)(stride * height) };
    const void *values[5];
    unsigned count = 0;
    while (count < 5) {
        values[count] = surface_api.number(NULL, 3, &dimensions[count]);
        if (!values[count]) break;
        ++count;
    }
    Surface aligned = NULL;
    if (count == 5) {
        const void *properties = CFDictionaryCreate(NULL, surface_api.keys, values, count,
                                                    surface_api.key_callbacks,
                                                    surface_api.value_callbacks);
        if (properties) {
            aligned = surface_api.create(properties);
            CFRelease(properties);
        }
    }
    while (count) CFRelease(values[--count]);
    return aligned;
}

static Surface copy_surface(Surface source)
{
    if (surface_api.lock(source, 1, NULL)) return NULL;
    size_t width = surface_api.width(source), height = surface_api.height(source);
    size_t stride = surface_api.stride(source), alloc = surface_api.allocation(source);
    const uint8_t *from = surface_api.base(source);

    const uint32_t *client = *(const uint32_t *const *)((const uint8_t *)source + 8);
    size_t offset = client[11];
    Surface aligned = NULL;
    if (from && (uintptr_t)from == (uintptr_t)client[2] + offset &&
        width && height && width <= stride / 4 && stride <= (32u << 20) / height &&
        offset <= alloc && (height - 1) * stride + width * 4 <= alloc - offset) {
        aligned = create_aligned(width, height, stride);
    }

    bool copied = false;
    if (aligned && !surface_api.lock(aligned, 0, NULL)) {
        uint8_t *to = surface_api.base(aligned);
        size_t to_stride = surface_api.stride(aligned), to_alloc = surface_api.allocation(aligned);
        size_t row_bytes = width * 4;
        copied = to && !((uintptr_t)to & 15) && to_stride >= row_bytes &&
                 to_alloc >= row_bytes && height - 1 <= (to_alloc - row_bytes) / to_stride;
        if (copied) {
            for (size_t row = 0; row < height; ++row)
                memcpy(to + row * to_stride, from + row * stride, row_bytes);
        }
        if (surface_api.unlock(aligned, 0, NULL)) copied = false;
    }
    if (surface_api.unlock(source, 1, NULL)) copied = false;
    if (copied) return aligned;
    if (aligned) CFRelease(aligned);
    return NULL;
}

static void *bind_background(void *device, void *selector, void *descriptor,
                             Surface surface, unsigned plane)
{
    uintptr_t caller = (uintptr_t)__builtin_return_address(0) & ~(uintptr_t)1;
    if (!surface || plane || !((uintptr_t)surface_api.base(surface) & 15) ||
        !background_bind(caller) || !access(DISABLE_FILE, F_OK) ||
        surface_api.planes(surface) || surface_api.format(surface) ||
        surface_api.element(surface) != 4 || property(descriptor, usage_selector) ||
        property(descriptor, format_selector) != MTLPixelFormatRGBA8Unorm)
        return original_bind(device, selector, descriptor, surface, plane);

    Surface aligned = copy_surface(surface);
    if (!aligned) return NULL;
    void *texture = original_bind(device, selector, descriptor, aligned, plane);
    CFRelease(aligned);
    return texture;
}

static bool load_surface_api(void)
{

    static const uint8_t iosurface_uuid[16] = {
        0x99, 0x25, 0xfb, 0xc4, 0xa0, 0x8d, 0x3a, 0x17,
        0xb7, 0x2a, 0xc8, 0x07, 0xcb, 0xbb, 0xa8, 0xba
    };
    dl_address = dlsym(RTLD_DEFAULT, "dladdr");
    if (!dl_address) return false;
    void *iosurface = dlopen("/System/Library/PrivateFrameworks/IOSurface.framework/IOSurface",
                             RTLD_NOW | RTLD_LOCAL);
    if (!iosurface) return false;
    const struct { void **function; const char *name; } symbols[] = {
        { (void **)&surface_api.create, "IOSurfaceCreate" },
        { (void **)&surface_api.base, "IOSurfaceGetBaseAddress" },
        { (void **)&surface_api.width, "IOSurfaceGetWidth" },
        { (void **)&surface_api.height, "IOSurfaceGetHeight" },
        { (void **)&surface_api.stride, "IOSurfaceGetBytesPerRow" },
        { (void **)&surface_api.element, "IOSurfaceGetBytesPerElement" },
        { (void **)&surface_api.planes, "IOSurfaceGetPlaneCount" },
        { (void **)&surface_api.allocation, "IOSurfaceGetAllocSize" },
        { (void **)&surface_api.format, "IOSurfaceGetPixelFormat" },
        { (void **)&surface_api.lock, "IOSurfaceLock" },
        { (void **)&surface_api.unlock, "IOSurfaceUnlock" },
    };
    for (unsigned index = 0; index < sizeof(symbols) / sizeof(symbols[0]); ++index) {
        *symbols[index].function = dlsym(iosurface, symbols[index].name);
        if (!*symbols[index].function) return false;
    }
    Dl_info image;
    uintptr_t base_function = (uintptr_t)surface_api.base & ~(uintptr_t)1;
    if (!dl_address((const void *)base_function, &image) ||
        !has_uuid(image.dli_fbase, iosurface_uuid)) return false;
    const char *const keys[] = { "kIOSurfaceWidth", "kIOSurfaceHeight",
                                 "kIOSurfaceBytesPerElement", "kIOSurfaceBytesPerRow",
                                 "kIOSurfaceAllocSize" };
    for (unsigned index = 0; index < sizeof(keys) / sizeof(keys[0]); ++index) {
        const void *const *key = dlsym(iosurface, keys[index]);
        if (!key || !*key) return false;
        surface_api.keys[index] = *key;
    }
    surface_api.number = dlsym(RTLD_DEFAULT, "CFNumberCreate");
    surface_api.key_callbacks = dlsym(RTLD_DEFAULT, "kCFTypeDictionaryKeyCallBacks");
    surface_api.value_callbacks = dlsym(RTLD_DEFAULT, "kCFTypeDictionaryValueCallBacks");
    return surface_api.number && surface_api.key_callbacks && surface_api.value_callbacks;
}

static void install_background_bind(void *context)
{
    (void)context;
    if (!load_surface_api()) return;
    void *metal = dlopen("/System/Library/Frameworks/Metal.framework/Metal", RTLD_NOW | RTLD_LOCAL);
    if (!metal) return;
    void *(*default_device)(void) = dlsym(metal, "MTLCreateSystemDefaultDevice");
    void *(*object_class)(void *) = dlsym(RTLD_DEFAULT, "object_getClass");
    void *(*selector_named)(const char *) = dlsym(RTLD_DEFAULT, "sel_registerName");
    void *(*instance_method)(void *, void *) = dlsym(RTLD_DEFAULT, "class_getInstanceMethod");
    BindTexture (*implementation)(void *) = dlsym(RTLD_DEFAULT, "method_getImplementation");
    const char *(*encoding)(void *) = dlsym(RTLD_DEFAULT, "method_getTypeEncoding");
    BindTexture (*replace)(void *, void *, BindTexture, const char *) =
        dlsym(RTLD_DEFAULT, "class_replaceMethod");
    property = dlsym(RTLD_DEFAULT, "objc_msgSend");
    if (!default_device || !object_class || !selector_named || !instance_method ||
        !implementation || !encoding || !replace || !property) return;

    void *device = default_device();
    if (!device) return;
    void *class = object_class(device);
    void *selector = selector_named("newTextureWithDescriptor:iosurface:plane:");
    void *method = instance_method(class, selector);
    if (!method) return;
    usage_selector = selector_named("usage");
    format_selector = selector_named("pixelFormat");
    original_bind = implementation(method);
    if (original_bind) replace(class, selector, bind_background, encoding(method));
}

__attribute__((constructor))
static void skeuse_iosurface_align_init(void)
{
    if (strcmp(getprogname(), "backboardd") || !access(DISABLE_FILE, F_OK)) return;
    dispatch_after_f(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(),
                     NULL, install_background_bind);
}

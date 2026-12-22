#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
typedef void *P;
typedef struct __attribute__((packed)) {
    uint32_t version;
    uint64_t size;
    P reserved[4];
    int (*copy)(P, P, P, P *);
    int (*set)(P, P, P);
} Base;
typedef struct {
    uint64_t version;
    Base *base;
    P stream;
} VT;
#define FN(T, name, params)                                                                        \
    T(*name) params = dlsym(RTLD_DEFAULT, #name);                                                  \
    if (!name) {                                                                                   \
        fprintf(stderr, "missing " #name "\n");                                                    \
        return 1;                                                                                  \
    }
static inline unsigned char sat(int a) { return a < 0 ? 0 : a > 255 ? 255 : a; }
typedef struct __attribute__((packed)) {
    unsigned version;
    int (*start)(P);
    int (*stop)(P);
} Stream;

static void set_torch(Base *base, P rear, float level) {
    if (!base || !rear)
        return;
    P (*cfnum)(P, int, P) = dlsym(RTLD_DEFAULT, "CFNumberCreate");
    void (*cfrel)(P) = dlsym(RTLD_DEFAULT, "CFRelease");
    P (*cfstr)(P, const char *, unsigned) = dlsym(RTLD_DEFAULT, "CFStringCreateWithCString");
    if (!cfnum || !cfrel)
        return;
    P *sym = dlsym(RTLD_DEFAULT, "kFigCaptureStreamProperty_TorchLevel");
    P key = (sym && *sym) ? *sym : (cfstr ? cfstr(0, "TorchLevel", 0x08000100) : 0);
    if (!key)
        return;
    P num = cfnum(0, 5, &level);
    if (num) {
        base->set(rear, key, num);
        cfrel(num);
    }
    if (!sym || !*sym)
        cfrel(key);
}

static int serve(P queue, int pipefd, P rear, Base *base) {
    FN(void, CFRelease, (P));
    FN(int, usleep, (unsigned));
    FN(P, CVPixelBufferGetIOSurface, (P));
    FN(P, IOSurfaceGetBaseAddress, (P));
    FN(long, IOSurfaceGetAllocSize, (P));
    FN(long, IOSurfaceGetWidth, (P));
    FN(long, IOSurfaceGetHeight, (P));
    FN(P, CMBufferQueueDequeueAndRetain, (P));
    FN(P, CMSampleBufferGetImageBuffer, (P));
    FN(long, CVPixelBufferGetWidth, (P));
    FN(long, CVPixelBufferGetHeight, (P));
    FN(unsigned, CVPixelBufferGetPixelFormatType, (P));
    FN(long, CVPixelBufferGetPlaneCount, (P));
    FN(int, CVPixelBufferLockBaseAddress, (P, unsigned long));
    FN(int, CVPixelBufferUnlockBaseAddress, (P, unsigned long));

    FN(long, write, (int, const void *, long));
    FN(long, read, (int, void *, long));
    FN(P, malloc, (long));
    FN(void, free, (P));
    unsigned char *out = malloc(1920 * 1440 * 4);
    uint32_t req[3] = {0};
    int served = 0;
    float torch = 0.0f;
    int last_luma = 128;
    P *autofocus = dlsym(RTLD_DEFAULT, "kFigCaptureStreamProperty_AutoFocusNow");
    P *yes = dlsym(RTLD_DEFAULT, "kCFBooleanTrue");
    while (out && read(0, req, 12) == 12) {
        if (req[0] == 0x534e4554) {
            torch = req[1] > 1000 ? 1.0f : (float)req[1] * 0.001f;
            if (rear)
                set_torch(base, rear, torch);
            if (write(pipefd, req, 12) != 12)
                break;
            continue;
        }
        if ((req[0] != 0x534e454c && req[0] != 0x534e454d &&
             req[0] != 0x534e4546 && req[0] != 0x534e4541) ||
            req[1] < 32 || req[1] > 1920 || req[2] < 32 || req[2] > 1440)
            break;
        if (req[0] == 0x534e454d && rear) {
            int error = autofocus && *autofocus && yes && *yes
                            ? base->set(rear, *autofocus, *yes) : -1;
            if (error)
                fprintf(stderr, "H9 autofocus unavailable (%d)\n", error);
        }
        int fire_flash = rear && (req[0] == 0x534e4546 || (req[0] == 0x534e4541 && last_luma < 65));
        if (fire_flash) {
            set_torch(base, rear, 1.0f);
            for (int d = 0; d < 7; d++) {
                usleep(20000);
                P stale = CMBufferQueueDequeueAndRetain(queue);
                if (stale)
                    CFRelease(stale);
            }
        }
        P sb = 0;
        for (int retry = 0; retry < 125 && !sb; retry++) {
            sb = CMBufferQueueDequeueAndRetain(queue);
            if (!sb)
                usleep(16000);
        }
        if (!sb) {
            if (fire_flash)
                set_torch(base, rear, torch);
            break;
        }
        for (int drain = 0; drain < 4; drain++) {
            P more = CMBufferQueueDequeueAndRetain(queue);
            if (!more)
                break;
            CFRelease(sb);
            sb = more;
        }
        if (fire_flash)
            set_torch(base, rear, torch);
        P pb = CMSampleBufferGetImageBuffer(sb);
        if (!pb || CVPixelBufferGetPlaneCount(pb) != 2 ||
            CVPixelBufferGetPixelFormatType(pb) != '420v' || CVPixelBufferLockBaseAddress(pb, 1)) {
            CFRelease(sb);
            break;
        }
        long w = CVPixelBufferGetWidth(pb), h = CVPixelBufferGetHeight(pb);

        P surface = CVPixelBufferGetIOSurface(pb);
        unsigned char *Y = surface ? IOSurfaceGetBaseAddress(surface) : 0;
        long size = surface ? IOSurfaceGetAllocSize(surface) : 0;
        long sy = w, suv = w;

        if (!Y || w != 1024 || h != 768 || IOSurfaceGetWidth(surface) != w ||
            IOSurfaceGetHeight(surface) != h || size < 64 + w * h * 3 / 2) {
            CVPixelBufferUnlockBaseAddress(pb, 1);
            CFRelease(sb);
            break;
        }
        Y += 64;
        last_luma = Y[(h / 2) * sy + (w / 2)];
        unsigned char *UV = Y + w * h;

        unsigned ow = req[1], oh = req[2];
        long cw = w, ch = h;
        if (w * oh > h * ow)
            cw = h * ow / oh;
        else
            ch = w * oh / ow;
        if (cw <= 0 || ch <= 0) {
            CVPixelBufferUnlockBaseAddress(pb, 1);
            CFRelease(sb);
            break;
        }

        for (unsigned y = 0; y < oh; y++) {
            unsigned fy = (h - ch) / 2 + y * ch / oh;
            unsigned char *l = Y + sy * fy, *c = UV + suv * (fy >> 1), *dst = out + 4 * ow * y;
            for (unsigned x = 0; x < ow; x++) {
                unsigned fx = (w - cw) / 2 + x * cw / ow;
                int a = 298 * ((int)l[fx] - 16) + 128;
                int u = c[fx & ~1u] - 128, v = c[fx | 1] - 128;
                *dst++ = sat((a + 516 * u) >> 8);
                *dst++ = sat((a - 100 * u - 208 * v) >> 8);
                *dst++ = sat((a + 409 * v) >> 8);
                *dst++ = 255;
            }
        }
        CVPixelBufferUnlockBaseAddress(pb, 1);
        CFRelease(sb);
        uint32_t header[3] = {req[0], ow, oh};
        long total = 4 * ow * oh;
        if (write(pipefd, header, 12) != 12)
            break;
        long sent = 0;
        while (sent < total) {
            long z = write(pipefd, out + sent, total - sent);
            if (z < 1)
                break;
            sent += z;
        }
        if (sent != total)
            break;
        served++;
    }

    if (rear && torch > 0.0f)
        set_torch(base, rear, 0.0f);
    free(out);
    return served ? 0 : 1;
}

static int capture(P device, long lens, int pipefd) {
    FN(VT *, CMBaseObjectGetVTable, (P));
    FN(P, CFArrayGetValueAtIndex, (P, long));
    FN(long, CFArrayGetCount, (P));
    FN(void, CFRelease, (P));
    FN(P, CFNumberCreate, (P, int, P));
    P *streams = dlsym(RTLD_DEFAULT, "kFigCaptureDeviceProperty_StreamArray");
    P *buffers = dlsym(RTLD_DEFAULT, "kFigCaptureStreamProperty_BufferQueue");
    P *format = dlsym(RTLD_DEFAULT, "kFigCaptureStreamProperty_FormatIndex");
    if (!streams || !*streams || !buffers || !*buffers || !format || !*format)
        return 2;
    VT *vt = CMBaseObjectGetVTable(device);
    P arr = 0, queue = 0;
    if (!vt || !vt->base || vt->base->version != 1 || vt->base->size != 232 || !vt->base->copy ||
        vt->base->copy(device, *streams, 0, &arr) || !arr)
        return 3;
    int rc = 4;
    if (lens >= CFArrayGetCount(arr))
        goto done;
    P st = CFArrayGetValueAtIndex(arr, lens);
    VT *v = CMBaseObjectGetVTable(st);
    if (!v || !v->base || !v->stream || !v->base->copy || !v->base->set)
        goto done;
    Stream *op = v->stream;
    if (op->version != 2 || !op->start || !op->stop || v->base->copy(st, *buffers, 0, &queue) ||
        !queue)
        goto done;
    int index = lens ? 5 : 3;
    P value = CFNumberCreate(0, 3, &index);
    if (!value)
        goto done;
    int mode = v->base->set(st, *format, value);
    CFRelease(value);
    if (!mode && !op->start(st)) {
        rc = serve(queue, pipefd, lens ? NULL : st, v->base);
        op->stop(st);
    }
done:
    if (queue)
        CFRelease(queue);
    CFRelease(arr);
    return rc;
}

static int torch_hold(P device, unsigned milli) {
    FN(VT *, CMBaseObjectGetVTable, (P));
    FN(P, CFArrayGetValueAtIndex, (P, long));
    FN(long, CFArrayGetCount, (P));
    FN(void, CFRelease, (P));
    FN(P, CFNumberCreate, (P, int, P));
    FN(P, CMBufferQueueDequeueAndRetain, (P));
    FN(int, poll, (P, unsigned, int));
    FN(long, read, (int, void *, long));
    P *streams = dlsym(RTLD_DEFAULT, "kFigCaptureDeviceProperty_StreamArray");
    P *buffers = dlsym(RTLD_DEFAULT, "kFigCaptureStreamProperty_BufferQueue");
    P *format = dlsym(RTLD_DEFAULT, "kFigCaptureStreamProperty_FormatIndex");
    if (!streams || !*streams || !buffers || !*buffers || !format || !*format)
        return 2;
    VT *vt = CMBaseObjectGetVTable(device);
    P arr = 0, q = 0;
    if (!vt || !vt->base || !vt->base->copy || vt->base->copy(device, *streams, 0, &arr) || !arr)
        return 3;
    int rc = 4;
    if (CFArrayGetCount(arr) > 0) {
        P st = CFArrayGetValueAtIndex(arr, 0);
        VT *v = CMBaseObjectGetVTable(st);
        Stream *op = v ? v->stream : 0;
        if (v && v->base && v->base->set && v->base->copy && op && op->start && op->stop) {
            if (v->base->copy(st, *buffers, 0, &q) || !q)
                goto done;
            int idx = 3;
            P val = CFNumberCreate(0, 3, &idx);
            if (!val)
                goto done;
            int mode = v->base->set(st, *format, val);
            CFRelease(val);
            if (mode || op->start(st))
                goto done;
            float lvl = milli > 1000 ? 1.0f : (float)milli * 0.001f;
            set_torch(v->base, st, lvl);
            rc = 0;
            char b;
            for (;;) {
                struct { int fd; short events, revents; } input = {0, 1, 0};
                int ready = poll(&input, 1, 33);
                long r = ready > 0 ? read(0, &b, 1) : 1;
                if (ready < 0 || r < 0) {
                    rc = 1;
                    break;
                }
                if (r == 0)
                    break;
                if (q) {
                    P sb = CMBufferQueueDequeueAndRetain(q);
                    if (sb)
                        CFRelease(sb);
                }
            }
            set_torch(v->base, st, 0.0f);
            op->stop(st);
        }
    }
done:
    if (q)
        CFRelease(q);
    CFRelease(arr);
    return rc;
}

int main(int argc, char **argv) {
    int is_torch = argc == 3 && argv[1][0] == 't' && !argv[1][1];
    if (!is_torch && (argc != 3 || !argv[1][0] || argv[1][1] || (*argv[1] != '0' && *argv[1] != '1')))
        return 2;
    FN(int, dup, (int));
    FN(int, dup2, (int, int));
    int pipefd = is_torch ? -1 : dup(1);
    if (!is_torch && (pipefd < 0 || dup2(2, 1) < 0))
        return 1;
    const char *p[] = {"/usr/lib/libMobileGestalt.dylib",
                       "/System/Library/Frameworks/CoreMedia.framework/CoreMedia",
                       "/System/Library/Frameworks/MediaToolbox.framework/MediaToolbox",
                       "/System/Library/MediaCapture/H9ISP.mediacapture", 0};
    for (int i = 0; p[i]; i++)
        if (!dlopen(p[i], RTLD_NOW | RTLD_GLOBAL)) {
            fprintf(stderr, "load failed %s\n", dlerror());
            return 1;
        }

    FN(int, H9ISPCaptureDeviceCreate, (P, P, P *));

    FN(void, CFRelease, (P));
    P dev = 0;
    if (H9ISPCaptureDeviceCreate(0, 0, &dev) || !dev)
        return 3;
    int rc;
    if (is_torch) {
        unsigned milli = 0;
        for (const char *q = argv[2]; *q >= '0' && *q <= '9'; q++)
            milli = milli * 10u + (unsigned)(*q - '0');
        rc = torch_hold(dev, milli);
    } else {
        rc = capture(dev, argv[1][0] - '0', pipefd);
    }
    CFRelease(dev);
    return rc;
}

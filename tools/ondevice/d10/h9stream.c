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

static int set_torch(Base *base, P rear, float level) {
    if (!base || !base->set || !rear)
        return -1;
    P (*cfnum)(P, int, P) = dlsym(RTLD_DEFAULT, "CFNumberCreate");
    void (*cfrel)(P) = dlsym(RTLD_DEFAULT, "CFRelease");
    P (*cfstr)(P, const char *, unsigned) = dlsym(RTLD_DEFAULT, "CFStringCreateWithCString");
    if (!cfnum || !cfrel)
        return -1;
    P *sym = dlsym(RTLD_DEFAULT, "kFigCaptureStreamProperty_TorchLevel");
    P key = (sym && *sym) ? *sym : (cfstr ? cfstr(0, "TorchLevel", 0x08000100) : 0);
    if (!key)
        return -1;
    P num = cfnum(0, 5, &level);
    int error = -1;
    if (num) {
        error = base->set(rear, key, num);
        cfrel(num);
    }
    if (!sym || !*sym)
        cfrel(key);
    if (error)
        fprintf(stderr, "H9 torch failed (%d)\n", error);
    return error;
}

static int read_request(long (*read)(int, void *, long), uint32_t req[3]) {
    unsigned char *p = (unsigned char *)req;
    long left = 3 * sizeof(*req);
    while (left) {
        long n = read(0, p, left);
        if (n <= 0)
            return 0;
        p += n;
        left -= n;
    }
    return 1;
}
static int write_data(long (*write)(int, const void *, long), int fd, const void *data, long left) {
    const unsigned char *p = data;
    while (left) {
        long n = write(fd, p, left);
        if (n <= 0)
            return 0;
        p += n;
        left -= n;
    }
    return 1;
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
    /* SNEL preview, SNEM focus, SNEF flash, SNEA auto-flash, SNET torch. */
    uint32_t req[3] = {0};
    int served = 0, failed = 0;
    float torch = 0.0f;
    int last_luma = 128;
    P *autofocus = dlsym(RTLD_DEFAULT, "kFigCaptureStreamProperty_AutoFocusNow");
    P *yes = dlsym(RTLD_DEFAULT, "kCFBooleanTrue");
    while (out && read_request(read, req)) {
        if (req[0] == 0x534e4554) {
            torch = req[1] > 1000 ? 1.0f : (float)req[1] * 0.001f;
            if (rear && set_torch(base, rear, torch)) {
                failed = 1;
                break;
            }
            if (!write_data(write, pipefd, req, sizeof req))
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
            if (set_torch(base, rear, 1.0f)) {
                failed = 1;
                break;
            }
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
            if (fire_flash && set_torch(base, rear, torch))
                failed = 1;
            break;
        }
        for (int drain = 0; drain < 4; drain++) {
            P more = CMBufferQueueDequeueAndRetain(queue);
            if (!more)
                break;
            CFRelease(sb);
            sb = more;
        }
        if (fire_flash && set_torch(base, rear, torch)) {
            CFRelease(sb);
            failed = 1;
            break;
        }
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
        if (!write_data(write, pipefd, header, sizeof header) ||
            !write_data(write, pipefd, out, 4 * ow * oh))
            break;
        served++;
    }

    if (rear && (torch > 0.0f || failed) && set_torch(base, rear, 0.0f))
        failed = 1;
    free(out);
    return failed || !served;
}

static int serve_torch(P queue, P rear, Base *base, unsigned milli) {
    FN(void, CFRelease, (P));
    FN(P, CMBufferQueueDequeueAndRetain, (P));
    FN(int, poll, (P, unsigned, int));
    FN(long, read, (int, void *, long));
    float level = milli > 1000 ? 1.0f : (float)milli * 0.001f;
    int rc = set_torch(base, rear, level) ? 1 : 0;
    while (!rc) {
        struct { int fd; short events, revents; } input = {0, 1, 0};
        int ready = poll(&input, 1, 33);
        char byte;
        long n = ready > 0 ? read(0, &byte, 1) : 1;
        if (ready < 0 || n < 0) {
            rc = 1;
            break;
        }
        if (!n)
            break;
        P sb = CMBufferQueueDequeueAndRetain(queue);
        if (sb)
            CFRelease(sb);
    }
    if (set_torch(base, rear, 0.0f))
        rc = 1;
    return rc;
}

static int capture(P device, long lens, int pipefd, unsigned milli) {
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
    if (lens < 0 || lens >= CFArrayGetCount(arr))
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
        rc = pipefd < 0 ? serve_torch(queue, st, v->base, milli)
                        : serve(queue, pipefd, lens ? NULL : st, v->base);
        op->stop(st);
    }
done:
    if (queue)
        CFRelease(queue);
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
        rc = capture(dev, 0, -1, milli);
    } else {
        rc = capture(dev, argv[1][0] - '0', pipefd, 0);
    }
    CFRelease(dev);
    return rc;
}

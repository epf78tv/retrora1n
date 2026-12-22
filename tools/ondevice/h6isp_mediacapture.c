#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdarg.h>

extern void    *malloc(size_t size);
extern void    *calloc(size_t count, size_t size);
extern void     free(void *ptr);
extern void    *memcpy(void *dst, const void *src, size_t n);
extern void    *memset(void *s, int c, size_t n);
extern int      snprintf(char *str, size_t size, const char *fmt, ...);
extern int      vsnprintf(char *str, size_t size, const char *fmt, va_list ap);
extern int      open(const char *path, int oflag, ...);
extern long     read(int fd, void *buf, size_t nbyte);
extern long     write(int fd, const void *buf, size_t nbyte);
extern int64_t  lseek(int fd, int64_t offset, int whence);
extern int      close(int fd);
extern int      usleep(unsigned int usec);
extern void    *dlopen(const char *path, int mode);
extern void    *dlsym(void *handle, const char *symbol);
extern char    *dlerror(void);
extern uint32_t mach_task_self_;
extern uint64_t mach_absolute_time(void);

typedef struct { long __sig; char __opaque[40]; } pthread_mutex_t;
typedef void *pthread_t;
extern int pthread_mutex_init(pthread_mutex_t *m, const void *attr);
extern int pthread_mutex_lock(pthread_mutex_t *m);
extern int pthread_mutex_unlock(pthread_mutex_t *m);
extern int pthread_mutex_destroy(pthread_mutex_t *m);
extern int pthread_create(pthread_t *t, const void *attr, void *(*fn)(void *), void *arg);
extern int pthread_join(pthread_t t, void **ret);

#define O_RDONLY     0x0000
#define O_WRONLY     0x0001
#define O_APPEND     0x0008
#define O_CREAT      0x0200
#define SEEK_SET     0
#define SEEK_END     2
#define RTLD_NOW     2
#define RTLD_GLOBAL  8
#define RTLD_DEFAULT ((void *)(intptr_t)-2)

typedef int32_t     OSStatus;
typedef int32_t     kern_return_t;
typedef uint32_t    mach_port_t;
typedef uint32_t    io_object_t;
typedef uint32_t    io_service_t;
typedef uint32_t    io_connect_t;
typedef void       *IONotificationPortRef;

typedef const void *CFTypeRef;
typedef const void *CFAllocatorRef;
typedef const void *CFStringRef;
typedef const void *CFNumberRef;
typedef const void *CFBooleanRef;
typedef const void *CFArrayRef;
typedef void       *CFMutableArrayRef;
typedef const void *CFDictionaryRef;
typedef void       *CFMutableDictionaryRef;
typedef void       *CFRunLoopRef;
typedef void       *CFRunLoopSourceRef;
typedef int32_t     CFIndex;
typedef double      CFTimeInterval;
typedef uint32_t    CFTypeID;

typedef void       *IOSurfaceRef;
typedef void       *CVPixelBufferRef;
typedef void       *CVBufferRef;

typedef void       *CMBaseObjectRef;
typedef void       *FigCaptureDeviceRef;
typedef void       *FigCaptureStreamRef;
typedef void       *CMClockRef;
typedef void       *CMBufferQueueRef;
typedef void       *CMVideoFormatDescriptionRef;
typedef void       *CMSampleBufferRef;
typedef void       *CMNotificationCenterRef;
typedef uint32_t    CMBaseClassID;

typedef struct {
    int64_t  value;
    int32_t  timescale;
    uint32_t flags;
    int64_t  epoch;
} CMTime;

typedef struct {
    CMTime duration;
    CMTime presentationTimeStamp;
    CMTime decodeTimeStamp;
} CMSampleTimingInfo;

typedef struct {
    uint32_t version;
    size_t   derivedStorageSize;
    OSStatus (*init)(CMBaseObjectRef);
    void     (*finalize)(CMBaseObjectRef);
    OSStatus (*invalidate)(CMBaseObjectRef);
    CFStringRef (*copyFormattingDescription)(CMBaseObjectRef, CFDictionaryRef);
    OSStatus (*copyProperty)(CMBaseObjectRef, CFStringRef, CFAllocatorRef, void *);
    OSStatus (*setProperty)(CMBaseObjectRef, CFStringRef, CFTypeRef);
    void     *reserved;
} CMBaseClass;

typedef struct {
    uint32_t version;
    const CMBaseClass *baseClass;
    const void *derivedClass;
} CMBaseVTable;

typedef struct {
    uint32_t version;
    OSStatus (*Start)(FigCaptureStreamRef stream);
    OSStatus (*Stop)(FigCaptureStreamRef stream);
    void     *reserved;
} FigCaptureStreamVTable;

#define kCFStringEncodingUTF8           0x08000100u
#define kCFNumberSInt32Type             3
#define kCFNumberFloat32Type            5
#define kCFNumberFloat64Type            6
#define kCMAttachmentMode_ShouldPropagate 1u
#define kCVAttachmentMode_ShouldPropagate 1u

#define kFigBaseObjectError_PropertyNotFound  (-12784)
#define kFigBaseObjectError_InvalidParameter  (-12780)
#define kFigBaseObjectError_AllocationFailed  (-12786)

#define H6_NUM_STREAMS  2
#define H6_NUM_SLOTS    8
#define H6_ASSET_DIR    "/System/Library/MediaCapture/H6ISP"
#define H6_LOG_PATH     "/var/log/skeuse_h6isp.log"
#define PIXFMT_420V     0x34323076u
#define PIXFMT_420F     0x34323066u
#define MODULE_PARAMS_SIZE 0x364u

static pthread_mutex_t g_log_mu;
static int g_log_mu_init = 0;
static int g_log_fd = -1;

static void h6log_init(void) {
    if (!g_log_mu_init) {
        pthread_mutex_init(&g_log_mu, NULL);
        g_log_mu_init = 1;
    }
}

static void h6log(const char *fmt, ...) {
#ifdef SKEUSE_D10

    (void)fmt;
    return;
#endif
    char buf[768];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;
    if ((size_t)n >= sizeof(buf)) n = (int)(sizeof(buf) - 1);

    if (g_log_mu_init) pthread_mutex_lock(&g_log_mu);
    if (g_log_fd < 0) {
        g_log_fd = open(H6_LOG_PATH, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (g_log_fd < 0) {
            g_log_fd = open("/private/var/tmp/skeuse_h6isp.log", O_WRONLY | O_CREAT | O_APPEND, 0644);
        }
    }
    if (g_log_fd >= 0) {
        (void)write(g_log_fd, buf, (size_t)n);
    }
    if (g_log_mu_init) pthread_mutex_unlock(&g_log_mu);
}

static CFTypeRef    (*p_CFRetain)(CFTypeRef);
static void         (*p_CFRelease)(CFTypeRef);
static CFIndex      (*p_CFGetRetainCount)(CFTypeRef);
static bool         (*p_CFEqual)(CFTypeRef, CFTypeRef);
static CFTypeID     (*p_CFGetTypeID)(CFTypeRef);
static CFTypeID     (*p_CFNumberGetTypeID)(void);
static CFTypeID     (*p_CFBooleanGetTypeID)(void);
static CFTypeID     (*p_CFDictionaryGetTypeID)(void);
static CFTypeID     (*p_CFStringGetTypeID)(void);
static bool         (*p_CFBooleanGetValue)(CFBooleanRef);
static CFStringRef  (*p_CFStringCreateWithCString)(CFAllocatorRef, const char *, uint32_t);
static bool         (*p_CFStringGetCString)(CFStringRef, char *, CFIndex, uint32_t);
static CFNumberRef  (*p_CFNumberCreate)(CFAllocatorRef, int32_t, const void *);
static bool         (*p_CFNumberGetValue)(CFNumberRef, int32_t, void *);
static CFMutableDictionaryRef (*p_CFDictionaryCreateMutable)(CFAllocatorRef, CFIndex, const void *, const void *);
static void         (*p_CFDictionarySetValue)(CFMutableDictionaryRef, const void *, const void *);
static const void  *(*p_CFDictionaryGetValue)(CFDictionaryRef, const void *);
static CFMutableArrayRef (*p_CFArrayCreateMutable)(CFAllocatorRef, CFIndex, const void *);
static void         (*p_CFArrayAppendValue)(CFMutableArrayRef, const void *);
static CFRunLoopRef (*p_CFRunLoopGetCurrent)(void);
static void         (*p_CFRunLoopAddSource)(CFRunLoopRef, CFRunLoopSourceRef, CFStringRef);
static int32_t      (*p_CFRunLoopRunInMode)(CFStringRef, CFTimeInterval, bool);
static void         (*p_CFRunLoopStop)(CFRunLoopRef);
static const void  *p_kCFTypeDictionaryKeyCallBacks;
static const void  *p_kCFTypeDictionaryValueCallBacks;
static const void  *p_kCFTypeArrayCallBacks;
static CFStringRef *p_kCFRunLoopDefaultMode;
static CFBooleanRef *p_kCFBooleanTrue;
static CFBooleanRef *p_kCFBooleanFalse;

static mach_port_t  *p_kIOMasterPortDefault;
static void        *(*p_IOServiceMatching)(const char *);
static io_service_t (*p_IOServiceGetMatchingService)(mach_port_t, void *);
static kern_return_t (*p_IOServiceOpen)(io_service_t, mach_port_t, uint32_t, io_connect_t *);
static kern_return_t (*p_IOServiceClose)(io_connect_t);
static kern_return_t (*p_IOObjectRelease)(io_object_t);
static kern_return_t (*p_IOConnectCallScalarMethod)(io_connect_t, uint32_t, const uint64_t *, uint32_t, uint64_t *, uint32_t *);
static kern_return_t (*p_IOConnectCallMethod)(io_connect_t, uint32_t, const uint64_t *, uint32_t, const void *, size_t, uint64_t *, uint32_t *, void *, size_t *);
static kern_return_t (*p_IOConnectCallAsyncMethod)(io_connect_t, uint32_t, mach_port_t, uint64_t *, uint32_t, const uint64_t *, uint32_t, const void *, size_t, uint64_t *, uint32_t *, void *, size_t *);
static IONotificationPortRef (*p_IONotificationPortCreate)(mach_port_t);
static mach_port_t  (*p_IONotificationPortGetMachPort)(IONotificationPortRef);
static CFRunLoopSourceRef (*p_IONotificationPortGetRunLoopSource)(IONotificationPortRef);
static void         (*p_IONotificationPortDestroy)(IONotificationPortRef);

static uint32_t     (*p_IOSurfaceGetID)(IOSurfaceRef);
static bool         (*p_IOSurfaceIsInUse)(IOSurfaceRef);
static kern_return_t (*p_IOSurfaceLock)(IOSurfaceRef, uint32_t, uint32_t *);
static kern_return_t (*p_IOSurfaceUnlock)(IOSurfaceRef, uint32_t, uint32_t *);
static void        *(*p_IOSurfaceGetBaseAddress)(IOSurfaceRef);
static void        *(*p_IOSurfaceGetBaseAddressOfPlane)(IOSurfaceRef, size_t);
static size_t       (*p_IOSurfaceGetBytesPerRow)(IOSurfaceRef);
static size_t       (*p_IOSurfaceGetBytesPerRowOfPlane)(IOSurfaceRef, size_t);
static size_t       (*p_IOSurfaceGetWidthOfPlane)(IOSurfaceRef, size_t);
static size_t       (*p_IOSurfaceGetHeightOfPlane)(IOSurfaceRef, size_t);

static OSStatus     (*p_CVPixelBufferCreate)(CFAllocatorRef, size_t, size_t, uint32_t, CFDictionaryRef, CVPixelBufferRef *);
static IOSurfaceRef (*p_CVPixelBufferGetIOSurface)(CVPixelBufferRef);
static void         (*p_CVBufferSetAttachment)(CVBufferRef, CFStringRef, CFTypeRef, uint32_t);
static CFStringRef *p_kCVPixelBufferWidthKey;
static CFStringRef *p_kCVPixelBufferHeightKey;
static CFStringRef *p_kCVPixelBufferPixelFormatTypeKey;
static CFStringRef *p_kCVPixelBufferBytesPerRowAlignmentKey;
static CFStringRef *p_kCVPixelBufferIOSurfacePropertiesKey;
static CFStringRef *p_kCVImageBufferYCbCrMatrixKey;
static CFStringRef *p_kCVImageBufferYCbCrMatrix_ITU_R_601_4;
static CFStringRef *p_kCVImageBufferYCbCrMatrix_ITU_R_709_2;
static CFStringRef *p_kCVImageBufferColorPrimariesKey;
static CFStringRef *p_kCVImageBufferColorPrimaries_ITU_R_709_2;
static CFStringRef *p_kCVImageBufferTransferFunctionKey;
static CFStringRef *p_kCVImageBufferTransferFunction_ITU_R_709_2;

static OSStatus     (*p_CMDerivedObjectCreate)(CFAllocatorRef, const CMBaseVTable *, CMBaseClassID, CMBaseObjectRef *);
static void        *(*p_CMBaseObjectGetDerivedStorage)(CMBaseObjectRef);
static CMBaseClassID (*p_FigCaptureDeviceGetClassID)(void);
static CMBaseClassID (*p_FigCaptureStreamGetClassID)(void);
static CMNotificationCenterRef (*p_FigCaptureDeviceGetNotificationCenter)(void);
static OSStatus     (*p_CMNotificationCenterPostNotification)(CMNotificationCenterRef, CFStringRef, const void *, CFTypeRef);
static CMClockRef   (*p_CMClockGetHostTimeClock)(void);
static OSStatus     (*p_CMBufferQueueCreate)(CFAllocatorRef, CFIndex, const void *, CMBufferQueueRef *);
static const void  *(*p_CMBufferQueueGetCallbacksForUnsortedSampleBuffers)(void);
static OSStatus     (*p_CMBufferQueueEnqueue)(CMBufferQueueRef, CFTypeRef);
static CFIndex      (*p_CMBufferQueueGetBufferCount)(CMBufferQueueRef);
static OSStatus     (*p_CMBufferQueueReset)(CMBufferQueueRef);
static OSStatus     (*p_CMVideoFormatDescriptionCreate)(CFAllocatorRef, uint32_t, int32_t, int32_t, CFDictionaryRef, CMVideoFormatDescriptionRef *);
static OSStatus     (*p_CMVideoFormatDescriptionCreateForImageBuffer)(CFAllocatorRef, CVPixelBufferRef, CMVideoFormatDescriptionRef *);
static OSStatus     (*p_CMSampleBufferCreateForImageBuffer)(CFAllocatorRef, CVPixelBufferRef, bool, void *, void *, CMVideoFormatDescriptionRef, const CMSampleTimingInfo *, CMSampleBufferRef *);
static void         (*p_CMSetAttachment)(CFTypeRef, CFStringRef, CFTypeRef, uint32_t);
static int64_t      (*p_FigHostTimeToNanoseconds)(uint64_t);
static CMTime       (*p_CMTimeMake)(int64_t, int32_t);
static const CMTime *p_kCMTimeInvalid;

static CFStringRef *p_kFigCaptureDeviceProperty_StreamArray;
static CFStringRef *p_kFigCaptureDeviceProperty_Clock;
static CFStringRef *p_kFigCaptureDeviceProperty_FirmwareVersion;
static CFStringRef *p_kFigCaptureProperty_SupportedPropertiesDictionary;

static CFStringRef *p_kFigCaptureStreamProperty_PortType;
static CFStringRef *p_kFigCaptureStreamProperty_SupportedFormatsArray;
static CFStringRef *p_kFigCaptureStreamProperty_FormatIndex;
static CFStringRef *p_kFigCaptureStreamProperty_FormatDescription;
static CFStringRef *p_kFigCaptureStreamProperty_AlternateOutputSize;
static CFStringRef *p_kFigCaptureStreamProperty_AlternateOutputSizeLimits;
static CFStringRef *p_kFigCaptureStreamProperty_BufferQueue;
static CFStringRef *p_kFigCaptureStreamProperty_StillImageBufferQueue;
static CFStringRef *p_kFigCaptureStreamProperty_StillImageCaptureNow;
static CFStringRef *p_kFigCaptureStreamProperty_ModuleInfo;
static CFStringRef *p_kFigCaptureStreamProperty_ColorRange;
static CFStringRef *p_kFigCaptureStreamProperty_MinimumFrameRate;
static CFStringRef *p_kFigCaptureStreamProperty_MaximumFrameRate;
static CFStringRef *p_kFigCaptureStreamProperty_AEEnabled;
static CFStringRef *p_kFigCaptureStreamProperty_AWBEnabled;
static CFStringRef *p_kFigCaptureStreamProperty_AutoFocusNow;
static CFStringRef *p_kFigCaptureStreamProperty_LockAENow;
static CFStringRef *p_kFigCaptureStreamProperty_UnlockAENow;
static CFStringRef *p_kFigCaptureStreamProperty_LockAWBNow;
static CFStringRef *p_kFigCaptureStreamProperty_UnlockAWBNow;
static CFStringRef *p_kFigCaptureStreamProperty_TorchLevel;
static CFStringRef *p_kFigCaptureStreamProperty_FlashMode;

static CFStringRef *p_kFigCapturePortType_Camera;
static CFStringRef *p_kFigCapturePortType_FrontFacingCamera;

static CFStringRef *p_kFigSupportedFormat_FormatDescription;
static CFStringRef *p_kFigSupportedFormat_VideoMinFrameRate;
static CFStringRef *p_kFigSupportedFormat_VideoMaxFrameRate;
static CFStringRef *p_kFigSupportedFormat_VideoIsBinned;
static CFStringRef *p_kFigSupportedFormat_VideoScaleFactor;

static CFStringRef *p_kFigCaptureStreamNotification_StreamStarted;
static CFStringRef *p_kFigCaptureStreamNotification_StreamStopped;
static CFStringRef *p_kFigCaptureStreamNotification_AFOperationCompleted;

static CFStringRef *p_kFigCapturePropertyValue_ColorRangeFull;
static CFStringRef *p_kFigCapturePropertyValue_ColorRangeSDVideo;
static CFStringRef *p_kFigCapturePropertyValue_SensorID;
static CFStringRef *p_kFigCapturePropertyValue_ModuleIntegratorInfo;

static CFStringRef *p_kFigCaptureStreamPropertyValue_OutputWidth;
static CFStringRef *p_kFigCaptureStreamPropertyValue_OutputHeight;
static CFStringRef *p_kFigCaptureStreamPropertyValue_OutputWidthMinimum;
static CFStringRef *p_kFigCaptureStreamPropertyValue_OutputWidthMaximum;
static CFStringRef *p_kFigCaptureStreamPropertyValue_OutputHeightMinimum;
static CFStringRef *p_kFigCaptureStreamPropertyValue_OutputHeightMaximum;
static CFStringRef *p_kFigCaptureStreamPropertyValue_FirmwareName;
static CFStringRef *p_kFigCaptureStreamPropertyValue_MetadataVersion;

static CFStringRef *p_kFigCapturePropertyReadWriteStatusKey;
static CFStringRef *p_kFigCapturePropertyReadWriteStatus_ReadOnly;
static CFStringRef *p_kFigCapturePropertyReadWriteStatus_ReadWrite;
static CFStringRef *p_kFigCapturePropertyReadWriteStatus_WriteOnly;
static CFStringRef *p_kFigCapturePropertyTypeKey;
static CFStringRef *p_kFigCapturePropertyType_Collection;
static CFStringRef *p_kFigCapturePropertyType_Clock;
static CFStringRef *p_kFigCapturePropertyType_BufferQueue;
static CFStringRef *p_kFigCapturePropertyType_FormatDescription;
static CFStringRef *p_kFigCapturePropertyType_Number;
static CFStringRef *p_kFigCapturePropertyType_Boolean;
static CFStringRef *p_kFigCapturePropertyType_String;

static CFStringRef *p_kFigCaptureSampleBufferAttachmentKey_MetadataDictionary;
static CFStringRef *p_kFigCaptureStreamMetadata_SensorID;
static CFStringRef *p_kFigCaptureStreamMetadata_AEStable;
static CFStringRef *p_kFigCaptureStreamMetadata_AWBStable;
static CFStringRef *p_kFigCaptureStreamMetadata_AFStable;
static CFStringRef *p_kFigCaptureStreamMetadata_AFStatus;
static CFStringRef *p_kFigCaptureStreamMetadata_CurrentFocusPosition;
static CFStringRef *p_kFigCaptureStreamMetadata_FullyExposed;
static CFStringRef *p_kFigCaptureStreamMetadata_ExposureTime;
static CFStringRef *p_kFigCaptureStreamMetadata_ISOSpeedRating;
static CFStringRef *p_kFigCaptureStreamMetadata_Fnumber;
static CFStringRef *p_kFigCaptureStreamMetadata_FocalLength;

static int g_symbols_resolved = 0;

static void *sym_lookup(void *fallback_handle, const char *name) {
    void *p = dlsym(RTLD_DEFAULT, name);
    if (!p && fallback_handle) p = dlsym(fallback_handle, name);
    return p;
}

#define REQ_SYM(h, name) do { \
    p_##name = sym_lookup((h), #name); \
    if (!p_##name) { h6log("[h6isp] FAIL: required symbol %s not found\n", #name); return -1; } \
} while (0)

#define OPT_SYM(h, name) do { \
    p_##name = sym_lookup((h), #name); \
    if (!p_##name) { h6log("[h6isp] WARN: optional symbol %s not found\n", #name); } \
} while (0)

static int resolve_all_symbols(void) {
    if (g_symbols_resolved) return 0;

    void *hCF  = dlopen("/System/Library/Frameworks/CoreFoundation.framework/CoreFoundation", RTLD_NOW | RTLD_GLOBAL);
    void *hIO  = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW | RTLD_GLOBAL);
    void *hIS  = dlopen("/System/Library/PrivateFrameworks/IOSurface.framework/IOSurface", RTLD_NOW | RTLD_GLOBAL);
    void *hCM  = dlopen("/System/Library/Frameworks/CoreMedia.framework/CoreMedia", RTLD_NOW | RTLD_GLOBAL);
    void *hCV  = dlopen("/System/Library/Frameworks/CoreVideo.framework/CoreVideo", RTLD_NOW | RTLD_GLOBAL);
    void *hMT  = dlopen("/System/Library/Frameworks/MediaToolbox.framework/MediaToolbox", RTLD_NOW | RTLD_GLOBAL);
    void *hCel = dlopen("/System/Library/PrivateFrameworks/Celestial.framework/Celestial", RTLD_NOW | RTLD_GLOBAL);

    h6log("[h6isp] resolve_all_symbols: hCF=%p hIO=%p hIS=%p hCM=%p hCV=%p hMT=%p hCel=%p\n",
          hCF, hIO, hIS, hCM, hCV, hMT, hCel);

    REQ_SYM(hCF, CFRetain);
    REQ_SYM(hCF, CFRelease);
    REQ_SYM(hCF, CFGetRetainCount);
    REQ_SYM(hCF, CFEqual);
    REQ_SYM(hCF, CFGetTypeID);
    REQ_SYM(hCF, CFNumberGetTypeID);
    REQ_SYM(hCF, CFBooleanGetTypeID);
    REQ_SYM(hCF, CFDictionaryGetTypeID);
    REQ_SYM(hCF, CFStringGetTypeID);
    REQ_SYM(hCF, CFBooleanGetValue);
    REQ_SYM(hCF, CFStringCreateWithCString);
    REQ_SYM(hCF, CFStringGetCString);
    REQ_SYM(hCF, CFNumberCreate);
    REQ_SYM(hCF, CFNumberGetValue);
    REQ_SYM(hCF, CFDictionaryCreateMutable);
    REQ_SYM(hCF, CFDictionarySetValue);
    REQ_SYM(hCF, CFDictionaryGetValue);
    REQ_SYM(hCF, CFArrayCreateMutable);
    REQ_SYM(hCF, CFArrayAppendValue);
    REQ_SYM(hCF, CFRunLoopGetCurrent);
    REQ_SYM(hCF, CFRunLoopAddSource);
    REQ_SYM(hCF, CFRunLoopRunInMode);
    REQ_SYM(hCF, CFRunLoopStop);
    REQ_SYM(hCF, kCFTypeDictionaryKeyCallBacks);
    REQ_SYM(hCF, kCFTypeDictionaryValueCallBacks);
    REQ_SYM(hCF, kCFTypeArrayCallBacks);
    REQ_SYM(hCF, kCFRunLoopDefaultMode);
    REQ_SYM(hCF, kCFBooleanTrue);
    REQ_SYM(hCF, kCFBooleanFalse);

    REQ_SYM(hIO, kIOMasterPortDefault);
    REQ_SYM(hIO, IOServiceMatching);
    REQ_SYM(hIO, IOServiceGetMatchingService);
    REQ_SYM(hIO, IOServiceOpen);
    REQ_SYM(hIO, IOServiceClose);
    REQ_SYM(hIO, IOObjectRelease);
    REQ_SYM(hIO, IOConnectCallScalarMethod);
    REQ_SYM(hIO, IOConnectCallMethod);
    REQ_SYM(hIO, IOConnectCallAsyncMethod);
    REQ_SYM(hIO, IONotificationPortCreate);
    REQ_SYM(hIO, IONotificationPortGetMachPort);
    REQ_SYM(hIO, IONotificationPortGetRunLoopSource);
    REQ_SYM(hIO, IONotificationPortDestroy);

    REQ_SYM(hIS, IOSurfaceGetID);
    REQ_SYM(hIS, IOSurfaceIsInUse);
    REQ_SYM(hIS, IOSurfaceLock);
    REQ_SYM(hIS, IOSurfaceUnlock);
    REQ_SYM(hIS, IOSurfaceGetBaseAddress);
    REQ_SYM(hIS, IOSurfaceGetBaseAddressOfPlane);
    REQ_SYM(hIS, IOSurfaceGetBytesPerRow);
    REQ_SYM(hIS, IOSurfaceGetBytesPerRowOfPlane);
    REQ_SYM(hIS, IOSurfaceGetWidthOfPlane);
    REQ_SYM(hIS, IOSurfaceGetHeightOfPlane);

    REQ_SYM(hCV, CVPixelBufferCreate);
    REQ_SYM(hCV, CVPixelBufferGetIOSurface);
    REQ_SYM(hCV, CVBufferSetAttachment);
    REQ_SYM(hCV, kCVPixelBufferWidthKey);
    REQ_SYM(hCV, kCVPixelBufferHeightKey);
    REQ_SYM(hCV, kCVPixelBufferPixelFormatTypeKey);
    REQ_SYM(hCV, kCVPixelBufferBytesPerRowAlignmentKey);
    REQ_SYM(hCV, kCVPixelBufferIOSurfacePropertiesKey);
    OPT_SYM(hCV, kCVImageBufferYCbCrMatrixKey);
    OPT_SYM(hCV, kCVImageBufferYCbCrMatrix_ITU_R_601_4);
    OPT_SYM(hCV, kCVImageBufferYCbCrMatrix_ITU_R_709_2);
    OPT_SYM(hCV, kCVImageBufferColorPrimariesKey);
    OPT_SYM(hCV, kCVImageBufferColorPrimaries_ITU_R_709_2);
    OPT_SYM(hCV, kCVImageBufferTransferFunctionKey);
    OPT_SYM(hCV, kCVImageBufferTransferFunction_ITU_R_709_2);

    REQ_SYM(hCM, CMDerivedObjectCreate);
    REQ_SYM(hCM, CMBaseObjectGetDerivedStorage);
    REQ_SYM(hMT, FigCaptureDeviceGetClassID);
    REQ_SYM(hMT, FigCaptureStreamGetClassID);
    REQ_SYM(hMT, FigCaptureDeviceGetNotificationCenter);
    REQ_SYM(hCM, CMNotificationCenterPostNotification);
    REQ_SYM(hCM, CMClockGetHostTimeClock);
    REQ_SYM(hCM, CMBufferQueueCreate);
    REQ_SYM(hCM, CMBufferQueueGetCallbacksForUnsortedSampleBuffers);
    REQ_SYM(hCM, CMBufferQueueEnqueue);
    REQ_SYM(hCM, CMBufferQueueGetBufferCount);
    REQ_SYM(hCM, CMBufferQueueReset);
    REQ_SYM(hCM, CMVideoFormatDescriptionCreate);
    REQ_SYM(hCM, CMVideoFormatDescriptionCreateForImageBuffer);
    REQ_SYM(hCM, CMSampleBufferCreateForImageBuffer);
    REQ_SYM(hCM, CMSetAttachment);
    REQ_SYM(hCM, FigHostTimeToNanoseconds);
    REQ_SYM(hCM, CMTimeMake);
    REQ_SYM(hCM, kCMTimeInvalid);

    REQ_SYM(hMT, kFigCaptureDeviceProperty_StreamArray);
    REQ_SYM(hMT, kFigCaptureDeviceProperty_Clock);
    OPT_SYM(hMT, kFigCaptureDeviceProperty_FirmwareVersion);
    OPT_SYM(hMT, kFigCaptureProperty_SupportedPropertiesDictionary);

    REQ_SYM(hMT, kFigCaptureStreamProperty_PortType);
    REQ_SYM(hMT, kFigCaptureStreamProperty_SupportedFormatsArray);
    REQ_SYM(hMT, kFigCaptureStreamProperty_FormatIndex);
    REQ_SYM(hMT, kFigCaptureStreamProperty_FormatDescription);
    OPT_SYM(hMT, kFigCaptureStreamProperty_AlternateOutputSize);
    OPT_SYM(hMT, kFigCaptureStreamProperty_AlternateOutputSizeLimits);
    REQ_SYM(hMT, kFigCaptureStreamProperty_BufferQueue);
    REQ_SYM(hMT, kFigCaptureStreamProperty_StillImageBufferQueue);
    REQ_SYM(hMT, kFigCaptureStreamProperty_StillImageCaptureNow);
    OPT_SYM(hMT, kFigCaptureStreamProperty_ModuleInfo);
    OPT_SYM(hMT, kFigCaptureStreamProperty_ColorRange);
    OPT_SYM(hMT, kFigCaptureStreamProperty_MinimumFrameRate);
    OPT_SYM(hMT, kFigCaptureStreamProperty_MaximumFrameRate);
    OPT_SYM(hMT, kFigCaptureStreamProperty_AEEnabled);
    OPT_SYM(hMT, kFigCaptureStreamProperty_AWBEnabled);
    OPT_SYM(hMT, kFigCaptureStreamProperty_AutoFocusNow);
    OPT_SYM(hMT, kFigCaptureStreamProperty_LockAENow);
    OPT_SYM(hMT, kFigCaptureStreamProperty_UnlockAENow);
    OPT_SYM(hMT, kFigCaptureStreamProperty_LockAWBNow);
    OPT_SYM(hMT, kFigCaptureStreamProperty_UnlockAWBNow);
    OPT_SYM(hMT, kFigCaptureStreamProperty_TorchLevel);
    OPT_SYM(hMT, kFigCaptureStreamProperty_FlashMode);

    REQ_SYM(hMT, kFigCapturePortType_Camera);
    REQ_SYM(hMT, kFigCapturePortType_FrontFacingCamera);

    REQ_SYM(hMT, kFigSupportedFormat_FormatDescription);
    REQ_SYM(hMT, kFigSupportedFormat_VideoMinFrameRate);
    REQ_SYM(hMT, kFigSupportedFormat_VideoMaxFrameRate);
    OPT_SYM(hMT, kFigSupportedFormat_VideoIsBinned);
    OPT_SYM(hMT, kFigSupportedFormat_VideoScaleFactor);

    REQ_SYM(hMT, kFigCaptureStreamNotification_StreamStarted);
    REQ_SYM(hMT, kFigCaptureStreamNotification_StreamStopped);
    OPT_SYM(hMT, kFigCaptureStreamNotification_AFOperationCompleted);

    OPT_SYM(hMT, kFigCapturePropertyValue_ColorRangeFull);
    OPT_SYM(hMT, kFigCapturePropertyValue_ColorRangeSDVideo);
    OPT_SYM(hMT, kFigCapturePropertyValue_SensorID);
    OPT_SYM(hMT, kFigCapturePropertyValue_ModuleIntegratorInfo);

    OPT_SYM(hMT, kFigCaptureStreamPropertyValue_OutputWidth);
    OPT_SYM(hMT, kFigCaptureStreamPropertyValue_OutputHeight);
    OPT_SYM(hMT, kFigCaptureStreamPropertyValue_OutputWidthMinimum);
    OPT_SYM(hMT, kFigCaptureStreamPropertyValue_OutputWidthMaximum);
    OPT_SYM(hMT, kFigCaptureStreamPropertyValue_OutputHeightMinimum);
    OPT_SYM(hMT, kFigCaptureStreamPropertyValue_OutputHeightMaximum);
    OPT_SYM(hMT, kFigCaptureStreamPropertyValue_FirmwareName);
    OPT_SYM(hMT, kFigCaptureStreamPropertyValue_MetadataVersion);

    OPT_SYM(hMT, kFigCapturePropertyReadWriteStatusKey);
    OPT_SYM(hMT, kFigCapturePropertyReadWriteStatus_ReadOnly);
    OPT_SYM(hMT, kFigCapturePropertyReadWriteStatus_ReadWrite);
    OPT_SYM(hMT, kFigCapturePropertyReadWriteStatus_WriteOnly);
    OPT_SYM(hMT, kFigCapturePropertyTypeKey);
    OPT_SYM(hMT, kFigCapturePropertyType_Collection);
    OPT_SYM(hMT, kFigCapturePropertyType_Clock);
    OPT_SYM(hMT, kFigCapturePropertyType_BufferQueue);
    OPT_SYM(hMT, kFigCapturePropertyType_FormatDescription);
    OPT_SYM(hMT, kFigCapturePropertyType_Number);
    OPT_SYM(hMT, kFigCapturePropertyType_Boolean);
    OPT_SYM(hMT, kFigCapturePropertyType_String);

    OPT_SYM(hMT, kFigCaptureSampleBufferAttachmentKey_MetadataDictionary);
    OPT_SYM(hMT, kFigCaptureStreamMetadata_SensorID);
    OPT_SYM(hMT, kFigCaptureStreamMetadata_AEStable);
    OPT_SYM(hMT, kFigCaptureStreamMetadata_AWBStable);
    OPT_SYM(hMT, kFigCaptureStreamMetadata_AFStable);
    OPT_SYM(hMT, kFigCaptureStreamMetadata_AFStatus);
    OPT_SYM(hMT, kFigCaptureStreamMetadata_CurrentFocusPosition);
    OPT_SYM(hMT, kFigCaptureStreamMetadata_FullyExposed);
    OPT_SYM(hMT, kFigCaptureStreamMetadata_ExposureTime);
    OPT_SYM(hMT, kFigCaptureStreamMetadata_ISOSpeedRating);
    OPT_SYM(hMT, kFigCaptureStreamMetadata_Fnumber);
    OPT_SYM(hMT, kFigCaptureStreamMetadata_FocalLength);

    g_symbols_resolved = 1;
    h6log("[h6isp] resolve_all_symbols OK\n");
    return 0;
}

static void cfstr_to_cstr(CFStringRef s, char *buf, size_t sz) {
    if (!s || !sz) { if (sz) buf[0] = '\0'; return; }
    if (!p_CFStringGetCString(s, buf, (CFIndex)sz, kCFStringEncodingUTF8)) {
        snprintf(buf, sz, "<CFString %p>", s);
    }
}

static bool key_eq(CFStringRef a, CFStringRef *b_sym) {
    return (a && b_sym && *b_sym && p_CFEqual(a, *b_sym));
}

static CFMutableDictionaryRef dict_create(void) {
    return p_CFDictionaryCreateMutable(NULL, 0,
                                       p_kCFTypeDictionaryKeyCallBacks,
                                       p_kCFTypeDictionaryValueCallBacks);
}

static void dict_set_i32(CFMutableDictionaryRef d, CFStringRef k, int32_t v) {
    if (!d || !k) return;
    CFNumberRef n = p_CFNumberCreate(NULL, kCFNumberSInt32Type, &v);
    if (n) {
        p_CFDictionarySetValue(d, k, n);
        p_CFRelease(n);
    }
}

static void dict_set_f32(CFMutableDictionaryRef d, CFStringRef k, float v) {
    CFNumberRef n = p_CFNumberCreate(NULL, kCFNumberFloat32Type, &v);
    if (n) {
        p_CFDictionarySetValue(d, k, n);
        p_CFRelease(n);
    }
}

static void dict_set_f64(CFMutableDictionaryRef d, CFStringRef k, double v) {
    if (!d || !k) return;
    CFNumberRef n = p_CFNumberCreate(NULL, kCFNumberFloat64Type, &v);
    if (n) {
        p_CFDictionarySetValue(d, k, n);
        p_CFRelease(n);
    }
}

static void dict_set_cstr(CFMutableDictionaryRef d, CFStringRef k, const char *s) {
    if (!d || !k || !s) return;
    CFStringRef cs = p_CFStringCreateWithCString(NULL, s, kCFStringEncodingUTF8);
    if (cs) {
        p_CFDictionarySetValue(d, k, cs);
        p_CFRelease(cs);
    }
}

static bool cf_to_i32(CFTypeRef v, int32_t *out) {
    if (!v || !out) return false;
    CFTypeID tid = p_CFGetTypeID(v);
    if (tid == p_CFNumberGetTypeID()) {
        return p_CFNumberGetValue((CFNumberRef)v, kCFNumberSInt32Type, out);
    }
    if (tid == p_CFBooleanGetTypeID()) {
        *out = p_CFBooleanGetValue((CFBooleanRef)v) ? 1 : 0;
        return true;
    }
    return false;
}

static void add_supported_prop(CFMutableDictionaryRef dict, CFStringRef *key_sym,
                               CFStringRef *rw_sym, CFStringRef *type_sym) {
    if (!dict || !key_sym || !*key_sym) return;
    CFMutableDictionaryRef info = dict_create();
    if (!info) return;
    if (p_kFigCapturePropertyReadWriteStatusKey && rw_sym && *rw_sym) {
        p_CFDictionarySetValue(info, *p_kFigCapturePropertyReadWriteStatusKey, *rw_sym);
    }
    if (p_kFigCapturePropertyTypeKey && type_sym && *type_sym) {
        p_CFDictionarySetValue(info, *p_kFigCapturePropertyTypeKey, *type_sym);
    }
    p_CFDictionarySetValue(dict, *key_sym, info);
    p_CFRelease(info);
}

struct __attribute__((packed)) H6ISPSendBufferArgs {
    uint64_t callback;
    uint64_t refcon;
    uint32_t surfaceID;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t channel;
    uint32_t pad;
};

struct H6Device;
struct H6Stream;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t pixfmt;
    int32_t  min_fps;
    int32_t  max_fps;
    CMVideoFormatDescriptionRef fmt_desc;
    CFDictionaryRef dict;
} H6FormatDesc;

typedef struct {
    struct H6Stream *stream;
    uint32_t         index;
    CVPixelBufferRef pb;
    IOSurfaceRef     surf;
    uint32_t         sid;
    CVPixelBufferRef bgra_pb;
    IOSurfaceRef     bgra_surf;
    volatile int     in_isp;
} H6BufferSlot;

typedef struct H6Stream {
#ifdef SKEUSE_D10
    int child, fd;
    pthread_t thread;
#endif
    struct H6Device     *dev;
    FigCaptureStreamRef  self_ref;
    uint32_t             channel;
    pthread_mutex_t      lock;

    H6FormatDesc         formats[5];
    int                  num_formats;
    CFArrayRef           supported_formats_array;
    int32_t              format_index;

    uint32_t             alt_w;
    uint32_t             alt_h;
    int                  color_range_set;
    int                  color_range_full;
    int32_t              min_fps;
    int32_t              max_fps;
    int                  ae_enabled;
    int                  ae_locked;
    unsigned             rear_target;
    int                  awb_enabled;

    CMBufferQueueRef     preview_queue;
    CMBufferQueueRef     still_queue;
    CMVideoFormatDescriptionRef active_fmt_desc;

    uint32_t             preview_w, preview_h;
    uint32_t             out_w;
    uint32_t             out_h;
    uint32_t             out_pixfmt;
    uint32_t             pool_id;

    volatile int         running;
    volatile int         still_pending;
    uint32_t             frame_count;
#ifdef SKEUSE_D10
    unsigned             pending_af;
    unsigned             pending_torch;
    unsigned             torch_milli;
    unsigned             pending_still; /* 0 idle; 1 off; 2 on; 3 auto. */
    int32_t              flash_mode;
    int                  torch_fd;
    int                  torch_child;
#endif
    bool                 focus_window_changed;
    unsigned             focus_frames;
    unsigned             settle_frames;
    unsigned             focus_stable_samples;
    unsigned             focus_dac;
    int                  focus_position;
    uint32_t             still_count;

    H6BufferSlot         slots[H6_NUM_SLOTS];

    int                  setfile_loaded;
    uint16_t             hw_sensor_id;
    uint16_t             hw_mod_id;
    uint32_t             hw_sf_variant;
} H6Stream;

typedef struct H6Device {
    pthread_mutex_t       isp_lock;
    io_connect_t          conn;
    int                   isp_opened;
    int                   isp_powered;
    int                   active_stream_count;

    IONotificationPortRef notif_port;
    mach_port_t           wake_port;
    pthread_t             rl_thread;
    int                   rl_thread_started;
    volatile int          rl_ready;
    volatile int          rl_stop;
    CFRunLoopRef          rl;

    FigCaptureStreamRef   streams[H6_NUM_STREAMS];
    CFArrayRef            stream_array;
} H6Device;

#ifndef SKEUSE_D10
static uint8_t *load_file_blob(const char *path, size_t *out_len) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        h6log("[h6isp] FAIL: open('%s') failed\n", path);
        return NULL;
    }
    int64_t sz = lseek(fd, 0, SEEK_END);
    if (sz <= 0 || sz > (16 * 1024 * 1024)) {
        h6log("[h6isp] FAIL: invalid file size %lld for '%s'\n", (long long)sz, path);
        close(fd);
        return NULL;
    }
    lseek(fd, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) {
        h6log("[h6isp] FAIL: malloc(%lld) failed\n", (long long)sz);
        close(fd);
        return NULL;
    }
    size_t got = 0;
    while (got < (size_t)sz) {
        long r = read(fd, buf + got, (size_t)sz - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    if (got != (size_t)sz) {
        h6log("[h6isp] FAIL: short read %u/%u for '%s'\n", (unsigned)got, (unsigned)sz, path);
        free(buf);
        return NULL;
    }
    *out_len = got;
    return buf;
}

static kern_return_t isp_send_cmd_ex(io_connect_t conn, const void *cmd, size_t len,
                                     uint64_t arg3, const char *name) {
    uint64_t s_in[4] = { (uint64_t)(uintptr_t)cmd, (uint64_t)len, 0, arg3 };
    kern_return_t kr = p_IOConnectCallScalarMethod(conn, 9, s_in, 4, NULL, NULL);
    h6log("[h6isp] sel 9 (%s, %u B, arg3=0x%llx): kr=0x%08x\n",
          name, (unsigned)len, (unsigned long long)arg3, (uint32_t)kr);
    return kr;
}

static kern_return_t isp_send_cmd(io_connect_t conn, const void *cmd, size_t len, const char *name) {
    return isp_send_cmd_ex(conn, cmd, len, 0xffffffffULL, name);
}

static void on_frame_done(void *refcon, kern_return_t result, void **args, uint32_t numArgs);

static void recycle_free_slots_locked(H6Stream *st) {
    H6Device *dev = st->dev;
    if (!dev || !dev->conn || !st->running) return;
    uint64_t async_ref[8];
    for (int i = 0; i < H6_NUM_SLOTS; i++) {
        H6BufferSlot *s = &st->slots[i];
        CVPixelBufferRef chk_pb = st->out_w != 4032 && s->bgra_pb ? s->bgra_pb : s->pb;
        if (!s->in_isp && s->pb && s->surf && chk_pb && p_CFGetRetainCount(chk_pb) == 1) {
            struct H6ISPSendBufferArgs arg;
            memset(&arg, 0, sizeof(arg));
            arg.callback  = (uint64_t)(uintptr_t)on_frame_done;
            arg.refcon    = (uint64_t)(uintptr_t)s;
            arg.surfaceID = s->sid;
            arg.width     = st->out_w;
            arg.height    = st->out_h;
            arg.format    = 0;
            arg.channel   = st->pool_id;
            arg.pad       = 0;

            memset(async_ref, 0, sizeof(async_ref));
            s->in_isp = 1;
            kern_return_t kr = p_IOConnectCallAsyncMethod(
                dev->conn, 5, dev->wake_port, async_ref, 8,
                NULL, 0, &arg, sizeof(arg),
                NULL, NULL, NULL, NULL);
            if (kr != 0) {
                s->in_isp = 0;
                h6log("[h6isp] WARN: recycle sel 5 slot=%d kr=0x%08x\n", i, (uint32_t)kr);
            }
        }
    }
}

static void *isp_runloop_thread_fn(void *arg) {
    H6Device *dev = (H6Device *)arg;
    dev->notif_port = p_IONotificationPortCreate(*p_kIOMasterPortDefault);
    dev->wake_port  = p_IONotificationPortGetMachPort(dev->notif_port);
    dev->rl         = p_CFRunLoopGetCurrent();
    CFRunLoopSourceRef src = p_IONotificationPortGetRunLoopSource(dev->notif_port);
    p_CFRunLoopAddSource(dev->rl, src, *p_kCFRunLoopDefaultMode);
    dev->rl_ready = 1;
    h6log("[h6isp] runloop thread ready (wake_port=0x%x)\n", dev->wake_port);

    while (!dev->rl_stop) {
        p_CFRunLoopRunInMode(*p_kCFRunLoopDefaultMode, 0.03, false);
        for (int c = 0; c < H6_NUM_STREAMS; c++) {
            if (dev->streams[c]) {
                H6Stream *st = (H6Stream *)p_CMBaseObjectGetDerivedStorage(dev->streams[c]);
                if (st && st->running) {
                    pthread_mutex_lock(&st->lock);
                    recycle_free_slots_locked(st);
                    pthread_mutex_unlock(&st->lock);
                }
            }
        }
    }

    if (dev->notif_port) {
        p_IONotificationPortDestroy(dev->notif_port);
        dev->notif_port = NULL;
        dev->wake_port  = 0;
    }
    dev->rl = NULL;
    h6log("[h6isp] runloop thread exiting\n");
    return NULL;
}

static int isp_ensure_runloop(H6Device *dev) {
    if (dev->rl_thread_started) return 0;
    dev->rl_ready = 0;
    dev->rl_stop  = 0;
    if (pthread_create(&dev->rl_thread, NULL, isp_runloop_thread_fn, dev) != 0) {
        h6log("[h6isp] FAIL: pthread_create for ISP runloop failed\n");
        return -1;
    }
    dev->rl_thread_started = 1;
    for (int i = 0; i < 200 && !dev->rl_ready; i++) {
        usleep(5000);
    }
    if (!dev->rl_ready || !dev->wake_port) {
        h6log("[h6isp] FAIL: ISP runloop thread did not become ready\n");
        return -1;
    }
    return 0;
}

static int isp_ensure_powered_locked(H6Device *dev) {
    if (isp_ensure_runloop(dev) != 0) return -1;

    uint64_t s_in[4], s_out[2];
    uint32_t s_out_cnt;
    kern_return_t kr;

    if (!dev->isp_opened) {
        io_service_t svc = p_IOServiceGetMatchingService(*p_kIOMasterPortDefault,
                                                         p_IOServiceMatching("AppleH6CamIn"));
        if (!svc) {
            h6log("[h6isp] FAIL: AppleH6CamIn service not found\n");
            return -1;
        }
        kr = p_IOServiceOpen(svc, mach_task_self_, 0, &dev->conn);
        p_IOObjectRelease(svc);
        if (kr != 0 || !dev->conn) {
            h6log("[h6isp] FAIL: IOServiceOpen(AppleH6CamIn) kr=0x%08x\n", (uint32_t)kr);
            return -1;
        }
        s_in[0] = 0;
        kr = p_IOConnectCallScalarMethod(dev->conn, 0, s_in, 1, NULL, NULL);
        h6log("[h6isp] IOServiceOpen conn=0x%x sel 0 (Open): kr=0x%08x\n", dev->conn, (uint32_t)kr);
        if (kr != 0) {
            p_IOServiceClose(dev->conn);
            dev->conn = 0;
            return -1;
        }
        dev->isp_opened = 1;
    }

    if (dev->isp_powered) {
        s_out_cnt = 1; s_out[0] = 0;
        kr = p_IOConnectCallScalarMethod(dev->conn, 4, NULL, 0, s_out, &s_out_cnt);
        if (kr == 0 && s_out[0] != 0) return 0;
        h6log("[h6isp] ISP auto-powered-off (sel 4 kr=0x%08x powered=%llu); re-powering and reloading setfiles\n",
              (uint32_t)kr, (unsigned long long)s_out[0]);
        dev->isp_powered = 0;
        for (int c = 0; c < H6_NUM_STREAMS; c++) {
            if (dev->streams[c]) {
                H6Stream *cst = (H6Stream *)p_CMBaseObjectGetDerivedStorage(dev->streams[c]);
                if (cst) cst->setfile_loaded = 0;
            }
        }
    }

    kr = p_IOConnectCallScalarMethod(dev->conn, 10, NULL, 0, NULL, NULL);
    h6log("[h6isp] sel 10 (ISP_PowerOnCamera #1): kr=0x%08x\n", (uint32_t)kr);

    if (kr != 0) {
        char fw_path[256];
        snprintf(fw_path, sizeof(fw_path), "%s/adc-poseidon.bin", H6_ASSET_DIR);
        size_t fw_len = 0;
        uint8_t *fw_buf = load_file_blob(fw_path, &fw_len);
        if (!fw_buf) return -1;

        s_in[0] = (uint64_t)(uintptr_t)fw_buf;
        s_in[1] = (uint64_t)fw_len;
        s_in[2] = 0;
        kr = p_IOConnectCallScalarMethod(dev->conn, 6, s_in, 3, NULL, NULL);
        h6log("[h6isp] sel 6 (ISP_LoadFirmware %u B): kr=0x%08x\n", (unsigned)fw_len, (uint32_t)kr);
        free(fw_buf);
        if (kr != 0 && (uint32_t)kr != 0xe00002ebu) return -1;

        kr = p_IOConnectCallScalarMethod(dev->conn, 10, NULL, 0, NULL, NULL);
        h6log("[h6isp] sel 10 (ISP_PowerOnCamera #2): kr=0x%08x\n", (uint32_t)kr);
        if (kr != 0) return -1;
    }

    for (int i = 0; i < 30; i++) {
        s_out_cnt = 1; s_out[0] = 0;
        kr = p_IOConnectCallScalarMethod(dev->conn, 4, NULL, 0, s_out, &s_out_cnt);
        if (s_out[0] != 0) break;
        usleep(100000);
    }
    h6log("[h6isp] sel 4 (IsPowered after boot): kr=0x%08x powered=%llu\n",
          (uint32_t)kr, (unsigned long long)s_out[0]);
    dev->isp_powered = 1;
    return 0;
}

static const char *pick_setfile(uint32_t ch, uint16_t mod_id, uint32_t sf_variant, size_t *out_exact_len) {
    uint8_t vendor = (uint8_t)(mod_id >> 4);
    if (ch == 0) {
        if (sf_variant == 2) {
            if (vendor == 3) { *out_exact_len = 0x3fa8; return "IMX247_setfile_9613_03XX.bin"; }
            *out_exact_len = 0x4050;
            return "IMX247_setfile_9611_03XX.bin";
        }
        if (vendor == 2) { *out_exact_len = 0x9e24; return "IMX247_setfile_9612_01XX.bin"; }
        if (vendor == 3) { *out_exact_len = 0x9db4; return "IMX247_setfile_9613_01XX.bin"; }
        *out_exact_len = 0x9f3c;
        return "IMX247_setfile_9611_01XX.bin";
    } else {
        *out_exact_len = 0xa7f4;
        if (vendor == 2) return "OV9762_setfile_7152_01XX.bin";
        if (vendor == 3) return "OV9762_setfile_7153_01XX.bin";
        return "OV9762_setfile_7151_01XX.bin";
    }
}

static int isp_ensure_setfile_locked(H6Stream *st) {
    if (st->setfile_loaded) return 0;
    H6Device *dev = st->dev;

    uint8_t mod_params[MODULE_PARAMS_SIZE];
    memset(mod_params, 0, sizeof(mod_params));
    size_t mp_len = sizeof(mod_params);
    uint64_t s_in[3] = { st->channel, 0, 0 };
    kern_return_t kr = p_IOConnectCallMethod(dev->conn, 13, s_in, 1, NULL, 0,
                                             NULL, NULL, mod_params, &mp_len);
    h6log("[h6isp] sel 13 (GetModuleParams ch=%u): kr=0x%08x outLen=0x%x\n",
          st->channel, (uint32_t)kr, (unsigned)mp_len);

    uint32_t mp_w1 = 0, sf_var = 0;
    uint16_t sensor_id = 0, mod_id = 0;
    if (kr == 0 && mp_len >= 0x360) {
        memcpy(&mp_w1, mod_params + 4, 4);
        memcpy(&mod_id, mod_params + 10, 2);
        memcpy(&sf_var, mod_params + 0x35c, 4);
        sensor_id = (uint16_t)(mp_w1 >> 16);
        st->hw_sensor_id  = sensor_id;
        st->hw_mod_id     = mod_id;
        st->hw_sf_variant = sf_var;
        h6log("[h6isp] ch=%u ModuleParams: sensorID=0x%04x modID=0x%04x(v=%u) sfVar=%u\n",
              st->channel, sensor_id, mod_id, (unsigned)(mod_id >> 4), sf_var);
    }

    size_t exact_len = 0;
    const char *sf_name = pick_setfile(st->channel, mod_id, sf_var, &exact_len);
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", H6_ASSET_DIR, sf_name);
    size_t sf_len = 0;
    uint8_t *sf_buf = load_file_blob(path, &sf_len);
    if (!sf_buf) return -1;
    if (exact_len > 0 && exact_len <= sf_len) sf_len = exact_len;

    s_in[0] = (uint64_t)(uintptr_t)sf_buf;
    s_in[1] = (uint64_t)sf_len;
    s_in[2] = st->channel;
    kr = p_IOConnectCallScalarMethod(dev->conn, 7, s_in, 3, NULL, NULL);
    h6log("[h6isp] sel 7 (LoadSetfile ch=%u %s %u B): kr=0x%08x\n",
          st->channel, sf_name, (unsigned)sf_len, (uint32_t)kr);
    free(sf_buf);

    if (kr != 0 && (uint32_t)kr != 0xe00002ebu && (uint32_t)kr != 0xe00002d5u) return -1;

    st->setfile_loaded = 1;
    return 0;
}

typedef struct {
    uint32_t cfg_idx;
    int      use_fes;
    uint32_t fes_out_w, fes_out_h;
    uint32_t fes_crop_x, fes_crop_y, fes_crop_w, fes_crop_h;
    uint32_t sc_crop_x, sc_crop_y, sc_crop_w, sc_crop_h;
} H6ISPPreset;

static void choose_isp_preset(uint32_t ch, uint32_t out_w, uint32_t out_h, H6ISPPreset *p) {
    memset(p, 0, sizeof(*p));

    int is_16x9 = (out_w * 100 > out_h * 155);
    if (ch == 0 && out_w == 4032) {
        p->cfg_idx = 7;
        p->sc_crop_w = 4032;
        p->sc_crop_h = 3024;
        return;
    }
    if (ch == 0) {
        if (is_16x9 && out_w <= 1280) {

            p->cfg_idx = 5;
            p->use_fes = 1;
            p->fes_out_w = 1408; p->fes_out_h = 792;
            p->fes_crop_w = 2048; p->fes_crop_h = 1152;
            p->sc_crop_w = 1408; p->sc_crop_h = 792;
        } else if (is_16x9) {
            p->cfg_idx = 4;
            p->use_fes = 0;
            p->sc_crop_w = 2048; p->sc_crop_h = 1152;
        } else {

            p->cfg_idx = 5;
            p->use_fes = 1;
            p->fes_crop_x = 256; p->fes_crop_y = 0;
            p->fes_crop_w = 1536; p->fes_crop_h = 1152;
            p->fes_out_w = 1024; p->fes_out_h = 768;
            p->sc_crop_w = 1024; p->sc_crop_h = 768;
        }
    } else {

        if (is_16x9) {
            p->cfg_idx = 1;
            p->use_fes = 0;
            p->sc_crop_w = 1376; p->sc_crop_h = 776;
        } else {
            p->cfg_idx = 0;
            p->use_fes = 0;
            p->sc_crop_w = 1280; p->sc_crop_h = 960;
        }
    }
}

#endif

static CFMutableDictionaryRef build_frame_metadata(H6Stream *st) {
    CFMutableDictionaryRef m = dict_create();
    if (!m) return NULL;
    int32_t reported_sid = (st->channel == 0) ? 0x0149 : 0x9760;
    if (p_kFigCaptureStreamMetadata_SensorID)
        dict_set_i32(m, *p_kFigCaptureStreamMetadata_SensorID, reported_sid);

    if (p_kFigCaptureStreamMetadata_AEStable)
        dict_set_i32(m, *p_kFigCaptureStreamMetadata_AEStable, 1);
    if (p_kFigCaptureStreamMetadata_AWBStable)
        dict_set_i32(m, *p_kFigCaptureStreamMetadata_AWBStable, 1);
    if (p_kFigCaptureStreamMetadata_AFStable)
        dict_set_i32(m, *p_kFigCaptureStreamMetadata_AFStable, !(st->focus_frames));
    if (p_kFigCaptureStreamMetadata_FullyExposed)
        dict_set_i32(m, *p_kFigCaptureStreamMetadata_FullyExposed, 1);
    {
        if (p_kFigCaptureStreamMetadata_CurrentFocusPosition && !st->channel && st->focus_position >= 0)
            dict_set_i32(m, *p_kFigCaptureStreamMetadata_CurrentFocusPosition, st->focus_position);
        CFStringRef kAE = p_CFStringCreateWithCString(NULL, "AELimitsReached", kCFStringEncodingUTF8);
        if (p_kFigCaptureStreamMetadata_AFStatus)
            dict_set_i32(m, *p_kFigCaptureStreamMetadata_AFStatus, st->focus_frames ? 2 : 4);
        if (kAE) { dict_set_i32(m, kAE, 0); p_CFRelease(kAE); }
    }
    if (p_kFigCaptureStreamMetadata_ExposureTime)
        dict_set_f64(m, *p_kFigCaptureStreamMetadata_ExposureTime, 0.033);
    if (p_kFigCaptureStreamMetadata_ISOSpeedRating)
        dict_set_i32(m, *p_kFigCaptureStreamMetadata_ISOSpeedRating, 100);
    if (p_kFigCaptureStreamMetadata_Fnumber)
        dict_set_f64(m, *p_kFigCaptureStreamMetadata_Fnumber, (st->channel == 0) ? 2.2 : 2.4);
    if (p_kFigCaptureStreamMetadata_FocalLength)
        dict_set_f64(m, *p_kFigCaptureStreamMetadata_FocalLength, (st->channel == 0) ? 4.15 : 2.15);
    return m;
}

#ifdef SKEUSE_D10
#include "d10/capture.inc"
#else
static inline uint8_t clamp_u8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static inline int smooth_sample(const uint8_t *p, int stride, int step, int limit) {
    int center = *p, delta = 0;
    for (int r = -stride; r <= stride; r += stride) {
        for (int x = -step; x <= step; x += step) {
            int d = p[r+x] - center;
            delta += (unsigned)(d + limit) <= (unsigned)(2 * limit) ? d : 0;
        }
    }
    return center + ((delta + 4) >> 3);
}

static void convert_nv12_to_bgra(IOSurfaceRef src_nv12, IOSurfaceRef dst_bgra,
                                 uint32_t w, uint32_t h, uint32_t sw, uint32_t sh, int rotate180) {
    if (!src_nv12 || !dst_bgra) return;
    p_IOSurfaceLock(src_nv12, 1 , NULL);
    p_IOSurfaceLock(dst_bgra, 0, NULL);
    const uint8_t *y_base  = (const uint8_t *)p_IOSurfaceGetBaseAddressOfPlane(src_nv12, 0);
    const uint8_t *uv_base = (const uint8_t *)p_IOSurfaceGetBaseAddressOfPlane(src_nv12, 1);
    size_t y_bpr  = p_IOSurfaceGetBytesPerRowOfPlane(src_nv12, 0);
    size_t uv_bpr = p_IOSurfaceGetBytesPerRowOfPlane(src_nv12, 1);
    uint8_t *dst_base = (uint8_t *)p_IOSurfaceGetBaseAddress(dst_bgra);
    size_t dst_bpr = p_IOSurfaceGetBytesPerRow(dst_bgra);

    if (y_base && uv_base && dst_base) {

        bool still = sw == 4032 && sh == 3024 && w == 3264 && h == 2448;
        uint8_t *lines = still ? malloc(2 * sw) : NULL;
        int cached[2] = {-1, -1};
        for (uint32_t row = 0; row < h; row++) {
            unsigned sy = still ? (row * 21 + 2) / 17 : row * sh / h;
            unsigned fy = still ? (row * 21 + 2) % 17 : 0;
            const uint8_t *yp = y_base + sy * y_bpr;
            const uint8_t *uvp = uv_base + ((sy + (fy >= 9)) >> 1) * uv_bpr;
            if (lines) {
                for (int r = sy; r <= (int)sy + 1; r++) {
                    if (cached[r & 1] == r) continue;
                    uint8_t *line = lines + (r & 1) * sw;
                    const uint8_t *src = y_base + r * y_bpr;
                    for (unsigned i = 0; i < sw; i++)
                        line[i] = r && r + 1 < (int)sh && i && i + 1 < sw ?
                            smooth_sample(src + i, y_bpr, 1, 16) : src[i];
                    cached[r & 1] = r;
                }
            }
            uint32_t dst_row = rotate180 ? (h - 1u - row) : row;
            uint32_t *dp = (uint32_t *)(dst_base + dst_row * dst_bpr);
            for (uint32_t col = 0; col < w; col += 2) {
                uint32_t x = sw == w ? col : col * sw / w;
                uint32_t x1 = sw == w ? col + 1 : (col + 1) * sw / w;
                int u = (int)uvp[x & ~1u]     - 128;
                int v = (int)uvp[x | 1u] - 128;
                int y0 = yp[x], y1 = yp[x1];
                if (still) {
                    unsigned cx = 2 * ((col / 2 * 21 + 10) / 17);
                    if (sy >= 2 && sy + 3 < sh && cx >= 2 && cx + 3 < sw) {
                        u = smooth_sample(uvp + cx, uv_bpr, 2, 24) - 128;
                        v = smooth_sample(uvp + cx + 1, uv_bpr, 2, 24) - 128;
                    }
                    if (lines) {
                        const uint8_t *a = lines + (sy & 1) * sw;
                        const uint8_t *b = lines + ((sy + 1) & 1) * sw;
                        for (unsigned j = 0; j < 2; j++) {
                            unsigned px = (col + j) * 21 + 2;
                            unsigned ix = px / 17, fx = px % 17;
                            unsigned top = a[ix] * (17-fx) + a[ix+1] * fx;
                            unsigned bot = b[ix] * (17-fx) + b[ix+1] * fx;
                            int value = (top * (17-fy) + bot * fy + 144) / 289;
                            if (j) y1 = value; else y0 = value;
                        }
                    }
                }
                int rv = (359 * v) >> 8;
                int guv = (-88 * u - 183 * v) >> 8;
                int bu = (454 * u) >> 8;

                uint32_t p0 = 0xFF000000u | ((uint32_t)clamp_u8(y0 + rv) << 16)
                                          | ((uint32_t)clamp_u8(y0 + guv) << 8)
                                          |  (uint32_t)clamp_u8(y0 + bu);
                uint32_t p1 = 0xFF000000u | ((uint32_t)clamp_u8(y1 + rv) << 16)
                                          | ((uint32_t)clamp_u8(y1 + guv) << 8)
                                          |  (uint32_t)clamp_u8(y1 + bu);
                if (rotate180) {
                    dp[w - 1u - col] = p0;
                    dp[w - 2u - col] = p1;
                } else {
                    dp[col]          = p0;
                    dp[col + 1u]     = p1;
                }
            }
        }
        free(lines);
    }
    p_IOSurfaceUnlock(dst_bgra, 0, NULL);
    p_IOSurfaceUnlock(src_nv12, 1, NULL);
}

static int start_sweep(H6Stream *st) {
    struct { uint32_t reserved, opcode, channel; } focus = {0, 0x0407, 0};
    pthread_mutex_lock(&st->dev->isp_lock);
    int err = isp_send_cmd(st->dev->conn, &focus, sizeof(focus), "OneShotAF");
    pthread_mutex_unlock(&st->dev->isp_lock);
    if (!err) {
        st->settle_frames = 0;
        st->focus_frames = 1;
        st->focus_stable_samples = 0;
    }
    return err;
}

static unsigned rear_bias(const uint8_t *y, size_t stride, unsigned current) {
    unsigned clipped = 0, bright = 0, samples = 0;
    if (!y || stride < 4032) return current;
    for (unsigned r = 12; r < 3024; r += 25) {
        for (unsigned x = 12; x < 4032; x += 25) {
            unsigned v = y[r * stride + x];
            clipped += v >= 251;
            bright += v >= 226;
            samples++;
        }
    }
    if (clipped * 500 >= samples && current > 64)
        return current > 80 ? current - 16 : 64;
    if (bright * 500 < samples && current < 158)
        return current < 142 ? current + 16 : 158;
    return current;
}

static void on_frame_done(void *refcon, kern_return_t result, void **args, uint32_t numArgs) {
    (void)args;
    (void)numArgs;
    H6BufferSlot *slot = (H6BufferSlot *)refcon;
    if (!slot || !slot->stream) return;
    H6Stream *st = slot->stream;
    H6Device *dev = st->dev;

    pthread_mutex_lock(&st->lock);
    slot->in_isp = 0;

    if (!st->running) {
        pthread_mutex_unlock(&st->lock);
        return;
    }

    bool completed = !result && st->settle_frames && --st->settle_frames == 0;
    if (st->focus_frames && result == 0) {
        unsigned age = st->focus_frames++;
        if (age % 3 == 0) {
            struct { uint32_t reserved, opcode, channel; uint16_t dac, pad; }
                sample = {0, 0x0709, 0, 0, 0};
            pthread_mutex_lock(&dev->isp_lock);
            int err = isp_send_cmd(dev->conn, &sample, sizeof(sample), "FocusDAC");
            pthread_mutex_unlock(&dev->isp_lock);
            if (!err && sample.dac == st->focus_dac)
                st->focus_stable_samples++;
            else
                st->focus_stable_samples = 0;
            st->focus_dac = sample.dac;
            if ((age >= 15 && st->focus_stable_samples >= 2) || age >= 60) {
                h6log("[h6isp] AF end age=%u dac=%u stable=%u\n", age, sample.dac, st->focus_stable_samples);
                struct { uint32_t reserved, opcode, channel, value; } pos = {0, 0x0703, 0, 0};
                pthread_mutex_lock(&dev->isp_lock);
                int pos_err = isp_send_cmd(dev->conn, &pos, sizeof(pos), "FocusPosition");
                pthread_mutex_unlock(&dev->isp_lock);
                st->focus_position = pos_err ? -1 : (int)(pos.value & 255);
                h6log("[h6isp] AF completed position=%d frame=%u\n", st->focus_position, st->frame_count);
                st->focus_frames = 0;
                st->settle_frames = 10;
            }
        }
    }
    st->frame_count++;
    if (st->still_count && st->frame_count % 30 == 0)
        h6log("[h6isp] after still frame=%u preview=%d\n", st->frame_count, (int)p_CMBufferQueueGetBufferCount(st->preview_queue));
    if (st->frame_count <= 5 || (st->frame_count % 100) == 0 || result != 0) {
        h6log("[h6isp] ch=%u frame #%u slot=%u sid=%u result=0x%08x qcnt=%ld stillPending=%d\n",
              st->channel, st->frame_count, slot->index, slot->sid, (uint32_t)result,
              (long)p_CMBufferQueueGetBufferCount(st->preview_queue), st->still_pending);
    }

    if (result == 0 && slot->pb && st->active_fmt_desc) {
        H6BufferSlot *preview = slot;
        if (st->out_w == 4032) {
            if (st->rear_target && st->ae_enabled && !st->ae_locked &&
                !st->still_pending && st->frame_count % 10 == 0 &&
                slot->surf && !p_IOSurfaceLock(slot->surf, 1, NULL)) {
                unsigned next = rear_bias(p_IOSurfaceGetBaseAddressOfPlane(slot->surf, 0),
                    p_IOSurfaceGetBytesPerRowOfPlane(slot->surf, 0), st->rear_target);
                p_IOSurfaceUnlock(slot->surf, 1, NULL);
                if (next != st->rear_target) {
                    uint32_t cmd[5] = {0, 0x0204, 0, next, 0};
                    pthread_mutex_lock(&dev->isp_lock);
                    int err = isp_send_cmd(dev->conn, cmd, sizeof(cmd), "HighlightBias");
                    pthread_mutex_unlock(&dev->isp_lock);
                    h6log("[h6isp] rear target %u -> %u err=%d\n", st->rear_target, next, err);
                    st->rear_target = err ? 0 : next;
                }
            }
            preview = NULL;
            for (unsigned n = 0; n < H6_NUM_SLOTS; n++) {
                H6BufferSlot *candidate = &st->slots[(st->frame_count + n) % H6_NUM_SLOTS];
                if (candidate->bgra_pb && candidate->bgra_surf &&
                    p_CFGetRetainCount(candidate->bgra_pb) == 1) {
                    preview = candidate;
                    break;
                }
            }
        }
        CVPixelBufferRef out_pb = preview ? slot->pb : NULL;
        if (preview && preview->bgra_pb && preview->bgra_surf) {
            convert_nv12_to_bgra(slot->surf, preview->bgra_surf, st->preview_w, st->preview_h,
                                 st->out_w, st->out_h, st->channel == 0);
            out_pb = preview->bgra_pb;
        }
        int64_t ns = p_FigHostTimeToNanoseconds(mach_absolute_time());
        CMSampleTimingInfo timing;
        timing.duration              = *p_kCMTimeInvalid;
        timing.presentationTimeStamp = p_CMTimeMake(ns, 1000000000);
        timing.decodeTimeStamp       = *p_kCMTimeInvalid;

        CFMutableDictionaryRef meta = build_frame_metadata(st);

        if (out_pb && p_CMBufferQueueGetBufferCount(st->preview_queue) < 5) {
            CMSampleBufferRef sbuf = NULL;
            OSStatus err = p_CMSampleBufferCreateForImageBuffer(
                NULL, out_pb, true, NULL, NULL, st->active_fmt_desc, &timing, &sbuf);
            if (err == 0 && sbuf) {
                if (meta && p_kFigCaptureSampleBufferAttachmentKey_MetadataDictionary) {
                    p_CMSetAttachment(sbuf, *p_kFigCaptureSampleBufferAttachmentKey_MetadataDictionary,
                                      meta, kCMAttachmentMode_ShouldPropagate);
                }
                OSStatus qerr = p_CMBufferQueueEnqueue(st->preview_queue, sbuf);
                if (st->frame_count <= 5 || qerr != 0) {
                    h6log("[h6isp] ch=%u preview enqueue frame #%u -> err=%d\n",
                          st->channel, st->frame_count, (int)qerr);
                }
                p_CFRelease(sbuf);
            } else {
                h6log("[h6isp] FAIL: CMSampleBufferCreateForImageBuffer preview err=%d\n", (int)err);
            }
        }

        if (st->still_pending && out_pb) {
            st->still_pending = 0;
            st->still_count++;
            CMSampleBufferRef still_sbuf = NULL;
            CVPixelBufferRef photo_pb = NULL;
            CMVideoFormatDescriptionRef photo_desc = NULL;
            if (st->out_w == 4032) {
                CFMutableDictionaryRef attrs = dict_create();
                CFMutableDictionaryRef props = dict_create();
                p_CFDictionarySetValue(attrs, *p_kCVPixelBufferIOSurfacePropertiesKey, props);
                OSStatus alloc = p_CVPixelBufferCreate(NULL, 3264, 2448, 0x42475241, attrs, &photo_pb);
                p_CFRelease(props);
                p_CFRelease(attrs);
                IOSurfaceRef target = photo_pb ? p_CVPixelBufferGetIOSurface(photo_pb) : NULL;
                if (target) {
                    convert_nv12_to_bgra(slot->surf, target, 3264, 2448, 4032, 3024, 1);
                    alloc = p_CMVideoFormatDescriptionCreateForImageBuffer(NULL, photo_pb, &photo_desc);
                }
                h6log("[h6isp] 3264x2448 still ready=%d err=%d\n", photo_desc != NULL, (int)alloc);
            }
            OSStatus err = p_CMSampleBufferCreateForImageBuffer(
                NULL, photo_desc ? photo_pb : out_pb, true, NULL, NULL,
                photo_desc ? photo_desc : st->active_fmt_desc, &timing, &still_sbuf);
            if (photo_desc) p_CFRelease(photo_desc);
            if (photo_pb) p_CFRelease(photo_pb);
            if (err == 0 && still_sbuf) {
                if (meta && p_kFigCaptureSampleBufferAttachmentKey_MetadataDictionary) {
                    p_CMSetAttachment(still_sbuf, *p_kFigCaptureSampleBufferAttachmentKey_MetadataDictionary,
                                      meta, kCMAttachmentMode_ShouldPropagate);
                }
                OSStatus qerr = p_CMBufferQueueEnqueue(st->still_queue, still_sbuf);
                h6log("[h6isp] ch=%u STILL #%u enqueued on frame #%u -> err=%d\n",
                      st->channel, st->still_count, st->frame_count, (int)qerr);
                p_CFRelease(still_sbuf);
            } else {
                h6log("[h6isp] FAIL: CMSampleBufferCreateForImageBuffer still err=%d\n", (int)err);
            }
        }

        if (meta) p_CFRelease(meta);
    }

    recycle_free_slots_locked(st);
    CFMutableDictionaryRef info = completed ? build_frame_metadata(st) : NULL;
    pthread_mutex_unlock(&st->lock);
    if (completed && p_kFigCaptureStreamNotification_AFOperationCompleted)
        p_CMNotificationCenterPostNotification(p_FigCaptureDeviceGetNotificationCenter(),
            *p_kFigCaptureStreamNotification_AFOperationCompleted, st->self_ref, info);
    if (info) p_CFRelease(info);
}

static OSStatus h6_stream_start(FigCaptureStreamRef streamRef) {
    H6Stream *st = (H6Stream *)p_CMBaseObjectGetDerivedStorage(streamRef);
    if (!st || !st->dev) return kFigBaseObjectError_InvalidParameter;
    H6Device *dev = st->dev;

    h6log("[h6isp] === StreamStart ch=%u fmtIdx=%d alt=%ux%u ===\n",
          st->channel, st->format_index, st->alt_w, st->alt_h);

    pthread_mutex_lock(&st->lock);
    if (st->running) {
        pthread_mutex_unlock(&st->lock);
        h6log("[h6isp] StreamStart ch=%u already running\n", st->channel);
        return 0;
    }

    int idx = st->format_index;
    if (idx < 0 || idx >= st->num_formats) idx = 0;
    H6FormatDesc *fmt = &st->formats[idx];

    uint32_t out_w = (st->alt_w > 0 && st->alt_h > 0) ? ((st->alt_w + 1u) & ~1u) : fmt->width;
    uint32_t out_h = (st->alt_w > 0 && st->alt_h > 0) ? ((st->alt_h + 1u) & ~1u) : fmt->height;

    if (st->channel == 0 && out_w > 1920) {
        h6log("[h6isp] clamping ch=0 out %ux%u -> 1024x768 (proven cfgIdx=5+FES)\n", out_w, out_h);
        out_w = 1024;
        out_h = 768;
    }
    uint32_t out_pf = st->color_range_set
                          ? (st->color_range_full ? PIXFMT_420F : PIXFMT_420V)
                          : fmt->pixfmt;

    st->rear_target = 0;
    st->ae_locked = 0;
    st->preview_w = out_w;
    st->preview_h = out_h;
    bool photo = st->channel == 0 && out_w == 640 && out_h == 480;
    int slots = photo ? 4 : H6_NUM_SLOTS;
    if (photo) {
        out_w = 4032;
        out_h = 3024;
    }
    st->out_w      = out_w;
    st->out_h      = out_h;
    st->out_pixfmt = out_pf;
    st->focus_frames = 0;
    st->focus_position = -1;
    st->settle_frames = 0;
    st->frame_count = 0;
    st->focus_window_changed = false;
    st->still_pending = 0;

    if (st->active_fmt_desc) {
        p_CFRelease(st->active_fmt_desc);
        st->active_fmt_desc = NULL;
    }

    CFMutableDictionaryRef pb_attrs = dict_create();
    CFMutableDictionaryRef io_props = dict_create();
    dict_set_i32(pb_attrs, *p_kCVPixelBufferWidthKey, (int32_t)out_w);
    dict_set_i32(pb_attrs, *p_kCVPixelBufferHeightKey, (int32_t)out_h);
    dict_set_i32(pb_attrs, *p_kCVPixelBufferPixelFormatTypeKey, (int32_t)out_pf);
    dict_set_i32(pb_attrs, *p_kCVPixelBufferBytesPerRowAlignmentKey, 64);
    p_CFDictionarySetValue(pb_attrs, *p_kCVPixelBufferIOSurfacePropertiesKey, io_props);

    uint32_t stride_y  = (out_w + 63u) & ~63u;
    uint32_t stride_uv = stride_y;

    for (int i = 0; i < slots; i++) {
        CVPixelBufferRef pb = NULL;
        OSStatus perr = p_CVPixelBufferCreate(NULL, out_w, out_h, out_pf, pb_attrs, &pb);
        if (perr != 0 || !pb) {
            h6log("[h6isp] FAIL: CVPixelBufferCreate[%d] %ux%u err=%d\n", i, out_w, out_h, (int)perr);
            p_CFRelease(io_props);
            p_CFRelease(pb_attrs);
            for (int j = 0; j < i; j++) {
                if (st->slots[j].pb) { p_CFRelease(st->slots[j].pb); st->slots[j].pb = NULL; }
                st->slots[j].surf = NULL;
                st->slots[j].sid  = 0;
            }
            pthread_mutex_unlock(&st->lock);
            return perr ? perr : kFigBaseObjectError_AllocationFailed;
        }

        if (p_kCVImageBufferYCbCrMatrixKey) {
            CFStringRef *mat = (out_h >= 720 && p_kCVImageBufferYCbCrMatrix_ITU_R_709_2)
                                   ? p_kCVImageBufferYCbCrMatrix_ITU_R_709_2
                                   : p_kCVImageBufferYCbCrMatrix_ITU_R_601_4;
            if (mat && *mat)
                p_CVBufferSetAttachment(pb, *p_kCVImageBufferYCbCrMatrixKey, *mat, kCVAttachmentMode_ShouldPropagate);
        }
        if (p_kCVImageBufferColorPrimariesKey && p_kCVImageBufferColorPrimaries_ITU_R_709_2) {
            p_CVBufferSetAttachment(pb, *p_kCVImageBufferColorPrimariesKey,
                                    *p_kCVImageBufferColorPrimaries_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
        }
        if (p_kCVImageBufferTransferFunctionKey && p_kCVImageBufferTransferFunction_ITU_R_709_2) {
            p_CVBufferSetAttachment(pb, *p_kCVImageBufferTransferFunctionKey,
                                    *p_kCVImageBufferTransferFunction_ITU_R_709_2, kCVAttachmentMode_ShouldPropagate);
        }

        IOSurfaceRef surf = p_CVPixelBufferGetIOSurface(pb);
        uint32_t sid = surf ? p_IOSurfaceGetID(surf) : 0;
        st->slots[i].stream    = st;
        st->slots[i].index     = (uint32_t)i;
        st->slots[i].pb        = pb;
        st->slots[i].surf      = surf;
        st->slots[i].sid       = sid;
        st->slots[i].bgra_pb   = NULL;
        st->slots[i].bgra_surf = NULL;
        st->slots[i].in_isp    = 0;

        if (i == 0 && surf) {
            size_t b0 = p_IOSurfaceGetBytesPerRowOfPlane(surf, 0);
            size_t b1 = p_IOSurfaceGetBytesPerRowOfPlane(surf, 1);
            if (b0 > 0) stride_y  = (uint32_t)b0;
            if (b1 > 0) stride_uv = (uint32_t)b1;
            h6log("[h6isp] ch=%u slot[0] sid=%u %ux%u pf=0x%08x p0=%ux%u(bpr=%u) p1=%ux%u(bpr=%u)\n",
                  st->channel, sid, out_w, out_h, out_pf,
                  (unsigned)p_IOSurfaceGetWidthOfPlane(surf, 0),
                  (unsigned)p_IOSurfaceGetHeightOfPlane(surf, 0), stride_y,
                  (unsigned)p_IOSurfaceGetWidthOfPlane(surf, 1),
                  (unsigned)p_IOSurfaceGetHeightOfPlane(surf, 1), stride_uv);
        }
    }
    for (int i = 0; i < H6_NUM_SLOTS; i++) {

        CFMutableDictionaryRef bgra_attrs = dict_create();
        dict_set_i32(bgra_attrs, *p_kCVPixelBufferWidthKey, (int32_t)st->preview_w);
        dict_set_i32(bgra_attrs, *p_kCVPixelBufferHeightKey, (int32_t)st->preview_h);
        dict_set_i32(bgra_attrs, *p_kCVPixelBufferPixelFormatTypeKey, 0x42475241 );
        dict_set_i32(bgra_attrs, *p_kCVPixelBufferBytesPerRowAlignmentKey, 64);
        p_CFDictionarySetValue(bgra_attrs, *p_kCVPixelBufferIOSurfacePropertiesKey, io_props);
        CVPixelBufferRef bpb = NULL;
        if (p_CVPixelBufferCreate(NULL, st->preview_w, st->preview_h, 0x42475241, bgra_attrs, &bpb) == 0 && bpb) {
            st->slots[i].bgra_pb   = bpb;
            st->slots[i].bgra_surf = p_CVPixelBufferGetIOSurface(bpb);
        }
        p_CFRelease(bgra_attrs);

    }
    p_CFRelease(io_props);
    p_CFRelease(pb_attrs);

    CVPixelBufferRef fd_pb = st->slots[0].bgra_pb ? st->slots[0].bgra_pb : st->slots[0].pb;
    OSStatus err = p_CMVideoFormatDescriptionCreateForImageBuffer(NULL, fd_pb, &st->active_fmt_desc);
    if (err != 0 || !st->active_fmt_desc) {
        h6log("[h6isp] FAIL: CMVideoFormatDescriptionCreateForImageBuffer err=%d\n", (int)err);
        pthread_mutex_unlock(&st->lock);
        return err ? err : -1;
    }

    pthread_mutex_lock(&dev->isp_lock);
    if (isp_ensure_powered_locked(dev) != 0 || isp_ensure_setfile_locked(st) != 0) {
        pthread_mutex_unlock(&dev->isp_lock);
        goto fail_release_slots;
    }

    uint64_t s_in[4] = { st->channel, 1, 0, 0 };
    kern_return_t kr = p_IOConnectCallScalarMethod(dev->conn, 21, s_in, 3, NULL, NULL);
    h6log("[h6isp] sel 21 (EnableSensorPower ch=%u on): kr=0x%08x\n", st->channel, (uint32_t)kr);
    if (kr != 0) {
        pthread_mutex_unlock(&dev->isp_lock);
        goto fail_release_slots;
    }

    H6ISPPreset preset;
    choose_isp_preset(st->channel, out_w, out_h, &preset);
    h6log("[h6isp] ch=%u preset: cfgIdx=%u fes=%d scCrop=%ux%u out=%ux%u stride=%u/%u cr=%u\n",
          st->channel, preset.cfg_idx, preset.use_fes, preset.sc_crop_w, preset.sc_crop_h,
          out_w, out_h, stride_y, stride_uv, (out_pf == PIXFMT_420F) ? 1u : 0u);

    {
        struct __attribute__((packed)) { uint32_t r; uint16_t op, pad; uint32_t ch, cfgIdx; }
            c107 = {0, 0x0107, 0, st->channel, preset.cfg_idx};
        if (isp_send_cmd(dev->conn, &c107, sizeof(c107), "SelectSensorCfg") != 0) goto fail_sensor_off;

        if (preset.use_fes) {
            struct __attribute__((packed)) { uint32_t r; uint16_t op, pad; uint32_t ch, w, h; }
                c901 = {0, 0x0901, 0, st->channel, preset.fes_out_w, preset.fes_out_h};
            if (isp_send_cmd(dev->conn, &c901, sizeof(c901), "SetFESOutSize") != 0) goto fail_sensor_off;

            struct __attribute__((packed)) { uint32_t r; uint16_t op, pad; uint32_t ch, x, y, w, h; }
                c900 = {0, 0x0900, 0, st->channel, preset.fes_crop_x, preset.fes_crop_y, preset.fes_crop_w, preset.fes_crop_h};
            if (isp_send_cmd(dev->conn, &c900, sizeof(c900), "SetFESCrop") != 0) goto fail_sensor_off;
        }

        struct __attribute__((packed)) { uint32_t r; uint16_t op, pad; uint32_t ch, x, y, w, h; }
            c801 = {0, 0x0801, 0, st->channel, preset.sc_crop_x, preset.sc_crop_y, preset.sc_crop_w, preset.sc_crop_h};
        if (isp_send_cmd(dev->conn, &c801, sizeof(c801), "SetScalerCrop") != 0) goto fail_sensor_off;

        uint32_t cr_flag = photo ? 0u : (out_pf == PIXFMT_420F) ? 1u : 0u;
        struct __attribute__((packed)) {
            uint32_t r; uint16_t op, pad; uint32_t ch, w, h, colorRange, outFmt, s0, s1, r2, arg7;
        } cb01 = {0, 0x0b01, 0, st->channel, out_w, out_h, cr_flag, 0, stride_y, stride_uv, 0, 0};
        if (isp_send_cmd(dev->conn, &cb01, sizeof(cb01), "SetOutputFormat") != 0) goto fail_sensor_off;

        struct __attribute__((packed)) { uint32_t r; uint16_t op, pad; uint32_t ch, en; }
            c10e = {0, 0x010e, 0, st->channel, 1};
        if (isp_send_cmd(dev->conn, &c10e, sizeof(c10e), "EnableOutput") != 0) goto fail_sensor_off;

        struct __attribute__((packed)) { uint32_t r; uint16_t op, pad; uint32_t ch; }
            c10f = {0, 0x010f, 0, st->channel};
        if (isp_send_cmd(dev->conn, &c10f, sizeof(c10f), "CommitConfig") != 0) goto fail_sensor_off;
    }

    {
        uint8_t cfg_info[0x74];
        memset(cfg_info, 0, sizeof(cfg_info));
        size_t cfg_info_len = sizeof(cfg_info);
        s_in[0] = st->channel;
        s_in[1] = preset.cfg_idx;
        kr = p_IOConnectCallMethod(dev->conn, 31, s_in, 2, NULL, 0,
                                   NULL, NULL, cfg_info, &cfg_info_len);
        st->pool_id = 0;
        if (kr == 0 && cfg_info_len >= 0x14) {
            memcpy(&st->pool_id, cfg_info + 0x10, 4);
        }
        h6log("[h6isp] sel 31 (GetSensorConfigInfo ch=%u cfg=%u): kr=0x%08x poolID=%u\n",
              st->channel, preset.cfg_idx, (uint32_t)kr, st->pool_id);
    }

    {
        struct H6ISPSendBufferArgs bufs[H6_NUM_SLOTS];
        memset(bufs, 0, sizeof(bufs));
        for (int i = 0; i < slots; i++) {
            bufs[i].callback  = (uint64_t)(uintptr_t)on_frame_done;
            bufs[i].refcon    = (uint64_t)(uintptr_t)&st->slots[i];
            bufs[i].surfaceID = st->slots[i].sid;
            bufs[i].width     = out_w;
            bufs[i].height    = out_h;
            bufs[i].format    = 0;
            bufs[i].channel   = st->pool_id;
            bufs[i].pad       = 0;
            st->slots[i].in_isp = 1;
        }
        uint64_t async_ref[8];
        memset(async_ref, 0, sizeof(async_ref));
        kr = p_IOConnectCallAsyncMethod(dev->conn, 5, dev->wake_port, async_ref, 8,
                                        NULL, 0, bufs, slots * sizeof(bufs[0]),
                                        NULL, NULL, NULL, NULL);
        h6log("[h6isp] sel 5 (SendBuffers x%d ch=%u pool=%u): kr=0x%08x\n",
              slots, st->channel, st->pool_id, (uint32_t)kr);
        if (kr != 0) {
            for (int i = 0; i < H6_NUM_SLOTS; i++) st->slots[i].in_isp = 0;
            goto fail_sensor_off;
        }
    }

    st->running = 1;
    dev->active_stream_count++;

    {
        struct __attribute__((packed)) { uint32_t r; uint16_t op, pad; uint32_t ch; }
            c100 = {0, 0x0100, 0, st->channel};
        kr = isp_send_cmd(dev->conn, &c100, sizeof(c100), "StartCamera");
        if (kr != 0) {
            st->running = 0;
            dev->active_stream_count--;
            goto fail_sensor_off;
        }

        if (st->ae_enabled) {
            struct __attribute__((packed)) { uint32_t r; uint16_t op, pad; uint32_t ch; }
                c200 = {0, 0x0200, 0, st->channel};
            isp_send_cmd(dev->conn, &c200, sizeof(c200), "EnableAE");
            if (st->channel == 0 && out_w == 4032 && out_h == 3024) {

                uint32_t bias[5] = {0, 0x0204, 0, 158, 0};
                if (!isp_send_cmd(dev->conn, bias, sizeof(bias), "RearExposureBias"))
                    st->rear_target = bias[3];
            }
        }
        if (st->awb_enabled) {
            struct __attribute__((packed)) { uint32_t r; uint16_t op, pad; uint32_t ch; }
                c300 = {0, 0x0300, 0, st->channel};
            isp_send_cmd(dev->conn, &c300, sizeof(c300), "EnableAWB");
        }
        if (st->channel == 0) {
            struct __attribute__((packed)) { uint32_t r; uint16_t op, pad; uint32_t ch; uint8_t en, mode; uint16_t pad2; }
                c840f = {0, 0x840f, 0, 0, 0, 0, 0};
            isp_send_cmd(dev->conn, &c840f, sizeof(c840f), "DisableCAF");
        }
    }

    pthread_mutex_unlock(&dev->isp_lock);
    pthread_mutex_unlock(&st->lock);

    if (p_kFigCaptureStreamNotification_StreamStarted) {
        p_CMNotificationCenterPostNotification(
            p_FigCaptureDeviceGetNotificationCenter(),
            *p_kFigCaptureStreamNotification_StreamStarted,
            st->self_ref,
            NULL);
        h6log("[h6isp] posted StreamStarted for ch=%u\n", st->channel);
    }
    return 0;

fail_sensor_off:
    {
        uint64_t off_in[3] = { st->channel, 0, 0 };
        p_IOConnectCallScalarMethod(dev->conn, 21, off_in, 3, NULL, NULL);
    }
    pthread_mutex_unlock(&dev->isp_lock);
fail_release_slots:
    for (int i = 0; i < H6_NUM_SLOTS; i++) {
        if (st->slots[i].pb) { p_CFRelease(st->slots[i].pb); st->slots[i].pb = NULL; }
        st->slots[i].surf   = NULL;
        st->slots[i].sid    = 0;
        st->slots[i].in_isp = 0;
    }
    pthread_mutex_unlock(&st->lock);
    return -1;
}

static OSStatus h6_stream_stop(FigCaptureStreamRef streamRef) {
    H6Stream *st = (H6Stream *)p_CMBaseObjectGetDerivedStorage(streamRef);
    if (!st || !st->dev) return kFigBaseObjectError_InvalidParameter;
    H6Device *dev = st->dev;

    h6log("[h6isp] === StreamStop ch=%u (frames=%u stills=%u) ===\n",
          st->channel, st->frame_count, st->still_count);

    pthread_mutex_lock(&st->lock);
    if (!st->running) {
        pthread_mutex_unlock(&st->lock);
        return 0;
    }
    st->running = 0;
    st->still_pending = 0;
    pthread_mutex_unlock(&st->lock);

    pthread_mutex_lock(&dev->isp_lock);
    if (dev->isp_opened && dev->conn) {
        struct __attribute__((packed)) { uint32_t r; uint16_t op, pad; uint32_t ch; }
            c101 = {0, 0x0101, 0, st->channel};
        isp_send_cmd_ex(dev->conn, &c101, sizeof(c101), 3, "StopCamera");

        uint64_t off_in[3] = { st->channel, 0, 0 };
        kern_return_t kr = p_IOConnectCallScalarMethod(dev->conn, 21, off_in, 3, NULL, NULL);
        h6log("[h6isp] sel 21 (EnableSensorPower ch=%u off): kr=0x%08x\n", st->channel, (uint32_t)kr);
    }
    if (dev->active_stream_count > 0) dev->active_stream_count--;
    pthread_mutex_unlock(&dev->isp_lock);

    usleep(30000);

    pthread_mutex_lock(&st->lock);
    if (st->preview_queue) p_CMBufferQueueReset(st->preview_queue);
    if (st->still_queue)   p_CMBufferQueueReset(st->still_queue);
    for (int i = 0; i < H6_NUM_SLOTS; i++) {
        if (st->slots[i].pb) {
            p_CFRelease(st->slots[i].pb);
            st->slots[i].pb = NULL;
        }
        if (st->slots[i].bgra_pb) {
            p_CFRelease(st->slots[i].bgra_pb);
            st->slots[i].bgra_pb = NULL;
        }
        st->slots[i].surf      = NULL;
        st->slots[i].bgra_surf = NULL;
        st->slots[i].sid       = 0;
        st->slots[i].in_isp    = 0;
    }
    pthread_mutex_unlock(&st->lock);

    if (p_kFigCaptureStreamNotification_StreamStopped) {
        p_CMNotificationCenterPostNotification(
            p_FigCaptureDeviceGetNotificationCenter(),
            *p_kFigCaptureStreamNotification_StreamStopped,
            st->self_ref,
            NULL);
        h6log("[h6isp] posted StreamStopped for ch=%u\n", st->channel);
    }
    return 0;
}

#endif

static OSStatus h6_stream_copy_property(CMBaseObjectRef obj, CFStringRef key,
                                        CFAllocatorRef alloc, void *valueOut) {
    (void)alloc;
    if (valueOut) *(CFTypeRef *)valueOut = NULL;
    H6Stream *st = (H6Stream *)p_CMBaseObjectGetDerivedStorage(obj);
    if (!st || !key || !valueOut) return kFigBaseObjectError_InvalidParameter;

    char kname[128];
    cfstr_to_cstr(key, kname, sizeof(kname));

    if (key_eq(key, p_kFigCaptureStreamProperty_PortType)) {
        CFStringRef pt = (st->channel == 0) ? *p_kFigCapturePortType_Camera
                                            : *p_kFigCapturePortType_FrontFacingCamera;
        *(CFTypeRef *)valueOut = p_CFRetain(pt);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> %s\n", st->channel, kname,
              (st->channel == 0) ? "Back" : "Front");
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_SupportedFormatsArray)) {
        *(CFTypeRef *)valueOut = p_CFRetain(st->supported_formats_array);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> %d formats\n", st->channel, kname, st->num_formats);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_FormatIndex)) {
        *(CFTypeRef *)valueOut = p_CFNumberCreate(NULL, kCFNumberSInt32Type, &st->format_index);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> %d\n", st->channel, kname, st->format_index);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_FormatDescription)) {
        int idx = (st->format_index >= 0 && st->format_index < st->num_formats) ? st->format_index : 0;
        CMVideoFormatDescriptionRef fd = st->active_fmt_desc ? st->active_fmt_desc : st->formats[idx].fmt_desc;
        *(CFTypeRef *)valueOut = p_CFRetain(fd);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> idx=%d\n", st->channel, kname, idx);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_BufferQueue)) {
        *(CFTypeRef *)valueOut = p_CFRetain(st->preview_queue);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> %p\n", st->channel, kname, st->preview_queue);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_StillImageBufferQueue)) {
        *(CFTypeRef *)valueOut = p_CFRetain(st->still_queue);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> %p\n", st->channel, kname, st->still_queue);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_AlternateOutputSize)) {
        CFMutableDictionaryRef d = dict_create();
        int idx = (st->format_index >= 0 && st->format_index < st->num_formats) ? st->format_index : 0;
        int32_t w = (int32_t)(st->alt_w ? st->alt_w : st->formats[idx].width);
        int32_t h = (int32_t)(st->alt_h ? st->alt_h : st->formats[idx].height);
        if (p_kFigCaptureStreamPropertyValue_OutputWidth)  dict_set_i32(d, *p_kFigCaptureStreamPropertyValue_OutputWidth, w);
        if (p_kFigCaptureStreamPropertyValue_OutputHeight) dict_set_i32(d, *p_kFigCaptureStreamPropertyValue_OutputHeight, h);
        *(CFTypeRef *)valueOut = d;
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> %dx%d\n", st->channel, kname, w, h);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_AlternateOutputSizeLimits)) {
        CFMutableDictionaryRef d = dict_create();
        if (p_kFigCaptureStreamPropertyValue_OutputWidthMinimum)  dict_set_i32(d, *p_kFigCaptureStreamPropertyValue_OutputWidthMinimum, 160);
        if (p_kFigCaptureStreamPropertyValue_OutputWidthMaximum)  dict_set_i32(d, *p_kFigCaptureStreamPropertyValue_OutputWidthMaximum, 1920);
        if (p_kFigCaptureStreamPropertyValue_OutputHeightMinimum) dict_set_i32(d, *p_kFigCaptureStreamPropertyValue_OutputHeightMinimum, 120);
        if (p_kFigCaptureStreamPropertyValue_OutputHeightMaximum) dict_set_i32(d, *p_kFigCaptureStreamPropertyValue_OutputHeightMaximum, 1080);
        *(CFTypeRef *)valueOut = d;
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> 320..1920 x 240..1080\n", st->channel, kname);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_ModuleInfo)) {

        CFMutableDictionaryRef d = dict_create();
        int32_t sid = (st->channel == 0) ? 0x0149 : 0x9760;
        if (p_kFigCapturePropertyValue_SensorID)
            dict_set_i32(d, *p_kFigCapturePropertyValue_SensorID, sid);
        if (p_kFigCapturePropertyValue_ModuleIntegratorInfo)
            dict_set_i32(d, *p_kFigCapturePropertyValue_ModuleIntegratorInfo, 5);
        *(CFTypeRef *)valueOut = d;
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> SensorID=0x%04x\n", st->channel, kname, sid);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_ColorRange)) {
        CFStringRef *cr = st->color_range_full ? p_kFigCapturePropertyValue_ColorRangeFull
                                               : p_kFigCapturePropertyValue_ColorRangeSDVideo;
        if (cr && *cr) {
            *(CFTypeRef *)valueOut = p_CFRetain(*cr);
            h6log("[h6isp] Stream[%u] CopyProperty(%s) -> full=%d\n", st->channel, kname, st->color_range_full);
            return 0;
        }
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_MinimumFrameRate)) {
        *(CFTypeRef *)valueOut = p_CFNumberCreate(NULL, kCFNumberSInt32Type, &st->min_fps);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> %d\n", st->channel, kname, st->min_fps);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_MaximumFrameRate)) {
        *(CFTypeRef *)valueOut = p_CFNumberCreate(NULL, kCFNumberSInt32Type, &st->max_fps);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> %d\n", st->channel, kname, st->max_fps);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_AEEnabled)) {
        *(CFTypeRef *)valueOut = p_CFRetain(st->ae_enabled ? *p_kCFBooleanTrue : *p_kCFBooleanFalse);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> %d\n", st->channel, kname, st->ae_enabled);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_AWBEnabled)) {
        *(CFTypeRef *)valueOut = p_CFRetain(st->awb_enabled ? *p_kCFBooleanTrue : *p_kCFBooleanFalse);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> %d\n", st->channel, kname, st->awb_enabled);
        return 0;
    }
    extern int strcmp(const char *, const char *);
#ifdef SKEUSE_D10
    if (st->channel == 0 && (key_eq(key, p_kFigCaptureStreamProperty_TorchLevel) || strcmp(kname, "TorchLevel") == 0)) {
        float lvl = (float)__atomic_load_n(&st->torch_milli, __ATOMIC_ACQUIRE) * 0.001f;
        *(CFTypeRef *)valueOut = p_CFNumberCreate(NULL, kCFNumberFloat32Type, &lvl);
        return 0;
    }
    if (st->channel == 0 && (key_eq(key, p_kFigCaptureStreamProperty_FlashMode) || strcmp(kname, "FlashMode") == 0)) {
        int32_t flash = __atomic_load_n(&st->flash_mode, __ATOMIC_ACQUIRE);
        const char *mode = flash == 1 ? "ForceFlashOn" : flash == 2 ? "Auto" : "ForceFlashOff";
        *(CFTypeRef *)valueOut = p_CFStringCreateWithCString(NULL, mode, 0x08000100);
        return 0;
    }
#endif
    if (strcmp(kname, "ColorPrimaries") == 0 && p_kCVImageBufferColorPrimaries_ITU_R_709_2 && *p_kCVImageBufferColorPrimaries_ITU_R_709_2) {
        *(CFTypeRef *)valueOut = p_CFRetain(*p_kCVImageBufferColorPrimaries_ITU_R_709_2);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> ITU_R_709_2\n", st->channel, kname);
        return 0;
    }
    if (strcmp(kname, "TransferFunction") == 0 && p_kCVImageBufferTransferFunction_ITU_R_709_2 && *p_kCVImageBufferTransferFunction_ITU_R_709_2) {
        *(CFTypeRef *)valueOut = p_CFRetain(*p_kCVImageBufferTransferFunction_ITU_R_709_2);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> ITU_R_709_2\n", st->channel, kname);
        return 0;
    }
    if (strcmp(kname, "YCbCrMatrix") == 0 && p_kCVImageBufferYCbCrMatrix_ITU_R_601_4 && *p_kCVImageBufferYCbCrMatrix_ITU_R_601_4) {
        int idx = (st->format_index >= 0 && st->format_index < st->num_formats) ? st->format_index : 0;
        CFStringRef *mat = (st->formats[idx].height >= 720 && p_kCVImageBufferYCbCrMatrix_ITU_R_709_2 && *p_kCVImageBufferYCbCrMatrix_ITU_R_709_2)
                               ? p_kCVImageBufferYCbCrMatrix_ITU_R_709_2
                               : p_kCVImageBufferYCbCrMatrix_ITU_R_601_4;
        *(CFTypeRef *)valueOut = p_CFRetain(*mat);
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> matrix\n", st->channel, kname);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureProperty_SupportedPropertiesDictionary)) {
        CFMutableDictionaryRef d = dict_create();
        add_supported_prop(d, p_kFigCaptureStreamProperty_PortType, p_kFigCapturePropertyReadWriteStatus_ReadOnly, p_kFigCapturePropertyType_String);
        add_supported_prop(d, p_kFigCaptureStreamProperty_SupportedFormatsArray, p_kFigCapturePropertyReadWriteStatus_ReadOnly, p_kFigCapturePropertyType_Collection);
        add_supported_prop(d, p_kFigCaptureStreamProperty_FormatIndex, p_kFigCapturePropertyReadWriteStatus_ReadWrite, p_kFigCapturePropertyType_Number);
        add_supported_prop(d, p_kFigCaptureStreamProperty_FormatDescription, p_kFigCapturePropertyReadWriteStatus_ReadOnly, p_kFigCapturePropertyType_FormatDescription);
        add_supported_prop(d, p_kFigCaptureStreamProperty_BufferQueue, p_kFigCapturePropertyReadWriteStatus_ReadOnly, p_kFigCapturePropertyType_BufferQueue);
        add_supported_prop(d, p_kFigCaptureStreamProperty_StillImageBufferQueue, p_kFigCapturePropertyReadWriteStatus_ReadOnly, p_kFigCapturePropertyType_BufferQueue);
        add_supported_prop(d, p_kFigCaptureStreamProperty_StillImageCaptureNow, p_kFigCapturePropertyReadWriteStatus_WriteOnly, p_kFigCapturePropertyType_Collection);
        add_supported_prop(d, p_kFigCaptureStreamProperty_AlternateOutputSize, p_kFigCapturePropertyReadWriteStatus_ReadWrite, p_kFigCapturePropertyType_Collection);
        add_supported_prop(d, p_kFigCaptureStreamProperty_AlternateOutputSizeLimits, p_kFigCapturePropertyReadWriteStatus_ReadOnly, p_kFigCapturePropertyType_Collection);
        add_supported_prop(d, p_kFigCaptureStreamProperty_ModuleInfo, p_kFigCapturePropertyReadWriteStatus_ReadOnly, p_kFigCapturePropertyType_Collection);
        add_supported_prop(d, p_kFigCaptureStreamProperty_ColorRange, p_kFigCapturePropertyReadWriteStatus_ReadWrite, p_kFigCapturePropertyType_String);
        add_supported_prop(d, p_kFigCaptureStreamProperty_MinimumFrameRate, p_kFigCapturePropertyReadWriteStatus_ReadWrite, p_kFigCapturePropertyType_Number);
        add_supported_prop(d, p_kFigCaptureStreamProperty_MaximumFrameRate, p_kFigCapturePropertyReadWriteStatus_ReadWrite, p_kFigCapturePropertyType_Number);
        add_supported_prop(d, p_kFigCaptureStreamProperty_AEEnabled, p_kFigCapturePropertyReadWriteStatus_ReadWrite, p_kFigCapturePropertyType_Boolean);
        add_supported_prop(d, p_kFigCaptureStreamProperty_AWBEnabled, p_kFigCapturePropertyReadWriteStatus_ReadWrite, p_kFigCapturePropertyType_Boolean);
        add_supported_prop(d, p_kFigCaptureStreamProperty_AutoFocusNow, p_kFigCapturePropertyReadWriteStatus_WriteOnly, p_kFigCapturePropertyType_Boolean);
#ifdef SKEUSE_D10
        if (st->channel == 0) {
            add_supported_prop(d, p_kFigCaptureStreamProperty_TorchLevel, p_kFigCapturePropertyReadWriteStatus_ReadWrite, p_kFigCapturePropertyType_Number);
            add_supported_prop(d, p_kFigCaptureStreamProperty_FlashMode, p_kFigCapturePropertyReadWriteStatus_ReadWrite, p_kFigCapturePropertyType_String);
        }
#endif
        *(CFTypeRef *)valueOut = d;
        h6log("[h6isp] Stream[%u] CopyProperty(%s) -> dict\n", st->channel, kname);
        return 0;
    }

    h6log("[h6isp] Stream[%u] CopyProperty(%s) -> NOT FOUND (-12784)\n", st->channel, kname);
    return kFigBaseObjectError_PropertyNotFound;
}

#ifdef SKEUSE_D10

static void stream_send_3a_cmd(H6Stream *st, uint16_t op, const char *name) {
    (void)st; (void)op; (void)name;
}
#else
static void stream_send_3a_cmd(H6Stream *st, uint16_t opcode, const char *name) {
    H6Device *dev = st->dev;
    if (!dev) return;
    pthread_mutex_lock(&dev->isp_lock);
    if (dev->isp_opened && dev->conn && st->running) {
        struct __attribute__((packed)) { uint32_t r; uint16_t op, pad; uint32_t ch; }
            cmd = {0, opcode, 0, st->channel};
        isp_send_cmd(dev->conn, &cmd, sizeof(cmd), name);
    }
    pthread_mutex_unlock(&dev->isp_lock);
}
#endif

#ifdef SKEUSE_D10
static int32_t cf_to_flash_mode(CFTypeRef value) {
    extern int strcmp(const char *, const char *);
    if (!value) return 0;
    int32_t m = 0;
    if (cf_to_i32(value, &m)) return m;
    if (p_CFGetTypeID(value) == p_CFStringGetTypeID()) {
        char s[64];
        cfstr_to_cstr((CFStringRef)value, s, sizeof(s));
        if (strcmp(s, "ForceFlashOn") == 0 || strcmp(s, "On") == 0 || strcmp(s, "FlashModeOn") == 0 || strcmp(s, "1") == 0) return 1;
        if (strcmp(s, "Auto") == 0 || strcmp(s, "FlashModeAuto") == 0 || strcmp(s, "2") == 0) return 2;
    }
    return 0;
}
#endif

static OSStatus h6_stream_set_property(CMBaseObjectRef obj, CFStringRef key, CFTypeRef value) {
    H6Stream *st = (H6Stream *)p_CMBaseObjectGetDerivedStorage(obj);
    if (!st || !key) return kFigBaseObjectError_InvalidParameter;

    char kname[128];
    cfstr_to_cstr(key, kname, sizeof(kname));

    if (key_eq(key, p_kFigCaptureStreamProperty_FormatIndex)) {
        int32_t idx = 0;
        if (cf_to_i32(value, &idx) && idx >= 0 && idx < st->num_formats) {
            st->format_index = idx;
            st->alt_w = 0;
            st->alt_h = 0;
            h6log("[h6isp] Stream[%u] SetProperty(%s) = %d (%ux%u)\n",
                  st->channel, kname, idx, st->formats[idx].width, st->formats[idx].height);
            return 0;
        }
        h6log("[h6isp] Stream[%u] SetProperty(%s) invalid idx=%d\n", st->channel, kname, idx);
        return kFigBaseObjectError_InvalidParameter;
    }

    if (key_eq(key, p_kFigCaptureStreamProperty_AlternateOutputSize)) {
        if (!value) {
            st->alt_w = 0;
            st->alt_h = 0;
            h6log("[h6isp] Stream[%u] SetProperty(%s) = NULL (cleared)\n", st->channel, kname);
            return 0;
        }
        if (p_CFGetTypeID(value) == p_CFDictionaryGetTypeID()) {
            CFDictionaryRef d = (CFDictionaryRef)value;
            int32_t w = 0, h = 0;
            if (p_kFigCaptureStreamPropertyValue_OutputWidth) {
                CFTypeRef vw = p_CFDictionaryGetValue(d, *p_kFigCaptureStreamPropertyValue_OutputWidth);
                cf_to_i32(vw, &w);
            }
            if (p_kFigCaptureStreamPropertyValue_OutputHeight) {
                CFTypeRef vh = p_CFDictionaryGetValue(d, *p_kFigCaptureStreamPropertyValue_OutputHeight);
                cf_to_i32(vh, &h);
            }
            if (w > 0 && h > 0) {
                st->alt_w = (uint32_t)w;
                st->alt_h = (uint32_t)h;
            }
            h6log("[h6isp] Stream[%u] SetProperty(%s) = %ux%u\n", st->channel, kname, st->alt_w, st->alt_h);
        }
        return 0;
    }

    if (key_eq(key, p_kFigCaptureStreamProperty_StillImageCaptureNow)) {
#ifdef SKEUSE_D10
        int32_t fl = __atomic_load_n(&st->flash_mode, __ATOMIC_ACQUIRE);
        if (value && p_CFGetTypeID(value) == p_CFDictionaryGetTypeID()) {
            CFStringRef fk = p_CFStringCreateWithCString(NULL, "FlashMode", 0x08000100);
            if (fk) {
                CFTypeRef fv = p_CFDictionaryGetValue((CFDictionaryRef)value, fk);
                if (fv) fl = cf_to_flash_mode(fv);
                p_CFRelease(fk);
            }
        }
        __atomic_store_n(&st->pending_still, (fl == 1 || fl == 2) ? (unsigned)fl + 1u : 1u, __ATOMIC_RELEASE);
#else
        pthread_mutex_lock(&st->lock);
        st->still_pending = 1;
        pthread_mutex_unlock(&st->lock);
#endif
        h6log("[h6isp] Stream[%u] SetProperty(%s) -> stillPending=1\n", st->channel, kname);
        return 0;
    }

    if (key_eq(key, p_kFigCaptureStreamProperty_ColorRange)) {
        st->color_range_set = 1;
        if (value && p_kFigCapturePropertyValue_ColorRangeFull &&
            p_CFEqual(value, *p_kFigCapturePropertyValue_ColorRangeFull)) {
            st->color_range_full = 1;
        } else {
            st->color_range_full = 0;
        }
        h6log("[h6isp] Stream[%u] SetProperty(%s) -> full=%d\n", st->channel, kname, st->color_range_full);
        return 0;
    }

    if (key_eq(key, p_kFigCaptureStreamProperty_MinimumFrameRate)) {
        int32_t v = 1;
        cf_to_i32(value, &v);
        st->min_fps = v;
        h6log("[h6isp] Stream[%u] SetProperty(%s) = %d\n", st->channel, kname, v);
        return 0;
    }

    if (key_eq(key, p_kFigCaptureStreamProperty_MaximumFrameRate)) {
        int32_t v = 30;
        cf_to_i32(value, &v);
        st->max_fps = v;
        h6log("[h6isp] Stream[%u] SetProperty(%s) = %d\n", st->channel, kname, v);
        return 0;
    }

    if (key_eq(key, p_kFigCaptureStreamProperty_AEEnabled)) {
        int32_t en = 1;
        cf_to_i32(value, &en);
        st->ae_enabled = en ? 1 : 0;
        stream_send_3a_cmd(st, en ? 0x0200 : 0x0201, en ? "EnableAE" : "DisableAE");
        h6log("[h6isp] Stream[%u] SetProperty(%s) = %d\n", st->channel, kname, st->ae_enabled);
        return 0;
    }

    if (key_eq(key, p_kFigCaptureStreamProperty_AWBEnabled)) {
        int32_t en = 1;
        cf_to_i32(value, &en);
        st->awb_enabled = en ? 1 : 0;
        stream_send_3a_cmd(st, en ? 0x0300 : 0x0301, en ? "EnableAWB" : "DisableAWB");
        h6log("[h6isp] Stream[%u] SetProperty(%s) = %d\n", st->channel, kname, st->awb_enabled);
        return 0;
    }

    if (key_eq(key, p_kFigCaptureStreamProperty_LockAENow)) {
        st->ae_locked = 1;
        stream_send_3a_cmd(st, 0x0201, "LockAE");
        h6log("[h6isp] Stream[%u] SetProperty(%s)\n", st->channel, kname);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_UnlockAENow)) {
        st->ae_locked = 0;
        stream_send_3a_cmd(st, 0x0200, "UnlockAE");
        h6log("[h6isp] Stream[%u] SetProperty(%s)\n", st->channel, kname);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_LockAWBNow)) {
        stream_send_3a_cmd(st, 0x0301, "LockAWB");
        h6log("[h6isp] Stream[%u] SetProperty(%s)\n", st->channel, kname);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureStreamProperty_UnlockAWBNow)) {
        stream_send_3a_cmd(st, 0x0300, "UnlockAWB");
        h6log("[h6isp] Stream[%u] SetProperty(%s)\n", st->channel, kname);
        return 0;
    }

    extern int strcmp(const char *, const char *);
#ifdef SKEUSE_D10
    if (st->channel == 0 && (key_eq(key, p_kFigCaptureStreamProperty_TorchLevel) || strcmp(kname, "TorchLevel") == 0 || strcmp(kname, "TorchMode") == 0)) {
        float lvl = 0.0f;
        if (value && p_CFGetTypeID(value) == p_CFNumberGetTypeID()) {
            p_CFNumberGetValue((CFNumberRef)value, kCFNumberFloat32Type, &lvl);
        } else if (value && p_CFGetTypeID(value) == p_CFStringGetTypeID()) {
            char s[32];
            cfstr_to_cstr((CFStringRef)value, s, sizeof(s));
            if (strcmp(s, "On") == 0 || strcmp(s, "1") == 0) lvl = 1.0f;
        }
        if (!(lvl >= 0.0f)) lvl = 0.0f;
        if (lvl > 1.0f) lvl = 1.0f;
        unsigned milli = (unsigned)(lvl * 1000.0f + 0.5f);
        pthread_mutex_lock(&st->lock);
        __atomic_store_n(&st->torch_milli, milli, __ATOMIC_RELEASE);
        if (st->running)
            __atomic_store_n(&st->pending_torch, 1, __ATOMIC_RELEASE);
        else
            d10_set_standalone_torch(st, milli);
        pthread_mutex_unlock(&st->lock);
        return 0;
    }
    if (st->channel == 0 && (key_eq(key, p_kFigCaptureStreamProperty_FlashMode) || strcmp(kname, "FlashMode") == 0)) {
        __atomic_store_n(&st->flash_mode, cf_to_flash_mode(value), __ATOMIC_RELEASE);
        return 0;
    }
#endif
    if (st->channel == 0 && st->dev && strcmp(kname, "AFWindowParams") == 0) {
        pthread_mutex_lock(&st->lock);
        st->focus_window_changed = true;
        pthread_mutex_unlock(&st->lock);
        return 0;
    }

    if (key_eq(key, p_kFigCaptureStreamProperty_AutoFocusNow)) {
#ifdef SKEUSE_D10
        if (!st->channel)
            __atomic_store_n(&st->pending_af, 1, __ATOMIC_RELEASE);
#else
        if (st->channel == 0 && st->dev) {
            pthread_mutex_lock(&st->lock);
            int err = 0;
            if (st->running) {

                if ((!st->focus_frames && !st->settle_frames) || st->focus_window_changed) {
                    h6log("[h6isp] AF request frame=%u window=%d\n",
                          st->frame_count, st->focus_window_changed);
                    err = start_sweep(st);
                }
                st->focus_window_changed = false;
            }
            pthread_mutex_unlock(&st->lock);
            return err;
        }
#endif

        if (p_kFigCaptureStreamNotification_AFOperationCompleted) {
            p_CMNotificationCenterPostNotification(
                p_FigCaptureDeviceGetNotificationCenter(),
                *p_kFigCaptureStreamNotification_AFOperationCompleted,
                st->self_ref,
                NULL);
        }
        h6log("[h6isp] Stream[%u] SetProperty(%s) -> posted AFCompleted\n", st->channel, kname);
        return 0;
    }

    h6log("[h6isp] Stream[%u] SetProperty(%s) -> ignored (noErr)\n", st->channel, kname);
    return 0;
}

__attribute__((unused)) static OSStatus h6_stream_invalidate(CMBaseObjectRef obj) {
    H6Stream *st = (H6Stream *)p_CMBaseObjectGetDerivedStorage(obj);
    if (!st) return 0;
    h6log("[h6isp] Stream[%u] Invalidate\n", st->channel);
#ifdef SKEUSE_D10
    if (st->running || st->child > 1) h6_stream_stop(obj);
    d10_stop_torch_child(st);
#else
    if (st->running) h6_stream_stop(obj);
#endif
    return 0;
}

static void h6_stream_finalize(CMBaseObjectRef obj) {
    H6Stream *st = (H6Stream *)p_CMBaseObjectGetDerivedStorage(obj);
    if (!st) return;
    h6log("[h6isp] Stream[%u] Finalize\n", st->channel);
#ifdef SKEUSE_D10
    if (st->running || st->child > 1) h6_stream_stop(obj);
    d10_stop_torch_child(st);
#else
    if (st->running) h6_stream_stop(obj);
#endif
    if (st->active_fmt_desc) { p_CFRelease(st->active_fmt_desc); st->active_fmt_desc = NULL; }
    if (st->preview_queue)   { p_CFRelease(st->preview_queue);   st->preview_queue = NULL; }
    if (st->still_queue)     { p_CFRelease(st->still_queue);     st->still_queue = NULL; }
    if (st->supported_formats_array) { p_CFRelease(st->supported_formats_array); st->supported_formats_array = NULL; }
    for (int i = 0; i < st->num_formats; i++) {
        if (st->formats[i].fmt_desc) { p_CFRelease(st->formats[i].fmt_desc); st->formats[i].fmt_desc = NULL; }
        if (st->formats[i].dict)     { p_CFRelease(st->formats[i].dict);     st->formats[i].dict = NULL; }
    }
    pthread_mutex_destroy(&st->lock);
}

static const CMBaseClass kH6StreamBaseClass = {
    1,
    sizeof(H6Stream),
    NULL,
    h6_stream_finalize,
    NULL,
    NULL,
    h6_stream_copy_property,
    h6_stream_set_property,
    NULL
};

static const FigCaptureStreamVTable kH6StreamDerivedVTable = {
    1,
    h6_stream_start,
    h6_stream_stop,
    NULL
};

static const CMBaseVTable kH6StreamVTable = {
    0,
    &kH6StreamBaseClass,
    &kH6StreamDerivedVTable
};

static int init_stream_formats(H6Stream *st, uint32_t channel) {
    typedef struct { uint32_t w, h, pf; int32_t min_fps, max_fps; } FmtSpec;
    static const FmtSpec kBackFormats[5] = {
        {  640,  480, PIXFMT_420V,  1, 30 },
        {  960,  540, PIXFMT_420V,  1, 30 },
        { 1280,  720, PIXFMT_420V,  1, 30 },
        { 1920, 1080, PIXFMT_420V,  1, 30 },
        { 3264, 2448, PIXFMT_420F, 15, 20 },
    };
    static const FmtSpec kFrontFormats[5] = {
        {  640,  480, PIXFMT_420V,  1, 30 },
        {  352,  288, PIXFMT_420V,  1, 30 },
        {  960,  540, PIXFMT_420V,  1, 30 },
        { 1280,  720, PIXFMT_420V,  1, 30 },
        { 1280,  960, PIXFMT_420F, 15, 30 },
    };
    const FmtSpec *specs = (channel == 0) ? kBackFormats : kFrontFormats;
    st->num_formats = 5;

    CFMutableArrayRef arr = p_CFArrayCreateMutable(NULL, 5, p_kCFTypeArrayCallBacks);
    if (!arr) return -1;

    for (int i = 0; i < 5; i++) {
        CMVideoFormatDescriptionRef fdesc = NULL;
        OSStatus err = p_CMVideoFormatDescriptionCreate(
            NULL, specs[i].pf, (int32_t)specs[i].w, (int32_t)specs[i].h, NULL, &fdesc);
        if (err != 0 || !fdesc) {
            h6log("[h6isp] FAIL: CMVideoFormatDescriptionCreate ch=%u [%d] err=%d\n", channel, i, (int)err);
            p_CFRelease(arr);
            return -1;
        }
        CFMutableDictionaryRef d = dict_create();
        p_CFDictionarySetValue(d, *p_kFigSupportedFormat_FormatDescription, fdesc);
        dict_set_i32(d, *p_kFigSupportedFormat_VideoMinFrameRate, specs[i].min_fps);
        dict_set_i32(d, *p_kFigSupportedFormat_VideoMaxFrameRate, specs[i].max_fps);
        if (p_kFigSupportedFormat_VideoIsBinned)
            p_CFDictionarySetValue(d, *p_kFigSupportedFormat_VideoIsBinned, *p_kCFBooleanFalse);
        if (p_kFigSupportedFormat_VideoScaleFactor)
            dict_set_f32(d, *p_kFigSupportedFormat_VideoScaleFactor, 1.0f);

        st->formats[i].width    = specs[i].w;
        st->formats[i].height   = specs[i].h;
        st->formats[i].pixfmt   = specs[i].pf;
        st->formats[i].min_fps  = specs[i].min_fps;
        st->formats[i].max_fps  = specs[i].max_fps;
        st->formats[i].fmt_desc = fdesc;
        st->formats[i].dict     = d;

        p_CFArrayAppendValue(arr, d);
    }

    st->supported_formats_array = arr;
    return 0;
}

static OSStatus create_h6_stream(CFAllocatorRef alloc, H6Device *dev, uint32_t channel,
                                 FigCaptureStreamRef *outStream) {
    FigCaptureStreamRef sref = NULL;
    OSStatus err = p_CMDerivedObjectCreate(alloc, &kH6StreamVTable,
                                           p_FigCaptureStreamGetClassID(), &sref);
    if (err != 0 || !sref) {
        h6log("[h6isp] FAIL: CMDerivedObjectCreate(Stream ch=%u) err=%d\n", channel, (int)err);
        return err ? err : kFigBaseObjectError_AllocationFailed;
    }

    H6Stream *st = (H6Stream *)p_CMBaseObjectGetDerivedStorage(sref);
    memset(st, 0, sizeof(*st));
    st->dev         = dev;
    st->self_ref    = sref;
    st->channel     = channel;
    st->format_index = 0;
    st->min_fps     = 15;
    st->max_fps     = 30;
    st->ae_enabled  = 1;
    st->awb_enabled = 1;
#ifdef SKEUSE_D10
    st->fd          = -1;
    st->torch_fd    = -1;
#endif
    pthread_mutex_init(&st->lock, NULL);

    if (init_stream_formats(st, channel) != 0) {
        p_CFRelease(sref);
        return kFigBaseObjectError_AllocationFailed;
    }

    const void *qcb = p_CMBufferQueueGetCallbacksForUnsortedSampleBuffers();
    err = p_CMBufferQueueCreate(alloc, 6, qcb, &st->preview_queue);
    if (err != 0 || !st->preview_queue) {
        h6log("[h6isp] FAIL: CMBufferQueueCreate(preview ch=%u) err=%d\n", channel, (int)err);
        p_CFRelease(sref);
        return err ? err : kFigBaseObjectError_AllocationFailed;
    }
    err = p_CMBufferQueueCreate(alloc, 4, qcb, &st->still_queue);
    if (err != 0 || !st->still_queue) {
        h6log("[h6isp] FAIL: CMBufferQueueCreate(still ch=%u) err=%d\n", channel, (int)err);
        p_CFRelease(sref);
        return err ? err : kFigBaseObjectError_AllocationFailed;
    }

    *outStream = sref;
    h6log("[h6isp] created Stream ch=%u (%p) previewQ=%p stillQ=%p\n",
          channel, sref, st->preview_queue, st->still_queue);
    return 0;
}

static OSStatus h6_device_copy_property(CMBaseObjectRef obj, CFStringRef key,
                                        CFAllocatorRef alloc, void *valueOut) {
    (void)alloc;
    if (valueOut) *(CFTypeRef *)valueOut = NULL;
    H6Device *dev = (H6Device *)p_CMBaseObjectGetDerivedStorage(obj);
    if (!dev || !key || !valueOut) return kFigBaseObjectError_InvalidParameter;

    char kname[128];
    cfstr_to_cstr(key, kname, sizeof(kname));

    if (key_eq(key, p_kFigCaptureDeviceProperty_StreamArray)) {
        *(CFTypeRef *)valueOut = p_CFRetain(dev->stream_array);
        h6log("[h6isp] Device CopyProperty(%s) -> 2 streams\n", kname);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureDeviceProperty_Clock)) {
        *(CFTypeRef *)valueOut = p_CFRetain(p_CMClockGetHostTimeClock());
        h6log("[h6isp] Device CopyProperty(%s) -> HostTimeClock\n", kname);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureDeviceProperty_FirmwareVersion)) {
        CFMutableDictionaryRef d = dict_create();
        if (p_kFigCaptureStreamPropertyValue_FirmwareName)
            dict_set_cstr(d, *p_kFigCaptureStreamPropertyValue_FirmwareName, "Poseidon-H8");
        if (p_kFigCaptureStreamPropertyValue_MetadataVersion)
            dict_set_i32(d, *p_kFigCaptureStreamPropertyValue_MetadataVersion, 1);
        *(CFTypeRef *)valueOut = d;
        h6log("[h6isp] Device CopyProperty(%s) -> Poseidon-H8\n", kname);
        return 0;
    }
    if (key_eq(key, p_kFigCaptureProperty_SupportedPropertiesDictionary)) {
        CFMutableDictionaryRef d = dict_create();
        add_supported_prop(d, p_kFigCaptureDeviceProperty_StreamArray, p_kFigCapturePropertyReadWriteStatus_ReadOnly, p_kFigCapturePropertyType_Collection);
        add_supported_prop(d, p_kFigCaptureDeviceProperty_Clock, p_kFigCapturePropertyReadWriteStatus_ReadOnly, p_kFigCapturePropertyType_Clock);
        add_supported_prop(d, p_kFigCaptureDeviceProperty_FirmwareVersion, p_kFigCapturePropertyReadWriteStatus_ReadOnly, p_kFigCapturePropertyType_Collection);
        *(CFTypeRef *)valueOut = d;
        h6log("[h6isp] Device CopyProperty(%s) -> dict\n", kname);
        return 0;
    }

    h6log("[h6isp] Device CopyProperty(%s) -> NOT FOUND (-12784)\n", kname);
    return kFigBaseObjectError_PropertyNotFound;
}

static OSStatus h6_device_set_property(CMBaseObjectRef obj, CFStringRef key, CFTypeRef value) {
    (void)obj;
    (void)value;
    char kname[128];
    cfstr_to_cstr(key, kname, sizeof(kname));
    h6log("[h6isp] Device SetProperty(%s) -> ignored (noErr)\n", kname);
    return 0;
}

#ifdef SKEUSE_D10

static void h6_device_shutdown_isp(H6Device *dev) { (void)dev; }
#else
static void h6_device_shutdown_isp(H6Device *dev) {
    if (!dev) return;
    pthread_mutex_lock(&dev->isp_lock);
    if (dev->isp_opened && dev->conn) {
        if (dev->isp_powered) {
            kern_return_t kr = p_IOConnectCallScalarMethod(dev->conn, 11, NULL, 0, NULL, NULL);
            h6log("[h6isp] sel 11 (ISP_PowerOffCamera): kr=0x%08x\n", (uint32_t)kr);
            dev->isp_powered = 0;
        }
        p_IOConnectCallScalarMethod(dev->conn, 1, NULL, 0, NULL, NULL);
        p_IOServiceClose(dev->conn);
        dev->conn = 0;
        dev->isp_opened = 0;
    }
    pthread_mutex_unlock(&dev->isp_lock);

    if (dev->rl_thread_started) {
        dev->rl_stop = 1;
        if (dev->rl) p_CFRunLoopStop(dev->rl);
        pthread_join(dev->rl_thread, NULL);
        dev->rl_thread_started = 0;
    }
}
#endif

__attribute__((unused)) static OSStatus h6_device_invalidate(CMBaseObjectRef obj) {
    H6Device *dev = (H6Device *)p_CMBaseObjectGetDerivedStorage(obj);
    if (!dev) return 0;
    h6log("[h6isp] Device Invalidate\n");
    for (int i = 0; i < H6_NUM_STREAMS; i++) {
        if (dev->streams[i]) h6_stream_stop(dev->streams[i]);
    }
    h6_device_shutdown_isp(dev);
    return 0;
}

static void h6_device_finalize(CMBaseObjectRef obj) {
    H6Device *dev = (H6Device *)p_CMBaseObjectGetDerivedStorage(obj);
    if (!dev) return;
    h6log("[h6isp] Device Finalize\n");
    for (int i = 0; i < H6_NUM_STREAMS; i++) {
        if (dev->streams[i]) h6_stream_stop(dev->streams[i]);
    }
    h6_device_shutdown_isp(dev);
    if (dev->stream_array) { p_CFRelease(dev->stream_array); dev->stream_array = NULL; }
    for (int i = 0; i < H6_NUM_STREAMS; i++) {
        if (dev->streams[i]) { p_CFRelease(dev->streams[i]); dev->streams[i] = NULL; }
    }
    pthread_mutex_destroy(&dev->isp_lock);
}

static const CMBaseClass kH6DeviceBaseClass = {
    1,
    sizeof(H6Device),
    NULL,
    h6_device_finalize,
    NULL,
    NULL,
    h6_device_copy_property,
    h6_device_set_property,
    NULL
};

static const uint32_t kH6EmptyDerived = 0;

static const CMBaseVTable kH6DeviceVTable = {
    0,
    &kH6DeviceBaseClass,
    &kH6EmptyDerived
};

__attribute__((visibility("default")))
OSStatus H6ISPCaptureDeviceCreate(CFAllocatorRef allocator,
                                  CFDictionaryRef options,
                                  FigCaptureDeviceRef *outDevice) {
    (void)options;
    h6log_init();
    h6log("[h6isp] ============================================================\n");
    h6log("[h6isp] H6ISPCaptureDeviceCreate(alloc=%p, outDevice=%p)\n", allocator, outDevice);

    if (!outDevice) return kFigBaseObjectError_InvalidParameter;
    *outDevice = NULL;

    if (resolve_all_symbols() != 0) {
        return -1;
    }

    FigCaptureDeviceRef devRef = NULL;
    OSStatus err = p_CMDerivedObjectCreate(allocator, &kH6DeviceVTable,
                                           p_FigCaptureDeviceGetClassID(), &devRef);
    if (err != 0 || !devRef) {
        h6log("[h6isp] FAIL: CMDerivedObjectCreate(Device) err=%d\n", (int)err);
        return err ? err : kFigBaseObjectError_AllocationFailed;
    }

    H6Device *dev = (H6Device *)p_CMBaseObjectGetDerivedStorage(devRef);
    memset(dev, 0, sizeof(*dev));
    pthread_mutex_init(&dev->isp_lock, NULL);

    CFMutableArrayRef arr = p_CFArrayCreateMutable(allocator, H6_NUM_STREAMS, p_kCFTypeArrayCallBacks);
    if (!arr) {
        p_CFRelease(devRef);
        return kFigBaseObjectError_AllocationFailed;
    }

    for (uint32_t ch = 0; ch < H6_NUM_STREAMS; ch++) {
        err = create_h6_stream(allocator, dev, ch, &dev->streams[ch]);
        if (err != 0) {
            p_CFRelease(arr);
            p_CFRelease(devRef);
            return err;
        }
        p_CFArrayAppendValue(arr, dev->streams[ch]);
    }
    dev->stream_array = arr;

    *outDevice = devRef;
    h6log("[h6isp] H6ISPCaptureDeviceCreate OK -> dev=%p (back=%p, front=%p)\n",
          devRef, dev->streams[0], dev->streams[1]);
    return 0;
}

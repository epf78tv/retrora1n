#include <string.h>
#include <unistd.h>
#include <stdint.h>
typedef const void *CFTypeRef;
typedef const void *CFStringRef;
typedef const void *CFAllocatorRef;
extern const CFTypeRef kCFBooleanTrue;
extern unsigned char CFStringGetCString(CFStringRef, char *, long, uint32_t);
extern CFTypeRef IORegistryEntryCreateCFProperty(uint32_t, CFStringRef, CFAllocatorRef, uint32_t);
extern const char *getprogname(void);

static CFTypeRef my_IORegistryEntryCreateCFProperty(uint32_t e, CFStringRef k, CFAllocatorRef a, uint32_t o) {
    CFTypeRef r = IORegistryEntryCreateCFProperty(e, k, a, o);
    char b[32];
    if (!r && k && CFStringGetCString(k, b, sizeof b, 0x08000100) && !strcmp(b, "DisablePowerForUILock")
        && getprogname() && !strcmp(getprogname(), "backboardd") && access("/private/var/tmp/skeuse_no_mtpower", F_OK))
        return kCFBooleanTrue;
    return r;
}
__attribute__((used)) static const struct { const void *r, *o; } _ip_mtpower
    __attribute__((section("__DATA,__interpose"))) = { (const void *)my_IORegistryEntryCreateCFProperty, (const void *)IORegistryEntryCreateCFProperty };

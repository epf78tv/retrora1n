#include <stdio.h>
#include <string.h>

extern void *IOServiceMatching(const char *);
extern unsigned IOServiceGetMatchingService(unsigned, void *);
extern void *IORegistryEntryCreateCFProperty(unsigned, void *, void *, unsigned);
extern int IOObjectRelease(unsigned);
extern void *CFStringCreateWithCString(void *, const char *, unsigned);
extern unsigned CFGetTypeID(void *);
extern unsigned CFStringGetTypeID(void);
extern int CFStringGetCString(void *, char *, long, unsigned);
extern void CFRelease(void *);

int main(void) {
    unsigned service = IOServiceGetMatchingService(0, IOServiceMatching("AppleBCMWLANBusInterfacePCIe"));
    if (!service)
        return 75;
    void *key = CFStringCreateWithCString(NULL, "vendor-id", 0x08000100);
    void *vendor = key ? IORegistryEntryCreateCFProperty(service, key, NULL, 0) : NULL;
    IOObjectRelease(service);
    if (key)
        CFRelease(key);
    if (!vendor)
        return 75;
    char value[32] = {0};
    int valid = CFGetTypeID(vendor) == CFStringGetTypeID() &&
                CFStringGetCString(vendor, value, sizeof(value), 0x08000100);
    CFRelease(vendor);
    if (!valid || (strcmp(value, "Murata") && strcmp(value, "USI")))
        return 69;
    puts(value);
    return 0;
}

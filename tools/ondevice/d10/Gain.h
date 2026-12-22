#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
typedef uint32_t U;
typedef void *P;
extern P CFStringCreateWithCString(P, const char *, U);
extern int CFStringGetCString(P, char *, long, U);
extern void CFRelease(P);
extern uint64_t mach_absolute_time(void);
typedef struct {
    volatile U magic, tick, level, media, ring, updates, starts, ends;
    volatile U fmt, flags, bits, channels, callbacks, frames, applied, nonzero, changes;
    char uid[48];
    volatile U speaker, nb, bytes, bufferchannels;
} State;
#define FLAG 0xd1070102u
#define TARGET "/private/var/db/skeuse-d10-camera/speaker.state"
static State *mapState(void) {
    int (*op)(const char *, int, ...) = dlsym(RTLD_DEFAULT, "open");
    P (*map)(P, unsigned, int, int, int, int64_t) = dlsym(RTLD_DEFAULT, "mmap");
    if (!op || !map)
        return 0;
    int fd = op(TARGET, 2);
    if (fd < 0)
        return 0;
    if (lseek(fd, 0, SEEK_END) < (off_t)sizeof(State)) {
        close(fd);
        return 0;
    }
    P p = map(NULL, 16384, 3, 1, fd, 0);
    close(fd);
    return p == (P)-1 ? 0 : p;
}

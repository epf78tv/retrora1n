#include "Gain.h"
static U level(float v) { return (U)(v * 65536.0f + 0.5f); }
int main(int argc, char **argv) {
    State *s = mapState();
    if (!s)
        return 1;
    if (argc > 1) {
        printf("magic=%x age=%ums level=%u media=%u ring=%u updates=%u start=%u end=%u uid=%.47s "
               "format=%x flags=%x bits=%u ch=%u callbacks=%u frames=%u gain=%u activeBlocks=%u "
               "changes=%u speaker=%u buffers=%u bytes=%u channels=%u\n",
               s->magic, ((U)mach_absolute_time() - s->tick) / 24000, s->level, s->media, s->ring,
               s->updates, s->starts, s->ends, s->uid, s->fmt, s->flags, s->bits, s->channels,
               s->callbacks, s->frames, s->applied, s->nonzero, s->changes, s->speaker, s->nb,
               s->bytes, s->bufferchannels);
        return 0;
    }
    dlopen("/System/Library/Frameworks/Foundation.framework/Foundation", RTLD_NOW | RTLD_GLOBAL);
    dlopen("/System/Library/PrivateFrameworks/Celestial.framework/Celestial",
           RTLD_NOW | RTLD_GLOBAL);
    dlopen("/System/Library/Frameworks/MediaToolbox.framework/MediaToolbox",
           RTLD_NOW | RTLD_GLOBAL);
    P (*cls)(const char *) = dlsym(RTLD_DEFAULT, "objc_getClass");
    P (*sel)(const char *) = dlsym(RTLD_DEFAULT, "sel_registerName");
    P (*msg)(P, P) = dlsym(RTLD_DEFAULT, "objc_msgSend");
    if (!cls || !sel || !msg)
        return 2;
    P pool = msg(cls("NSAutoreleasePool"), sel("new"));
    P sc = msg(cls("AVSystemController"), sel("sharedAVSystemController"));
    if (!sc)
        return 3;
    int (*get)(P, P, float *, P) = (void *)msg;
    int (*active)(P, P, float *, P *) = (void *)msg;
    P av = CFStringCreateWithCString(0, "Audio/Video", 0x08000100),
      ring = CFStringCreateWithCString(0, "Ringtone", 0x08000100);
    P getsel = sel("getVolume:forCategory:"), asel = sel("getActiveCategoryVolume:andName:");
    P toolbox = dlopen("/System/Library/Frameworks/AudioToolbox.framework/AudioToolbox", RTLD_NOW);
    int (*init)(P, P, P, P) = dlsym(toolbox, "AudioSessionInitialize");
    int (*info)(U, U *, P) = dlsym(toolbox, "AudioSessionGetProperty");
    if (!init || !info)
        return 4;
    init(0, 0, 0, 0);
    U prev = 0;
    for (;;) {
        P mini = msg(cls("NSAutoreleasePool"), sel("new"));
        float x = -1, a = -1, r = -1;
        P category = 0;
        if (active(sc, asel, &x, &category) && x >= 0 && x <= 1) {
            P route = 0;
            U size = sizeof route;
            char name[96] = {0};
            if (!info('rout', &size, &route) && route) {
                if (CFStringGetCString(route, name, sizeof name, 0x08000100)) {
                    int ext = strstr(name, "Head") || strstr(name, "Bluetooth") ||
                              strstr(name, "AirPlay") || strstr(name, "LineOut") ||
                              strstr(name, "USB") || strstr(name, "HDMI");
                    s->speaker = ext ? 2 : 1;
                }
                CFRelease(route);
            }
            U v = level(x);
            if (v != s->level)
                s->changes++;
            s->level = v;
            s->tick = (U)mach_absolute_time();
            s->updates++;
            s->magic = FLAG;
            if (!(s->updates % 12) || s->updates == 1) {
                if (get(sc, getsel, &a, av) && a >= 0 && a <= 1)
                    s->media = level(a);
                if (get(sc, getsel, &r, ring) && r >= 0 && r <= 1)
                    s->ring = level(r);
            }
        }
        msg(mini, sel("drain"));
        U cb = s->callbacks;
        usleep(cb == prev ? 120000 : 35000);
        prev = cb;
    }
    msg(pool, sel("drain"));
    return 0;
}

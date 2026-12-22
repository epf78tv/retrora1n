#include "Gain.h"
#include "dsp.h"
typedef int (*Proc)(U, const void *, const List *, const void *, List *, const void *, P);
typedef int (*Create)(U, Proc, P, P *);
typedef int (*Destroy)(U, P);
typedef struct {
    Proc callback;
    P client;
    P tag;
    U dev, bits, gain;
    U has_level, updates, live;
    uint64_t started, published;
    State *state;
} Speaker;
static Speaker speakers[8];
static const char *core = "/System/Library/Frameworks/CoreAudio.framework/CoreAudio";
static int output(U dev, const void *now, const List *in, const void *it, List *out, const void *ot,
                  P ctx) {
    Speaker *p = ctx;
    int rc = p->callback(dev, now, in, it, out, ot, p->client);
    if (!rc && out && p->dev == dev) {
        State *s = p->state;
        U v = s->level;
        uint64_t now = mach_absolute_time();
        U updates = s->updates;
        if (updates != p->updates) {
            p->updates = updates;
            p->published = now;
            p->live = 1;
        }
        int fresh = s->magic == FLAG && v <= GAIN_ONE &&
                    ((U)now - s->tick) < LEVEL_TIMEOUT_TICKS &&
                    now - p->published < LEVEL_TIMEOUT_TICKS;
        U route = s->speaker, target;
        if (route == 2 && !p->live)
            route = 0;
        if (fresh) {
            target = route == 2 ? GAIN_ONE : taper(v);
            if (route != 1 && route != 2 && target > GAIN_FALLBACK)
                target = GAIN_FALLBACK;
        } else if (p->has_level) {
            target = p->gain < GAIN_FALLBACK ? p->gain : GAIN_FALLBACK;
        } else {
            // Give Level three seconds to publish before using reduced-volume fallback.
            target = now - p->started < LEVEL_TIMEOUT_TICKS ? 0 : GAIN_FALLBACK;
        }
        s->nb = out->count;
        if (out->count) {
            s->bytes = out->b[0].bytes;
            s->bufferchannels = out->b[0].channels;
        }
        U active = 0, n = render(out, p->bits, p->gain, target, &active);
        if (n) {
            p->gain = target;
            p->has_level |= fresh;
            s->callbacks++;
            s->frames += n;
            s->applied = target;
            s->nonzero += active;
        }
    }
    return rc;
}
static int property(P h, U dev, U selector, U scope, P data, U sz) {
    int (*get)(U, U *, U, P, U *, P) = dlsym(h, "AudioObjectGetPropertyData");
    U attr[3] = {selector, scope, 0}, got = sz;
    return get && !get(dev, attr, 0, 0, &got, data) && got == sz;
}
static State *state;
int AudioDeviceCreateIOProcID(U dev, Proc proc, P arg, P *result) {
    P h = dlopen(core, RTLD_LAZY | RTLD_LOCAL);
    Create create = h ? dlsym(h, "AudioDeviceCreateIOProcID") : 0;
    if (!create || create == AudioDeviceCreateIOProcID)
        return -1;
    if (!state)
        state = mapState();
    State *s = state;
    P uid = 0;
    char name[48] = {0};
    Format f = {0};
    if (s && proc && result && property(h, dev, 'uid ', 'glob', &uid, sizeof uid) && uid) {
        CFStringGetCString(uid, name, sizeof name, 0x08000100);
        CFRelease(uid);
        if (!s->starts || !strcmp(name, "Speaker"))
            memcpy(s->uid, name, sizeof name);
        s->starts++;
        U stream = 0;
        if ((!strcmp(name, "VAD Aggregate Device UID 1") || !strcmp(name, "Speaker")) &&
            property(h, dev, 'stm#', 'outp', &stream, sizeof stream) &&
            property(h, stream, 'sfmt', 'glob', &f, sizeof f)) {
            s->fmt = f.format;
            s->flags = f.flags;
            s->bits = f.bits;
            s->channels = f.channels;
            if (f.format == 'lpcm' && f.rate == 48000 && !(f.flags & 2) &&
                (f.channels == 1 || f.channels == 2) && f.bits == 16 && (f.flags & 5) == 4 &&
                f.bpf == ((f.flags & 32) ? 1 : f.channels) * f.bits / 8) {
                for (int i = 0; i < 8; i++) {
                    Speaker *p = &speakers[i];
                    if (!__sync_bool_compare_and_swap(&p->dev, 0, dev))
                        continue;
                    p->callback = proc;
                    p->client = arg;
                    p->bits = f.bits;
                    p->gain = 0;
                    p->has_level = 0;
                    p->live = 0;
                    p->started = mach_absolute_time();
                    p->published = p->started;
                    p->updates = s->updates;
                    p->state = s;
                    int rc = create(dev, output, p, result);
                    if (rc)
                        p->dev = 0;
                    else
                        p->tag = *result;
                    return rc;
                }
            }
        }
    }
    return create(dev, proc, arg, result);
}
int AudioDeviceDestroyIOProcID(U dev, P id) {
    P h = dlopen(core, RTLD_LAZY | RTLD_LOCAL);
    Destroy destroy = h ? dlsym(h, "AudioDeviceDestroyIOProcID") : 0;
    if (!destroy || destroy == AudioDeviceDestroyIOProcID)
        return -1;
    int r = destroy(dev, id);
    if (!r)
        for (int i = 0; i < 8; i++)
            if (speakers[i].dev == dev && speakers[i].tag == id) {
                speakers[i].tag = 0;
                __sync_lock_release(&speakers[i].dev);
            }
    if (state)
        state->ends++;
    return r;
}

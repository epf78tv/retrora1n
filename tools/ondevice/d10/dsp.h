typedef struct {
    U channels, bytes;
    void *data;
} Buffer;
typedef struct {
    U count;
    Buffer b[1];
} List;
typedef struct {
    double rate;
    U format, flags, bpp, fpp, bpf, channels, bits, reserved;
} Format;

static U taper(U x) { return x >= 65536 ? 65536 : (U)(((uint64_t)x * x + 32768) >> 16); }
static U render(List *l, U bits, U initial, U goal, U *active) {
    if ((bits != 16 && bits != 32) || !l || l->count < 1 || l->count > 2 || initial > 65536 ||
        goal > 65536)
        return 0;
    U frames = 0;
    for (U i = 0; i < l->count; i++) {
        Buffer *b = &l->b[i];
        if (!b->data || !b->channels || b->channels > 2 || b->bytes > 131072 ||
            b->bytes % (bits / 8 * b->channels))
            return 0;
        U n = b->bytes / (bits / 8 * b->channels);
        if (!n || (i && frames != n))
            return 0;
        frames = n;
    }
    for (U j = 0; j < l->count; j++) {
        Buffer *b = &l->b[j];
        U len = frames < 240 ? frames : 240;
        for (U i = 0; i < frames; i++) {
            int g = i < len ? (int)initial + ((int)goal - (int)initial) * (int)(i + 1) / (int)len
                            : (int)goal;
            for (U c = 0; c < b->channels; c++) {
                U k = i * b->channels + c;
                if (bits == 16) {
                    int16_t *p = b->data;
                    if (p[k])
                        *active = 1;
                    p[k] = (int16_t)(((int64_t)p[k] * g) / 65536);
                } else {
                    float *p = b->data;
                    if (p[k] != 0)
                        *active = 1;
                    p[k] *= (float)g * (1.0f / 65536.0f);
                }
            }
        }
    }
    return frames;
}

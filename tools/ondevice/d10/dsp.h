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

enum { GAIN_ONE = 65536, GAIN_FALLBACK = GAIN_ONE / 4, GAIN_RAMP_FRAMES = 240,
       MAX_AUDIO_BYTES = 131072, LEVEL_TIMEOUT_TICKS = 72000000 };

static U taper(U x) { return x >= GAIN_ONE ? GAIN_ONE : (U)(((uint64_t)x * x + GAIN_ONE / 2) >> 16); }
static U render(List *l, U bits, U initial, U goal, U *active) {
    if ((bits != 16 && bits != 32) || !l || l->count < 1 || l->count > 2 || initial > GAIN_ONE ||
        goal > GAIN_ONE)
        return 0;
    U frames = 0;
    for (U i = 0; i < l->count; i++) {
        Buffer *b = &l->b[i];
        if (!b->data || !b->channels || b->channels > 2 || b->bytes > MAX_AUDIO_BYTES ||
            b->bytes % (bits / 8 * b->channels))
            return 0;
        U n = b->bytes / (bits / 8 * b->channels);
        if (!n || (i && frames != n))
            return 0;
        frames = n;
    }
    U ramp_frames = frames < GAIN_RAMP_FRAMES ? frames : GAIN_RAMP_FRAMES;
    for (U j = 0; j < l->count; j++) {
        Buffer *b = &l->b[j];
        for (U i = 0; i < frames; i++) {
            int g = i < ramp_frames ? (int)initial + ((int)goal - (int)initial) * (int)(i + 1) / (int)ramp_frames
                            : (int)goal;
            for (U c = 0; c < b->channels; c++) {
                U k = i * b->channels + c;
                if (bits == 16) {
                    int16_t *p = b->data;
                    if (p[k])
                        *active = 1;
                    p[k] = (int16_t)(((int64_t)p[k] * g) / GAIN_ONE);
                } else {
                    float *p = b->data;
                    if (p[k] != 0)
                        *active = 1;
                    p[k] *= (float)g * (1.0f / GAIN_ONE);
                }
            }
        }
    }
    return frames;
}

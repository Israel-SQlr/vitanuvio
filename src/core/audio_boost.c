#include "audio_boost.h"

void audio_boost_apply(const int16_t *in, int16_t *out, int n, int pct) {
    if (pct <= 100) { /* original audio: no gain, no limiting */
        for (int i = 0; i < n; i++) out[i] = in[i];
        return;
    }
    const int knee = 24000;
    for (int i = 0; i < n; i++) {
        int v = (int)in[i] * pct / 100;
        int a = v < 0 ? -v : v;
        if (a > knee) {
            a = knee + (a - knee) / 4;
            if (a > 32767) a = 32767;
            v = v < 0 ? -a : a;
        }
        out[i] = (int16_t)v;
    }
}

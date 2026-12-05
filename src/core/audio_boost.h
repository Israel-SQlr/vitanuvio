#ifndef NUVIO_AUDIO_BOOST_H
#define NUVIO_AUDIO_BOOST_H

#include <stdint.h>

/* Scales 16-bit PCM by pct/100 with a soft knee (4:1 above 24000) so boosted
 * audio compresses instead of clipping harshly. in and out may be the same. */
void audio_boost_apply(const int16_t *in, int16_t *out, int n, int pct);

#endif

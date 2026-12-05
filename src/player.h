#ifndef VN_PLAYER_H
#define VN_PLAYER_H

/* One video at a time, decoded by the Vita's SceAvPlayer from an HTTP stream.
 * The desktop build plays nothing: it shows a stand-in frame and a clock so the
 * player screen can be designed and screenshotted. */
#include "astro/astro.h"
#include <stdint.h>

typedef enum { PL_IDLE, PL_CONNECTING, PL_PLAYING, PL_ENDED, PL_FAILED } PlState;

void pl_global_init(void);
void pl_open(const char *url, char **hdr_names, char **hdr_values, int nhdr, uint64_t resume_ms);
void pl_update(void);              /* once per frame */
void pl_draw(AsRect dst);          /* letterboxed video */
void pl_close(void);
PlState pl_state(void);
const char *pl_error(void);
int pl_has_frame(void);
uint64_t pl_pos_ms(void);
uint64_t pl_dur_ms(void);
int pl_paused(void);
void pl_pause(int paused);
void pl_seek_ms(uint64_t ms);
int pl_waiting(void);              /* blocked on the network */
float pl_buffered(void);           /* 0..1 of the file buffered ahead */
void pl_set_boost(int pct);        /* 100..300 */

/* Picture size: fit (letterbox), fill (crop), stretch, or a forced 16:9 / 4:3 shape. */
enum { PL_AR_FIT, PL_AR_FILL, PL_AR_STRETCH, PL_AR_16_9, PL_AR_4_3, PL_AR_COUNT };
void pl_set_aspect(int mode);
int pl_aspect(void);
const char *pl_aspect_name(int mode);

/* Audio tracks of the current video (known once the picture starts). */
int pl_audio_count(void);
const char *pl_audio_label(int i);   /* "English · 6 ch" */
int pl_audio_current(void);
void pl_audio_select(int i);

/* System volume and screen brightness (right stick in the player), 0..100.
 * Brightness is restored to the system setting by pl_restore_brightness(). If the
 * system refuses, volume falls back to the player's own gain and brightness to a
 * dimming layer (pl_dim() says how much to darken the picture). */
int pl_volume(void);
void pl_set_volume(int pct);
int pl_brightness(void);
void pl_set_brightness(int pct);
void pl_restore_brightness(void);
float pl_dim(void);

#endif

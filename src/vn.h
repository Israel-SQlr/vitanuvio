/* VitaNuvio (Astro UI): shared declarations. */
#ifndef VN_H
#define VN_H

#include "astro/astro.h"
#include "addon.h"
#include "common.h"
#include "store.h"

#define TH (as_theme())

/* ---------------- add-on registry (main thread only) ---------------- */
#define MAX_ADDONS 32
extern Addon *g_addons[MAX_ADDONS];
extern int g_naddons;
extern int g_addons_version;      /* bumps when the list or a manifest changes */
extern int g_manifests_pending;

void reg_load(void);
void reg_save(void);
Addon *reg_by_url(const char *manifest_url);
void reg_install(const char *input_url);   /* validates in the background, toasts the result */
void reg_remove(int index);
void reg_move(int index, int delta);
void app_addons_set_urls(char **urls, int n); /* from account sync */

typedef struct {
    char *base_url;
    char *name;
} AddonRef;
AddonRef addonref_make(const Addon *a);
void addonref_free(AddonRef *r);
void addonref_stub(const AddonRef *r, Addon *stub);

/* ---------------- playback context (details -> streams -> player) ---------------- */
typedef struct {
    char *type, *meta_id, *name, *poster;
    char *video_id, *ep_label, *ep_title;
    char **q_ids, **q_labels, **q_titles;   /* following episodes */
    int nq;
} PlayCtx;
#define PLAYCTX_MAX_QUEUE 64
void playctx_copy(PlayCtx *dst, const PlayCtx *src);
void playctx_clear(PlayCtx *c);
void playctx_queue_add(PlayCtx *c, const char *id, const char *label, const char *title);
int playctx_advance(PlayCtx *dst, const PlayCtx *c);
/* Context for playing meta->videos[vidx], queueing the episodes after it. */
void playctx_for_episode(PlayCtx *c, const Meta *m, int vidx, const char *type, const char *meta_id,
                         const char *name, const char *poster);
void vn_episode_label(const Video *v, char *out, size_t n);   /* "S1E2" / "Special 3" */

/* Streams */
void stream_copy(Stream *dst, const Stream *src);
/* Compatibility badge (green Plays / orange May not play / red Won't play), right edge at x. Returns its width. */
float vn_compat_badge(float right, float cy, Compat c);
float vn_compat_badge_w(Compat c);
/* A run of spaces at least w px wide in AS_T_BODY (reserves room in an AsRowSpec value). */
const char *vn_spacer(float w);
void vn_strip_symbols(char *s);   /* remove emoji / pictographs, tidy spaces */

/* ---------------- network images -> AsImage ---------------- */
void img_init(void);
void img_pump(void);                               /* once per frame, main thread */
const AsImage *img_get(const char *url, int max_side);   /* NULL until loaded */
int img_state(const char *url, int max_side);      /* 1 ready, 0 loading, -1 failed/none */
void img_clear(void);                              /* free every texture (before playback) */
/* Art for a cover: image if ready, else Astro's placeholder for the title. */
AsArt vn_art(const char *url, int max_side, const char *title, const char *meta);
/* Cover art cropped to exactly w x h px with Astro's rounded corners baked in. */
AsArt vn_cover_art(const char *url, int w, int h, const char *title, const char *meta);
/* Draws an image cropped to fill r (backdrops). */
void vn_image_cover(const AsImage *img, AsRect r, float alpha);

/* ---------------- text input (system keyboard on the Vita) ---------------- */
typedef void (*TextCb)(const char *text, void *ud);  /* text NULL = cancelled */
void vn_text_init(void);
void vn_text_open(const char *title, const char *initial, int password, TextCb cb, void *ud);
int vn_text_active(void);
void vn_text_pump(void);

/* ---------------- screens ---------------- */
typedef struct VnScreen VnScreen;
struct VnScreen {
    void (*frame)(VnScreen *s);      /* input + drawing for one frame */
    void (*resume)(VnScreen *s);     /* became the top screen again (optional) */
    void (*destroy)(VnScreen *s);    /* free owned data (not the struct) */
    int refs;                        /* outstanding async jobs */
    int closed;
};
void vn_push(VnScreen *s);
void vn_pop(void);                   /* deferred to the end of the frame */
void vn_replace(int npop, VnScreen *s);
VnScreen *vn_top(void);
void vn_end_frame(void);
void vn_screen_retain(VnScreen *s);
int vn_screen_release(VnScreen *s);  /* 1 if still alive */
void vn_toast(const char *msg);
void vn_toast_ok(const char *msg);
void vn_toast_err(const char *msg);
void vn_request_exit(void);
int vn_should_exit(void);

VnScreen *scr_main_create(void);    /* tabs: Home, Search, My List, Add-ons, Account */
VnScreen *scr_details_create(const char *type, const char *id, const char *name, const char *poster);
VnScreen *scr_streams_create(const PlayCtx *ctx, const char *binge, const char *addon, int autoplay);
VnScreen *scr_player_create(const StreamList *streams, int index, const PlayCtx *ctx);

/* Shared bits */
void vn_back_title(AsRect bar, const char *title, const char *meta); /* "○ title · meta" top bar */
void vn_status(float right, float cy);   /* clock + battery % + battery icon */
const char *vn_type_label(const char *type);

#endif

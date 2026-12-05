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
VnScreen *scr_folder_create(const char *coll_id, const char *folder_id);
/* Poster grid of items in area. Returns the item chosen this frame (✕ / tap), -1 none;
 * *long_press gets an item long-pressed or □ pressed on (-1 none). */
int vn_poster_grid(AsId id, AsRect area, const MetaPreview *items, int n, AsGrid *g, bool input, int cols, int *long_press);
VnScreen *scr_streams_create(const PlayCtx *ctx, const char *binge, const char *addon, int autoplay);
VnScreen *scr_player_create(const StreamList *streams, int index, const PlayCtx *ctx);

/* Shared bits */
void vn_back_title(AsRect bar, const char *title, const char *meta); /* "○ title · meta" top bar */
void vn_status(float right, float cy);   /* clock + battery % + battery icon */

#define VN_VERSION "1.0.2"
#define VN_AUTHOR "Israel Sekhwela"
#define VN_REPO_URL "https://github.com/Israel-SQlr/vitanuvio"
#define VN_DONATE_URL "https://paypal.me/IsraelSQlr"

/* Scrollable list of rows in area. Returns the row chosen this frame (✕ or tap), else -1.
 * *cycle (may be NULL) gets -1 / +1 when Left / Right is pressed on the focused row. */
int vn_list(AsId id, AsRect area, const AsRowSpec *rows, int n, AsList *l, bool input, int *cycle);

/* A centred picker sheet: title + options; draw it last each frame. */
typedef struct {
    int open;
    char title[64];
    char **opts;
    int n;
    AsList l;
    int tag;            /* caller's meaning */
} VnChoice;
void vn_choice_open(VnChoice *c, const char *title, const char *const *opts, int n, int selected, int tag);
int vn_choice_frame(VnChoice *c);   /* index chosen this frame, -1 none (closes itself on choose/back) */
void vn_choice_free(VnChoice *c);

int vn_open_url(const char *url);   /* system browser; 0 ok */

/* Home rows: every catalog that can appear on Home, in the user's order. */
typedef struct {
    Addon *a;
    AddonCatalog *c;
    int visible;
    char key[400];      /* manifest|type|id */
} HomeCat;
#define MAX_HOME_CATS 96
int vn_home_catalogs(HomeCat *out, int max);
/* Home layouts (scr_main.c): Cinema, Showcase, Wide, Compact, Poster wall; setting "home.layout" */
int vn_home_layout(void);
int vn_home_layout_count(void);
const char *vn_home_layout_name(int i);
const char *vn_home_layout_blurb(int i);
void vn_home_save(const HomeCat *cats, int n);
int vn_setting_on(const char *key, int def);    /* "1"/"0" settings */

/* ---------------- library saves with full details (for the Nuvio library) ---------------- */
int vn_library_toggle_preview(const MetaPreview *p);   /* returns the new state */
int vn_library_toggle_meta(const char *type, const char *id, const char *name, const char *poster, const Meta *m);

/* ---------------- updates (GitHub releases) ---------------- */
typedef enum { UP_IDLE, UP_CHECKING, UP_CURRENT, UP_AVAILABLE, UP_FAILED, UP_DOWNLOADING, UP_READY, UP_DL_FAILED } UpState;
void up_check(int quiet);           /* ask GitHub for the newest release (quiet: no toast unless newer) */
void up_download(void);             /* fetch the newest VPK to up_file() and verify it */
UpState up_state(void);
const char *up_latest(void);        /* newest tag, e.g. "v1.0.0-beta.4" ("" unknown) */
const char *up_notes(void);         /* its release notes (markdown-ish) */
long up_size(void);                 /* its VPK size in bytes */
long up_downloads(void);            /* total downloads across releases, -1 unknown */
int up_counts_stale(void);          /* the count is the last one seen, not fresh */
const char *up_message(void);       /* last error */
const char *up_file(void);          /* where the downloaded VPK is saved */
int up_launch_installer(void);      /* save state and open VitaShell (0 ok) */
int vn_version_newer(const char *a, const char *b);
VnScreen *scr_updates_create(void);   /* Settings › Updates */
/* QR code for text, drawn dark-on-white filling r (square) */
void vn_qr(const char *text, AsRect r);

/* the root screen's tabs */
enum { TAB_HOME, TAB_SEARCH, TAB_LIST, TAB_SETTINGS, TAB_COUNT };
void vn_settings_tab(bool input);    /* Settings tab body (scr_settings.c) */
void vn_apply_appearance(void);      /* theme + clock from settings */
const char *vn_type_label(const char *type);

#endif

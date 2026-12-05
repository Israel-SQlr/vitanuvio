/* Player (Aurora): the picture fills the screen; the chrome (title, seek bar,
 * transport, options) fades in over soft shades and steps aside after a few
 * seconds of playback.
 *
 *   ✕ show chrome / press the focused control   □ play / pause
 *   L / R  back 10 s / forward 30 s             △ audio boost (or play the next episode)
 *   options row: Episodes · Subtitles · Audio · Source · Aspect (each opens a side panel)
 *   double tap the left / right third of the picture: back / forward 10 s */
#include "vn.h"
#include "player.h"
#include "account.h"
#include "jobs.h"
#include "net.h"
#include "subs.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BOOST_MIN 100
#define BOOST_MAX 300
#define BOOST_STEP 10
#define CHROME_IDLE 3.5f
#define SAVE_EVERY_MS 10000
#define UPNEXT_LEAD_MS 30000
#define COUNTDOWN_S 8.0f
#define MAX_SEASONS 64
#define PANEL_MAX 240

enum { B_BOOST, B_BACK10, B_PLAY, B_FWD10, B_NEXT, B_COUNT };
enum { Z_BUTTONS, Z_SEEK, Z_BOOST, Z_OPTIONS };
enum { O_EPISODES, O_SUBS, O_AUDIO, O_SOURCE, O_ASPECT, O_COUNT };
enum { P_NONE, P_EPISODES, P_SUBS, P_AUDIO, P_SOURCE, P_ASPECT };

typedef struct {
    VnScreen base;
    PlayCtx ctx;
    Stream *streams;
    int nstreams, cur;
    int zone, btn, opt;
    float idle;
    bool chrome;
    int boost;
    int64_t seek_target;     /* pending seek (-1 none) */
    float seek_commit;       /* seconds until the pending seek is sent */
    uint64_t last_save;
    int ended_handled;
    float countdown;         /* > 0: next episode starts when it reaches 0 */
    int upnext_dismissed;
    float last_tap_t;
    int last_tap_side;
    /* side panel */
    int panel, panel_last;
    AsList plist;
    /* subtitles */
    SubTrack *subs;
    int nsubs, subs_pending;
    int sub_sel;             /* -1 off */
    int sub_gen, sub_loading, sub_auto;
    SubCue *cues;
    int ncues;
    /* episodes */
    Meta *meta;
    int meta_state;          /* 0 loading, 1 ready, -1 failed / not a series */
    int season;              /* season shown in the panel */
    int wait_manifests;      /* opened before the add-ons finished loading */
    int skip_ms;             /* skip interval from Settings › Player */
    int autoplay;
    AsType sub_type;
    /* right stick: volume (up / down) and brightness (left / right) */
    float stick_t;
    int hud;                 /* 1 volume, 2 brightness */
    float hud_t;
    int touched_bright;
} Player;

/* ------------------------------------------------------------------ progress + navigation */

static void save_progress(Player *p, int finished) {
    uint64_t dur = pl_dur_ms(), pos = finished ? dur : pl_pos_ms();
    if (!p->ctx.video_id || (pos == 0 && !finished) || dur == 0) return;
    progress_update(p->ctx.video_id, p->ctx.meta_id, p->ctx.type, p->ctx.name, p->ctx.poster, p->ctx.ep_label, pos, dur);
    if (finished) {
        int se = -1, ep = -1;
        video_id_episode(p->ctx.video_id, &se, &ep);
        watched_add(p->ctx.meta_id, se, ep);
        if (p->ctx.nq > 0)
            progress_set_next_up(p->ctx.q_ids[0], p->ctx.meta_id, p->ctx.type, p->ctx.name, p->ctx.poster, p->ctx.q_labels[0]);
    }
    progress_save();
    g_local_version++;
    p->last_save = now_ms();
}

static const Stream *cur_stream(Player *p) { return p->nstreams ? &p->streams[p->cur] : NULL; }

/* hand over to the stream picker for another episode, auto-playing a matching stream */
static void play_ctx(Player *p, const PlayCtx *next) {
    const Stream *st = cur_stream(p);
    VnScreen *s = scr_streams_create(next, st ? st->binge_group : NULL, st ? st->addon_name : NULL, 1);
    pl_close();
    vn_replace(2, s);   /* this player and the old stream list */
}

static void play_next(Player *p) {
    PlayCtx next;
    if (!playctx_advance(&next, &p->ctx)) return;
    play_ctx(p, &next);
    playctx_clear(&next);
}

static uint64_t shown_pos(Player *p) { return p->seek_target >= 0 ? (uint64_t)p->seek_target : pl_pos_ms(); }

static void seek_by(Player *p, int64_t delta) {
    int64_t t = (int64_t)shown_pos(p) + delta;
    int64_t dur = (int64_t)pl_dur_ms();
    if (t < 0) t = 0;
    if (dur > 0 && t > dur - 2000) t = dur - 2000;
    if (t < 0) t = 0;
    p->seek_target = t;
    p->seek_commit = 0.45f;
    p->idle = 0;
}

static void toggle_pause(Player *p) {
    int paused = !pl_paused();
    pl_pause(paused);
    if (paused) { save_progress(p, 0); account_changed(); }
    p->idle = 0;
}

static void set_boost(Player *p, int pct) {
    pct = AS_CLAMP(pct, BOOST_MIN, BOOST_MAX);
    if (pct == p->boost) return;
    p->boost = pct;
    pl_set_boost(pct);
    char v[16];
    snprintf(v, sizeof(v), "%d", pct);
    settings_set("player.boost", v);
}

static void leave(Player *p) {
    save_progress(p, 0);
    account_changed();
    vn_pop();
}

static void switch_stream(Player *p, int i) {
    if (i < 0 || i >= p->nstreams || i == p->cur) return;
    uint64_t pos = shown_pos(p);
    save_progress(p, 0);
    p->cur = i;
    p->seek_target = -1;
    p->ended_handled = 0;
    const Stream *st = &p->streams[i];
    pl_open(st->url, st->hdr_names, st->hdr_values, st->nhdr, pos > 5000 ? pos - 2000 : 0);
    char msg[160];
    snprintf(msg, sizeof msg, "Switching to %s", st->addon_name ? st->addon_name : "another stream");
    vn_toast(msg);
}

/* ------------------------------------------------------------------ subtitles (add-ons) */

typedef struct {
    Player *p;
    AddonRef ref;
    char *type, *id;
    SubTrack *tracks;
    int n;
} SubListJob;

static void sublist_work(void *ud) {
    SubListJob *j = ud;
    Addon stub;
    addonref_stub(&j->ref, &stub);
    char *url = addon_resource_url(&stub, "subtitles", j->type, j->id, NULL);
    char *data = NULL;
    size_t len = 0;
    if (url && http_get(url, NULL, 0, &data, &len, 2 * 1024 * 1024) == 200 && data)
        j->n = subs_parse_list(data, len, j->ref.name ? j->ref.name : "Subtitles", &j->tracks, 0);
    free(data);
    free(url);
}

static const char *pref_lang(void) {
    const char *l = settings_get("player.sublang");
    return l ? l : "";
}

static void load_sub(Player *p, int i);

static int lang_rank(const char *lang) {
    const char *pref = pref_lang();
    if (*pref && strcmp(pref, "off") && lang && !strcmp(lang, pref)) return 0;
    if (lang && (!strcmp(lang, "eng") || !strcmp(lang, "en"))) return 1;
    return 2;
}

static void sublist_done(void *ud) {
    SubListJob *j = ud;
    Player *p = j->p;
    if (vn_screen_release(&p->base)) {
        p->subs_pending--;
        if (j->n) {
            SubTrack *t = realloc(p->subs, sizeof(SubTrack) * (size_t)(p->nsubs + j->n));
            if (t) {
                p->subs = t;
                memcpy(p->subs + p->nsubs, j->tracks, sizeof(SubTrack) * (size_t)j->n);
                p->nsubs += j->n;
                free(j->tracks);
                j->tracks = NULL;
                j->n = 0;
                /* preferred language first, then English, then the rest by language (stable) */
                for (int a = 1; a < p->nsubs; a++)
                    for (int b = a; b > 0; b--) {
                        SubTrack *x = &p->subs[b - 1], *y = &p->subs[b];
                        int rx = lang_rank(x->lang), ry = lang_rank(y->lang);
                        int swap = ry < rx || (ry == rx && rx == 2 && strcmp(y->lang, x->lang) < 0);
                        if (!swap) break;
                        SubTrack tmp = *x; *x = *y; *y = tmp;
                        if (p->sub_sel == b) p->sub_sel = b - 1; else if (p->sub_sel == b - 1) p->sub_sel = b;
                    }
            }
        }
        /* remembered language: switch it on automatically */
        const char *pref = pref_lang();
        if (p->sub_auto && *pref && strcmp(pref, "off"))
            for (int i = 0; i < p->nsubs; i++)
                if (!strcmp(p->subs[i].lang, pref)) { p->sub_auto = 0; load_sub(p, i); break; }
    }
    subs_free_list(j->tracks, j->n);
    addonref_free(&j->ref);
    free(j->type);
    free(j->id);
    free(j);
}

typedef struct {
    Player *p;
    int gen;
    char *url;
    SubCue *cues;
    int n;
} SubLoadJob;

static void subload_work(void *ud) {
    SubLoadJob *j = ud;
    char *data = NULL;
    size_t len = 0;
    if (http_get(j->url, NULL, 0, &data, &len, 4 * 1024 * 1024) == 200 && data) j->n = subs_parse_cues(data, len, &j->cues);
    free(data);
}

static void subload_done(void *ud) {
    SubLoadJob *j = ud;
    Player *p = j->p;
    if (vn_screen_release(&p->base) && j->gen == p->sub_gen) {
        p->sub_loading = 0;
        if (j->n) {
            subs_free_cues(p->cues, p->ncues);
            p->cues = j->cues;
            p->ncues = j->n;
            j->cues = NULL;
            j->n = 0;
        } else {
            p->sub_sel = -1;
            vn_toast_err("Couldn't load those subtitles");
        }
    }
    subs_free_cues(j->cues, j->n);
    free(j->url);
    free(j);
}

static void load_sub(Player *p, int i) {
    p->sub_gen++;
    subs_free_cues(p->cues, p->ncues);
    p->cues = NULL;
    p->ncues = 0;
    p->sub_loading = 0;
    if (i < 0 || i >= p->nsubs) { p->sub_sel = -1; return; }
    p->sub_sel = i;
    SubLoadJob *j = calloc(1, sizeof(SubLoadJob));
    if (!j) return;
    j->p = p;
    j->gen = p->sub_gen;
    j->url = xstrdup(p->subs[i].url);
    p->sub_loading = 1;
    vn_screen_retain(&p->base);
    jobs_submit(subload_work, subload_done, j);
}

static void fetch_subs(Player *p) {
    if (!p->ctx.video_id) return;
    for (int i = 0; i < g_naddons; i++) {
        if (!addon_supports(g_addons[i], "subtitles", p->ctx.type, p->ctx.video_id)) continue;
        SubListJob *j = calloc(1, sizeof(SubListJob));
        if (!j) continue;
        j->p = p;
        j->ref = addonref_make(g_addons[i]);
        j->type = xstrdup(p->ctx.type);
        j->id = xstrdup(p->ctx.video_id);
        p->subs_pending++;
        vn_screen_retain(&p->base);
        jobs_submit(sublist_work, sublist_done, j);
    }
}

static const char *lang_label(const char *code) {
    const char *n = subs_lang_name(code);
    return n ? n : code && *code && strcmp(code, "und") ? code : "Unknown language";
}

/* ------------------------------------------------------------------ episodes (meta) */

typedef struct {
    Player *p;
    char *type, *id;
    AddonRef refs[MAX_ADDONS];
    int nrefs;
    Meta *result;
} MetaJob;

static void meta_work(void *ud) {
    MetaJob *j = ud;
    for (int i = 0; i < j->nrefs && !j->result; i++) {
        Addon stub;
        addonref_stub(&j->refs[i], &stub);
        j->result = addon_fetch_meta(&stub, j->type, j->id);
    }
}

static int video_index(Player *p) {
    if (!p->meta || !p->ctx.video_id) return -1;
    for (int i = 0; i < p->meta->nvideos; i++)
        if (p->meta->videos[i].id && !strcmp(p->meta->videos[i].id, p->ctx.video_id)) return i;
    return -1;
}

static void meta_done(void *ud) {
    MetaJob *j = ud;
    Player *p = j->p;
    if (vn_screen_release(&p->base)) {
        p->meta = j->result;
        j->result = NULL;
        p->meta_state = p->meta && p->meta->nvideos ? 1 : -1;
        int vi = video_index(p);
        if (vi >= 0) p->season = p->meta->videos[vi].season;
        else if (p->meta && p->meta->nvideos) p->season = p->meta->videos[0].season;
    }
    meta_free(j->result);
    for (int i = 0; i < j->nrefs; i++) addonref_free(&j->refs[i]);
    free(j->type);
    free(j->id);
    free(j);
}

static void fetch_meta(Player *p) {
    p->meta_state = -1;
    if (!p->ctx.type || strcmp(p->ctx.type, "series") || !p->ctx.meta_id) return;
    MetaJob *j = calloc(1, sizeof(MetaJob));
    if (!j) return;
    j->p = p;
    j->type = xstrdup(p->ctx.type);
    j->id = xstrdup(p->ctx.meta_id);
    for (int i = 0; i < g_naddons; i++)
        if (addon_supports(g_addons[i], "meta", p->ctx.type, p->ctx.meta_id)) j->refs[j->nrefs++] = addonref_make(g_addons[i]);
    p->meta_state = 0;
    vn_screen_retain(&p->base);
    jobs_submit(meta_work, meta_done, j);
}

static int seasons_list(Player *p, int *out) {
    int n = 0;
    for (int i = 0; p->meta && i < p->meta->nvideos && n < MAX_SEASONS; i++) {
        int s = p->meta->videos[i].season, found = 0;
        for (int k = 0; k < n; k++) if (out[k] == s) { found = 1; break; }
        if (!found) out[n++] = s;
    }
    if (n > 1 && out[0] == 0) { memmove(out, out + 1, sizeof(int) * (size_t)(n - 1)); out[n - 1] = 0; }
    return n;
}

/* ------------------------------------------------------------------ side panels */

typedef struct {
    char label[128], detail[128];
    bool selected, disabled;
    int badge;   /* Compat, or -1 */
    int value;   /* what choosing it means (episode video index, track, ...) */
} PItem;

static PItem g_items[PANEL_MAX];

static int build_items(Player *p, int panel, char *title, size_t tn, char *sub, size_t sn) {
    int n = 0;
    sub[0] = 0;
    switch (panel) {
    case P_EPISODES: {
        snprintf(title, tn, "Episodes");
        if (p->meta_state == 0) { snprintf(sub, sn, "Loading\xE2\x80\xA6"); break; }
        if (p->meta_state < 0) { snprintf(sub, sn, "Episodes aren't available for this title"); break; }
        int seasons[MAX_SEASONS], ns = seasons_list(p, seasons);
        if (p->season == 0 && ns > 1) snprintf(sub, sn, "Specials");
        else snprintf(sub, sn, "Season %d", p->season);
        if (ns > 1) { size_t l = strlen(sub); snprintf(sub + l, sn - l, "  \xC2\xB7  L / R for other seasons"); }
        for (int i = 0; i < p->meta->nvideos && n < PANEL_MAX; i++) {
            const Video *v = &p->meta->videos[i];
            if (v->season != p->season) continue;
            PItem *it = &g_items[n++];
            memset(it, 0, sizeof *it);
            it->badge = -1;
            it->value = i;
            snprintf(it->label, sizeof it->label, "%d. %s", v->episode, v->title && *v->title ? v->title : "Episode");
            char lab[32];
            vn_episode_label(v, lab, sizeof lab);
            const Progress *pr = progress_get(v->id);
            if (p->ctx.video_id && !strcmp(v->id, p->ctx.video_id)) snprintf(it->detail, sizeof it->detail, "%s  \xC2\xB7  Playing now", lab);
            else if (watched_has(p->ctx.meta_id, v->season, v->episode)) snprintf(it->detail, sizeof it->detail, "%s  \xC2\xB7  Watched", lab);
            else if (pr && pr->duration_ms && pr->position_ms > 30000)
                snprintf(it->detail, sizeof it->detail, "%s  \xC2\xB7  %d min left", lab, (int)((pr->duration_ms - AS_MIN(pr->position_ms, pr->duration_ms)) / 60000));
            else snprintf(it->detail, sizeof it->detail, "%s", lab);
            it->selected = p->ctx.video_id && !strcmp(v->id, p->ctx.video_id);
        }
        break;
    }
    case P_SUBS: {
        snprintf(title, tn, "Subtitles");
        if (p->subs_pending) snprintf(sub, sn, "Searching your subtitle add-ons\xE2\x80\xA6");
        else if (!p->nsubs) snprintf(sub, sn, "No subtitles found. Install a subtitles add-on such as OpenSubtitles.");
        else snprintf(sub, sn, "%d available", p->nsubs);
        PItem *off = &g_items[n++];
        memset(off, 0, sizeof *off);
        snprintf(off->label, sizeof off->label, "Off");
        off->badge = -1;
        off->value = -1;
        off->selected = p->sub_sel < 0;
        for (int i = 0; i < p->nsubs && n < PANEL_MAX; i++) {
            PItem *it = &g_items[n++];
            memset(it, 0, sizeof *it);
            it->badge = -1;
            it->value = i;
            int nth = 1, total = 0;   /* "English 2" when a language has several tracks */
            for (int k = 0; k < p->nsubs; k++)
                if (!strcmp(p->subs[k].lang, p->subs[i].lang)) { total++; if (k < i) nth++; }
            if (total > 1) snprintf(it->label, sizeof it->label, "%s %d", lang_label(p->subs[i].lang), nth);
            else snprintf(it->label, sizeof it->label, "%s", lang_label(p->subs[i].lang));
            snprintf(it->detail, sizeof it->detail, "%s%s", p->subs[i].addon ? p->subs[i].addon : "",
                     p->sub_sel == i && p->sub_loading ? "  \xC2\xB7  Loading\xE2\x80\xA6" : "");
            it->selected = p->sub_sel == i;
        }
        break;
    }
    case P_AUDIO: {
        snprintf(title, tn, "Audio");
        int na = pl_audio_count();
        if (na <= 1) snprintf(sub, sn, "This video has one audio track");
        else snprintf(sub, sn, "%d tracks", na);
        for (int i = 0; i < na && n < PANEL_MAX; i++) {
            PItem *it = &g_items[n++];
            memset(it, 0, sizeof *it);
            it->badge = -1;
            it->value = i;
            snprintf(it->label, sizeof it->label, "%s", pl_audio_label(i));
            it->selected = i == pl_audio_current();
        }
        break;
    }
    case P_SOURCE: {
        snprintf(title, tn, "Source");
        snprintf(sub, sn, "%d stream%s  \xC2\xB7  switching keeps your place", p->nstreams, p->nstreams == 1 ? "" : "s");
        for (int i = 0; i < p->nstreams && n < PANEL_MAX; i++) {
            const Stream *st = &p->streams[i];
            PItem *it = &g_items[n++];
            memset(it, 0, sizeof *it);
            it->value = i;
            it->badge = (int)st->compat;
            const char *nm = st->name ? st->name : "";
            const char *nl = strchr(nm, '\n');
            if (nl) snprintf(it->label, sizeof it->label, "%.*s  \xC2\xB7  %s", (int)(nl - nm), nm, nl + 1);
            else snprintf(it->label, sizeof it->label, "%s", nm[0] ? nm : "Stream");
            for (char *c = it->label; *c; c++) if (*c == '\n') *c = ' ';
            const char *t = st->title ? st->title : "";
            const char *tl = strchr(t, '\n');
            snprintf(it->detail, sizeof it->detail, "%s  \xC2\xB7  %.*s", st->addon_name ? st->addon_name : "", tl ? (int)(tl - t) : (int)strlen(t), t);
            vn_strip_symbols(it->label);
            vn_strip_symbols(it->detail);
            it->selected = i == p->cur;
        }
        break;
    }
    case P_ASPECT: {
        static const char *const D[PL_AR_COUNT] = { "Whole picture, black bars if needed", "Fill the screen, crops the edges",
                                                    "Fill the screen, distorts the shape", "Force a widescreen shape", "Force a classic TV shape" };
        snprintf(title, tn, "Picture size");
        for (int i = 0; i < PL_AR_COUNT; i++) {
            PItem *it = &g_items[n++];
            memset(it, 0, sizeof *it);
            it->badge = -1;
            it->value = i;
            snprintf(it->label, sizeof it->label, "%s", pl_aspect_name(i));
            snprintf(it->detail, sizeof it->detail, "%s", D[i]);
            it->selected = i == pl_aspect();
        }
        break;
    }
    }
    return n;
}

static void open_panel(Player *p, int panel) {
    char t[64], s[160];
    p->panel = panel;
    p->panel_last = panel;
    int n = build_items(p, panel, t, sizeof t, s, sizeof s);
    int sel = 0;
    for (int i = 0; i < n; i++) if (g_items[i].selected) { sel = i; break; }
    as_list_set(&p->plist, n, sel);
    p->plist.scroll_target = AS_MAX(0.f, sel - 2.f);
    p->idle = 0;
    as_input_consume();   /* the press that opened it must not pick a row */
}

static void choose(Player *p, const PItem *it) {
    switch (p->panel) {
    case P_EPISODES: {
        if (it->selected || !p->meta) { p->panel = P_NONE; return; }
        save_progress(p, 0);
        account_changed();
        PlayCtx c;
        playctx_for_episode(&c, p->meta, it->value, p->ctx.type, p->ctx.meta_id, p->ctx.name, p->ctx.poster);
        play_ctx(p, &c);
        playctx_clear(&c);
        return;
    }
    case P_SUBS:
        if (it->value < 0) { load_sub(p, -1); settings_set("player.sublang", "off"); }
        else { load_sub(p, it->value); settings_set("player.sublang", p->subs[it->value].lang); }
        p->sub_auto = 0;
        break;
    case P_AUDIO:
        pl_audio_select(it->value);
        break;
    case P_SOURCE:
        switch_stream(p, it->value);
        break;
    case P_ASPECT: {
        pl_set_aspect(it->value);
        char v[8];
        snprintf(v, sizeof v, "%d", it->value);
        settings_set("player.aspect", v);
        break;
    }
    }
    p->panel = P_NONE;
}

/* input for an open panel; returns true when it consumed the frame */
static void panel_input(Player *p, int n, float vis) {
    p->idle = 0;
    if (as_pressed(AS_BACK) || as_pressed(AS_TRIANGLE)) { p->panel = P_NONE; as_input_consume(); return; }
    if (p->panel == P_EPISODES && p->meta_state == 1) {
        int dir = as_nav(AS_L) || as_nav(AS_LEFT) ? -1 : as_nav(AS_R) || as_nav(AS_RIGHT) ? 1 : 0;
        int seasons[MAX_SEASONS], ns = seasons_list(p, seasons), pos = 0;
        for (int k = 0; k < ns; k++) if (seasons[k] == p->season) pos = k;
        if (dir && pos + dir >= 0 && pos + dir < ns) {
            p->season = seasons[pos + dir];
            char t[64], s[160];
            int m = build_items(p, P_EPISODES, t, sizeof t, s, sizeof s);
            as_list_set(&p->plist, m, 0);
            p->plist.scroll_target = 0;
            as_input_consume();
            return;
        }
    }
    if (n) {
        as_list_nav(&p->plist, false, vis);
        if (as_pressed(AS_CONFIRM)) { PItem it = g_items[p->plist.index]; choose(p, &it); }
    }
    as_input_consume();
}

static void draw_panel(Player *p, bool input) {
    float open = as_spring(as_id("vn.pl.panel"), p->panel != P_NONE ? 1.f : 0.f, AS_SPRING_GLIDE);
    if (open < 0.01f) return;
    char title[64], sub[160];
    int n = build_items(p, p->panel != P_NONE ? p->panel : p->panel_last, title, sizeof title, sub, sizeof sub);
    if (p->plist.count != n) as_list_set(&p->plist, n, AS_CLAMP(p->plist.index, 0, n ? n - 1 : 0));
    const float rh = AS_H_ROW_DETAIL;
    AsRect pr = as_rect(AS_SCREEN_W - AS_MARGIN - AS_U(52), AS_U(2), AS_U(52), AS_SCREEN_H - AS_U(9));
    pr.x += (1 - open) * AS_U(6);
    AsRect c = as_sheet(pr, open, true);
    AsRect lr = c;
    as_cut_top(&lr, as_txt_h(AS_T_TITLE) + as_txt_h(AS_T_META) + AS_U(2));
    float vis = lr.h / rh;
    if (input && p->panel != P_NONE) panel_input(p, n, vis);
    as_alpha_push(open);
    as_txt_fit(AS_T_TITLE, title, c.x, c.y, c.w, TH->text, AS_AL_LEFT);
    as_txt_fit(AS_T_META, sub, c.x, c.y + as_txt_h(AS_T_TITLE), c.w, TH->text2, AS_AL_LEFT);
    if (p->panel == P_EPISODES && p->meta_state == 0) as_spinner(as_cx(lr), lr.y + AS_U(6), AS_U(3), TH->text2);
    float maxs = AS_MAX(0.f, n - vis);
    p->plist.scroll_target = AS_CLAMP(p->plist.scroll_target, 0, maxs);
    float pos = as_touch_scroll(as_id("vn.pl.plist"), lr, false, &p->plist.scroll_target, rh, maxs);
    as_clip_push(as_rect(lr.x - AS_U(2), lr.y - AS_HALF, lr.w + AS_U(4), lr.h + AS_HALF));
    for (int i = 0; i < n; i++) {
        float y = roundf(lr.y + (i - pos) * rh);
        if (y > as_bottom(lr) || y + rh < lr.y) continue;
        const PItem *it = &g_items[i];
        AsRowSpec row;
        memset(&row, 0, sizeof row);
        row.label = it->label;
        row.detail = it->detail[0] ? it->detail : NULL;
        row.selected = it->selected;
        row.acc = it->badge >= 0 ? AS_ACC_VALUE : AS_ACC_CHECK;
        row.on = it->selected;
        if (it->badge >= 0) row.value = vn_spacer(vn_compat_badge_w((Compat)it->badge));
        AsRect r = as_rect(lr.x - AS_U(2), y, lr.w + AS_U(4), rh);
        bool foc = p->panel != P_NONE && i == p->plist.index;
        AsGesture g = as_row(as_idx(as_id("vn.pl.prow"), i), r, &row, foc);
        if (it->badge >= 0) vn_compat_badge(as_right(r) - AS_U(2), as_cy(r) - (foc ? 2 : 0), (Compat)it->badge);
        if (g == AS_G_TAP && p->panel != P_NONE) {
            if (foc) { PItem copy = *it; choose(p, &copy); }
            else as_list_focus(&p->plist, i, vis);
        }
    }
    as_clip_pop();
    if (n > vis) as_scrollbar(lr, pos, vis, (float)n);
    as_alpha_pop();
}

/* ------------------------------------------------------------------ chrome pieces */

static void press(Player *p, int b) {
    p->idle = 0;
    switch (b) {
    case B_BOOST: p->zone = p->zone == Z_BOOST ? Z_BUTTONS : Z_BOOST; break;
    case B_BACK10: seek_by(p, -p->skip_ms); break;
    case B_PLAY: toggle_pause(p); break;
    case B_FWD10: seek_by(p, p->skip_ms); break;
    case B_NEXT: if (p->ctx.nq > 0) { save_progress(p, 0); account_changed(); play_next(p); } break;
    }
}

static bool opt_available(Player *p, int o) {
    switch (o) {
    case O_EPISODES: return p->meta_state >= 0;
    case O_AUDIO: return pl_audio_count() > 1;
    case O_SOURCE: return p->nstreams > 1;
    default: return true;
    }
}

static void opt_press(Player *p, int o) {
    static const int P[O_COUNT] = { P_EPISODES, P_SUBS, P_AUDIO, P_SOURCE, P_ASPECT };
    open_panel(p, P[o]);
}

static void opt_step(Player *p, int dir) {
    int o = p->opt;
    for (int k = 0; k < O_COUNT; k++) {
        o += dir;
        if (o < 0 || o >= O_COUNT) return;
        if (opt_available(p, o)) { p->opt = o; return; }
    }
}

static void draw_options(Player *p, float y) {
    char sub_l[64], asp_l[32];
    if (p->sub_sel >= 0 && p->sub_sel < p->nsubs) snprintf(sub_l, sizeof sub_l, "Subtitles  \xC2\xB7  %s", lang_label(p->subs[p->sub_sel].lang));
    else snprintf(sub_l, sizeof sub_l, "Subtitles");
    snprintf(asp_l, sizeof asp_l, "Aspect  \xC2\xB7  %s", pl_aspect_name(pl_aspect()));
    AsButtonSpec spec[O_COUNT] = {
        { "Episodes", as_icon_grid, AS_NO_BTN, AS_BTN_SECONDARY, false, true },
        { sub_l, as_icon_list, AS_NO_BTN, AS_BTN_SECONDARY, false, true },
        { "Audio", as_icon_music, AS_NO_BTN, AS_BTN_SECONDARY, false, true },
        { "Source", as_icon_wifi, AS_NO_BTN, AS_BTN_SECONDARY, false, true },
        { asp_l, as_icon_display, AS_NO_BTN, AS_BTN_SECONDARY, false, true },
    };
    float total = 0;
    int shown = 0;
    for (int o = 0; o < O_COUNT; o++) if (opt_available(p, o)) { total += as_button_w(&spec[o]); shown++; }
    total += AS_U(2) * (shown - 1);
    float x = roundf(AS_SCREEN_W * 0.5f - total * 0.5f);
    for (int o = 0; o < O_COUNT; o++) {
        if (!opt_available(p, o)) continue;
        float w = as_button_w(&spec[o]);
        if (as_button(as_idx(as_id("vn.pl.opt"), o), as_rect(x, y, w, AS_H_BUTTON_SM), &spec[o], p->zone == Z_OPTIONS && p->opt == o) == AS_G_TAP) {
            p->zone = Z_OPTIONS;
            p->opt = o;
            opt_press(p, o);
        }
        x += w + AS_U(2);
    }
}

static void draw_subtitle(Player *p, bool chrome_up) {
    if (p->sub_sel < 0 || !p->ncues) return;
    const SubCue *c = subs_at(p->cues, p->ncues, shown_pos(p));
    if (!c) return;
    char buf[600];
    snprintf(buf, sizeof buf, "%s", c->text);
    for (char *q = buf; *q; q++) if (*q == '\n') *q = ' ';
    const float mw = AS_U(92);
    float lw = ceilf(as_txt_w(p->sub_type, buf));
    float w = AS_MIN(lw, mw);
    float h = as_txt_wrap(p->sub_type, buf, 0, 0, mw, as_hexa(0, 0), AS_AL_CENTER, 3);
    float bottom = chrome_up ? AS_U(33) : AS_SCREEN_H - AS_U(3);
    AsRect box = as_rect(roundf(AS_SCREEN_W * 0.5f - w * 0.5f - AS_U(2)), roundf(bottom - h - AS_U(1)), w + AS_U(4), h + AS_U(2));
    as_fill(box, AS_R_SM, as_hexa(0x000000, 0.6f));
    as_txt_wrap(p->sub_type, buf, AS_SCREEN_W * 0.5f - mw * 0.5f, box.y + AS_U(1), mw, as_hex(0xFFFFFF), AS_AL_CENTER, 3);
}

static void draw_hud(Player *p) {
    float k = as_spring(as_id("vn.pl.hud"), p->hud_t > 0 ? 1.f : 0.f, AS_SPRING_SOFT);
    if (k < 0.01f || !p->hud) return;
    bool vol = p->hud == 1;
    int v = vol ? pl_volume() : pl_brightness();
    as_alpha_push(k);
    /* a tall pill: brightness on the left edge, volume on the right, like phone players */
    float w = AS_U(8), h = AS_U(22);
    float x = vol ? AS_SCREEN_W - AS_MARGIN - w : AS_MARGIN;
    AsRect r = as_rect(x, AS_U(12), w, h);   /* above the seek bar, clear of the controls */
    as_fill(r, w * 0.5f, as_hexa(0x000000, 0.65f));
    AsRect track = as_rect(r.x + w * 0.5f - 3, r.y + AS_U(3), 6, h - AS_U(9));
    as_fill(track, 3, as_hexa(0xFFFFFF, 0.25f));
    float fh = roundf(track.h * v / 100.f);
    as_fill(as_rect(track.x, as_bottom(track) - fh, track.w, fh), 3, TH->accent);
    if (vol) as_icon_volume(as_cx(r), as_bottom(r) - AS_U(3), AS_U(3), as_hex(0xFFFFFF));
    else as_icon_sun(as_cx(r), as_bottom(r) - AS_U(3), AS_U(3), as_hex(0xFFFFFF));
    char t[8];
    snprintf(t, sizeof t, "%d", v);
    as_txt(AS_T_TINY, t, as_cx(r), r.y - AS_U(3), as_hex(0xFFFFFF), AS_AL_CENTER);
    as_alpha_pop();
}

static void center_status(const char *title, const char *line, bool spin) {
    AsRect r = as_center(as_screen(), AS_U(64), AS_U(20));
    float y = r.y;
    if (spin) { as_spinner(as_cx(r), y + AS_U(3), AS_U(4), TH->text); y += AS_U(8); }
    as_txt(AS_T_TITLE, title, as_cx(r), y, TH->text, AS_AL_CENTER);
    y += as_txt_h(AS_T_TITLE) + AS_HALF;
    if (line) as_txt_wrap(AS_T_CALLOUT, line, r.x, y, r.w, TH->text2, AS_AL_CENTER, 3);
}

/* ------------------------------------------------------------------ frame */

static void player_frame(VnScreen *s) {
    Player *p = (Player *)s;
    AsMode saved = as_theme_mode();
    as_theme_set(AS_MODE_INK, as_theme_accent());
    pl_update();
    PlState st = pl_state();
    uint64_t dur = pl_dur_ms(), pos = pl_pos_ms();
    bool can_next = p->ctx.nq > 0;
    float dt = as_dt();

    if (p->seek_target >= 0) {
        p->seek_commit -= dt;
        if (p->seek_commit <= 0) { pl_seek_ms((uint64_t)p->seek_target); p->seek_target = -1; }
    }
    if (st == PL_PLAYING && !pl_paused() && now_ms() - p->last_save > SAVE_EVERY_MS) save_progress(p, 0);

    if (st == PL_ENDED && !p->ended_handled) {
        p->ended_handled = 1;
        save_progress(p, 1);
        account_changed();
        if (can_next && p->autoplay) p->countdown = COUNTDOWN_S;
        else if (can_next) { vn_pop(); as_theme_set(saved, as_theme_accent()); return; }
        else { vn_pop(); as_theme_set(saved, as_theme_accent()); return; }
    }
    bool upnext = can_next && !p->upnext_dismissed && st == PL_PLAYING && dur > 120000 && pos + UPNEXT_LEAD_MS > dur;
    if (!opt_available(p, p->opt)) { p->opt = O_SUBS; }
    if (p->wait_manifests && g_manifests_pending == 0) {   /* add-ons are ready now: ask them */
        p->wait_manifests = 0;
        fetch_subs(p);
        fetch_meta(p);
    }

    /* ---------------- input */
    bool panel_open = p->panel != P_NONE;
    bool any = as_nav(AS_UP) || as_nav(AS_DOWN) || as_nav(AS_LEFT) || as_nav(AS_RIGHT) || as_pressed(AS_CONFIRM) || as_pressed(AS_TRIANGLE);
    if (p->countdown > 0) {
        p->countdown -= dt;
        if (as_pressed(AS_CONFIRM) || p->countdown <= 0) { p->countdown = 0; play_next(p); as_theme_set(saved, as_theme_accent()); return; }
        if (as_pressed(AS_BACK)) { p->countdown = 0; vn_pop(); }
        as_input_consume();
    } else if (panel_open) {
        /* the panel handles its own input when drawn */
        if (as_pressed(AS_SQUARE)) toggle_pause(p);
    } else if (st == PL_FAILED) {
        if (as_pressed(AS_TRIANGLE) && p->nstreams > 1) open_panel(p, P_SOURCE);
        else if (as_pressed(AS_BACK) || as_pressed(AS_CONFIRM)) vn_pop();
    } else if (st == PL_CONNECTING || st == PL_IDLE) {
        if (as_pressed(AS_BACK)) vn_pop();
    } else {
        bool was = p->chrome;
        p->idle = any ? 0 : p->idle + dt;
        if (as_pressed(AS_SQUARE)) toggle_pause(p);
        if (as_nav(AS_L)) seek_by(p, -p->skip_ms);
        if (as_nav(AS_R)) seek_by(p, p->skip_ms);
        if (upnext && as_pressed(AS_TRIANGLE)) { save_progress(p, 0); account_changed(); play_next(p); as_theme_set(saved, as_theme_accent()); return; }
        if (!was && any) {
            as_input_consume();     /* the waking press only wakes */
            p->zone = Z_BUTTONS;
            p->btn = B_PLAY;
        } else if (as_pressed(AS_BACK)) {
            if (p->zone == Z_BOOST) p->zone = Z_BUTTONS;
            else if (p->chrome && !pl_paused()) p->idle = 99;
            else leave(p);
        } else if (as_pressed(AS_TRIANGLE)) {
            p->zone = p->zone == Z_BOOST ? Z_BUTTONS : Z_BOOST;
        } else if (p->zone == Z_BOOST) {
            if (as_nav(AS_LEFT) || as_nav(AS_DOWN)) set_boost(p, p->boost - BOOST_STEP);
            if (as_nav(AS_RIGHT) || as_nav(AS_UP)) set_boost(p, p->boost + BOOST_STEP);
            if (as_pressed(AS_CONFIRM)) p->zone = Z_BUTTONS;
        } else if (p->zone == Z_SEEK) {
            if (as_nav(AS_LEFT)) seek_by(p, -p->skip_ms);
            if (as_nav(AS_RIGHT)) seek_by(p, p->skip_ms);
            if (as_nav(AS_DOWN)) p->zone = Z_BUTTONS;
            if (as_pressed(AS_CONFIRM)) toggle_pause(p);
        } else if (p->zone == Z_OPTIONS) {
            if (as_nav(AS_LEFT)) opt_step(p, -1);
            if (as_nav(AS_RIGHT)) opt_step(p, 1);
            if (as_nav(AS_UP)) p->zone = Z_BUTTONS;
            if (as_pressed(AS_CONFIRM)) opt_press(p, p->opt);
        } else {
            if (as_nav(AS_LEFT)) { p->btn--; if (p->btn < 0) p->btn = 0; }
            if (as_nav(AS_RIGHT)) { p->btn++; if (p->btn == B_NEXT && !can_next) p->btn--; if (p->btn >= B_COUNT) p->btn = B_COUNT - 1; }
            if (as_nav(AS_UP)) p->zone = Z_SEEK;
            if (as_nav(AS_DOWN)) p->zone = Z_OPTIONS;
            if (as_pressed(AS_CONFIRM)) press(p, p->btn);
        }
        p->chrome = pl_paused() || p->idle < CHROME_IDLE || p->zone == Z_BOOST;
        if (!p->chrome) p->zone = Z_BUTTONS;
    }
    if (p->panel != P_NONE) { p->chrome = true; p->idle = 0; }

    /* ---------------- right stick: volume and brightness */
    {
        const AsInput *in = as_in();
        float ax = fabsf(in->rx) > 0.55f ? in->rx : 0.f, ay = fabsf(in->ry) > 0.55f ? in->ry : 0.f;
        if (ax || ay) {
            p->stick_t -= dt;
            if (p->stick_t <= 0) {
                p->stick_t = 0.09f;
                if (fabsf(ay) >= fabsf(ax)) { pl_set_volume(pl_volume() + (ay < 0 ? 4 : -4)); p->hud = 1; }
                else { pl_set_brightness(pl_brightness() + (ax > 0 ? 5 : -5)); p->hud = 2; p->touched_bright = 1; }
                p->hud_t = 1.2f;
            }
        } else p->stick_t = 0;
        if (p->hud_t > 0) p->hud_t -= dt;
    }

    /* ---------------- picture */
    as_clear(as_hex(0x000000));
    if (pl_has_frame()) pl_draw(as_screen());
    if (pl_dim() > 0.01f) as_fill(as_screen(), 0, as_hexa(0x000000, pl_dim()));
    AsRect scr = as_screen();
    if (as_touch_block(as_id("vn.pl.frame"), scr) == AS_G_TAP && st == PL_PLAYING) {
        float tx = as_in()->front.x, now = as_time();
        int side = tx < AS_SCREEN_W / 3.f ? -1 : tx > AS_SCREEN_W * 2.f / 3.f ? 1 : 0;
        if (p->panel != P_NONE) p->panel = P_NONE;
        else if (side && side == p->last_tap_side && now - p->last_tap_t < 0.35f) {
            seek_by(p, side * p->skip_ms);
            p->last_tap_t = 0;
            char t[48];
            snprintf(t, sizeof t, side < 0 ? "Back %d seconds" : "Forward %d seconds", p->skip_ms / 1000);
            as_toast_show(AS_TOAST_INFO, t);
        } else {
            p->last_tap_t = now;
            p->last_tap_side = side;
            if (p->chrome && !pl_paused()) p->idle = 99; else p->idle = 0;
            p->chrome = pl_paused() || p->idle < CHROME_IDLE;
        }
    }

    if (st == PL_CONNECTING || st == PL_IDLE) {
        char line[200];
        snprintf(line, sizeof(line), "%s%s%s", p->ctx.name ? p->ctx.name : "", p->ctx.ep_label ? "  \xC2\xB7  " : "", p->ctx.ep_label ? p->ctx.ep_label : "");
        center_status("Connecting", line, true);
    } else if (st == PL_FAILED) {
        AsRect r = as_center(as_screen(), AS_U(72), AS_U(36));
        bool other = p->nstreams > 1;
        as_empty(r, as_icon_warning, "Can't play this stream", pl_error() && *pl_error() ? pl_error() : "The stream couldn't be opened. Try another one.",
                 other ? AS_TRIANGLE : AS_BACK, other ? "Try another source" : "Choose another stream");
    } else if (pl_waiting() && !pl_paused() && p->seek_target < 0) {
        as_spinner(AS_SCREEN_W * 0.5f, AS_SCREEN_H * 0.5f, AS_U(4), as_hexa(0xFFFFFF, 0.9f));
    }

    /* ---------------- chrome */
    float show = as_spring(as_id("vn.pl.show"), (p->chrome && st == PL_PLAYING) || st == PL_CONNECTING ? 1.f : 0.f, AS_SPRING_SOFT);
    if (st == PL_PLAYING) draw_subtitle(p, show > 0.5f);
    if (show > 0.01f) {
        as_alpha_push(show);
        as_fill_v(as_rect(0, 0, AS_SCREEN_W, AS_U(16)), 0, as_hexa(0x000000, 0.75f), as_hexa(0x000000, 0));
        AsRect bar = as_frame_top();
        char meta[200] = "";
        if (p->ctx.ep_label) snprintf(meta, sizeof(meta), "%s%s%s", p->ctx.ep_label, p->ctx.ep_title && *p->ctx.ep_title ? "  \xC2\xB7  " : "", p->ctx.ep_title ? p->ctx.ep_title : "");
        vn_back_title(bar, p->ctx.name ? p->ctx.name : "", meta);

        if (st == PL_PLAYING) {
            float sh = AS_U(38);
            as_fill_v(as_rect(0, AS_SCREEN_H - sh, AS_SCREEN_W, sh), 0, as_hexa(0x000000, 0), as_hexa(0x000000, 0.9f));
            float len_s = dur ? dur / 1000.f : 0.f;
            AsRect sr = as_rect(AS_MARGIN, AS_U(34), AS_SCREEN_W - AS_MARGIN * 2, AS_U(3) + as_txt_h(AS_T_META));
            float cur_s = shown_pos(p) / 1000.f;
            float np = as_seek(as_id("vn.pl.seek"), sr, cur_s, len_s > 0 ? len_s : 1.f, p->zone == Z_SEEK && p->panel == P_NONE);
            if (fabsf(np - cur_s) > 0.5f && len_s > 0) {
                p->seek_target = (int64_t)(np * 1000.f);
                p->seek_commit = 0.25f;
                p->zone = Z_SEEK;
                p->idle = 0;
            }

            const float cy = AS_U(45), cx = AS_SCREEN_W * 0.5f;
            struct { float x, d; AsIcon ic; } B[B_COUNT] = {
                { AS_MARGIN + AS_U(3), AS_U(6), as_icon_volume },
                { cx - AS_U(11), AS_U(6), as_icon_chevron_left },
                { cx, AS_U(8), pl_paused() ? as_icon_play : as_icon_pause },
                { cx + AS_U(11), AS_U(6), as_icon_chevron_right },
                { AS_SCREEN_W - AS_MARGIN - AS_U(3), AS_U(6), as_icon_next },
            };
            for (int i = 0; i < B_COUNT; i++) {
                if (i == B_NEXT && !can_next) continue;
                bool f = p->panel == P_NONE && ((p->zone == Z_BUTTONS && p->btn == i) || (i == B_BOOST && p->zone == Z_BOOST));
                if (as_icon_button(as_idx(as_id("vn.pl.btn"), i), B[i].x, cy, B[i].d, B[i].ic, i == B_PLAY, f) == AS_G_TAP) {
                    p->zone = Z_BUTTONS;
                    p->btn = i;
                    press(p, i);
                }
            }
            char sk[8];
            snprintf(sk, sizeof sk, "%d", p->skip_ms / 1000);
            as_txt(AS_T_TINY, sk, B[B_BACK10].x, cy + AS_U(3) + AS_HALF, TH->text3, AS_AL_CENTER);
            as_txt(AS_T_TINY, sk, B[B_FWD10].x, cy + AS_U(3) + AS_HALF, TH->text3, AS_AL_CENTER);
            if (p->boost > 100) {
                char bl[16];
                snprintf(bl, sizeof(bl), "%d%%", p->boost);
                as_badge(B[B_BOOST].x + AS_U(4), cy, bl, true, AS_AL_LEFT);
            }
            if (can_next) as_txt(AS_T_TINY, p->ctx.q_labels[0] ? p->ctx.q_labels[0] : "Next", B[B_NEXT].x, cy + AS_U(3) + AS_HALF, TH->text3, AS_AL_CENTER);

            draw_options(p, AS_U(52));

            /* audio boost panel */
            float bo = as_spring(as_id("vn.pl.boost"), p->zone == Z_BOOST ? 1.f : 0.f, AS_SPRING_GLIDE);
            if (bo > 0.01f) {
                as_alpha_push(bo);
                AsRect pr = as_rect(AS_MARGIN, AS_U(16), AS_U(44), AS_U(15));
                AsRect c = as_sheet(pr, bo, true);
                char v[48];
                snprintf(v, sizeof(v), "%d%%", p->boost);
                as_txt(AS_T_HEADING, "Audio boost", c.x, c.y, TH->text, AS_AL_LEFT);
                as_txt(AS_T_HEADING, v, as_right(c), c.y, p->boost > 100 ? TH->accent_text : TH->text2, AS_AL_RIGHT);
                float val = (p->boost - BOOST_MIN) / (float)(BOOST_MAX - BOOST_MIN);
                float nv = as_slider(as_id("vn.pl.boost.s"), as_rect(c.x, c.y + AS_U(4), c.w, AS_U(3)), val, p->zone == Z_BOOST);
                if (fabsf(nv - val) > 0.001f) {
                    int pct = BOOST_MIN + (int)lroundf(nv * (BOOST_MAX - BOOST_MIN) / BOOST_STEP) * BOOST_STEP;
                    set_boost(p, pct);
                    p->zone = Z_BOOST;
                    p->idle = 0;
                }
                as_alpha_pop();
            }

            AsHint h[5];
            int nh = 0;
            if (p->panel != P_NONE) {
                h[nh++] = (AsHint){ AS_UP, AS_DOWN, "Move" };
                if (p->panel == P_EPISODES) h[nh++] = (AsHint){ AS_L, AS_R, "Season" };
                h[nh++] = (AsHint){ AS_CONFIRM, 0, "Select" };
                h[nh++] = (AsHint){ AS_BACK, 0, "Close" };
            } else if (p->zone == Z_BOOST) { h[nh++] = (AsHint){ AS_LEFT, AS_RIGHT, "Adjust" }; h[nh++] = (AsHint){ AS_BACK, 0, "Done" }; }
            else {
                h[nh++] = (AsHint){ AS_L, AS_R, "Seek" };
                h[nh++] = (AsHint){ AS_SQUARE, 0, pl_paused() ? "Play" : "Pause" };
                h[nh++] = (AsHint){ AS_TRIANGLE, 0, upnext ? "Play next" : "Audio boost" };
                h[nh++] = (AsHint){ AS_BACK, 0, pl_paused() ? "Exit" : "Hide" };
            }
            if (p->panel == P_NONE) as_hints(as_frame_hints(), h, nh);
            else as_hints(as_rect(AS_MARGIN, as_frame_hints().y, AS_SCREEN_W - AS_MARGIN * 2 - AS_U(54), AS_H_HINTS), h, nh);
        }
        as_alpha_pop();
    }

    draw_hud(p);

    /* side panel (also reachable from the error screen: Source) */
    draw_panel(p, true);

    /* "Up next" card in the last 30 s */
    float un = as_spring(as_id("vn.pl.upnext"), upnext && p->countdown <= 0 && p->panel == P_NONE ? 1.f : 0.f, AS_SPRING_SOFT);
    if (un > 0.01f && can_next) {
        as_alpha_push(un);
        AsRect r = as_rect(AS_SCREEN_W - AS_MARGIN - AS_U(36), AS_U(11) + (1 - un) * AS_U(2), AS_U(36), AS_U(11));
        as_surface(r, AS_R_LG, AS_RAISED, 0.5f);
        as_txt(AS_T_META, "Up next", r.x + AS_U(2), r.y + AS_U(2), TH->accent_text, AS_AL_LEFT);
        char t[200];
        snprintf(t, sizeof(t), "%s%s%s", p->ctx.q_labels[0] ? p->ctx.q_labels[0] : "", p->ctx.q_titles[0] ? "  \xC2\xB7  " : "", p->ctx.q_titles[0] ? p->ctx.q_titles[0] : "");
        as_txt_fit(AS_T_LABEL, t, r.x + AS_U(2), r.y + AS_U(5), r.w - AS_U(4), TH->text, AS_AL_LEFT);
        if (as_touch_item(as_id("vn.pl.upnext.t"), r, 0) == AS_G_TAP) { save_progress(p, 0); account_changed(); play_next(p); as_alpha_pop(); as_theme_set(saved, as_theme_accent()); return; }
        as_alpha_pop();
    }

    /* end-of-episode countdown */
    if (p->countdown > 0 && can_next) {
        as_scrim(0.7f);
        AsRect c = as_sheet(as_center(as_screen(), AS_U(60), AS_U(26)), 1.f, true);
        as_txt(AS_T_META, "Up next", c.x, c.y, TH->accent_text, AS_AL_LEFT);
        as_txt_fit(AS_T_TITLE, p->ctx.q_labels[0] ? p->ctx.q_labels[0] : "Next episode", c.x, c.y + AS_U(3), c.w, TH->text, AS_AL_LEFT);
        if (p->ctx.q_titles[0]) as_txt_fit(AS_T_CALLOUT, p->ctx.q_titles[0], c.x, c.y + AS_U(3) + as_txt_h(AS_T_TITLE), c.w, TH->text2, AS_AL_LEFT);
        float k = 1.f - p->countdown / COUNTDOWN_S;
        as_progress(as_id("vn.pl.count"), as_rect(c.x, as_bottom(c) - AS_H_BUTTON - AS_U(3), c.w, AS_HALF), k);
        char pl_lab[48];
        snprintf(pl_lab, sizeof(pl_lab), "Play now (%d)", (int)ceilf(p->countdown));
        AsButtonSpec go = { pl_lab, NULL, AS_CONFIRM, AS_BTN_PRIMARY, false, false };
        AsButtonSpec no = { "Cancel", NULL, AS_BACK, AS_BTN_QUIET, false, false };
        AsRect b1 = as_rect(c.x, as_bottom(c) - AS_H_BUTTON, as_button_w(&go), AS_H_BUTTON);
        AsRect b2 = as_rect(as_right(b1) + AS_U(2), b1.y, as_button_w(&no), AS_H_BUTTON);
        if (as_button(as_id("vn.pl.go"), b1, &go, true) == AS_G_TAP) { p->countdown = 0; play_next(p); as_theme_set(saved, as_theme_accent()); return; }
        if (as_button(as_id("vn.pl.no"), b2, &no, false) == AS_G_TAP) { p->countdown = 0; vn_pop(); }
    }
    as_theme_set(saved, as_theme_accent());
}

static void player_destroy(VnScreen *s) {
    Player *p = (Player *)s;
    pl_restore_brightness();   /* back to the system setting */
    if (pl_state() == PL_PLAYING && !p->ended_handled) save_progress(p, 0);
    pl_close();
    playctx_clear(&p->ctx);
    for (int i = 0; i < p->nstreams; i++) stream_free_fields(&p->streams[i]);
    free(p->streams);
    subs_free_list(p->subs, p->nsubs);
    subs_free_cues(p->cues, p->ncues);
    meta_free(p->meta);
}

VnScreen *scr_player_create(const StreamList *list, int index, const PlayCtx *ctx) {
    if (!list || index < 0 || index >= list->count) return NULL;
    Player *p = calloc(1, sizeof(Player));
    if (!p) return NULL;
    p->base.frame = player_frame;
    p->base.destroy = player_destroy;
    playctx_copy(&p->ctx, ctx);
    p->streams = calloc((size_t)list->count, sizeof(Stream));
    if (p->streams) {
        for (int i = 0; i < list->count; i++) stream_copy(&p->streams[i], &list->items[i]);
        p->nstreams = list->count;
        p->cur = index;
    }
    p->seek_target = -1;
    p->btn = B_PLAY;
    p->opt = O_SUBS;
    p->sub_sel = -1;
    p->sub_auto = 1;
    p->last_save = now_ms();
    const char *b = settings_get("player.boost");
    p->boost = b ? AS_CLAMP(atoi(b), BOOST_MIN, BOOST_MAX) : 100;
    pl_set_boost(p->boost);
    const char *a = settings_get("player.aspect");
    pl_set_aspect(a ? atoi(a) : PL_AR_FIT);
    const char *sk = settings_get("player.skip");
    p->skip_ms = AS_CLAMP(sk ? atoi(sk) : 10, 5, 60) * 1000;
    p->autoplay = vn_setting_on("player.autoplay", 1);
    const char *sz = settings_get("player.subsize");
    int zi = sz ? AS_CLAMP(atoi(sz), 0, 2) : 1;
    p->sub_type = zi == 0 ? AS_T_BODY : zi == 2 ? AS_T_TITLE : AS_T_HEADING;
    uint64_t resume = 0;
    const Progress *pr = ctx->video_id ? progress_get(ctx->video_id) : NULL;
    if (pr && pr->duration_ms && pr->position_ms > 30000 && pr->position_ms < pr->duration_ms * 95 / 100) resume = pr->position_ms - 3000;
    img_clear();   /* give the decoder the memory the artwork was using */
    const Stream *st = &list->items[index];
    pl_open(st->url, st->hdr_names, st->hdr_values, st->nhdr, resume);
    p->wait_manifests = g_manifests_pending > 0;
    if (p->wait_manifests) p->meta_state = p->ctx.type && !strcmp(p->ctx.type, "series") ? 0 : -1;   /* asked once ready */
    else { fetch_subs(p); fetch_meta(p); }
    return &p->base;
}

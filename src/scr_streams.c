/* Stream picker: asks every stream add-on at once and lists the results, the
 * ones most likely to play on the Vita first. In auto-play mode (next episode)
 * it starts the stream that matches the previous one. */
#include "vn.h"
#include "jobs.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define POSTER_W 152
#define POSTER_H 228

typedef struct {
    VnScreen base;
    PlayCtx ctx;
    StreamList list;
    char **labels, **details;   /* display strings per stream */
    int nlab;
    int total_jobs, done_jobs;
    AsList sel;             /* index within the current group */
    int user_moved;
    /* streams grouped by add-on */
    char *groups[MAX_ADDONS + 1];
    int gcount[MAX_ADDONS + 1];
    int ngroups, group;
    int *items;             /* list indexes in the current group */
    int nitems;
    int zone;               /* 0 add-on tabs, 1 streams */
    int maxq;               /* Settings › Player › Stream quality (0 any) */
    /* which add-ons are still searching (shown while results arrive) */
    char *asked[MAX_ADDONS];
    int asked_done[MAX_ADDONS], nasked;
    int above_hidden;       /* streams dropped for being above it */
    int none_low;           /* nothing at or below it: everything is shown */
    int autoplay;
    char *binge, *prev_addon;
} Streams;

typedef struct {
    Streams *s;
    AddonRef ref;
    char *type, *id;
    StreamList result;
    int ok;
} StreamJob;

static void stream_work(void *ud) {
    StreamJob *j = ud;
    Addon stub;
    addonref_stub(&j->ref, &stub);
    j->ok = addon_fetch_streams(&stub, j->type, j->id, &j->result) == 0;
}

static void free_labels(Streams *s) {
    for (int i = 0; i < s->nlab; i++) { free(s->labels[i]); free(s->details[i]); }
    free(s->labels); free(s->details);
    s->labels = s->details = NULL;
    s->nlab = 0;
}

/* "a\nb\nc" -> "a  ·  b  ·  c" (first `max` lines) */
static char *join_lines(const char *src, int max) {
    if (!src) return xstrdup("");
    char *own = xstrdup(src);
    vn_strip_symbols(own);
    const char *t = own;
    StrBuf b;
    memset(&b, 0, sizeof(b));
    int lines = 0;
    const char *p = t;
    while (*p && lines < max) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        while (n && (p[n - 1] == ' ' || p[n - 1] == '\r')) n--;
        if (n) {
            char *seg = xstrndup(p, n);
            if (lines) sb_append(&b, "  \xC2\xB7  ");
            sb_append(&b, seg);
            free(seg);
            lines++;
        }
        if (!e) break;
        p = e + 1;
    }
    char *out = b.s ? b.s : xstrdup("");
    free(own);
    return out;
}

static void rebuild_labels(Streams *s) {
    free_labels(s);
    int n = s->list.count;
    if (!n) return;
    s->labels = calloc((size_t)n, sizeof(char *));
    s->details = calloc((size_t)n, sizeof(char *));
    if (!s->labels || !s->details) { free(s->labels); free(s->details); s->labels = s->details = NULL; return; }
    for (int i = 0; i < n; i++) {
        Stream *st = &s->list.items[i];
        char *name = join_lines(st->name, 2);
        s->labels[i] = name[0] ? name : (free(name), xstrdup(st->addon_name ? st->addon_name : "Stream"));
        char *title = join_lines(st->title, 2);
        s->details[i] = xstrdup(title);
        free(title);
    }
    s->nlab = n;
}

/* Keep only streams at or below the chosen quality (unknown quality stays). If none are,
 * keep everything and say so rather than show an empty list. */
static void apply_quality(Streams *s) {
    s->none_low = 0;
    if (!s->maxq) return;
    int low = 0, above = 0;
    for (int i = 0; i < s->list.count; i++) {
        int q = s->list.items[i].quality;
        if (q > s->maxq) above++;
        else if (q > 0) low++;
    }
    if (!above) return;
    if (!low) { s->none_low = 1; return; }
    int w = 0;
    for (int i = 0; i < s->list.count; i++) {
        if (s->list.items[i].quality > s->maxq) { stream_free_fields(&s->list.items[i]); continue; }
        s->list.items[w++] = s->list.items[i];
    }
    s->above_hidden += s->list.count - w;
    s->list.count = w;
}

static void start_index(Streams *s, int idx) {
    if (idx < 0 || idx >= s->list.count) return;
    s->autoplay = 0;
    vn_push(scr_player_create(&s->list, idx, &s->ctx));
}

static int addon_order(const char *name) {
    for (int i = 0; i < g_naddons; i++)
        if (name && g_addons[i]->name && !strcmp(g_addons[i]->name, name)) return i;
    return MAX_ADDONS;
}

static void free_groups(Streams *s) {
    for (int i = 0; i < s->ngroups; i++) free(s->groups[i]);
    s->ngroups = 0;
    free(s->items);
    s->items = NULL;
    s->nitems = 0;
}

/* the current group's streams, best first (the list is already sorted) */
static void select_group(Streams *s, int g, int keep_idx) {
    s->group = AS_CLAMP(g, 0, s->ngroups ? s->ngroups - 1 : 0);
    free(s->items);
    s->items = calloc((size_t)(s->list.count ? s->list.count : 1), sizeof(int));
    s->nitems = 0;
    int sel = 0;
    for (int i = 0; s->items && i < s->list.count && s->ngroups; i++) {
        const char *a = s->list.items[i].addon_name ? s->list.items[i].addon_name : "";
        if (strcmp(a, s->groups[s->group])) continue;
        if (i == keep_idx) sel = s->nitems;
        s->items[s->nitems++] = i;
    }
    as_list_set(&s->sel, s->nitems, sel);
    s->sel.scroll_target = AS_MAX(0.f, sel - 2.f);
}

static void rebuild_groups(Streams *s, int keep_idx) {
    char *cur = s->ngroups ? xstrdup(s->groups[s->group]) : NULL;
    free_groups(s);
    for (int i = 0; i < s->list.count; i++) {
        const char *a = s->list.items[i].addon_name ? s->list.items[i].addon_name : "";
        int found = -1;
        for (int g = 0; g < s->ngroups; g++) if (!strcmp(s->groups[g], a)) { found = g; break; }
        if (found < 0 && s->ngroups < MAX_ADDONS + 1) { found = s->ngroups; s->groups[s->ngroups] = xstrdup(a); s->gcount[s->ngroups++] = 0; }
        if (found >= 0) s->gcount[found]++;
    }
    /* add-ons in installed order */
    for (int a = 1; a < s->ngroups; a++)
        for (int b = a; b > 0 && addon_order(s->groups[b]) < addon_order(s->groups[b - 1]); b--) {
            char *t = s->groups[b]; s->groups[b] = s->groups[b - 1]; s->groups[b - 1] = t;
            int c = s->gcount[b]; s->gcount[b] = s->gcount[b - 1]; s->gcount[b - 1] = c;
        }
    int g = 0;
    const char *want = cur;
    if (!want && keep_idx >= 0 && keep_idx < s->list.count) want = s->list.items[keep_idx].addon_name;
    if (!want && s->list.count) want = s->list.items[0].addon_name;   /* the add-on with the best stream */
    for (int i = 0; want && i < s->ngroups; i++) if (!strcmp(s->groups[i], want)) g = i;
    select_group(s, g, keep_idx);
    free(cur);
}

static void try_autoplay(Streams *s, int all_done) {
    if (!s->autoplay || s->list.count == 0) {
        if (s->autoplay && all_done) { s->autoplay = 0; vn_toast("No stream found for the next episode"); }
        return;
    }
    if (s->binge)
        for (int i = 0; i < s->list.count; i++)
            if (s->list.items[i].binge_group && !strcmp(s->list.items[i].binge_group, s->binge)) { start_index(s, i); return; }
    if (!all_done) return;
    for (int i = 0; i < s->list.count; i++)
        if (s->prev_addon && s->list.items[i].addon_name && !strcmp(s->list.items[i].addon_name, s->prev_addon) &&
            s->list.items[i].compat == COMPAT_LIKELY) { start_index(s, i); return; }
    if (s->list.items[0].compat == COMPAT_LIKELY) { start_index(s, 0); return; }
    s->autoplay = 0;
    vn_toast("Choose a stream for the next episode");
}

static void stream_done(void *ud) {
    StreamJob *j = ud;
    Streams *s = j->s;
    if (vn_screen_release(&s->base)) {
        s->done_jobs++;
        for (int k = 0; k < s->nasked; k++)
            if (!s->asked_done[k] && j->ref.name && !strcmp(s->asked[k], j->ref.name)) { s->asked_done[k] = 1; break; }
        char *sel_url = NULL;
        if (s->user_moved && s->sel.index < s->nitems) sel_url = xstrdup(s->list.items[s->items[s->sel.index]].url);
        streams_append(&s->list, &j->result);
        streams_sort(&s->list);
        apply_quality(s);
        rebuild_labels(s);
        int idx = -1;
        if (sel_url) {
            for (int i = 0; i < s->list.count; i++) if (!strcmp(s->list.items[i].url, sel_url)) { idx = i; break; }
            free(sel_url);
        }
        if (!s->user_moved) { free_groups(s); }   /* follow the best add-on until the user picks */
        rebuild_groups(s, idx);
        if (vn_top() == &s->base) try_autoplay(s, s->done_jobs >= s->total_jobs);
    }
    streamlist_free(&j->result);
    addonref_free(&j->ref);
    free(j->type);
    free(j->id);
    free(j);
}

static const char *quality_text(int q) {
    if (q >= 2000) return "4K";
    if (q >= 1000) return "1080p";
    if (q >= 700) return "720p";
    if (q >= 400) return "480p";
    if (q >= 300) return "360p";
    return NULL;
}

static void group_label(Streams *s, int g, char *out, size_t n) {
    snprintf(out, n, "%s  %d", s->groups[g][0] ? s->groups[g] : "Add-on", s->gcount[g]);
}

static void streams_frame(VnScreen *sc) {
    Streams *s = (Streams *)sc;
    const AsRect body = as_frame_body();
    AsRect list = body;
    AsRect left = as_cut_left(&list, POSTER_W + AS_U(2));
    as_cut_left(&list, AS_U(2));
    const float rh = AS_H_ROW_DETAIL + AS_HALF;
    AsRect head = as_cut_top(&list, AS_U(4));
    AsRect tabs = as_cut_top(&list, AS_H_CHIP);
    as_cut_top(&list, AS_U(2));
    AsRect lr = list;
    float vis = lr.h / rh;
    int n = s->nitems;
    bool loading = s->done_jobs < s->total_jobs;

    if (!vn_text_active()) {
        if (as_pressed(AS_BACK)) {
            if (s->autoplay) s->autoplay = 0;
            else vn_pop();
        } else {
            int dir = as_nav(AS_L) ? -1 : as_nav(AS_R) ? 1 : 0;
            if (s->zone == 0) {
                if (as_nav(AS_LEFT)) dir = -1;
                if (as_nav(AS_RIGHT)) dir = 1;
                if ((as_nav(AS_DOWN) || as_pressed(AS_CONFIRM)) && n) s->zone = 1;
            } else if (n) {
                int old = s->sel.index;
                if (as_nav(AS_UP) && s->sel.index == 0 && s->ngroups > 1) s->zone = 0;
                else as_list_nav(&s->sel, false, vis);
                if (s->sel.index != old) { s->user_moved = 1; s->autoplay = 0; }
                if (as_pressed(AS_CONFIRM)) start_index(s, s->items[s->sel.index]);
            }
            if (dir && s->ngroups > 1) {
                int g = AS_CLAMP(s->group + dir, 0, s->ngroups - 1);
                if (g != s->group) { select_group(s, g, -1); s->user_moved = 1; s->autoplay = 0; }
            }
        }
    }
    n = s->nitems;
    if (!n && s->zone == 1 && s->ngroups) s->zone = 0;

    AsArt pa = vn_cover_art(s->ctx.poster, POSTER_W, POSTER_H, s->ctx.name, NULL);
    as_ambient(as_art_color(&pa));
    as_backdrop();

    char meta[200] = "";
    if (s->ctx.ep_label) snprintf(meta, sizeof(meta), "%s%s%s", s->ctx.ep_label, s->ctx.ep_title && *s->ctx.ep_title ? "  \xC2\xB7  " : "", s->ctx.ep_title ? s->ctx.ep_title : "");
    vn_back_title(as_frame_top(), s->ctx.name ? s->ctx.name : "Streams", meta);

    /* left: poster + what we're playing */
    AsRect pr = as_rect(left.x, left.y, POSTER_W, POSTER_H);
    as_elevation(pr, AS_R_MD, AS_ELEV_3);
    as_art(pr, AS_R_MD, &pa);
    float y = as_bottom(pr) + AS_U(2);
    if (s->ctx.ep_label) {
        as_txt_fit(AS_T_LABEL, s->ctx.ep_label, left.x, y, left.w, TH->text, AS_AL_LEFT);
        y += as_txt_h(AS_T_LABEL);
        if (s->ctx.ep_title) as_txt_wrap(AS_T_META, s->ctx.ep_title, left.x, y, POSTER_W, TH->text2, AS_AL_LEFT, 2);
    } else {
        as_txt_wrap(AS_T_LABEL, s->ctx.name ? s->ctx.name : "", left.x, y, POSTER_W, TH->text, AS_AL_LEFT, 2);
    }

    /* header: count + progress */
    char hd[96], trail[96] = "";
    int total = s->list.count;
    if (loading && !total) snprintf(hd, sizeof(hd), "Finding streams");
    else snprintf(hd, sizeof(hd), "%d stream%s from %d add-on%s", total, total == 1 ? "" : "s", s->ngroups, s->ngroups == 1 ? "" : "s");
    if (loading) {   /* name who we're still waiting for */
        int w = 0;
        size_t tl = 0;
        for (int k = 0; k < s->nasked && tl < sizeof(trail) - 40; k++) {
            if (s->asked_done[k]) continue;
            if (w == 2) { tl += (size_t)snprintf(trail + tl, sizeof(trail) - tl, " +%d", s->total_jobs - s->done_jobs - 2); break; }
            tl += (size_t)snprintf(trail + tl, sizeof(trail) - tl, "%s%s", w ? ", " : "Waiting for ", s->asked[k]);
            w++;
        }
        if (!w) snprintf(trail, sizeof(trail), "%d of %d add-ons", s->done_jobs, s->total_jobs);
    }
    else if (s->none_low) snprintf(trail, sizeof(trail), "No %dp streams: showing all", s->maxq);
    else if (s->above_hidden) snprintf(trail, sizeof(trail), "%d above %dp hidden", s->above_hidden, s->maxq);
    else if (s->list.hidden_unsupported) snprintf(trail, sizeof(trail), "%d hidden (torrents, external links)", s->list.hidden_unsupported);
    as_section(head, hd, trail);
    if (loading) as_spinner(head.x + as_txt_w(AS_T_HEADING, hd) + AS_U(3), as_cy(head), AS_U(2), TH->text2);

    /* add-on tabs */
    if (s->ngroups) {
        float acc = 0, want = 0;
        for (int g = 0; g < s->ngroups; g++) {
            char t[96];
            group_label(s, g, t, sizeof t);
            float cw = as_chip_w(t);
            if (g == s->group) want = acc + cw;
            acc += cw + AS_U(1);
        }
        float off = as_spring(as_id("vn.st.tabs"), AS_MAX(0.f, want - tabs.w + AS_U(2)), AS_SPRING_GLIDE);
        as_clip_push(as_rect(tabs.x - AS_U(1), tabs.y - AS_U(1), tabs.w + AS_U(2), tabs.h + AS_U(2)));
        float cx = tabs.x;
        for (int g = 0; g < s->ngroups; g++) {
            char t[96];
            group_label(s, g, t, sizeof t);
            float cw = as_chip_w(t);
            AsRect r = as_rect(roundf(cx - off), tabs.y, cw, AS_H_CHIP);
            cx += cw + AS_U(1);
            if (as_chip(as_idx(as_id("vn.st.tab"), g), r, t, g == s->group, s->zone == 0 && g == s->group) == AS_G_TAP) {
                s->zone = 0;
                if (g != s->group) { select_group(s, g, -1); s->user_moved = 1; s->autoplay = 0; }
            }
        }
        as_clip_pop();
    }

    if (!n) {
        if (!loading) {
            if (s->total_jobs == 0)
                as_empty(lr, as_icon_grid, "No stream add-ons", "Install an add-on that provides streams from the Add-ons tab", AS_NO_BTN, NULL);
            else if (!total)
                as_empty(lr, as_icon_film, "No playable streams", "None of your add-ons returned a stream for this title", AS_NO_BTN, NULL);
        } else {
            for (int i = 0; i < 3; i++)
                as_fill(as_rect(lr.x, lr.y + i * rh, lr.w, AS_H_ROW_DETAIL), AS_R_LG, as_alpha(TH->surface1, 0.6f - i * 0.15f));
        }
    } else {
        float maxs = AS_MAX(0.f, n - vis);
        s->sel.scroll_target = AS_CLAMP(s->sel.scroll_target, 0, maxs);
        float pos = as_touch_scroll(as_id("vn.st.scroll"), lr, false, &s->sel.scroll_target, rh, maxs);
        as_clip_push(as_rect(lr.x - AS_U(2), lr.y - AS_HALF, lr.w + AS_U(4), lr.h + AS_HALF));
        for (int k = 0; k < n; k++) {
            float ry = roundf(lr.y + (k - pos) * rh);
            if (ry > as_bottom(lr) || ry + rh < lr.y) continue;
            int i = s->items[k];
            Stream *st = &s->list.items[i];
            const char *q = quality_text(st->quality);
            float qw = q ? AS_MAX(AS_H_BADGE, as_ceil8(as_txt_w(AS_T_TINY, q) + AS_U(2))) + AS_U(1) : 0;
            float bw = vn_compat_badge_w(st->compat) + qw;
            AsRowSpec row;
            memset(&row, 0, sizeof(row));
            row.icon = as_icon_play;
            row.label = s->labels ? s->labels[i] : st->addon_name;
            row.detail = s->details ? s->details[i] : NULL;
            row.value = vn_spacer(bw);    /* room for the badges drawn below */
            row.acc = AS_ACC_VALUE;
            AsRect r = as_rect(lr.x, ry, lr.w, AS_H_ROW_DETAIL);
            bool foc = s->zone == 1 && k == s->sel.index;
            AsGesture g = as_row(as_idx(as_id("vn.st.row"), i), r, &row, foc);
            float bx = as_right(r) - AS_U(2), cy = as_cy(r) - (foc ? 2 : 0);
            if (q) { as_badge(bx, cy, q, false, AS_AL_RIGHT); bx -= qw; }
            vn_compat_badge(bx, cy, st->compat);
            if (g == AS_G_TAP) {
                if (foc) start_index(s, i);
                else { s->zone = 1; as_list_focus(&s->sel, k, vis); s->user_moved = 1; s->autoplay = 0; }
            }
        }
        as_clip_pop();
        if (n > vis) as_scrollbar(lr, pos, vis, (float)n);
    }

    AsHint h[4];
    int nh = 0;
    if (s->ngroups > 1) h[nh++] = (AsHint){ AS_L, AS_R, "Add-on" };
    if (n && s->zone == 1) { h[nh++] = (AsHint){ AS_UP, AS_DOWN, "Move" }; h[nh++] = (AsHint){ AS_CONFIRM, 0, "Play" }; }
    else if (n) h[nh++] = (AsHint){ AS_CONFIRM, 0, "Streams" };
    h[nh++] = (AsHint){ AS_BACK, 0, s->autoplay ? "Cancel" : "Back" };
    as_hints(as_frame_hints(), h, nh);

    /* auto-play card */
    float ap = as_spring(as_id("vn.st.auto"), s->autoplay ? 1.f : 0.f, AS_SPRING_GLIDE);
    if (ap > 0.01f) {
        as_scrim(ap * 0.75f);
        as_alpha_push(ap);
        AsRect c = as_sheet(as_center(as_screen(), AS_U(56), AS_U(22)), ap, true);
        char t[160];
        snprintf(t, sizeof(t), "Up next  \xC2\xB7  %s", s->ctx.ep_label ? s->ctx.ep_label : "");
        as_txt_fit(AS_T_TITLE, t, c.x, c.y, c.w, TH->text, AS_AL_LEFT);
        as_txt_fit(AS_T_CALLOUT, s->ctx.ep_title ? s->ctx.ep_title : s->ctx.name, c.x, c.y + as_txt_h(AS_T_TITLE), c.w, TH->text2, AS_AL_LEFT);
        as_spinner(c.x + AS_U(2), as_bottom(c) - AS_U(2), AS_U(2), TH->accent);
        as_txt(AS_T_META, "Finding a matching stream\xE2\x80\xA6", c.x + AS_U(5), as_bottom(c) - AS_U(2) - as_txt_h(AS_T_META) / 2, TH->text3, AS_AL_LEFT);
        as_alpha_pop();
    }
}

static void streams_destroy(VnScreen *sc) {
    Streams *s = (Streams *)sc;
    free_labels(s);
    free_groups(s);
    for (int k = 0; k < s->nasked; k++) free(s->asked[k]);
    streamlist_free(&s->list);
    playctx_clear(&s->ctx);
    free(s->binge);
    free(s->prev_addon);
}

VnScreen *scr_streams_create(const PlayCtx *ctx, const char *binge, const char *addon, int autoplay) {
    Streams *s = calloc(1, sizeof(Streams));
    if (!s) return NULL;
    s->base.frame = streams_frame;
    s->base.destroy = streams_destroy;
    playctx_copy(&s->ctx, ctx);
    s->autoplay = autoplay;
    s->zone = 1;
    const char *mq = settings_get("player.maxq");
    s->maxq = mq ? atoi(mq) : 0;
    s->binge = xstrdup(binge);
    s->prev_addon = xstrdup(addon);
    for (int i = 0; i < g_naddons; i++) {
        if (!addon_supports(g_addons[i], "stream", ctx->type, ctx->video_id)) continue;
        StreamJob *j = calloc(1, sizeof(StreamJob));
        if (!j) continue;
        j->s = s;
        j->ref = addonref_make(g_addons[i]);
        j->type = xstrdup(ctx->type);
        j->id = xstrdup(ctx->video_id);
        s->total_jobs++;
        vn_screen_retain(&s->base);
        s->asked[s->nasked++] = xstrdup(g_addons[i]->name ? g_addons[i]->name : "Add-on");
        jobs_submit_urgent(stream_work, stream_done, j);
    }
    if (s->total_jobs == 0) s->autoplay = 0;
    return &s->base;
}

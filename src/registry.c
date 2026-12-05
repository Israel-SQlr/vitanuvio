/* Add-on registry, AddonRef and playback context (no UI). */
#include "vn.h"
#include "account.h"
#include "jobs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

Addon *g_addons[MAX_ADDONS];
int g_naddons = 0;
int g_addons_version = 0;
int g_manifests_pending = 0;

AddonRef addonref_make(const Addon *a) {
    AddonRef r;
    r.base_url = xstrdup(a->base_url);
    r.name = xstrdup(a->name);
    return r;
}

void addonref_free(AddonRef *r) {
    free(r->base_url);
    free(r->name);
    r->base_url = r->name = NULL;
}

void addonref_stub(const AddonRef *r, Addon *stub) {
    memset(stub, 0, sizeof(*stub));
    stub->base_url = r->base_url;
    stub->name = r->name;
    stub->loaded = 1;
}

Addon *reg_by_url(const char *manifest_url) {
    for (int i = 0; i < g_naddons; i++)
        if (strcmp(g_addons[i]->manifest_url, manifest_url) == 0) return g_addons[i];
    return NULL;
}

typedef struct {
    char *url;
    Addon *result;
    int install;
} ManifestJob;

static void manifest_work(void *ud) {
    ManifestJob *j = ud;
    j->result = addon_new(j->url);
    if (j->result) addon_fetch_manifest(j->result);
}

static void manifest_done(void *ud) {
    ManifestJob *j = ud;
    if (!j->install) g_manifests_pending--;
    Addon *res = j->result;
    if (j->install) {
        if (res && res->loaded) {
            if (reg_by_url(res->manifest_url)) {
                vn_toast("That add-on is already installed");
                addon_free(res);
            } else if (g_naddons >= MAX_ADDONS) {
                vn_toast_err("You've reached the add-on limit");
                addon_free(res);
            } else {
                g_addons[g_naddons++] = res;
                reg_save();
                g_addons_version++;
                account_addons_changed();
                char msg[200];
                snprintf(msg, sizeof(msg), "Installed %s", res->name ? res->name : "add-on");
                vn_toast_ok(msg);
            }
        } else {
            vn_toast_err("Couldn't install that add-on. Check the link and your connection");
            addon_free(res);
        }
    } else {
        int replaced = 0;
        for (int i = 0; i < g_naddons && res; i++) {
            if (strcmp(g_addons[i]->manifest_url, j->url) == 0) {
                addon_free(g_addons[i]);
                g_addons[i] = res;
                replaced = 1;
                break;
            }
        }
        if (!replaced) addon_free(res);
        g_addons_version++;
    }
    free(j->url);
    free(j);
}

static void load_url_list(char **urls, int n) {
    for (int i = 0; i < n; i++) {
        if (g_naddons >= MAX_ADDONS || !urls[i] || reg_by_url(urls[i])) continue;
        Addon *a = addon_new(urls[i]);
        if (!a) continue;
        g_addons[g_naddons++] = a;
        ManifestJob *j = calloc(1, sizeof(ManifestJob));
        if (j) {
            j->url = xstrdup(urls[i]);
            g_manifests_pending++;
            jobs_submit(manifest_work, manifest_done, j);
        }
    }
}

void reg_load(void) {
    char **urls = NULL;
    int n = store_load_addon_urls(&urls);
    load_url_list(urls, n);
    for (int i = 0; i < n; i++) free(urls[i]);
    free(urls);
    g_addons_version++;
}

void reg_save(void) {
    char *urls[MAX_ADDONS];
    for (int i = 0; i < g_naddons; i++) urls[i] = g_addons[i]->manifest_url;
    if (store_save_addon_urls(urls, g_naddons) != 0) vn_toast_err("Couldn't save your add-ons");
}

void reg_install(const char *input_url) {
    char *url = addon_normalize_url(input_url);
    if (!url) { vn_toast_err("That doesn't look like a valid link"); return; }
    if (reg_by_url(url)) { vn_toast("That add-on is already installed"); free(url); return; }
    ManifestJob *j = calloc(1, sizeof(ManifestJob));
    if (!j) { free(url); return; }
    j->url = url;
    j->install = 1;
    vn_toast("Installing...");
    jobs_submit(manifest_work, manifest_done, j);
}

void reg_remove(int index) {
    if (index < 0 || index >= g_naddons) return;
    addon_free(g_addons[index]);
    memmove(&g_addons[index], &g_addons[index + 1], sizeof(Addon *) * (size_t)(g_naddons - index - 1));
    g_naddons--;
    reg_save();
    g_addons_version++;
    account_addons_changed();
}

void reg_move(int index, int delta) {
    int to = index + delta;
    if (index < 0 || index >= g_naddons || to < 0 || to >= g_naddons) return;
    Addon *t = g_addons[to];
    g_addons[to] = g_addons[index];
    g_addons[index] = t;
    reg_save();
    g_addons_version++;
    account_addons_changed();
}

void app_addons_set_urls(char **urls, int n) {
    for (int i = 0; i < g_naddons; i++) addon_free(g_addons[i]);
    g_naddons = 0;
    load_url_list(urls, n);
    reg_save();
    g_addons_version++;
}

/* ------------------------------------------------------------------ playback context */

void playctx_queue_add(PlayCtx *c, const char *id, const char *label, const char *title) {
    if (!id || c->nq >= PLAYCTX_MAX_QUEUE) return;
    if (!c->q_ids) {
        c->q_ids = calloc(PLAYCTX_MAX_QUEUE, sizeof(char *));
        c->q_labels = calloc(PLAYCTX_MAX_QUEUE, sizeof(char *));
        c->q_titles = calloc(PLAYCTX_MAX_QUEUE, sizeof(char *));
        if (!c->q_ids || !c->q_labels || !c->q_titles) {
            free(c->q_ids); free(c->q_labels); free(c->q_titles);
            c->q_ids = c->q_labels = c->q_titles = NULL;
            return;
        }
    }
    c->q_ids[c->nq] = xstrdup(id);
    c->q_labels[c->nq] = xstrdup(label);
    c->q_titles[c->nq] = xstrdup(title);
    c->nq++;
}

static void copy_head(PlayCtx *dst, const PlayCtx *src) {
    memset(dst, 0, sizeof(*dst));
    dst->type = xstrdup(src->type);
    dst->meta_id = xstrdup(src->meta_id);
    dst->name = xstrdup(src->name);
    dst->poster = xstrdup(src->poster);
}

void playctx_copy(PlayCtx *dst, const PlayCtx *src) {
    copy_head(dst, src);
    dst->video_id = xstrdup(src->video_id);
    dst->ep_label = xstrdup(src->ep_label);
    dst->ep_title = xstrdup(src->ep_title);
    for (int i = 0; i < src->nq; i++) playctx_queue_add(dst, src->q_ids[i], src->q_labels[i], src->q_titles[i]);
}

void playctx_clear(PlayCtx *c) {
    free(c->type); free(c->meta_id); free(c->name); free(c->poster);
    free(c->video_id); free(c->ep_label); free(c->ep_title);
    for (int i = 0; i < c->nq; i++) { free(c->q_ids[i]); free(c->q_labels[i]); free(c->q_titles[i]); }
    free(c->q_ids); free(c->q_labels); free(c->q_titles);
    memset(c, 0, sizeof(*c));
}

int playctx_advance(PlayCtx *dst, const PlayCtx *c) {
    memset(dst, 0, sizeof(*dst));
    if (c->nq <= 0) return 0;
    copy_head(dst, c);
    dst->video_id = xstrdup(c->q_ids[0]);
    dst->ep_label = xstrdup(c->q_labels[0]);
    dst->ep_title = xstrdup(c->q_titles[0]);
    for (int i = 1; i < c->nq; i++) playctx_queue_add(dst, c->q_ids[i], c->q_labels[i], c->q_titles[i]);
    return 1;
}

const char *vn_type_label(const char *type) {
    if (!type) return "";
    if (!strcmp(type, "movie")) return "Movies";
    if (!strcmp(type, "series")) return "Series";
    if (!strcmp(type, "tv")) return "TV";
    if (!strcmp(type, "channel")) return "Channels";
    return type;
}

void vn_episode_label(const Video *v, char *out, size_t n) {
    if (v->season > 0) snprintf(out, n, "S%dE%d", v->season, v->episode);
    else snprintf(out, n, "Special %d", v->episode);
}

void playctx_for_episode(PlayCtx *c, const Meta *m, int vidx, const char *type, const char *meta_id,
                         const char *name, const char *poster) {
    memset(c, 0, sizeof(*c));
    if (!m || vidx < 0 || vidx >= m->nvideos) return;
    const Video *v = &m->videos[vidx];
    char label[32];
    vn_episode_label(v, label, sizeof(label));
    c->type = xstrdup(type);
    c->meta_id = xstrdup(meta_id);
    c->name = xstrdup(name);
    c->poster = xstrdup(poster);
    c->video_id = xstrdup(v->id);
    c->ep_label = xstrdup(label);
    c->ep_title = xstrdup(v->title);
    for (int i = vidx + 1; i < m->nvideos && c->nq < PLAYCTX_MAX_QUEUE; i++) {
        const Video *nv = &m->videos[i];
        if (nv->season == 0 && v->season != 0) break;   /* specials are sorted last */
        char nl[32];
        vn_episode_label(nv, nl, sizeof(nl));
        playctx_queue_add(c, nv->id, nl, nv->title);
    }
}

/* ------------------------------------------------------------------ streams */

void stream_copy(Stream *dst, const Stream *src) {
    memset(dst, 0, sizeof(*dst));
    dst->addon_name = xstrdup(src->addon_name);
    dst->name = xstrdup(src->name);
    dst->binge_group = xstrdup(src->binge_group);
    dst->title = xstrdup(src->title);
    dst->url = xstrdup(src->url);
    dst->compat = src->compat;
    dst->quality = src->quality;
    if (src->nhdr > 0) {
        dst->hdr_names = calloc((size_t)src->nhdr, sizeof(char *));
        dst->hdr_values = calloc((size_t)src->nhdr, sizeof(char *));
        if (dst->hdr_names && dst->hdr_values) {
            for (int i = 0; i < src->nhdr; i++) {
                dst->hdr_names[i] = xstrdup(src->hdr_names[i]);
                dst->hdr_values[i] = xstrdup(src->hdr_values[i]);
            }
            dst->nhdr = src->nhdr;
        }
    }
}

static const char *compat_text(Compat c) {
    return c == COMPAT_LIKELY ? "Plays" : c == COMPAT_UNKNOWN ? "May not play" : "Won't play";
}

float vn_compat_badge_w(Compat c) {
    return as_ceil8(as_txt_w(AS_T_TINY, compat_text(c)) + AS_U(2) + AS_U(1) + AS_HALF);
}

float vn_compat_badge(float right, float cy, Compat c) {
    const AsTheme *t = as_theme();
    AsColor col = c == COMPAT_LIKELY ? t->success : c == COMPAT_UNKNOWN ? t->warning : t->danger;
    float w = vn_compat_badge_w(c), h = AS_H_BADGE;
    AsRect r = as_rect(roundf(right - w), roundf(cy - h * 0.5f), w, h);
    as_fill(r, h * 0.5f, as_alpha(col, 0.18f));
    as_circle(r.x + AS_U(1) + 3, roundf(cy), 3, col);
    as_txt_mid(AS_T_TINY, compat_text(c), as_rect(r.x + AS_U(2), r.y, w - AS_U(3), h), col, AS_AL_LEFT);
    return w;
}

const char *vn_spacer(float w) {
    static char buf[160];
    float sw = as_txt_w(AS_T_BODY, " ");
    int n = sw > 0 ? (int)ceilf(w / sw) : 0;
    if (n > (int)sizeof(buf) - 1) n = (int)sizeof(buf) - 1;
    memset(buf, ' ', (size_t)n);
    buf[n] = 0;
    return buf;
}

/* Drop emoji and pictographs the UI font can't draw (stream titles are full of them), tidy spaces. */
void vn_strip_symbols(char *s) {
    if (!s) return;
    unsigned char *r = (unsigned char *)s, *w = (unsigned char *)s;
    while (*r) {
        unsigned c = *r;
        int len = c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1;
        unsigned cp = c;
        if (len == 2) cp = ((c & 0x1F) << 6) | (r[1] & 0x3F);
        else if (len == 3) cp = ((c & 0x0F) << 12) | ((r[1] & 0x3F) << 6) | (r[2] & 0x3F);
        else if (len == 4) cp = ((c & 0x07) << 18) | ((r[1] & 0x3F) << 12) | ((r[2] & 0x3F) << 6) | (r[3] & 0x3F);
        for (int k = 1; k < len; k++) if (!r[k]) { len = k; break; }
        int drop = len == 4 || (cp >= 0x2190 && cp <= 0x2BFF) || cp == 0xFE0F || cp == 0x200D || cp == 0x20E3;
        if (!drop) { memmove(w, r, (size_t)len); w += len; }
        r += len;
    }
    *w = 0;
    /* collapse runs of spaces and trim each line */
    r = w = (unsigned char *)s;
    int start = 1;
    while (*r) {
        if (*r == ' ' && (start || r[1] == ' ' || r[1] == '\n' || !r[1])) { r++; continue; }
        start = *r == '\n';
        *w++ = *r++;
    }
    *w = 0;
}

/* ------------------------------------------------------------------ home rows */

int vn_setting_on(const char *key, int def) {
    const char *v = settings_get(key);
    return v ? atoi(v) != 0 : def;
}

static int line_index(const char *list, const char *key) {
    if (!list) return -1;
    size_t kl = strlen(key);
    int idx = 0;
    for (const char *p = list; *p;) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n == kl && !strncmp(p, key, n)) return idx;
        idx++;
        if (!e) break;
        p = e + 1;
    }
    return -1;
}

int vn_home_catalogs(HomeCat *out, int max) {
    int n = 0;
    const char *order = settings_get("home.order"), *hidden = settings_get("home.hidden");
    for (int a = 0; a < g_naddons && n < max; a++) {
        Addon *ad = g_addons[a];
        if (!ad->loaded) continue;
        for (int c = 0; c < ad->ncats && n < max; c++) {
            AddonCatalog *cat = &ad->cats[c];
            if (cat->requires_other_extra || cat->search_required) continue;
            HomeCat *h = &out[n++];
            h->a = ad;
            h->c = cat;
            snprintf(h->key, sizeof h->key, "%s|%s|%s", ad->manifest_url, cat->type, cat->id);
            h->visible = line_index(hidden, h->key) < 0;
        }
    }
    /* stable insertion sort by saved position; unknown rows keep their default place at the end */
    for (int i = 1; i < n; i++) {
        HomeCat t = out[i];
        int ti = line_index(order, t.key);
        int j = i - 1;
        while (j >= 0) {
            int pj = line_index(order, out[j].key);
            int before = ti >= 0 && (pj < 0 || ti < pj);
            if (!before) break;
            out[j + 1] = out[j];
            j--;
        }
        out[j + 1] = t;
    }
    return n;
}

void vn_home_save(const HomeCat *cats, int n) {
    StrBuf o = { 0 }, h = { 0 };
    for (int i = 0; i < n; i++) {
        sb_printf(&o, "%s%s", o.s ? "\n" : "", cats[i].key);
        if (!cats[i].visible) sb_printf(&h, "%s%s", h.s ? "\n" : "", cats[i].key);
    }
    settings_set("home.order", o.s ? o.s : "");
    settings_set("home.hidden", h.s ? h.s : "");
    sb_free(&o);
    sb_free(&h);
    g_addons_version++;   /* Home rebuilds its rows */
}

/* ------------------------------------------------------------------ library saves */

static void meta_from(LibMeta *lm, const char *background, const char *description, const char *release,
                      double rating, const char *genres_csv) {
    libmeta_init(lm);
    lm->background = xstrdup(background);
    lm->description = xstrdup(description);
    lm->release_info = xstrdup(release);
    lm->imdb_rating = rating > 0 ? rating : -1;
    lm->genres_json = genres_csv_to_json(genres_csv);
    lm->poster_shape = xstrdup("POSTER");
}

int vn_library_toggle_preview(const MetaPreview *p) {
    if (!p || !p->id) return 0;
    LibraryItem it = { p->id, p->type, p->name, p->poster, 0, { 0 } };
    const LibraryItem *had = library_get(p->id);
    if (had) libmeta_copy(&it.meta, &had->meta);   /* removing: keep what we know */
    else meta_from(&it.meta, p->background, p->description, p->release, p->rating, p->genres);
    int on = library_toggle_item(&it);
    libmeta_free(&it.meta);
    return on;
}

int vn_library_toggle_meta(const char *type, const char *id, const char *name, const char *poster, const Meta *m) {
    if (!id) return 0;
    LibraryItem it = { (char *)id, (char *)type, (char *)name, (char *)poster, 0, { 0 } };
    const LibraryItem *had = library_get(id);
    if (had) libmeta_copy(&it.meta, &had->meta);
    else if (m) meta_from(&it.meta, m->background, m->description, m->release, m->rating ? atof(m->rating) : -1, m->genres);
    else libmeta_init(&it.meta);
    int on = library_toggle_item(&it);
    libmeta_free(&it.meta);
    return on;
}

/* A collection folder: every catalog in it merged into one poster grid. */
#include "vn.h"
#include "account.h"
#include "collections.h"
#include "jobs.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int vn_poster_grid(AsId id, AsRect area, const MetaPreview *items, int n, AsGrid *g, bool input, int cols, int *long_press) {
    if (long_press) *long_press = -1;
    if (n <= 0) return -1;
    const float gap = AS_U(3);
    const float cw = floorf((area.w - gap * (cols - 1)) / cols);
    const int pw = (int)cw, ph = (int)roundf(cw * 1.5f);
    const float rh = ph + AS_U(1) + 24 + 20 + AS_U(3);
    g->cols = cols;
    g->count = n;
    g->index = AS_CLAMP(g->index, 0, n - 1);
    float vis = area.h / rh;
    int chosen = -1;
    if (input) {
        as_grid_nav(g, vis);
        if (as_pressed(AS_CONFIRM)) chosen = g->index;
        if (as_pressed(AS_SQUARE) && long_press) *long_press = g->index;
    }
    int rows = (n + cols - 1) / cols;
    float maxs = AS_MAX(0.f, rows - vis);
    g->scroll_target = AS_CLAMP(g->scroll_target, 0, maxs);
    float pos = as_touch_scroll(as_idx(id, 0x52), area, false, &g->scroll_target, rh, maxs);
    as_clip_push(as_rect(0, area.y - AS_U(1), AS_SCREEN_W, area.h + AS_U(1)));
    for (int i = 0; i < n; i++) {
        int r = i / cols, c = i % cols;
        float y = roundf(area.y + (r - pos) * rh);
        if (y > as_bottom(area) || y + rh < area.y) continue;
        const MetaPreview *it = &items[i];
        char year[8] = "";
        if (it->release) snprintf(year, sizeof year, "%.4s", it->release);
        AsArt a = vn_cover_art(it->poster, pw, ph, it->name, year[0] ? year : vn_type_label(it->type));
        if (input && i == g->index) as_ambient(as_art_color(&a));
        AsGesture ge = as_cover(as_idx(id, i), as_rect(area.x + c * (cw + gap), y, cw, rh), (float)pw / ph, &a, input && i == g->index);
        if (ge == AS_G_TAP) {
            if (i == g->index) chosen = i;
            else as_grid_focus(g, i, vis);
        } else if (ge == AS_G_LONG_PRESS && long_press) *long_press = i;
    }
    as_clip_pop();
    return chosen;
}

/* ------------------------------------------------------------------ folder screen */

typedef struct {
    VnScreen base;
    char coll_id[128], folder_id[128];
    char title[128], coll_title[128];
    MetaPreview *items;
    int n, cap;
    int pending, gen;
    AsGrid grid;
} Folder;

typedef struct {
    Folder *f;
    int gen;
    AddonRef ref;
    char *type, *id;
    MetaList result;
    int ok;
} FJob;

static void fjob_work(void *ud) {
    FJob *j = ud;
    Addon stub;
    addonref_stub(&j->ref, &stub);
    AddonCatalog c;
    memset(&c, 0, sizeof c);
    c.type = j->type;
    c.id = j->id;
    j->ok = addon_fetch_catalog(&stub, &c, NULL, &j->result) == 0;
}

static int has_id(Folder *f, const char *id) {
    for (int i = 0; id && i < f->n; i++) if (f->items[i].id && !strcmp(f->items[i].id, id)) return 1;
    return 0;
}

static void fjob_done(void *ud) {
    FJob *j = ud;
    Folder *f = j->f;
    if (vn_screen_release(&f->base) && j->gen == f->gen) {
        f->pending--;
        /* merge, skipping titles another catalog already brought */
        for (int i = 0; i < j->result.count; i++) {
            MetaPreview *m = &j->result.items[i];
            if (!m->id || has_id(f, m->id)) continue;
            if (f->n == f->cap) {
                int nc = f->cap ? f->cap * 2 : 64;
                MetaPreview *g = realloc(f->items, sizeof(MetaPreview) * (size_t)nc);
                if (!g) break;
                f->items = g;
                f->cap = nc;
            }
            f->items[f->n++] = *m;
            memset(m, 0, sizeof *m);   /* moved */
        }
    }
    metalist_free(&j->result);
    addonref_free(&j->ref);
    free(j->type);
    free(j->id);
    free(j);
}

static JNode *find_folder(Folder *f, JNode **coll) {
    for (int i = 0; i < coll_count(); i++) {
        JNode *c = coll_at(i);
        const char *cid = json_str(c, "id");
        if (!cid || strcmp(cid, f->coll_id)) continue;
        for (int k = 0; k < coll_folder_count(c); k++) {
            JNode *fo = coll_folder(c, k);
            const char *fid = json_str(fo, "id");
            if (fid && !strcmp(fid, f->folder_id)) { if (coll) *coll = c; return fo; }
        }
    }
    return NULL;
}

static void load(Folder *f) {
    for (int i = 0; i < f->n; i++) {
        MetaPreview *m = &f->items[i];
        free(m->id); free(m->type); free(m->name); free(m->poster); free(m->release);
        free(m->background); free(m->logo); free(m->description); free(m->genres);
    }
    f->n = 0;
    f->gen++;
    f->pending = 0;
    JNode *c = NULL, *fo = find_folder(f, &c);
    if (!fo) return;
    snprintf(f->title, sizeof f->title, "%s", json_str(fo, "title") ? json_str(fo, "title") : "Folder");
    snprintf(f->coll_title, sizeof f->coll_title, "%s", coll_title(c));
    int ns = folder_source_count(fo);
    for (int s = 0; s < ns; s++) {
        const char *aid, *type, *cat;
        if (!folder_source(fo, s, &aid, &type, &cat)) continue;
        for (int a = 0; a < g_naddons; a++) {
            Addon *ad = g_addons[a];
            if (!ad->loaded || !ad->id || strcmp(ad->id, aid)) continue;
            FJob *j = calloc(1, sizeof(FJob));
            if (!j) break;
            j->f = f;
            j->gen = f->gen;
            j->ref = addonref_make(ad);
            j->type = xstrdup(type);
            j->id = xstrdup(cat);
            f->pending++;
            vn_screen_retain(&f->base);
            jobs_submit(fjob_work, fjob_done, j);
            break;
        }
    }
}

static void folder_frame(VnScreen *s) {
    Folder *f = (Folder *)s;
    bool input = !vn_text_active();
    as_backdrop();
    vn_back_title(as_frame_top(), f->title, f->coll_title);
    AsRect body = as_frame_body();
    int lp = -1;
    int r = vn_poster_grid(as_id("vn.folder.grid"), body, f->items, f->n, &f->grid, input, 7, &lp);
    if (r >= 0) vn_push(scr_details_create(f->items[r].type, f->items[r].id, f->items[r].name, f->items[r].poster));
    if (lp >= 0) {
        MetaPreview *m = &f->items[lp];
        int on = library_toggle(m->id, m->type, m->name, m->poster);
        account_changed();
        g_local_version++;
        if (on) vn_toast_ok("Added to My List"); else vn_toast("Removed from My List");
    }
    if (!f->n) {
        if (f->pending) as_spinner(as_cx(body), as_cy(body), AS_U(4), TH->text2);
        else as_empty(body, as_icon_folder, "This folder is empty", "Add catalogs to it in Settings \xE2\x80\xBA Collections", AS_NO_BTN, NULL);
    }
    if (input && as_pressed(AS_BACK)) vn_pop();
    AsHint h[] = { { AS_CONFIRM, 0, "Open" }, { AS_SQUARE, 0, "My List" }, { AS_BACK, 0, "Back" } };
    as_hints(as_frame_hints(), f->n ? h : &h[2], f->n ? 3 : 1);
}

static void folder_destroy(VnScreen *s) {
    Folder *f = (Folder *)s;
    MetaList l = { f->items, f->n };
    metalist_free(&l);
}

VnScreen *scr_folder_create(const char *coll_id, const char *folder_id) {
    Folder *f = calloc(1, sizeof(Folder));
    if (!f) return NULL;
    f->base.frame = folder_frame;
    f->base.destroy = folder_destroy;
    snprintf(f->coll_id, sizeof f->coll_id, "%s", coll_id ? coll_id : "");
    snprintf(f->folder_id, sizeof f->folder_id, "%s", folder_id ? folder_id : "");
    load(f);
    return &f->base;
}

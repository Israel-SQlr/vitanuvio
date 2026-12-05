/* Main screen: shoulder tabs Home · Search · My List · Add-ons · Account.
 *
 * Home (Cinema): the focused title's artwork fills the top of the screen behind
 * its name and synopsis; below, one shelf of posters per row (Continue
 * Watching, My List, then every add-on catalog). Up / Down (or a vertical
 * swipe) moves between rows. Search shows the same rows for a query. */
#include "vn.h"
#include "account.h"
#include "jobs.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_ROWS   40
#define POSTER_W   104
#define POSTER_H   156                          /* 2:3 */
#define POSTER_GAP AS_U(3)
#define COVER_H    (POSTER_H + AS_U(1) + 24 + 20)
#define ROW_H      (AS_U(4) + AS_U(1) + COVER_H + AS_U(3))
#define SHELF_VIS  (896.0f / (POSTER_W + POSTER_GAP))

enum { T_HOME, T_SEARCH, T_LIST, T_ADDONS, T_ACCOUNT, T_COUNT };
static const char *const TABS[T_COUNT] = { "Home", "Search", "My List", "Add-ons", "Account" };

typedef enum { ROW_LOADING, ROW_READY, ROW_FAILED } RowState;
typedef enum { ROWK_CATALOG, ROWK_CONTINUE, ROWK_LIBRARY } RowKind;

typedef struct {
    char *title;
    RowKind kind;
    MetaList list;
    char **labels;          /* per item caption override (episode) */
    float *fracs;           /* per item progress */
    char **years;           /* per item caption: release year */
    RowState state;
    AsList shelf;
} Row;

typedef struct {
    Row rows[MAX_ROWS];
    int nrows;
    int cur;                /* index into visible rows */
    float vtarget;
    int generation;
    char *query;
    AsId id;
} Feed;

enum { DLG_NONE, DLG_QUIT, DLG_REMOVE, DLG_SIGNOUT };

typedef struct {
    VnScreen base;
    int tab;
    Feed home, search;
    int built_version, local_version;
    int search_zone;        /* 0 field, 1 rows */
    /* hero cross-fade */
    char hero_key[256];
    /* My List */
    AsGrid grid;
    /* Add-ons */
    AsList addons;
    int sheet;              /* options sheet open */
    int sheet_focus;
    /* Account */
    int acc_focus;
    char email[256], pass[256];
    int busy;
    /* dialogs */
    int dlg, dlg_focus;
} Main;

typedef struct {
    Main *m;
    Feed *f;
    int generation, row;
    AddonRef ref;
    char *type, *id, *extra;
    MetaList result;
    int ok;
} CatalogJob;

/* ------------------------------------------------------------------ data */

static void free_row(Row *r) {
    free(r->title);
    for (int i = 0; i < r->list.count; i++) {
        if (r->labels) free(r->labels[i]);
        if (r->years) free(r->years[i]);
    }
    free(r->labels);
    free(r->years);
    free(r->fracs);
    metalist_free(&r->list);
    memset(r, 0, sizeof(*r));
}

static void make_years(Row *r) {
    r->years = calloc((size_t)(r->list.count ? r->list.count : 1), sizeof(char *));
    if (!r->years) return;
    for (int i = 0; i < r->list.count; i++) {
        const char *rel = r->list.items[i].release;
        if (rel && *rel) r->years[i] = xstrndup(rel, 4);
    }
}

static void catalog_work(void *ud) {
    CatalogJob *j = ud;
    Addon stub;
    addonref_stub(&j->ref, &stub);
    AddonCatalog c;
    memset(&c, 0, sizeof(c));
    c.type = j->type;
    c.id = j->id;
    j->ok = addon_fetch_catalog(&stub, &c, j->extra, &j->result) == 0;
}

static void catalog_done(void *ud) {
    CatalogJob *j = ud;
    if (vn_screen_release(&j->m->base) && j->generation == j->f->generation && j->row < j->f->nrows) {
        Row *r = &j->f->rows[j->row];
        r->list = j->result;
        r->state = j->ok && r->list.count > 0 ? ROW_READY : ROW_FAILED;
        j->result.items = NULL;
        j->result.count = 0;
        make_years(r);
        as_list_set(&r->shelf, r->list.count, 0);
    }
    metalist_free(&j->result);
    addonref_free(&j->ref);
    free(j->type);
    free(j->id);
    free(j->extra);
    free(j);
}

static void build_continue_row(Row *r) {
    const Progress *items[20];
    int n = progress_continue_list(items, 20);
    memset(r, 0, sizeof(*r));
    r->title = xstrdup("Continue Watching");
    r->kind = ROWK_CONTINUE;
    r->state = ROW_READY;
    if (n == 0) return;
    r->list.items = calloc((size_t)n, sizeof(MetaPreview));
    r->labels = calloc((size_t)n, sizeof(char *));
    r->fracs = calloc((size_t)n, sizeof(float));
    if (!r->list.items || !r->labels || !r->fracs) return;
    for (int i = 0; i < n; i++) {
        MetaPreview *p = &r->list.items[i];
        p->id = xstrdup(items[i]->meta_id);
        p->type = xstrdup(items[i]->type);
        p->name = xstrdup(items[i]->name);
        p->poster = xstrdup(items[i]->poster);
        if (items[i]->next_up && items[i]->episode_label) r->labels[i] = str_printf("Up next %s", items[i]->episode_label);
        else if (items[i]->episode_label) r->labels[i] = xstrdup(items[i]->episode_label);
        else {
            uint64_t left = items[i]->duration_ms > items[i]->position_ms ? items[i]->duration_ms - items[i]->position_ms : 0;
            r->labels[i] = str_printf("%d min left", (int)(left / 60000));
        }
        r->fracs[i] = items[i]->duration_ms ? (float)items[i]->position_ms / (float)items[i]->duration_ms : 0.0f;
        r->list.count++;
    }
    as_list_set(&r->shelf, r->list.count, 0);
}

static void build_library_row(Row *r) {
    const LibraryItem *items[60];
    int n = library_list(items, 60);
    memset(r, 0, sizeof(*r));
    r->title = xstrdup("My List");
    r->kind = ROWK_LIBRARY;
    r->state = ROW_READY;
    if (n == 0) return;
    r->list.items = calloc((size_t)n, sizeof(MetaPreview));
    if (!r->list.items) return;
    for (int i = 0; i < n; i++) {
        MetaPreview *p = &r->list.items[i];
        p->id = xstrdup(items[i]->id);
        p->type = xstrdup(items[i]->type);
        p->name = xstrdup(items[i]->name);
        p->poster = xstrdup(items[i]->poster);
        r->list.count++;
    }
    as_list_set(&r->shelf, r->list.count, 0);
}

static void feed_clear(Feed *f) {
    for (int i = 0; i < f->nrows; i++) free_row(&f->rows[i]);
    f->nrows = 0;
    f->generation++;
    f->cur = 0;
    f->vtarget = 0;
}

static void feed_build(Main *m, Feed *f) {
    feed_clear(f);
    if (!f->query) {
        build_continue_row(&f->rows[f->nrows++]);
        build_library_row(&f->rows[f->nrows++]);
    }
    char *equery = f->query ? url_encode_component(f->query, 0) : NULL;
    for (int a = 0; a < g_naddons && f->nrows < MAX_ROWS; a++) {
        Addon *ad = g_addons[a];
        if (!ad->loaded) continue;
        for (int c = 0; c < ad->ncats && f->nrows < MAX_ROWS; c++) {
            AddonCatalog *cat = &ad->cats[c];
            if (cat->requires_other_extra) continue;
            if (f->query ? !cat->supports_search : cat->search_required) continue;
            Row *r = &f->rows[f->nrows];
            memset(r, 0, sizeof(*r));
            if (f->query) r->title = str_printf("%s  \xC2\xB7  %s", vn_type_label(cat->type), ad->name ? ad->name : "");
            else r->title = str_printf("%s  \xC2\xB7  %s", cat->name ? cat->name : cat->id, vn_type_label(cat->type));
            r->state = ROW_LOADING;
            CatalogJob *j = calloc(1, sizeof(CatalogJob));
            if (!j) { free_row(r); continue; }
            j->m = m;
            j->f = f;
            j->generation = f->generation;
            j->row = f->nrows;
            j->ref = addonref_make(ad);
            j->type = xstrdup(cat->type);
            j->id = xstrdup(cat->id);
            j->extra = equery ? str_printf("search=%s", equery) : NULL;
            f->nrows++;
            vn_screen_retain(&m->base);
            jobs_submit(catalog_work, catalog_done, j);
        }
    }
    free(equery);
}

static int feed_visible(Feed *f, int *vis);

static void refresh_local_rows(Main *m) {
    m->local_version = g_local_version;
    Feed *f = &m->home;
    /* keep the cursor on the same row when My List / Continue Watching appear or vanish */
    int vis[MAX_ROWS], nvis = feed_visible(f, vis);
    int cur_row = nvis ? vis[AS_CLAMP(f->cur, 0, nvis - 1)] : -1;
    for (int i = 0; i < f->nrows && i < 2; i++) {
        Row *r = &f->rows[i];
        if (r->kind != ROWK_CONTINUE && r->kind != ROWK_LIBRARY) continue;
        int sel = r->shelf.index;
        RowKind k = r->kind;
        free_row(r);
        if (k == ROWK_CONTINUE) build_continue_row(r);
        else build_library_row(r);
        if (r->list.count) as_list_set(&r->shelf, r->list.count, AS_CLAMP(sel, 0, r->list.count - 1));
    }
    nvis = feed_visible(f, vis);
    for (int k = 0; k < nvis && cur_row >= 0; k++)
        if (vis[k] == cur_row) {
            if (k != f->cur) {
                f->cur = k;
                f->vtarget = (float)k;
                as_spring_set(as_idx(as_idx(f->id, 9999), 0x5c), (float)k);   /* as_touch_scroll's spring: jump, don't slide */
            }
            break;
        }
}

/* rows worth showing: loading (skeleton) or with items */
static int feed_visible(Feed *f, int *vis) {
    int n = 0;
    for (int i = 0; i < f->nrows; i++)
        if (f->rows[i].state == ROW_LOADING || f->rows[i].list.count > 0) vis[n++] = i;
    return n;
}

static int feed_loading(Feed *f) {
    for (int i = 0; i < f->nrows; i++) if (f->rows[i].state == ROW_LOADING) return 1;
    return 0;
}

static MetaPreview *feed_focused(Feed *f) {
    int vis[MAX_ROWS], n = feed_visible(f, vis);
    if (!n) return NULL;
    Row *r = &f->rows[vis[AS_CLAMP(f->cur, 0, n - 1)]];
    if (!r->list.count) return NULL;
    return &r->list.items[AS_CLAMP(r->shelf.index, 0, r->list.count - 1)];
}

static void open_preview(const MetaPreview *p) {
    if (p && p->id) vn_push(scr_details_create(p->type, p->id, p->name, p->poster));
}

static void toggle_list(const MetaPreview *p) {
    if (!p || !p->id) return;
    int on = library_toggle(p->id, p->type, p->name, p->poster);
    account_changed();
    g_local_version++;
    char msg[300];
    snprintf(msg, sizeof(msg), on ? "Added %s to My List" : "Removed %s from My List", p->name ? p->name : "it");
    if (on) vn_toast_ok(msg);
    else vn_toast(msg);
}

/* ------------------------------------------------------------------ feed drawing */

typedef struct { Row *row; AsId id; } ShelfCtx;

static AsGesture poster_item(int i, AsRect r, bool focused, void *user) {
    ShelfCtx *c = user;
    Row *row = c->row;
    MetaPreview *p = &row->list.items[i];
    const char *meta = row->labels && row->labels[i] ? row->labels[i] : row->years && row->years[i] ? row->years[i] : vn_type_label(p->type);
    AsArt a = vn_cover_art(p->poster, POSTER_W, POSTER_H, p->name, meta);
    if (row->fracs && row->fracs[i] > 0.01f) a.progress = row->fracs[i];
    return as_cover(as_idx(c->id, i), r, (float)POSTER_W / POSTER_H, &a, focused);
}

static void skeleton_row(AsRect r) {
    for (float x = r.x; x + POSTER_W <= as_right(r) + POSTER_W; x += POSTER_W + POSTER_GAP) {
        AsArt a;
        memset(&a, 0, sizeof(a));
        a.quiet = true;
        as_art(as_rect(x, r.y, POSTER_W, POSTER_H), AS_R_MD, &a);
        as_fill(as_rect(x, r.y + POSTER_H + AS_U(1) + 8, POSTER_W * 0.7f, 8), 4, TH->surface1);
    }
}

/* Input for a feed's rows (focused = the rows have focus). Returns 1 if Up left the top row. */
static int feed_input(Feed *f, int nvis, int *vis) {
    if (!nvis) return as_nav(AS_UP);
    f->cur = AS_CLAMP(f->cur, 0, nvis - 1);
    Row *r = &f->rows[vis[f->cur]];
    if (as_nav(AS_UP)) {
        if (f->cur == 0) return 1;
        f->cur--;
        f->vtarget = (float)f->cur;
    }
    if (as_nav(AS_DOWN) && f->cur < nvis - 1) { f->cur++; f->vtarget = (float)f->cur; }
    r = &f->rows[vis[f->cur]];
    as_list_nav(&r->shelf, true, SHELF_VIS);
    MetaPreview *p = feed_focused(f);
    if (as_pressed(AS_CONFIRM)) open_preview(p);
    if (as_pressed(AS_SQUARE)) toggle_list(p);
    return 0;
}

static void feed_draw(Feed *f, AsRect area, bool focused) {
    int vis[MAX_ROWS], nvis = feed_visible(f, vis);
    if (!nvis) return;
    f->cur = AS_CLAMP(f->cur, 0, nvis - 1);
    AsId sid = as_idx(f->id, 9999);
    float pos = as_touch_scroll(sid, area, false, &f->vtarget, ROW_H, (float)(nvis - 1));
    if (!as_touch_scrolling(sid)) {
        int c = AS_CLAMP((int)lroundf(f->vtarget), 0, nvis - 1);
        f->cur = c;
        f->vtarget = (float)c;
    } else {
        f->cur = AS_CLAMP((int)lroundf(pos), 0, nvis - 1);
    }
    as_clip_push(as_rect(0, area.y - AS_U(1), AS_SCREEN_W, area.h + AS_U(1)));
    for (int k = 0; k < nvis; k++) {
        float y = roundf(area.y + (k - pos) * ROW_H);
        if (y > as_bottom(area) || y + ROW_H < area.y - ROW_H) continue;
        Row *r = &f->rows[vis[k]];
        bool cur = focused && k == f->cur;
        char count[32] = "";
        if (r->list.count) snprintf(count, sizeof(count), "%d of %d", r->shelf.index + 1, r->list.count);
        float dim = k == f->cur ? 1.f : 0.55f;
        as_alpha_push(dim);
        as_section(as_rect(area.x, y, area.w, AS_U(4)), r->title ? r->title : "", k == f->cur ? count : "");
        AsRect sr = as_rect(area.x, y + AS_U(5), area.w, COVER_H);
        if (r->state == ROW_LOADING) skeleton_row(sr);
        else {
            ShelfCtx c = { r, as_idx(f->id, vis[k] + f->generation * 64) };
            AsHit hit = as_shelf(as_idx(c.id, 7777), sr, &r->shelf, POSTER_W, POSTER_GAP, cur, poster_item, &c);
            if (hit.gesture == AS_G_TAP) {
                if (k == f->cur && hit.index == r->shelf.index) open_preview(&r->list.items[hit.index]);
                else { f->cur = k; f->vtarget = (float)k; as_list_focus(&r->shelf, hit.index, SHELF_VIS); }
            } else if (hit.gesture == AS_G_LONG_PRESS) {
                f->cur = k;
                f->vtarget = (float)k;
                as_list_focus(&r->shelf, hit.index, SHELF_VIS);
                toggle_list(&r->list.items[hit.index]);
            }
        }
        as_alpha_pop();
    }
    as_clip_pop();
}

/* The focused title's art behind the top of the screen, fading into the room. */
static void hero_backdrop(Main *m, const MetaPreview *p) {
    if (!p) { m->hero_key[0] = 0; return; }
    const char *url = p->background && *p->background ? p->background : p->poster;
    AsId fid = as_id("vn.hero.fade");
    char key[256];
    snprintf(key, sizeof(key), "%s", p->id ? p->id : "");
    if (strcmp(key, m->hero_key)) { snprintf(m->hero_key, sizeof(m->hero_key), "%s", key); as_spring_set(fid, 0); }
    const AsImage *img = img_get(url, 640);
    float k = as_spring(fid, img ? 1.f : 0.f, AS_SPRING_GLIDE);
    if (img) {
        as_ambient(as_image_color(img));
        AsRect hr = as_rect(320, 0, AS_SCREEN_W - 320, 360);
        vn_image_cover(img, hr, 0.85f * k);
        /* fade to the room on the left and at the foot so text stays readable */
        AsColor g0 = as_mix(TH->bg_top, TH->bg_bottom, 0.0f), g1 = as_mix(TH->bg_top, TH->bg_bottom, 0.66f);
        as_fill_4(as_rect(320, 0, 280, 360), 0, g0, as_alpha(g0, 0), as_mix(g0, g1, 1.f), as_alpha(g1, 0));
        as_fill_v(as_rect(320, 200, AS_SCREEN_W - 320, 160), 0, as_alpha(g1, 0), g1);
        as_fill_v(as_rect(320, 0, AS_SCREEN_W - 320, 96), 0, as_alpha(g0, 0.9f), as_alpha(g0, 0));
    }
}

static void hero_text(const MetaPreview *p, AsRect r) {
    if (!p) return;
    float y = r.y;
    as_txt_fit(AS_T_DISPLAY, p->name ? p->name : "", r.x, y, r.w, TH->text, AS_AL_LEFT);
    y += as_txt_h(AS_T_DISPLAY);
    char meta[160];
    int n = snprintf(meta, sizeof(meta), "%s", p->type && !strcmp(p->type, "series") ? "Series" : p->type && !strcmp(p->type, "movie") ? "Movie" : vn_type_label(p->type));
    if (p->release && *p->release && n < (int)sizeof(meta)) n += snprintf(meta + n, sizeof(meta) - n, "  \xC2\xB7  %.4s", p->release);
    if (p->rating > 0 && n < (int)sizeof(meta)) n += snprintf(meta + n, sizeof(meta) - n, "  \xC2\xB7  %.1f", p->rating);
    if (p->genres && *p->genres && n < (int)sizeof(meta)) snprintf(meta + n, sizeof(meta) - n, "  \xC2\xB7  %s", p->genres);
    as_txt_fit(AS_T_CALLOUT, meta, r.x, y, r.w, TH->text2, AS_AL_LEFT);
    y += as_txt_h(AS_T_CALLOUT) + AS_HALF;
    if (p->description && *p->description)
        as_txt_wrap(AS_T_CALLOUT, p->description, r.x, y, AS_MIN(r.w, 520), TH->text3, AS_AL_LEFT, 2);
}

/* ------------------------------------------------------------------ tabs */

static void tab_home(Main *m, bool input) {
    Feed *f = &m->home;
    int vis[MAX_ROWS], nvis = feed_visible(f, vis);
    if (input) feed_input(f, nvis, vis);
    MetaPreview *p = feed_focused(f);
    hero_backdrop(m, p);
    AsRect body = as_frame_body();
    AsRect hero = as_cut_top(&body, AS_U(16));
    hero_text(p, hero);
    as_cut_top(&body, AS_U(1));
    if (nvis) feed_draw(f, body, true);
    else if (g_manifests_pending > 0 || feed_loading(f)) as_spinner(as_cx(body), as_cy(body), AS_U(4), TH->text2);
    else as_empty(as_frame_body(), as_icon_grid, "Nothing to show yet", "Install an add-on with catalogs from the Add-ons tab", AS_R, "Add-ons");
}

static void search_cb(const char *text, void *ud) {
    Main *m = ud;
    if (!text || !*text) return;
    free(m->search.query);
    m->search.query = xstrdup(text);
    feed_build(m, &m->search);
    m->search_zone = 1;
}

static void tab_search(Main *m, bool input) {
    Feed *f = &m->search;
    int vis[MAX_ROWS], nvis = f->query ? feed_visible(f, vis) : 0;
    if (input) {
        if (m->search_zone == 0 || !nvis) {
            m->search_zone = 0;
            if (as_nav(AS_DOWN) && nvis) m->search_zone = 1;
            if (as_pressed(AS_CONFIRM)) vn_text_open("Search movies and series", f->query, 0, search_cb, m);
        } else if (feed_input(f, nvis, vis)) m->search_zone = 0;
    }
    if (input && as_pressed(AS_TRIANGLE)) vn_text_open("Search movies and series", f->query, 0, search_cb, m);
    MetaPreview *p = m->search_zone == 1 ? feed_focused(f) : NULL;
    if (p) as_ambient(as_art_color(&(AsArt){ .title = p->name }));
    AsRect body = as_frame_body();
    AsRowSpec field = { as_icon_search, f->query ? f->query : "Search movies and series", NULL, NULL, AS_ACC_NONE };
    if (!f->query) field.label = "Search movies and series";
    AsRect fr = as_cut_top(&body, AS_H_ROW);
    as_surface(fr, AS_R_LG, AS_SUNKEN, 0);
    if (as_row(as_id("vn.search.field"), fr, &field, m->search_zone == 0) == AS_G_TAP) {
        m->search_zone = 0;
        vn_text_open("Search movies and series", f->query, 0, search_cb, m);
    }
    as_cut_top(&body, AS_U(3));
    if (!f->query) {
        as_empty(body, as_icon_film, "Find something to watch", "Searches every installed add-on that supports search", AS_CONFIRM, "Type a title");
    } else if (nvis) {
        feed_draw(f, body, m->search_zone == 1);
    } else if (feed_loading(f)) {
        as_spinner(as_cx(body), as_cy(body), AS_U(4), TH->text2);
    } else {
        char line[300];
        snprintf(line, sizeof(line), "Nothing matched \xE2\x80\x9C%s\xE2\x80\x9D. Try another title.", f->query);
        as_empty(body, as_icon_search, "No results", line, AS_TRIANGLE, "Search again");
    }
}

static void tab_list(Main *m, bool input) {
    const LibraryItem *items[200];
    int n = library_list(items, 200);
    AsRect body = as_frame_body();
    if (!n) {
        as_empty(body, as_icon_heart, "Your list is empty", "Press \xE2\x96\xA1 on any title to save it here for later", AS_NO_BTN, NULL);
        return;
    }
    const int cols = 7;
    const float gap = AS_U(3);
    const float cw = floorf((body.w - gap * (cols - 1)) / cols);
    const int pw = (int)cw, ph = (int)roundf(cw * 1.5f);
    const float rh = ph + AS_U(1) + 24 + 20 + AS_U(3);
    m->grid.cols = cols;
    m->grid.count = n;
    m->grid.index = AS_CLAMP(m->grid.index, 0, n - 1);
    float vis_rows = body.h / rh;
    if (input) {
        as_grid_nav(&m->grid, vis_rows);
        const LibraryItem *it = items[m->grid.index];
        MetaPreview p = { .id = it->id, .type = it->type, .name = it->name, .poster = it->poster };
        if (as_pressed(AS_CONFIRM)) open_preview(&p);
        if (as_pressed(AS_SQUARE)) { toggle_list(&p); return; }
    }
    int rows = (n + cols - 1) / cols;
    float maxs = AS_MAX(0.f, rows - vis_rows);
    m->grid.scroll_target = AS_CLAMP(m->grid.scroll_target, 0, maxs);
    float pos = as_touch_scroll(as_id("vn.list.scroll"), body, false, &m->grid.scroll_target, rh, maxs);
    as_clip_push(as_rect(0, body.y - AS_U(1), AS_SCREEN_W, body.h + AS_U(1)));
    for (int i = 0; i < n; i++) {
        int r = i / cols, c = i % cols;
        float y = roundf(body.y + (r - pos) * rh);
        if (y > as_bottom(body) || y + rh < body.y) continue;
        const LibraryItem *it = items[i];
        AsArt a = vn_cover_art(it->poster, pw, ph, it->name, vn_type_label(it->type));
        if (i == m->grid.index) as_ambient(as_art_color(&a));
        AsGesture g = as_cover(as_idx(as_id("vn.list.cover"), i), as_rect(body.x + c * (cw + gap), y, cw, rh), (float)pw / ph, &a, i == m->grid.index);
        if (g == AS_G_TAP) {
            MetaPreview p = { .id = it->id, .type = it->type, .name = it->name, .poster = it->poster };
            if (i == m->grid.index) open_preview(&p);
            else as_grid_focus(&m->grid, i, vis_rows);
        } else if (g == AS_G_LONG_PRESS) {
            MetaPreview p = { .id = it->id, .type = it->type, .name = it->name, .poster = it->poster };
            toggle_list(&p);
        }
    }
    as_clip_pop();
}

/* -------- add-ons */

static void install_cb(const char *text, void *ud) {
    (void)ud;
    if (text && *text) reg_install(text);
}

static void addon_detail(const Addon *a, char *out, size_t n) {
    if (a->failed) { snprintf(out, n, "Couldn't load this add-on"); return; }
    if (!a->loaded) { snprintf(out, n, "Loading\xE2\x80\xA6"); return; }
    char what[96] = "";
    int has_cat = a->ncats > 0, has_stream = addon_supports(a, "stream", NULL, NULL), has_meta = addon_supports(a, "meta", NULL, NULL);
    snprintf(what, sizeof(what), "%s%s%s%s%s", has_cat ? "Catalogs" : "", has_cat && (has_meta || has_stream) ? ", " : "",
             has_meta ? "details" : "", has_meta && has_stream ? ", " : "", has_stream ? "streams" : "");
    if (what[0] >= 'a' && what[0] <= 'z') what[0] = (char)(what[0] - 32);
    snprintf(out, n, "%s%s%s", a->version ? "v" : "", a->version ? a->version : "", what[0] ? "" : "");
    size_t l = strlen(out);
    if (what[0]) snprintf(out + l, n - l, "%s%s", l ? "  \xC2\xB7  " : "", what);
}

static void tab_addons(Main *m, bool input) {
    int count = g_naddons + 1;
    if (m->addons.count != count) as_list_set(&m->addons, count, AS_CLAMP(m->addons.index, 0, count - 1));
    AsRect body = as_frame_body();
    const float rh = AS_H_ROW_DETAIL + AS_U(1);
    float vis = body.h / rh;
    if (input) {
        as_list_nav(&m->addons, false, vis);
        if (as_pressed(AS_CONFIRM) || as_pressed(AS_TRIANGLE)) {
            if (m->addons.index == 0) {
                if (as_pressed(AS_CONFIRM)) vn_text_open("Add-on link (manifest.json or stremio://)", "", 0, install_cb, NULL);
            } else { m->sheet = 1; m->sheet_focus = 0; }
        }
    }
    float maxs = AS_MAX(0.f, count - vis);
    m->addons.scroll_target = AS_CLAMP(m->addons.scroll_target, 0, maxs);
    float pos = as_touch_scroll(as_id("vn.addons.scroll"), body, false, &m->addons.scroll_target, rh, maxs);
    as_clip_push(as_rect(0, body.y - AS_U(1), AS_SCREEN_W, body.h + AS_U(1)));
    for (int i = 0; i < count; i++) {
        float y = roundf(body.y + (i - pos) * rh);
        if (y > as_bottom(body) || y + rh < body.y) continue;
        AsRowSpec row;
        memset(&row, 0, sizeof(row));
        char detail[160];
        if (i == 0) {
            row.icon = as_icon_plus;
            row.label = "Install add-on";
            row.detail = "Paste a manifest link from any Stremio-compatible add-on";
            row.acc = AS_ACC_CHEVRON;
        } else {
            const Addon *a = g_addons[i - 1];
            addon_detail(a, detail, sizeof(detail));
            row.icon = a->failed ? as_icon_warning : as_icon_grid;
            row.label = a->name ? a->name : a->manifest_url;
            row.detail = detail;
            row.acc = AS_ACC_ICON;
            row.acc_icon = as_icon_more;
            row.danger = a->failed;
        }
        AsGesture g = as_row(as_idx(as_id("vn.addon.row"), i), as_rect(body.x, y, body.w, AS_H_ROW_DETAIL), &row, input && i == m->addons.index);
        if (g == AS_G_TAP || g == AS_G_LONG_PRESS) {
            as_list_focus(&m->addons, i, vis);
            if (i == 0) vn_text_open("Add-on link (manifest.json or stremio://)", "", 0, install_cb, NULL);
            else { m->sheet = 1; m->sheet_focus = 0; }
        }
    }
    as_clip_pop();
}

static void addon_sheet(Main *m) {
    float open = as_spring(as_id("vn.addon.sheet"), m->sheet ? 1.f : 0.f, AS_SPRING_GLIDE);
    if (open < 0.01f) return;
    int idx = m->addons.index - 1;
    if (idx < 0 || idx >= g_naddons) { m->sheet = 0; return; }
    const Addon *a = g_addons[idx];
    AsRowSpec rows[3];
    memset(rows, 0, sizeof(rows));
    rows[0] = (AsRowSpec){ .icon = as_icon_chevron_up, .label = "Move up", .disabled = idx == 0 };
    rows[1] = (AsRowSpec){ .icon = as_icon_chevron_down, .label = "Move down", .disabled = idx == g_naddons - 1 };
    rows[2] = (AsRowSpec){ .icon = as_icon_trash, .label = "Remove add-on", .danger = true };
    if (m->sheet && m->dlg == DLG_NONE) {
        if (as_nav(AS_UP) && m->sheet_focus > 0) m->sheet_focus--;
        if (as_nav(AS_DOWN) && m->sheet_focus < 2) m->sheet_focus++;
        if (as_pressed(AS_BACK) || as_pressed(AS_TRIANGLE)) m->sheet = 0;
        else if (as_pressed(AS_CONFIRM)) {
            if (m->sheet_focus == 0 && idx > 0) { reg_move(idx, -1); m->addons.index--; }
            else if (m->sheet_focus == 1 && idx < g_naddons - 1) { reg_move(idx, 1); m->addons.index++; }
            else if (m->sheet_focus == 2) { m->dlg = DLG_REMOVE; m->dlg_focus = 0; }
        }
        as_input_consume();
    }
    as_scrim(open * 0.8f);
    as_alpha_push(open);
    float gh = as_group_h(rows, 3);
    float h = AS_U(4) * 2 + as_txt_h(AS_T_TITLE) + as_txt_h(AS_T_META) + AS_U(2) + gh;
    AsRect sr = as_rect(AS_U(18), AS_SCREEN_H - h + AS_U(3), AS_SCREEN_W - AS_U(36), h);
    AsRect c = as_sheet(sr, open, false);
    as_txt_fit(AS_T_TITLE, a->name ? a->name : "Add-on", c.x, c.y, c.w, TH->text, AS_AL_LEFT);
    as_txt_fit(AS_T_META, a->manifest_url, c.x, c.y + as_txt_h(AS_T_TITLE), c.w, TH->text3, AS_AL_LEFT);
    AsHit hit = { -1, AS_G_NONE };
    as_group(as_id("vn.addon.sheet.g"), c.x, c.y + as_txt_h(AS_T_TITLE) + as_txt_h(AS_T_META) + AS_U(2), c.w, rows, 3, m->sheet ? m->sheet_focus : -1, &hit);
    if (hit.gesture == AS_G_TAP && m->sheet) {
        m->sheet_focus = hit.index;
        as_input_inject(AS_CONFIRM);
    }
    as_alpha_pop();
}

/* -------- account */

static void set_email(const char *text, void *ud) {
    Main *m = ud;
    if (text) snprintf(m->email, sizeof(m->email), "%s", text);
}

static void set_pass(const char *text, void *ud) {
    Main *m = ud;
    if (text) snprintf(m->pass, sizeof(m->pass), "%s", text);
}

static void sign_in_done(int ok, const char *message, void *ud) {
    Main *m = ud;
    if (!vn_screen_release(&m->base)) return;
    m->busy = 0;
    if (ok) {
        memset(m->pass, 0, sizeof(m->pass));
        m->acc_focus = 1;
        vn_toast_ok(message && *message ? message : "Signed in");
    } else vn_toast_err(message && *message ? message : "Couldn't sign in");
}

static void start_sign_in(Main *m, int create) {
    if (m->busy) return;
    if (!m->email[0] || !m->pass[0]) { vn_toast_err("Enter your email and password first"); return; }
    m->busy = 1 + create;
    vn_screen_retain(&m->base);
    account_sign_in(m->email, m->pass, create, sign_in_done, m);
}

static void fmt_ago(char *out, size_t n, uint64_t at) {
    if (!at) { snprintf(out, n, "Not synced yet"); return; }
    uint64_t s = (now_ms() - at) / 1000;
    if (s < 60) snprintf(out, n, "Synced just now");
    else if (s < 3600) snprintf(out, n, "Synced %d min ago", (int)(s / 60));
    else snprintf(out, n, "Synced %d h ago", (int)(s / 3600));
}

static void tab_account(Main *m, bool input) {
    AsRect body = as_frame_body();
    AsRect left = as_cut_left(&body, AS_U(40));
    as_cut_left(&body, AS_U(4));
    /* intro column */
    float y = left.y;
    as_txt(AS_T_TITLE, account_signed_in() ? "Your account" : "Nuvio account", left.x, y, TH->text, AS_AL_LEFT);
    y += as_txt_h(AS_T_TITLE) + AS_U(1);
    y += as_txt_wrap(AS_T_CALLOUT, account_signed_in()
                     ? "Your watch progress, My List and add-ons stay in step with Nuvio on your phone, TV and computer."
                     : "Sign in with your Nuvio account to sync watch progress, My List and add-ons with your other devices.",
                     left.x, y, left.w, TH->text2, AS_AL_LEFT, 5);
    y += AS_U(3);
    as_txt(AS_T_META, "VitaNuvio 1.0  \xC2\xB7  nuvio.tv", left.x, as_bottom(left) - as_txt_h(AS_T_META), TH->text3, AS_AL_LEFT);

    if (!account_signed_in()) {
        char dots[40];
        size_t pl = strlen(m->pass);
        memset(dots, 0, sizeof(dots));
        for (size_t i = 0; i < pl && i < 12; i++) memcpy(dots + i * 3, "\xE2\x80\xA2", 3);
        AsRowSpec rows[2];
        memset(rows, 0, sizeof(rows));
        rows[0] = (AsRowSpec){ .icon = as_icon_user, .label = "Email", .value = m->email[0] ? m->email : "Not set", .acc = AS_ACC_VALUE };
        rows[1] = (AsRowSpec){ .icon = as_icon_info, .label = "Password", .value = pl ? dots : "Not set", .acc = AS_ACC_VALUE };
        if (input) {
            if (as_nav(AS_UP)) m->acc_focus = m->acc_focus >= 2 ? 1 : AS_MAX(0, m->acc_focus - 1);
            if (as_nav(AS_DOWN)) m->acc_focus = m->acc_focus < 2 ? m->acc_focus + 1 : m->acc_focus;
            if (as_nav(AS_LEFT) && m->acc_focus == 3) m->acc_focus = 2;
            if (as_nav(AS_RIGHT) && m->acc_focus == 2) m->acc_focus = 3;
            if (as_pressed(AS_CONFIRM)) {
                if (m->acc_focus == 0) vn_text_open("Email", m->email, 0, set_email, m);
                else if (m->acc_focus == 1) vn_text_open("Password", "", 1, set_pass, m);
                else start_sign_in(m, m->acc_focus == 3);
            }
        }
        m->acc_focus = AS_CLAMP(m->acc_focus, 0, 3);
        AsHit hit = { -1, AS_G_NONE };
        float gh = as_group(as_id("vn.acc.form"), body.x, body.y, body.w, rows, 2, input && m->acc_focus < 2 ? m->acc_focus : -1, &hit);
        if (hit.gesture == AS_G_TAP) { m->acc_focus = hit.index; as_input_inject(AS_CONFIRM); }
        float by = body.y + gh + AS_U(3);
        AsButtonSpec in = { m->busy == 1 ? "Signing in\xE2\x80\xA6" : "Sign in", NULL, AS_CONFIRM, AS_BTN_PRIMARY, m->busy != 0, false };
        AsButtonSpec mk = { m->busy == 2 ? "Creating\xE2\x80\xA6" : "Create account", NULL, AS_NO_BTN, AS_BTN_SECONDARY, m->busy != 0, false };
        AsRect b1 = as_rect(body.x, by, as_button_w(&in), AS_H_BUTTON);
        AsRect b2 = as_rect(as_right(b1) + AS_U(2), by, as_button_w(&mk), AS_H_BUTTON);
        if (as_button(as_id("vn.acc.in"), b1, &in, input && m->acc_focus == 2) == AS_G_TAP) { m->acc_focus = 2; start_sign_in(m, 0); }
        if (as_button(as_id("vn.acc.mk"), b2, &mk, input && m->acc_focus == 3) == AS_G_TAP) { m->acc_focus = 3; start_sign_in(m, 1); }
        if (m->busy) as_spinner(as_right(b2) + AS_U(4), as_cy(b2), AS_U(3), TH->text2);
        return;
    }

    char synced[64], profile[96];
    fmt_ago(synced, sizeof(synced), account_last_sync());
    SyncState ss = account_sync_state();
    const char *sync_detail = ss == SYNC_RUNNING ? "Syncing\xE2\x80\xA6" : ss == SYNC_ERROR && account_sync_message() ? account_sync_message() : synced;
    int np = account_profile_count();
    snprintf(profile, sizeof(profile), "%s", account_profile_name() ? account_profile_name() : "Default");
    AsRowSpec rows[4];
    memset(rows, 0, sizeof(rows));
    rows[0] = (AsRowSpec){ .icon = as_icon_user, .label = "Signed in as", .detail = account_email(), .acc = AS_ACC_NONE, .disabled = false };
    rows[1] = (AsRowSpec){ .icon = as_icon_display, .label = "Profile", .value = profile, .acc = np > 1 ? AS_ACC_CYCLE : AS_ACC_VALUE };
    rows[2] = (AsRowSpec){ .icon = as_icon_refresh, .label = "Sync now", .detail = sync_detail, .acc = AS_ACC_NONE, .danger = ss == SYNC_ERROR };
    rows[3] = (AsRowSpec){ .icon = as_icon_close, .label = "Sign out", .danger = true };
    m->acc_focus = AS_CLAMP(m->acc_focus, 1, 3);
    int act = -1;
    if (input) {
        if (as_nav(AS_UP) && m->acc_focus > 1) m->acc_focus--;
        if (as_nav(AS_DOWN) && m->acc_focus < 3) m->acc_focus++;
        if (as_pressed(AS_CONFIRM)) act = m->acc_focus;
        if (m->acc_focus == 1 && (as_nav(AS_LEFT) || as_nav(AS_RIGHT))) act = 1;
    }
    AsHit hit = { -1, AS_G_NONE };
    as_group(as_id("vn.acc.in.g"), body.x, body.y, body.w, rows, 4, input ? m->acc_focus : -1, &hit);
    if (hit.gesture == AS_G_TAP && hit.index >= 1) { m->acc_focus = hit.index; act = hit.index; }
    if (act == 1 && np > 1) {
        int cur = account_profile(), pos = 0;
        for (int i = 0; i < np; i++) { int idx; account_profile_name_at(i, &idx); if (idx == cur) pos = i; }
        int idx = 0;
        account_profile_name_at((pos + (as_nav(AS_LEFT) ? np - 1 : 1)) % np, &idx);
        account_set_profile(idx);
    } else if (act == 2) account_sync_now();
    else if (act == 3) { m->dlg = DLG_SIGNOUT; m->dlg_focus = 0; }
}

/* ------------------------------------------------------------------ dialogs */

static void run_dialog(Main *m) {
    static int last = DLG_NONE;
    if (m->dlg != DLG_NONE) last = m->dlg;
    float open = as_spring(as_id("vn.main.dlg"), m->dlg != DLG_NONE ? 1.f : 0.f, AS_SPRING_GLIDE);
    if (open < 0.01f) return;
    AsDialog d;
    memset(&d, 0, sizeof(d));
    char body[300];
    if (last == DLG_QUIT) { d.title = "Quit VitaNuvio?"; d.body = NULL; d.cancel = "Stay"; d.confirm = "Quit"; }
    else if (last == DLG_REMOVE) {
        int idx = m->addons.index - 1;
        snprintf(body, sizeof(body), "%s will be removed from this Vita%s.", idx >= 0 && idx < g_naddons && g_addons[idx]->name ? g_addons[idx]->name : "This add-on",
                 account_signed_in() ? " and your Nuvio account" : "");
        d.title = "Remove add-on?"; d.body = body; d.cancel = "Cancel"; d.confirm = "Remove"; d.destructive = true;
    } else { d.title = "Sign out?"; d.body = "Your progress stays on this Vita. Sign in again any time to sync."; d.cancel = "Cancel"; d.confirm = "Sign out"; d.destructive = true; }
    d.focus = m->dlg_focus;
    int res = -1;
    if (m->dlg != DLG_NONE) {
        if (as_nav(AS_LEFT)) m->dlg_focus = 0;
        if (as_nav(AS_RIGHT)) m->dlg_focus = 1;
        if (as_pressed(AS_CONFIRM)) res = m->dlg_focus;
        if (as_pressed(AS_BACK)) res = 0;
        d.focus = m->dlg_focus;
        as_input_consume();
    }
    int t = as_dialog(as_id("vn.main.dialog"), &d, open);
    if (t >= 0 && m->dlg != DLG_NONE) res = t;
    if (res < 0 || m->dlg == DLG_NONE) return;
    int which = m->dlg;
    m->dlg = DLG_NONE;
    if (res != 1) return;
    if (which == DLG_QUIT) vn_request_exit();
    else if (which == DLG_REMOVE) {
        int idx = m->addons.index - 1;
        reg_remove(idx);
        m->sheet = 0;
        vn_toast("Add-on removed");
    } else if (which == DLG_SIGNOUT) {
        account_sign_out();
        m->acc_focus = 0;
        vn_toast("Signed out");
    }
}

/* ------------------------------------------------------------------ frame */

static void main_frame(VnScreen *s) {
    Main *m = (Main *)s;
    if (g_addons_version != m->built_version && g_manifests_pending == 0) {
        m->built_version = g_addons_version;
        m->local_version = g_local_version;
        feed_build(m, &m->home);
    } else if (g_local_version != m->local_version) refresh_local_rows(m);

    bool modal = m->dlg != DLG_NONE || m->sheet || vn_text_active();
    bool input = !modal;
    if (input) {
        int old = m->tab;
        as_tabs_nav(&m->tab, T_COUNT, false);
        if (m->tab != old) as_input_consume();
        if (as_pressed(AS_BACK)) {
            if (m->tab == T_SEARCH && m->search_zone == 1) m->search_zone = 0;
            else if (m->tab != T_HOME) m->tab = T_HOME;
            else { m->dlg = DLG_QUIT; m->dlg_focus = 1; }
            input = false;
        }
    }
    if (m->tab != T_HOME) as_ambient(as_hexa(0, 0));
    as_backdrop();
    if (m->tab == T_HOME) {
        /* backdrop art goes under the bar */
        tab_home(m, input);
    }
    AsRect bar = as_frame_top();
    int t = as_tabs(as_id("vn.tabs"), bar, TABS, T_COUNT, m->tab);
    if (t >= 0 && !modal) m->tab = t;
    vn_status(as_right(bar), as_cy(bar));
    switch (m->tab) {
    case T_SEARCH: tab_search(m, input); break;
    case T_LIST: tab_list(m, input); break;
    case T_ADDONS: tab_addons(m, input); break;
    case T_ACCOUNT: tab_account(m, input); break;
    default: break;
    }

    AsHint h[5];
    int nh = 0;
    h[nh++] = (AsHint){ AS_L, AS_R, "Tabs" };
    switch (m->tab) {
    case T_HOME:
        h[nh++] = (AsHint){ AS_CONFIRM, 0, "Open" };
        h[nh++] = (AsHint){ AS_SQUARE, 0, "My List" };
        h[nh++] = (AsHint){ AS_BACK, 0, "Quit" };
        break;
    case T_SEARCH:
        if (m->search_zone == 0) h[nh++] = (AsHint){ AS_CONFIRM, 0, "Type" };
        else { h[nh++] = (AsHint){ AS_CONFIRM, 0, "Open" }; h[nh++] = (AsHint){ AS_TRIANGLE, 0, "New search" }; }
        h[nh++] = (AsHint){ AS_BACK, 0, "Back" };
        break;
    case T_LIST:
        h[nh++] = (AsHint){ AS_CONFIRM, 0, "Open" };
        h[nh++] = (AsHint){ AS_SQUARE, 0, "Remove" };
        h[nh++] = (AsHint){ AS_BACK, 0, "Back" };
        break;
    case T_ADDONS:
        h[nh++] = (AsHint){ AS_CONFIRM, 0, m->addons.index == 0 ? "Install" : "Options" };
        h[nh++] = (AsHint){ AS_BACK, 0, "Back" };
        break;
    default:
        h[nh++] = (AsHint){ AS_CONFIRM, 0, "Select" };
        h[nh++] = (AsHint){ AS_BACK, 0, "Back" };
        break;
    }
    as_hints(as_frame_hints(), h, nh);

    addon_sheet(m);
    run_dialog(m);
}

static void main_resume(VnScreen *s) {
    Main *m = (Main *)s;
    if (g_local_version != m->local_version) refresh_local_rows(m);
}

static void main_destroy(VnScreen *s) {
    Main *m = (Main *)s;
    feed_clear(&m->home);
    feed_clear(&m->search);
    free(m->search.query);
    memset(m->pass, 0, sizeof(m->pass));
}

VnScreen *scr_main_create(void) {
    Main *m = calloc(1, sizeof(Main));
    if (!m) return NULL;
    m->base.frame = main_frame;
    m->base.resume = main_resume;
    m->base.destroy = main_destroy;
    m->home.id = as_id("vn.feed.home");
    m->search.id = as_id("vn.feed.search");
    m->built_version = -1;
    m->local_version = g_local_version;
    const char *tab = getenv("VN_TAB");
    if (tab) m->tab = AS_CLAMP(atoi(tab), 0, T_COUNT - 1);
    return &m->base;
}

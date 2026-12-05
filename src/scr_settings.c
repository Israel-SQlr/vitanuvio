/* Settings: the tab's list, and one page per section (account, add-ons,
 * collections, home rows, player, appearance, about). */
#include "vn.h"
#include "account.h"
#include "collections.h"
#include "jobs.h"
#include "net.h"
#include "player.h"
#include "subs.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { P_ACCOUNT, P_ADDONS, P_COLLECTIONS, P_COLLECTION, P_FOLDER, P_HOME, P_PLAYER, P_APPEARANCE, P_ABOUT, P_CREDITS, P_UPDATES, P_DONATE, P_QR, P_LAYOUT };
enum { DLG_NONE, DLG_SIGNOUT, DLG_REMOVE_ADDON, DLG_DELETE_COLL, DLG_DELETE_FOLDER, DLG_INSTALL };

typedef struct {
    VnScreen base;
    int kind;
    AsList list;
    VnChoice choice;
    int dlg, dlg_focus;
    int dlg_shown;           /* the pop-up has been on screen for a frame (ignore the press that opened it) */
    /* account */
    char email[256], pass[256];
    int busy;
    /* collections: which one, by id (indexes move when sync replaces the blob) */
    char coll_id[128], folder_id[128];
    /* home rows */
    HomeCat cats[MAX_HOME_CATS];
    int ncats;
    /* about */
    int dl_state;            /* 0 loading, 1 ok, -1 failed */
    AsImage *icon;
} Page;

static VnScreen *page_create(int kind);
static AsList g_tab_list;

/* ------------------------------------------------------------------ shared bits */

static void page_frame_begin(Page *p, const char *title, const char *meta) {
    as_ambient(as_hexa(0, 0));
    as_backdrop();
    vn_back_title(as_frame_top(), title, meta);
}

static bool page_input(Page *p) {
    return !vn_text_active() && !p->choice.open && p->dlg == DLG_NONE;
}

static void hints2(const char *confirm, const char *extra_label, AsButton extra) {
    AsHint h[4];
    int n = 0;
    if (extra_label) h[n++] = (AsHint){ extra, extra == AS_L ? AS_R : 0, extra_label };
    h[n++] = (AsHint){ AS_UP, AS_DOWN, "Move" };
    if (confirm) h[n++] = (AsHint){ AS_CONFIRM, 0, confirm };
    h[n++] = (AsHint){ AS_BACK, 0, "Back" };
    as_hints(as_frame_hints(), h, n);
}

/* confirmation dialog; returns 1 when confirmed this frame */
static int run_dialog(Page *p, const char *title, const char *body, const char *confirm) {
    float open = as_spring_from(as_id("vn.set.dlg"), 0.f, p->dlg != DLG_NONE ? 1.f : 0.f, AS_SPRING_GLIDE);
    if (p->dlg == DLG_NONE) { p->dlg_shown = 0; return 0; }
    AsDialog d = { title, body, "Cancel", confirm, true, p->dlg_focus };
    int res = -1;
    bool fresh = !p->dlg_shown;   /* the press that opened it must not also answer it */
    p->dlg_shown = 1;
    if (!fresh) {
        if (as_nav(AS_LEFT)) p->dlg_focus = 0;
        if (as_nav(AS_RIGHT)) p->dlg_focus = 1;
        if (as_pressed(AS_CONFIRM)) res = p->dlg_focus;
        if (as_pressed(AS_BACK)) res = 0;
    }
    d.focus = p->dlg_focus;
    as_input_consume();
    int t = as_dialog(as_id("vn.set.dialog"), &d, open);
    if (t >= 0 && !fresh) res = t;
    if (res < 0) return 0;
    p->dlg = DLG_NONE;
    p->dlg_shown = 0;
    return res == 1;
}


/* ------------------------------------------------------------------ settings tab (root screen) */

void vn_settings_tab(bool input) {
    char acc[200], add[64], coll[96], home[64], ver[96];
    if (account_signed_in()) snprintf(acc, sizeof acc, "Signed in as %s", account_email());
    else snprintf(acc, sizeof acc, "Sign in to sync with Nuvio");
    snprintf(add, sizeof add, "%d installed", g_naddons);
    int nc = coll_count();
    snprintf(coll, sizeof coll, "%d collection%s%s", nc, nc == 1 ? "" : "s", account_signed_in() ? "  \xC2\xB7  synced with Nuvio" : "");
    HomeCat cats[MAX_HOME_CATS];
    int n = vn_home_catalogs(cats, MAX_HOME_CATS), shown = 0;
    for (int i = 0; i < n; i++) shown += cats[i].visible;
    snprintf(home, sizeof home, "%d of %d catalogs shown", shown, n);
    snprintf(ver, sizeof ver, "Version %s  \xC2\xB7  by %s", VN_VERSION, VN_AUTHOR);
    char upd[120];
    switch (up_state()) {
    case UP_AVAILABLE: snprintf(upd, sizeof upd, "%s is available: download it here", up_latest()); break;
    case UP_READY: snprintf(upd, sizeof upd, "%s downloaded, ready to install", up_latest()); break;
    case UP_DOWNLOADING: snprintf(upd, sizeof upd, "Downloading %s\xE2\x80\xA6", up_latest()); break;
    case UP_CHECKING: snprintf(upd, sizeof upd, "Checking for updates\xE2\x80\xA6"); break;
    case UP_CURRENT: snprintf(upd, sizeof upd, "You're on the latest version (%s)", VN_VERSION); break;
    default: snprintf(upd, sizeof upd, "Check for a newer version of VitaNuvio"); break;
    }
    AsRowSpec rows[] = {
        { as_icon_user, "Account", acc, NULL, AS_ACC_CHEVRON },
        { as_icon_grid, "Add-ons", add, NULL, AS_ACC_CHEVRON },
        { as_icon_folder, "Collections", coll, NULL, AS_ACC_CHEVRON },
        { as_icon_home, "Home screen", home, NULL, AS_ACC_CHEVRON },
        { as_icon_play, "Player", "Subtitles, skipping, auto-play, picture size", NULL, AS_ACC_CHEVRON },
        { as_icon_moon, "Appearance", "Theme, accent colour, clock", NULL, AS_ACC_CHEVRON },
        { as_icon_download, "Updates", upd, NULL, AS_ACC_CHEVRON },
        { as_icon_heart, "Support VitaNuvio", "Donate with PayPal: paypal.me/IsraelSQlr", NULL, AS_ACC_ICON },
        { as_icon_info, "About VitaNuvio", ver, NULL, AS_ACC_CHEVRON },
    };
    rows[7].selected = up_state() == UP_AVAILABLE || up_state() == UP_READY;
    rows[8].acc_icon = as_icon_heart_fill;
    static const int K[] = { P_ACCOUNT, P_ADDONS, P_COLLECTIONS, P_HOME, P_PLAYER, P_APPEARANCE, P_UPDATES, P_DONATE, P_ABOUT };
    int r = vn_list(as_id("vn.settings.tab"), as_frame_body(), rows, (int)AS_LEN(rows), &g_tab_list, input, NULL);
    if (r >= 0) vn_push(page_create(K[r]));
}

/* ------------------------------------------------------------------ account */

static void set_email(const char *t, void *ud) { Page *p = ud; if (t) snprintf(p->email, sizeof p->email, "%s", t); }
static void set_pass(const char *t, void *ud) { Page *p = ud; if (t) snprintf(p->pass, sizeof p->pass, "%s", t); }

static void sign_in_done(int ok, const char *message, void *ud) {
    Page *p = ud;
    if (!vn_screen_release(&p->base)) return;
    p->busy = 0;
    if (ok) { memset(p->pass, 0, sizeof p->pass); as_list_set(&p->list, 4, 1); vn_toast_ok(message && *message ? message : "Signed in"); }
    else vn_toast_err(message && *message ? message : "Couldn't sign in");
}

static void start_sign_in(Page *p, int create) {
    if (p->busy) return;
    if (!p->email[0] || !p->pass[0]) { vn_toast_err("Enter your email and password first"); return; }
    p->busy = 1 + create;
    vn_screen_retain(&p->base);
    account_sign_in(p->email, p->pass, create, sign_in_done, p);
}

static void fmt_ago(char *out, size_t n, uint64_t at) {
    if (!at) { snprintf(out, n, "Not synced yet"); return; }
    uint64_t s = (now_ms() - at) / 1000;
    if (s < 60) snprintf(out, n, "Synced just now");
    else if (s < 3600) snprintf(out, n, "Synced %d min ago", (int)(s / 60));
    else snprintf(out, n, "Synced %d h ago", (int)(s / 3600));
}

static void frame_account(Page *p) {
    page_frame_begin(p, "Account", "Nuvio");
    bool input = page_input(p);
    AsRect body = as_frame_body();
    AsRect left = as_cut_left(&body, AS_U(36));
    as_cut_left(&body, AS_U(4));
    float y = left.y;
    as_txt(AS_T_TITLE, account_signed_in() ? "Your account" : "Nuvio account", left.x, y, TH->text, AS_AL_LEFT);
    y += as_txt_h(AS_T_TITLE) + AS_U(1);
    as_txt_wrap(AS_T_CALLOUT, account_signed_in()
                ? "Watch progress, Library, collections and add-ons stay in step with Nuvio on your phone, TV and computer."
                : "Sign in with your Nuvio account to sync watch progress, Library, collections and add-ons with your other devices.",
                left.x, y, left.w, TH->text2, AS_AL_LEFT, 6);

    if (!account_signed_in()) {
        char dots[40] = "";
        size_t pl = strlen(p->pass);
        for (size_t i = 0; i < pl && i < 12; i++) memcpy(dots + i * 3, "\xE2\x80\xA2", 3);
        AsRowSpec rows[5] = {
            { as_icon_grid, "Sign in with QR code", "Scan with your phone and approve, like Nuvio on TV", NULL, AS_ACC_CHEVRON },
            { as_icon_user, "Email", NULL, p->email[0] ? p->email : "Not set", AS_ACC_VALUE },
            { as_icon_info, "Password", NULL, pl ? dots : "Not set", AS_ACC_VALUE },
            { as_icon_check, p->busy == 1 ? "Signing in\xE2\x80\xA6" : "Sign in with email", NULL, NULL, AS_ACC_CHEVRON },
            { as_icon_plus, p->busy == 2 ? "Creating account\xE2\x80\xA6" : "Create account", NULL, NULL, AS_ACC_CHEVRON },
        };
        rows[0].selected = true;
        rows[3].disabled = rows[4].disabled = p->busy != 0;
        int r = vn_list(as_id("vn.acc.out"), body, rows, 5, &p->list, input, NULL);
        if (r == 0) vn_push(page_create(P_QR));
        else if (r == 1) vn_text_open("Email", p->email, 0, set_email, p);
        else if (r == 2) vn_text_open("Password", "", 1, set_pass, p);
        else if (r == 3) start_sign_in(p, 0);
        else if (r == 4) start_sign_in(p, 1);
        if (p->busy) as_spinner(as_right(body) - AS_U(4), body.y + (AS_H_ROW_DETAIL + AS_HALF) * 3.5f, AS_U(2), TH->text2);
    } else {
        char synced[64], profile[96];
        fmt_ago(synced, sizeof synced, account_last_sync());
        SyncState ss = account_sync_state();
        const char *sd = ss == SYNC_RUNNING ? "Syncing\xE2\x80\xA6" : ss == SYNC_ERROR && account_sync_message() ? account_sync_message() : synced;
        int np = account_profile_count();
        snprintf(profile, sizeof profile, "%s", account_profile_name() ? account_profile_name() : "Main");
        AsRowSpec rows[4] = {
            { as_icon_user, "Signed in as", account_email(), NULL, AS_ACC_NONE },
            { as_icon_display, "Profile", np > 1 ? "Left / right to switch" : NULL, profile, np > 1 ? AS_ACC_CYCLE : AS_ACC_VALUE },
            { as_icon_refresh, "Sync now", sd, NULL, AS_ACC_NONE },
            { as_icon_close, "Sign out", NULL, NULL, AS_ACC_NONE },
        };
        rows[0].disabled = true;
        rows[2].danger = ss == SYNC_ERROR;
        rows[3].danger = true;
        if (p->list.index == 0) p->list.index = 1;
        int cyc = 0;
        int r = vn_list(as_id("vn.acc.in"), body, rows, 4, &p->list, input, &cyc);
        if ((r == 1 || (cyc && p->list.index == 1)) && np > 1) {
            int cur = account_profile(), pos = 0, idx = 0;
            for (int i = 0; i < np; i++) { int ix; account_profile_name_at(i, &ix); if (ix == cur) pos = i; }
            account_profile_name_at((pos + (cyc < 0 ? np - 1 : 1)) % np, &idx);
            account_set_profile(idx);
        } else if (r == 2) account_sync_now();
        else if (r == 3) { p->dlg = DLG_SIGNOUT; p->dlg_focus = 1; }   /* you chose Sign out: confirm is the default */
    }
    if (input && as_pressed(AS_BACK)) vn_pop();
    hints2("Select", NULL, 0);
    if (run_dialog(p, "Sign out of Nuvio?", "VitaNuvio stops syncing with your Nuvio account. Your Library, progress and add-ons stay on this Vita, and you can sign in again any time.", "Sign out")) {
        account_sign_out();
        as_list_set(&p->list, 4, 0);
        vn_toast("Signed out");
    }
}

/* ------------------------------------------------------------------ add-ons */

static void install_cb(const char *t, void *ud) { (void)ud; if (t && *t) reg_install(t); }

static void addon_detail(const Addon *a, char *out, size_t n) {
    if (a->failed) { snprintf(out, n, "Couldn't load this add-on"); return; }
    if (!a->loaded) { snprintf(out, n, "Loading\xE2\x80\xA6"); return; }
    int cat = a->ncats > 0, st = addon_supports(a, "stream", NULL, NULL), me = addon_supports(a, "meta", NULL, NULL),
        su = addon_supports(a, "subtitles", NULL, NULL);
    snprintf(out, n, "%s%s%s%s%s%s%s%s", a->version ? "v" : "", a->version ? a->version : "",
             cat ? "  \xC2\xB7  catalogs" : "", me ? "  \xC2\xB7  details" : "", st ? "  \xC2\xB7  streams" : "",
             su ? "  \xC2\xB7  subtitles" : "", "", "");
}

static void frame_addons(Page *p) {
    char meta[32];
    snprintf(meta, sizeof meta, "%d installed", g_naddons);
    page_frame_begin(p, "Add-ons", meta);
    bool input = page_input(p);
    int n = g_naddons + 1;
    AsRowSpec *rows = calloc((size_t)n, sizeof(AsRowSpec));
    char (*det)[160] = calloc((size_t)n, sizeof *det);
    if (!rows || !det) { free(rows); free(det); return; }
    rows[0] = (AsRowSpec){ as_icon_plus, "Install add-on", "Paste a manifest link from any Stremio-compatible add-on", NULL, AS_ACC_CHEVRON };
    for (int i = 1; i < n; i++) {
        const Addon *a = g_addons[i - 1];
        addon_detail(a, det[i], sizeof det[i]);
        rows[i] = (AsRowSpec){ a->failed ? as_icon_warning : as_icon_grid, a->name ? a->name : a->manifest_url, det[i], NULL, AS_ACC_ICON };
        rows[i].acc_icon = as_icon_more;
        rows[i].danger = a->failed;
    }
    int r = vn_list(as_id("vn.addons"), as_frame_body(), rows, n, &p->list, input, NULL);
    free(rows);
    free(det);
    if (r == 0) vn_text_open("Add-on link (manifest.json or stremio://)", "", 0, install_cb, NULL);
    else if (r > 0 || (input && as_pressed(AS_TRIANGLE) && p->list.index > 0)) {
        int idx = (r > 0 ? r : p->list.index) - 1;
        const char *opts[] = { "Move up", "Move down", "Remove add-on" };
        vn_choice_open(&p->choice, g_addons[idx]->name ? g_addons[idx]->name : "Add-on", opts, 3, 0, idx);
    }
    if (input && as_pressed(AS_BACK)) vn_pop();
    hints2(p->list.index == 0 ? "Install" : "Options", NULL, 0);
    int c = vn_choice_frame(&p->choice);
    int idx = p->choice.tag;
    if (c == 0 && idx > 0) { reg_move(idx, -1); p->list.index--; }
    else if (c == 1 && idx < g_naddons - 1) { reg_move(idx, 1); p->list.index++; }
    else if (c == 2) { p->dlg = DLG_REMOVE_ADDON; p->dlg_focus = 0; }
    char body[300];
    snprintf(body, sizeof body, "%s will be removed from this Vita%s.", idx >= 0 && idx < g_naddons && g_addons[idx]->name ? g_addons[idx]->name : "This add-on",
             account_signed_in() ? " and your Nuvio account" : "");
    if (run_dialog(p, "Remove add-on?", body, "Remove")) { reg_remove(idx); vn_toast("Add-on removed"); }
}

/* ------------------------------------------------------------------ collections */

static int coll_index(const char *id) {
    for (int i = 0; i < coll_count(); i++) {
        const char *cid = json_str(coll_at(i), "id");
        if (cid && !strcmp(cid, id)) return i;
    }
    return -1;
}

static int folder_index(const JNode *c, const char *id) {
    for (int i = 0; i < coll_folder_count(c); i++) {
        const char *fid = json_str(coll_folder(c, i), "id");
        if (fid && !strcmp(fid, id)) return i;
    }
    return -1;
}

static void changed(void) { coll_save(); account_changed(); }

static void new_coll_cb(const char *t, void *ud) {
    (void)ud;
    if (!t || !*t) return;
    JNode *c = coll_add(t);
    changed();
    Page *np = (Page *)page_create(P_COLLECTION);
    if (np) { snprintf(np->coll_id, sizeof np->coll_id, "%s", json_str(c, "id")); vn_push(&np->base); }
}

static void frame_collections(Page *p) {
    page_frame_begin(p, "Collections", account_signed_in() ? "Synced with your Nuvio account" : "Stored on this Vita");
    bool input = page_input(p);
    int nc = coll_count(), n = nc + 1;
    AsRowSpec *rows = calloc((size_t)n, sizeof(AsRowSpec));
    char (*det)[96] = calloc((size_t)n, sizeof *det);
    if (!rows || !det) { free(rows); free(det); return; }
    rows[0] = (AsRowSpec){ as_icon_plus, "New collection", "Group catalogs into folders, shown as a row on Home", NULL, AS_ACC_CHEVRON };
    for (int i = 0; i < nc; i++) {
        JNode *c = coll_at(i);
        int nf = coll_folder_count(c);
        snprintf(det[i + 1], sizeof det[0], "%d folder%s%s", nf, nf == 1 ? "" : "s", coll_pinned(c) ? "  \xC2\xB7  pinned to top" : "");
        rows[i + 1] = (AsRowSpec){ as_icon_folder, coll_title(c), det[i + 1], NULL, AS_ACC_CHEVRON };
    }
    int r = vn_list(as_id("vn.colls"), as_frame_body(), rows, n, &p->list, input, NULL);
    free(rows);
    free(det);
    if (r == 0) vn_text_open("Collection name", "", 0, new_coll_cb, NULL);
    else if (r > 0) {
        Page *np = (Page *)page_create(P_COLLECTION);
        if (np) { snprintf(np->coll_id, sizeof np->coll_id, "%s", json_str(coll_at(r - 1), "id")); vn_push(&np->base); }
    }
    if (input && as_pressed(AS_BACK)) vn_pop();
    hints2("Open", NULL, 0);
}

static void rename_coll_cb(const char *t, void *ud) {
    Page *p = ud;
    int ci = coll_index(p->coll_id);
    if (!t || !*t || ci < 0) return;
    json_set_str(coll_at(ci), "title", t);
    changed();
}

static void new_folder_cb(const char *t, void *ud) {
    Page *p = ud;
    int ci = coll_index(p->coll_id);
    if (!t || !*t || ci < 0) return;
    JNode *f = coll_add_folder(coll_at(ci), t);
    changed();
    Page *np = (Page *)page_create(P_FOLDER);
    if (np) {
        snprintf(np->coll_id, sizeof np->coll_id, "%s", p->coll_id);
        snprintf(np->folder_id, sizeof np->folder_id, "%s", json_str(f, "id"));
        vn_push(&np->base);
    }
}

static void frame_collection(Page *p) {
    int ci = coll_index(p->coll_id);
    if (ci < 0) { vn_pop(); return; }
    JNode *c = coll_at(ci);
    page_frame_begin(p, coll_title(c), "Collection");
    bool input = page_input(p);
    int nf = coll_folder_count(c);
    int n = 4 + nf + 2;
    AsRowSpec *rows = calloc((size_t)n, sizeof(AsRowSpec));
    char (*det)[96] = calloc((size_t)n, sizeof *det);
    if (!rows || !det) { free(rows); free(det); return; }
    int k = 0;
    rows[k++] = (AsRowSpec){ as_icon_list, "Name", NULL, coll_title(c), AS_ACC_VALUE };
    rows[k] = (AsRowSpec){ as_icon_star, "Pin to top of Home", NULL, NULL, AS_ACC_TOGGLE };
    rows[k++].on = coll_pinned(c);
    rows[k] = (AsRowSpec){ as_icon_chevron_up, "Move up", NULL, NULL, AS_ACC_NONE };
    rows[k++].disabled = ci == 0;
    rows[k] = (AsRowSpec){ as_icon_chevron_down, "Move down", NULL, NULL, AS_ACC_NONE };
    rows[k++].disabled = ci == coll_count() - 1;
    for (int i = 0; i < nf; i++) {
        JNode *f = coll_folder(c, i);
        int ns = folder_source_count(f);
        const char *t = json_str(f, "title");
        snprintf(det[k], sizeof det[0], "Folder  \xC2\xB7  %d catalog%s", ns, ns == 1 ? "" : "s");
        rows[k] = (AsRowSpec){ as_icon_folder, t && *t ? t : "Untitled folder", det[k], NULL, AS_ACC_CHEVRON };
        k++;
    }
    rows[k++] = (AsRowSpec){ as_icon_plus, "Add folder", NULL, NULL, AS_ACC_CHEVRON };
    rows[k] = (AsRowSpec){ as_icon_trash, "Delete collection", NULL, NULL, AS_ACC_NONE };
    rows[k++].danger = true;
    int r = vn_list(as_id("vn.coll"), as_frame_body(), rows, k, &p->list, input, NULL);
    free(rows);
    free(det);
    if (r == 0) vn_text_open("Collection name", coll_title(c), 0, rename_coll_cb, p);
    else if (r == 1) { json_set_bool(c, "pinToTop", !coll_pinned(c)); changed(); }
    else if (r == 2) { coll_move(ci, -1); changed(); }
    else if (r == 3) { coll_move(ci, 1); changed(); }
    else if (r >= 4 && r < 4 + nf) {
        Page *np = (Page *)page_create(P_FOLDER);
        if (np) {
            snprintf(np->coll_id, sizeof np->coll_id, "%s", p->coll_id);
            snprintf(np->folder_id, sizeof np->folder_id, "%s", json_str(coll_folder(c, r - 4), "id"));
            vn_push(&np->base);
        }
    } else if (r == 4 + nf) vn_text_open("Folder name", "", 0, new_folder_cb, p);
    else if (r == 5 + nf) { p->dlg = DLG_DELETE_COLL; p->dlg_focus = 0; }
    if (input && as_pressed(AS_BACK)) vn_pop();
    hints2("Select", NULL, 0);
    if (run_dialog(p, "Delete collection?", "Its folders are deleted too. Your add-ons and catalogs aren't affected.", "Delete")) {
        coll_remove(ci);
        changed();
        vn_pop();
    }
}

static void rename_folder_cb(const char *t, void *ud) {
    Page *p = ud;
    int ci = coll_index(p->coll_id);
    if (!t || !*t || ci < 0) return;
    int fi = folder_index(coll_at(ci), p->folder_id);
    if (fi < 0) return;
    json_set_str(coll_folder(coll_at(ci), fi), "title", t);
    changed();
}

static void frame_folder(Page *p) {
    int ci = coll_index(p->coll_id);
    JNode *c = ci >= 0 ? coll_at(ci) : NULL;
    int fi = c ? folder_index(c, p->folder_id) : -1;
    if (fi < 0) { vn_pop(); return; }
    JNode *f = coll_folder(c, fi);
    const char *ft = json_str(f, "title");
    page_frame_begin(p, ft && *ft ? ft : "Folder", coll_title(c));
    bool input = page_input(p);
    static const char *const SHAPES[] = { "POSTER", "LANDSCAPE", "SQUARE" };
    static const char *const SHAPE_L[] = { "Poster", "Landscape", "Square" };
    const char *shape = json_str(f, "tileShape");
    int si = 0;
    for (int i = 0; i < 3; i++) if (shape && !strcmp(shape, SHAPES[i])) si = i;
    /* every browsable catalog from the installed add-ons */
    typedef struct { Addon *a; AddonCatalog *cat; } Src;
    Src srcs[160];
    int ns = 0;
    for (int a = 0; a < g_naddons; a++) {
        Addon *ad = g_addons[a];
        if (!ad->loaded || !ad->id) continue;
        for (int k = 0; k < ad->ncats && ns < 160; k++)
            if (!ad->cats[k].search_required && !ad->cats[k].other_required) srcs[ns++] = (Src){ ad, &ad->cats[k] };
    }
    int n = 3 + ns + 1;
    AsRowSpec *rows = calloc((size_t)n, sizeof(AsRowSpec));
    char (*lab)[160] = calloc((size_t)n, sizeof *lab);
    if (!rows || !lab) { free(rows); free(lab); return; }
    int k = 0;
    rows[k++] = (AsRowSpec){ as_icon_list, "Name", NULL, ft && *ft ? ft : "Untitled", AS_ACC_VALUE };
    rows[k++] = (AsRowSpec){ as_icon_image, "Tile shape", NULL, SHAPE_L[si], AS_ACC_CYCLE };
    rows[k] = (AsRowSpec){ as_icon_close, "Hide tile title", NULL, NULL, AS_ACC_TOGGLE };
    rows[k++].on = json_bool(f, "hideTitle", 0);
    for (int i = 0; i < ns; i++) {
        snprintf(lab[k], sizeof lab[0], "%s  \xC2\xB7  %s", srcs[i].cat->name ? srcs[i].cat->name : srcs[i].cat->id, vn_type_label(srcs[i].cat->type));
        rows[k] = (AsRowSpec){ as_icon_grid, lab[k], srcs[i].a->name, NULL, AS_ACC_CHECK };
        rows[k++].on = folder_has_source(f, srcs[i].a->id, srcs[i].cat->type, srcs[i].cat->id);
    }
    rows[k] = (AsRowSpec){ as_icon_trash, "Delete folder", NULL, NULL, AS_ACC_NONE };
    rows[k++].danger = true;
    int cyc = 0;
    int r = vn_list(as_id("vn.folder"), as_frame_body(), rows, k, &p->list, input, &cyc);
    free(rows);
    free(lab);
    if (r == 0) vn_text_open("Folder name", ft, 0, rename_folder_cb, p);
    else if (r == 1 || (cyc && p->list.index == 1)) { json_set_str(f, "tileShape", SHAPES[(si + (cyc < 0 ? 2 : 1)) % 3]); changed(); }
    else if (r == 2) { json_set_bool(f, "hideTitle", !json_bool(f, "hideTitle", 0)); changed(); }
    else if (r >= 3 && r < 3 + ns) { folder_toggle_source(f, srcs[r - 3].a->id, srcs[r - 3].cat->type, srcs[r - 3].cat->id); changed(); }
    else if (r == 3 + ns) { p->dlg = DLG_DELETE_FOLDER; p->dlg_focus = 0; }
    if (input && as_pressed(AS_BACK)) vn_pop();
    hints2(p->list.index >= 3 && p->list.index < 3 + ns ? "Add / remove" : "Select", NULL, 0);
    if (run_dialog(p, "Delete folder?", "The catalogs stay installed; only this folder goes.", "Delete")) {
        coll_remove_folder(c, fi);
        changed();
        vn_pop();
    }
}

/* ------------------------------------------------------------------ home screen rows */

static void frame_home(Page *p) {
    page_frame_begin(p, "Home screen", "Choose and order the rows");
    bool input = page_input(p);
    if (p->ncats == 0) p->ncats = vn_home_catalogs(p->cats, MAX_HOME_CATS);
    int n = 4 + p->ncats;
    AsRowSpec *rows = calloc((size_t)n, sizeof(AsRowSpec));
    char (*lab)[160] = calloc((size_t)n, sizeof *lab);
    if (!rows || !lab) { free(rows); free(lab); return; }
    char lay[160];
    snprintf(lay, sizeof lay, "%s  \xC2\xB7  %s", vn_home_layout_name(vn_home_layout()), vn_home_layout_blurb(vn_home_layout()));
    rows[0] = (AsRowSpec){ as_icon_home, "Layout", lay, NULL, AS_ACC_CHEVRON };
    rows[1] = (AsRowSpec){ as_icon_clock, "Continue Watching", NULL, NULL, AS_ACC_TOGGLE };
    rows[1].on = vn_setting_on("home.cw", 1);
    rows[2] = (AsRowSpec){ as_icon_heart, "Library", NULL, NULL, AS_ACC_TOGGLE };
    rows[2].on = vn_setting_on("home.mylist", 1);
    rows[3] = (AsRowSpec){ as_icon_folder, "Collections", NULL, NULL, AS_ACC_TOGGLE };
    rows[3].on = vn_setting_on("home.collections", 1);
    for (int i = 0; i < p->ncats; i++) {
        HomeCat *h = &p->cats[i];
        snprintf(lab[i + 4], sizeof lab[0], "%s  \xC2\xB7  %s", h->c->name ? h->c->name : h->c->id, vn_type_label(h->c->type));
        rows[i + 4] = (AsRowSpec){ as_icon_grid, lab[i + 4], h->a->name, NULL, AS_ACC_TOGGLE };
        rows[i + 4].on = h->visible;
    }
    int r = vn_list(as_id("vn.home.rows"), as_frame_body(), rows, n, &p->list, input, NULL);
    free(rows);
    free(lab);
    static const char *const K[] = { "home.cw", "home.mylist", "home.collections" };
    if (r == 0) vn_push(page_create(P_LAYOUT));
    else if (r >= 1 && r < 4) { settings_set(K[r - 1], vn_setting_on(K[r - 1], 1) ? "0" : "1"); g_addons_version++; }
    else if (r >= 4) { p->cats[r - 4].visible = !p->cats[r - 4].visible; vn_home_save(p->cats, p->ncats); }
    /* L / R move the focused catalog row */
    int i = p->list.index - 4;
    if (input && i >= 0 && i < p->ncats) {
        int d = as_nav(AS_L) ? -1 : as_nav(AS_R) ? 1 : 0;
        if (d && i + d >= 0 && i + d < p->ncats) {
            HomeCat t = p->cats[i]; p->cats[i] = p->cats[i + d]; p->cats[i + d] = t;
            p->list.index += d;
            vn_home_save(p->cats, p->ncats);
        }
    }
    if (input && as_pressed(AS_BACK)) vn_pop();
    AsHint h[4];
    int nh = 0;
    if (i >= 0) h[nh++] = (AsHint){ AS_L, AS_R, "Move row" };
    h[nh++] = (AsHint){ AS_CONFIRM, 0, p->list.index == 0 ? "Choose" : "Show / hide" };
    h[nh++] = (AsHint){ AS_BACK, 0, "Back" };
    as_hints(as_frame_hints(), h, nh);
}

/* ------------------------------------------------------------------ home layout picker
 * One card per layout, each with a little sketch of what Home looks like in it. */

static void sketch_posters(float x, float y, float w, float h, float gap, float right, AsColor c, int focus_first) {
    for (int i = 0; x + w <= right; i++, x += w + gap)
        as_fill(as_rect(x, y, w, h), 2, i == 0 && focus_first ? TH->accent : c);
}

static void layout_sketch(int kind, AsRect r) {
    AsColor art = as_alpha(TH->accent, 0.35f), card = TH->surface2, line = TH->text3, text = TH->text2;
    as_fill(r, AS_R_MD, TH->surface1);
    as_clip_push(r);
    float x = r.x + 8, right = as_right(r) - 4;
    switch (kind) {
    case 0:   /* Cinema */
        as_fill_4(as_rect(r.x + r.w * 0.4f, r.y, r.w * 0.6f, r.h * 0.48f), 0, as_alpha(art, 0), art, as_alpha(art, 0), as_alpha(art, 0.1f));
        as_fill(as_rect(x, r.y + 10, r.w * 0.4f, 8), 3, text);
        as_fill(as_rect(x, r.y + 22, r.w * 0.3f, 4), 2, line);
        as_fill(as_rect(x, r.y + 30, r.w * 0.45f, 4), 2, line);
        sketch_posters(x, r.y + r.h * 0.52f, 16, 24, 4, right, card, 1);
        sketch_posters(x, r.y + r.h * 0.52f + 30, 16, 24, 4, right, card, 0);
        break;
    case 1:   /* Showcase */
        as_fill_v(r, AS_R_MD, art, as_alpha(art, 0.15f));
        as_fill(as_rect(x, r.y + r.h * 0.42f, r.w * 0.45f, 10), 3, text);
        as_fill(as_rect(x, r.y + r.h * 0.42f + 14, r.w * 0.35f, 4), 2, line);
        sketch_posters(x, as_bottom(r) - 30, 14, 21, 4, right, card, 1);
        break;
    case 2:   /* Wide */
        as_fill_4(as_rect(r.x + r.w * 0.4f, r.y, r.w * 0.6f, r.h * 0.48f), 0, as_alpha(art, 0), art, as_alpha(art, 0), as_alpha(art, 0.1f));
        as_fill(as_rect(x, r.y + 10, r.w * 0.4f, 8), 3, text);
        as_fill(as_rect(x, r.y + 22, r.w * 0.3f, 4), 2, line);
        sketch_posters(x, r.y + r.h * 0.52f, 40, 22, 4, right, card, 1);
        sketch_posters(x, r.y + r.h * 0.52f + 28, 40, 22, 4, right, card, 0);
        break;
    case 3:   /* Compact */
        as_fill(as_rect(x, r.y + 8, r.w * 0.35f, 6), 3, text);
        for (int k = 0; k < 4; k++) sketch_posters(x, r.y + 20 + k * 21, 11, 17, 3, right, card, k == 0);
        break;
    default:  /* Poster wall */
        as_fill(as_rect(x, r.y + 7, r.w * 0.3f, 8), 4, TH->accent);
        for (int k = 0; k < 3; k++) sketch_posters(x, r.y + 22 + k * 30, 14, 24, 4, right, card, k == 0);
        break;
    }
    as_clip_pop();
}

static void frame_layout(Page *p) {
    page_frame_begin(p, "Home layout", "How the Home tab looks");
    bool input = page_input(p);
    int n = vn_home_layout_count(), cur = vn_home_layout();
    if (p->list.count != n) as_list_set(&p->list, n, cur);
    int pick = -1;
    if (input) {
        if (as_nav(AS_LEFT) && p->list.index > 0) p->list.index--;
        if (as_nav(AS_RIGHT) && p->list.index < n - 1) p->list.index++;
        if (as_nav(AS_UP) && p->list.index >= 3) p->list.index -= 3;
        if (as_nav(AS_DOWN) && p->list.index + 3 < n) p->list.index += 3;
        if (as_pressed(AS_CONFIRM)) pick = p->list.index;
    }
    /* 3 + 2 cards */
    AsRect body = as_frame_body();
    const float gap = AS_U(2), cw = (body.w - 2 * gap) / 3, sh = 104, ch = sh + AS_U(2) + 24 + 48 + AS_U(1);
    for (int i = 0; i < n; i++) {
        int row = i / 3, col = i % 3;
        float rowx = body.x + (row == 1 ? (cw + gap) / 2 : 0);
        AsRect c = as_rect(rowx + col * (cw + gap), body.y + row * (ch + gap), cw, ch);
        AsId id = as_idx(as_id("vn.set.layout"), i);
        AsGesture g = as_touch_item(id, c, 0);
        bool focused = i == p->list.index;
        float f = as_focus_anim(id, focused);
        as_surface(c, AS_R_LG, AS_RAISED, f);
        AsRect sk = as_rect(c.x + AS_U(1), c.y + AS_U(1), c.w - AS_U(2), sh);
        layout_sketch(i, sk);
        float ty = as_bottom(sk) + AS_U(1);
        as_txt(AS_T_LABEL, vn_home_layout_name(i), c.x + AS_U(1), ty, focused ? TH->text : TH->text2, AS_AL_LEFT);
        if (i == cur) {   /* badge in the sketch's corner */
            float bw = as_chip_w("In use");
            as_chip(as_idx(id, 1), as_rect(as_right(sk) - AS_U(1) - bw, sk.y + AS_U(1), bw, AS_H_CHIP), "In use", true, false);
        }
        as_txt_wrap(AS_T_META, vn_home_layout_blurb(i), c.x + AS_U(1), ty + 24, c.w - AS_U(2), TH->text3, AS_AL_LEFT, 2);
        as_focus_ring(c, AS_R_LG, f);
        if (g == AS_G_TAP) { if (focused) pick = i; else p->list.index = i; }
    }
    if (pick >= 0 && pick != cur) {
        char v[8];
        snprintf(v, sizeof v, "%d", pick);
        settings_set("home.layout", v);
        char msg[96];
        snprintf(msg, sizeof msg, "Home now uses the %s layout", vn_home_layout_name(pick));
        vn_toast_ok(msg);
    }
    if (input && as_pressed(AS_BACK)) vn_pop();
    AsHint h[] = { { AS_LEFT, AS_RIGHT, "Move" }, { AS_CONFIRM, 0, "Use this layout" }, { AS_BACK, 0, "Back" } };
    as_hints(as_frame_hints(), h, 3);
}

/* ------------------------------------------------------------------ player settings */

static const char *const SUB_CODES[] = { "off", "eng", "spa", "fre", "ger", "por", "ita", "dut", "pol", "tur", "ara", "hin", "jpn", "kor", "chi", "rus", "zul", "afr" };
#define NSUB ((int)AS_LEN(SUB_CODES))
static const int SKIPS[] = { 5, 10, 15, 30 };
static const int BOOSTS[] = { 100, 125, 150, 175, 200, 250, 300 };

static int idx_of_int(const int *v, int n, int x, int def) { for (int i = 0; i < n; i++) if (v[i] == x) return i; return def; }

static void frame_player(Page *p) {
    page_frame_begin(p, "Player", NULL);
    bool input = page_input(p);
    const char *sl = settings_get("player.sublang");
    int si = 0;
    for (int i = 0; i < NSUB; i++) if (sl && !strcmp(sl, SUB_CODES[i])) si = i;
    const char *sub_name = si == 0 ? "Off" : subs_lang_name(SUB_CODES[si]);
    const char *ss = settings_get("player.skip");
    int ki = idx_of_int(SKIPS, 4, ss ? atoi(ss) : 10, 1);
    char skip[32];
    snprintf(skip, sizeof skip, "%d seconds", SKIPS[ki]);
    static const char *const SIZES[] = { "Small", "Medium", "Large" };
    const char *zs = settings_get("player.subsize");
    int zi = zs ? AS_CLAMP(atoi(zs), 0, 2) : 1;
    const char *as_ = settings_get("player.aspect");
    int ai = as_ ? AS_CLAMP(atoi(as_), 0, PL_AR_COUNT - 1) : 0;
    const char *bs = settings_get("player.boost");
    int bi = idx_of_int(BOOSTS, (int)AS_LEN(BOOSTS), bs ? atoi(bs) : 100, 0);
    char boost[16];
    snprintf(boost, sizeof boost, "%d%%", BOOSTS[bi]);
    static const int QUAL[] = { 0, 480, 360 };
    static const char *const QUAL_L[] = { "Any", "Up to 480p", "Up to 360p" };
    const char *qs = settings_get("player.maxq");
    int qi = idx_of_int(QUAL, 3, qs ? atoi(qs) : 0, 0);
    const char *qdet = qi ? "Only streams at this quality or lower: smoother on slow Wi-Fi" : "Show streams of every quality";
    AsRowSpec rows[] = {
        { as_icon_next, "Auto-play next episode", "Start the next episode when one ends", NULL, AS_ACC_TOGGLE },
        { as_icon_chevron_right, "Skip back / forward", "The \xE2\x80\xB9 \xE2\x80\xBA buttons, L / R and double-tap", skip, AS_ACC_CYCLE },
        { as_icon_list, "Preferred subtitles", "Turned on automatically when available", sub_name, AS_ACC_CYCLE },
        { as_icon_list, "Subtitle size", NULL, SIZES[zi], AS_ACC_CYCLE },
        { as_icon_display, "Default picture size", NULL, pl_aspect_name(ai), AS_ACC_CYCLE },
        { as_icon_volume, "Default audio boost", "Louder than the Vita's maximum", boost, AS_ACC_CYCLE },
        { as_icon_wifi, "Stream quality", qdet, QUAL_L[qi], AS_ACC_CYCLE },
        { as_icon_sun, "Right stick", "Up / down: volume  \xC2\xB7  left / right: brightness", NULL, AS_ACC_NONE },
    };
    rows[0].on = vn_setting_on("player.autoplay", 1);
    rows[7].disabled = true;
    int cyc = 0;
    int r = vn_list(as_id("vn.set.player"), as_frame_body(), rows, (int)AS_LEN(rows), &p->list, input, &cyc);
    int focus = p->list.index, d = r >= 0 ? 1 : cyc;
    int target = r >= 0 ? r : cyc ? focus : -1;
    char v[16];
    switch (target) {
    case 0: if (r == 0) settings_set("player.autoplay", rows[0].on ? "0" : "1"); break;
    case 1: snprintf(v, sizeof v, "%d", SKIPS[(ki + d + 4) % 4]); settings_set("player.skip", v); break;
    case 2: settings_set("player.sublang", SUB_CODES[(si + d + NSUB) % NSUB]); break;
    case 3: snprintf(v, sizeof v, "%d", (zi + d + 3) % 3); settings_set("player.subsize", v); break;
    case 4: snprintf(v, sizeof v, "%d", (ai + d + PL_AR_COUNT) % PL_AR_COUNT); settings_set("player.aspect", v); break;
    case 5: { int nb = (int)AS_LEN(BOOSTS); snprintf(v, sizeof v, "%d", BOOSTS[(bi + d + nb) % nb]); settings_set("player.boost", v); break; }
    case 6: snprintf(v, sizeof v, "%d", QUAL[(qi + d + 3) % 3]); settings_set("player.maxq", v); break;
    default: break;
    }
    if (input && as_pressed(AS_BACK)) vn_pop();
    AsHint h[] = { { AS_LEFT, AS_RIGHT, "Change" }, { AS_CONFIRM, 0, "Select" }, { AS_BACK, 0, "Back" } };
    as_hints(as_frame_hints(), h, 3);
}

/* ------------------------------------------------------------------ appearance */

void vn_apply_appearance(void) {
    const char *m = settings_get("ui.mode"), *a = settings_get("ui.accent"), *c = settings_get("ui.clock");
    int mode = m ? AS_CLAMP(atoi(m), 0, AS_MODE_COUNT - 1) : AS_MODE_DUSK;
    int acc = a ? AS_CLAMP(atoi(a), 0, as_accent_count() - 1) : AS_ACCENT_IRIS;
    as_theme_set((AsMode)mode, acc);
    as_set_clock_24h(c ? atoi(c) : -1);
    as_motion_enable(!vn_setting_on("ui.reduce_motion", 0));
}

static void frame_appearance(Page *p) {
    page_frame_begin(p, "Appearance", NULL);
    bool input = page_input(p);
    static const char *const CLOCK[] = { "System", "12-hour", "24-hour" };
    const char *c = settings_get("ui.clock");
    int ci = c ? (atoi(c) < 0 ? 0 : atoi(c) == 0 ? 1 : 2) : 0;
    char accent[32];
    snprintf(accent, sizeof accent, "%s", as_accent_name(as_theme_accent()));
    if (accent[0] >= 'a' && accent[0] <= 'z') accent[0] = (char)(accent[0] - 32);
    char mode[32];
    snprintf(mode, sizeof mode, "%s", as_mode_name(as_theme_mode()));
    if (mode[0] >= 'a' && mode[0] <= 'z') mode[0] = (char)(mode[0] - 32);
    AsRowSpec rows[] = {
        { as_icon_moon, "Theme", "Ink and OLED use true black, kind to OLED screens", mode, AS_ACC_CYCLE },
        { as_icon_star, "Accent colour", NULL, accent, AS_ACC_CYCLE },
        { as_icon_clock, "Clock", NULL, CLOCK[ci], AS_ACC_CYCLE },
        { as_icon_refresh, "Reduce motion", "Turn off sliding and springy animations", NULL, AS_ACC_TOGGLE },
    };
    rows[3].on = vn_setting_on("ui.reduce_motion", 0);
    int cyc = 0;
    int r = vn_list(as_id("vn.set.look"), as_frame_body(), rows, 4, &p->list, input, &cyc);
    int target = r >= 0 ? r : cyc ? p->list.index : -1, d = r >= 0 ? 1 : cyc;
    char v[16];
    if (target == 0) { snprintf(v, sizeof v, "%d", (as_theme_mode() + d + AS_MODE_COUNT) % AS_MODE_COUNT); settings_set("ui.mode", v); }
    else if (target == 1) { int na = as_accent_count(); snprintf(v, sizeof v, "%d", (as_theme_accent() + d + na) % na); settings_set("ui.accent", v); }
    else if (target == 2) { static const char *const CV[] = { "-1", "0", "1" }; settings_set("ui.clock", CV[(ci + d + 3) % 3]); }
    else if (target == 3 && r == 3) settings_set("ui.reduce_motion", rows[3].on ? "0" : "1");
    if (target >= 0) vn_apply_appearance();
    if (input && as_pressed(AS_BACK)) vn_pop();
    AsHint h[] = { { AS_LEFT, AS_RIGHT, "Change" }, { AS_CONFIRM, 0, "Select" }, { AS_BACK, 0, "Back" } };
    as_hints(as_frame_hints(), h, 3);
}

/* ------------------------------------------------------------------ about */

static void fmt_count(char *out, size_t n, long v) {
    if (v >= 1000000) snprintf(out, n, "%ld,%03ld,%03ld", v / 1000000, v / 1000 % 1000, v % 1000);
    else if (v >= 1000) snprintf(out, n, "%ld,%03ld", v / 1000, v % 1000);
    else snprintf(out, n, "%ld", v);
}

static void frame_about(Page *p) {
    page_frame_begin(p, "About", NULL);
    bool input = page_input(p);
    AsRect body = as_frame_body();
    AsRect left = as_cut_left(&body, AS_U(36));
    as_cut_left(&body, AS_U(4));
    /* identity card */
    AsRect ic = as_rect(left.x, left.y, AS_U(12), AS_U(12));
    if (p->icon) as_image(p->icon, ic, 1.f);
    else { AsArt a = { NULL, "VitaNuvio", NULL, as_hexa(0, 0), as_icon_film }; as_art(ic, AS_R_LG, &a); }
    float y = as_bottom(ic) + AS_U(2);
    as_txt(AS_T_TITLE, "VitaNuvio", left.x, y, TH->text, AS_AL_LEFT);
    y += as_txt_h(AS_T_TITLE);
    char v[64];
    snprintf(v, sizeof v, "Version %s", VN_VERSION);
    as_txt(AS_T_CALLOUT, v, left.x, y, TH->text2, AS_AL_LEFT);
    y += as_txt_h(AS_T_CALLOUT);
    char by[64];
    snprintf(by, sizeof by, "Created by %s", VN_AUTHOR);
    as_txt(AS_T_LABEL, by, left.x, y, TH->accent_text, AS_AL_LEFT);
    y += as_txt_h(AS_T_LABEL) + AS_U(2);
    long dl = up_downloads();
    char dls[64];
    if (dl >= 0) { char n[32]; fmt_count(n, sizeof n, dl); snprintf(dls, sizeof dls, "%s download%s", n, dl == 1 ? "" : "s"); }
    else snprintf(dls, sizeof dls, up_state() == UP_CHECKING ? "Counting downloads\xE2\x80\xA6" : "Download count unavailable");
    const char *dl_note = dl >= 0 && up_counts_stale() && up_state() != UP_CHECKING ? "last known count, on GitHub" : "on GitHub, across all releases";
    as_icon_download(left.x + AS_U(1), y + as_txt_h(AS_T_HEADING) / 2, AS_U(3), TH->text2);
    as_txt(AS_T_HEADING, dls, left.x + AS_U(4), y, TH->text, AS_AL_LEFT);
    y += as_txt_h(AS_T_HEADING);
    as_txt(AS_T_META, dl_note, left.x + AS_U(4), y, TH->text3, AS_AL_LEFT);
    as_txt_wrap(AS_T_META, "Unofficial app. Not affiliated with Nuvio, Stremio or Sony. VitaNuvio doesn't host or provide any content.",
                left.x, as_bottom(left) - as_txt_h(AS_T_META) * 3, left.w, TH->text3, AS_AL_LEFT, 3);

    char upd[96];
    bool newer = up_state() == UP_AVAILABLE || up_state() == UP_READY;
    if (newer) snprintf(upd, sizeof upd, "%s is available", up_latest());
    else snprintf(upd, sizeof upd, up_state() == UP_CHECKING ? "Checking for updates\xE2\x80\xA6" : up_state() == UP_CURRENT ? "You're on the latest version" : "Check for a newer version");
    AsRowSpec rows[] = {
        { as_icon_download, newer ? "Update available" : "Updates", upd, NULL, AS_ACC_CHEVRON },
        { as_icon_heart, "Support development", "Donations through PayPal help my family and new features", NULL, AS_ACC_ICON },
        { as_icon_grid, "Source code", "github.com/Israel-SQlr/vitanuvio  \xC2\xB7  MIT licence", NULL, AS_ACC_CHEVRON },
        { as_icon_star, "Credits", "Astro, Cutscene, Nuvio, Stremio, VitaSDK and more", NULL, AS_ACC_CHEVRON },
    };
    rows[0].selected = newer;
    rows[1].acc_icon = as_icon_heart_fill;
    int r = vn_list(as_id("vn.about"), body, rows, 4, &p->list, input, NULL);
    if (r == 0) vn_push(page_create(P_UPDATES));
    else if (r == 2) vn_open_url(VN_REPO_URL);
    else if (r == 1) vn_push(page_create(P_DONATE));
    else if (r == 3) vn_push(page_create(P_CREDITS));
    if (input && as_pressed(AS_BACK)) vn_pop();
    hints2("Open", NULL, 0);
}

/* ------------------------------------------------------------------ QR sign-in */

static void frame_qr(Page *p) {
    page_frame_begin(p, "Sign in with QR code", "Nuvio");
    bool input = page_input(p);
    QrState st = account_qr_state();
    if (st == QR_DONE || (account_signed_in() && st != QR_EXCHANGING)) {
        account_qr_stop();
        vn_toast_ok("Signed in to Nuvio");
        vn_pop();
        return;
    }
    AsRect body = as_frame_body();
    AsRect card = as_rect(body.x, body.y, AS_U(36), AS_U(36));
    if (st == QR_WAITING || st == QR_EXCHANGING) {
        as_elevation(card, AS_R_LG, AS_ELEV_2);
        vn_qr(account_qr_url(), card);
        if (st == QR_EXCHANGING) {
            as_fill(card, AS_R_LG, as_hexa(0xFFFFFF, 0.85f));
            as_spinner(as_cx(card), as_cy(card), AS_U(4), as_hex(0x333333));
        }
    } else {
        as_fill(card, AS_R_LG, TH->surface1);
        if (st == QR_STARTING) as_spinner(as_cx(card), as_cy(card), AS_U(4), TH->text2);
        else as_icon_refresh(as_cx(card), as_cy(card), AS_U(6), TH->text3);
    }
    float x = as_right(card) + AS_U(5), w = as_right(body) - x, y = body.y;
    as_txt(AS_T_TITLE, "Link your Nuvio account", x, y, TH->text, AS_AL_LEFT);
    y += as_txt_h(AS_T_TITLE) + AS_U(1);
    static const char *const STEPS[] = {
        "1.  Scan the code with your phone's camera",
        "2.  Sign in to Nuvio on your phone if asked",
        "3.  Approve the PS Vita: VitaNuvio signs in by itself",
    };
    for (int i = 0; i < 3; i++) { as_txt_fit(AS_T_CALLOUT, STEPS[i], x, y, w, TH->text2, AS_AL_LEFT); y += as_txt_h(AS_T_CALLOUT) + AS_HALF; }
    y += AS_U(2);
    if (st == QR_WAITING || st == QR_EXCHANGING) {
        char link[160];
        const char *l = account_qr_link();
        if (!strncmp(l, "https://", 8)) l += 8;
        snprintf(link, sizeof link, "No camera? Go to %s and enter", l);
        as_txt_fit(AS_T_META, link, x, y, w, TH->text3, AS_AL_LEFT);
        y += as_txt_h(AS_T_META);
        as_txt_fit(AS_T_DISPLAY, account_qr_code(), x, y, w, TH->accent_text, AS_AL_LEFT);
        y += as_txt_h(AS_T_DISPLAY) + AS_U(1);
        char status[96];
        int left = account_qr_seconds_left();
        if (st == QR_EXCHANGING) snprintf(status, sizeof status, "Approved. Signing in\xE2\x80\xA6");
        else if (left >= 0) snprintf(status, sizeof status, "Waiting for approval  \xC2\xB7  code expires in %d:%02d", left / 60, left % 60);
        else snprintf(status, sizeof status, "Waiting for approval\xE2\x80\xA6");
        as_spinner(x + AS_U(1), y + as_txt_h(AS_T_LABEL) / 2, AS_U(2), TH->accent);
        as_txt_fit(AS_T_LABEL, status, x + AS_U(3), y, w - AS_U(3), TH->text, AS_AL_LEFT);
    } else if (st == QR_STARTING) {
        as_txt(AS_T_LABEL, "Getting a code from Nuvio\xE2\x80\xA6", x, y, TH->text2, AS_AL_LEFT);
    } else if (st == QR_FAILED || st == QR_EXPIRED) {
        as_txt_wrap(AS_T_CALLOUT, account_qr_message()[0] ? account_qr_message() : "Something went wrong", x, y, w, TH->danger, AS_AL_LEFT, 3);
        y += as_txt_h(AS_T_CALLOUT) * 2 + AS_U(2);
        AsRowSpec rows[] = { { as_icon_refresh, "Get a new code", NULL, NULL, AS_ACC_CHEVRON } };
        if (vn_list(as_id("vn.qr.retry"), as_rect(x - AS_U(2), y, w + AS_U(2), AS_H_ROW + AS_U(1)), rows, 1, &p->list, input, NULL) == 0) account_qr_start();
    }
    if (input && as_pressed(AS_TRIANGLE) && st != QR_EXCHANGING) account_qr_start();
    if (input && as_pressed(AS_BACK)) { account_qr_stop(); vn_pop(); }
    AsHint h[] = { { AS_TRIANGLE, 0, "New code" }, { AS_BACK, 0, "Back" } };
    as_hints(as_frame_hints(), h, 2);
}

/* ------------------------------------------------------------------ updates */

static void fmt_mb(char *out, size_t n, long bytes) { snprintf(out, n, "%.1f MB", bytes / 1048576.0); }

/* Release notes (GitHub markdown) as headings and bullet points, as far as they fit. */
static void clean_md(const char *in, size_t n, char *out, size_t on) {
    size_t o = 0;
    for (size_t i = 0; i < n && o + 1 < on; i++) {
        char c = in[i];
        if (c == '*' || c == '`' || (c == '_' && (i == 0 || in[i - 1] == ' ' || i + 1 == n || in[i + 1] == ' '))) continue;
        if (c == '[') continue;                                   /* [text](url) -> text */
        if (c == ']' && i + 1 < n && in[i + 1] == '(') { while (i < n && in[i] != ')') i++; continue; }
        if (c == '\r') continue;
        out[o++] = c;
    }
    out[o] = 0;
}

static void draw_notes(const char *notes, float x, float y, float w, float bottom) {
    const char *p = notes;
    bool first = true;
    while (*p && y < bottom - as_txt_h(AS_T_META)) {
        const char *e = strchr(p, '\n');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        const char *l = p;
        p = e ? e + 1 : p + n;
        int indent = 0;
        while (n && (*l == ' ' || *l == '\t')) { indent++; l++; n--; }
        if (!n || (n >= 2 && l[0] == '!' && l[1] == '[') || (n >= 3 && !strncmp(l, "---", 3))) continue;
        if (*l == '>') { l++; n--; while (n && *l == ' ') { l++; n--; } }
        char text[600];
        if (*l == '#') {   /* heading */
            while (n && *l == '#') { l++; n--; }
            while (n && *l == ' ') { l++; n--; }
            clean_md(l, n, text, sizeof text);
            if (!first) y += AS_HALF;
            as_txt_fit(AS_T_LABEL, text, x, y, w, TH->text, AS_AL_LEFT);
            y += as_txt_h(AS_T_LABEL);
        } else if ((*l == '-' || *l == '*' || *l == '+') && n > 1 && l[1] == ' ') {   /* bullet */
            l += 2; n -= 2;
            clean_md(l, n, text, sizeof text);
            float ix = x + (indent >= 2 ? AS_U(3) : 0);
            as_txt(AS_T_META, "\xE2\x80\xA2", ix + AS_HALF, y, TH->accent_text, AS_AL_LEFT);
            int lines_left = (int)((bottom - y) / as_txt_h(AS_T_META));
            if (lines_left < 1) break;
            y += as_txt_wrap(AS_T_META, text, ix + AS_U(2), y, w - (ix - x) - AS_U(2), TH->text2, AS_AL_LEFT, lines_left < 3 ? lines_left : 3);
        } else {
            clean_md(l, n, text, sizeof text);
            int lines_left = (int)((bottom - y) / as_txt_h(AS_T_META));
            if (lines_left < 1) break;
            y += as_txt_wrap(AS_T_META, text, x, y, w, TH->text2, AS_AL_LEFT, lines_left < 3 ? lines_left : 3);
        }
        first = false;
    }
}

static void frame_updates(Page *p) {
    page_frame_begin(p, "Updates", NULL);
    bool input = page_input(p);
    UpState st = up_state();
    AsRect body = as_frame_body();
    AsRect left = as_cut_left(&body, AS_U(48));
    as_cut_left(&body, AS_U(4));
    /* status + release notes */
    float y = left.y;
    char head[96], sub[120];
    if (st == UP_AVAILABLE || st == UP_DOWNLOADING || st == UP_READY) snprintf(head, sizeof head, "%s is available", up_latest());
    else if (st == UP_CURRENT) snprintf(head, sizeof head, "You're up to date");
    else if (st == UP_CHECKING) snprintf(head, sizeof head, "Checking GitHub\xE2\x80\xA6");
    else if (st == UP_FAILED) snprintf(head, sizeof head, "Couldn't check for updates");
    else snprintf(head, sizeof head, "VitaNuvio updates");
    snprintf(sub, sizeof sub, "This Vita has version %s", VN_VERSION);
    as_txt_fit(AS_T_TITLE, head, left.x, y, left.w, TH->text, AS_AL_LEFT);
    y += as_txt_h(AS_T_TITLE);
    as_txt(AS_T_CALLOUT, sub, left.x, y, TH->text2, AS_AL_LEFT);
    y += as_txt_h(AS_T_CALLOUT) + AS_U(2);
    if (st == UP_CHECKING) as_spinner(left.x + AS_U(3), y + AS_U(2), AS_U(3), TH->text2);
    else if ((st == UP_FAILED || st == UP_DL_FAILED) && up_message()[0])
        as_txt_wrap(AS_T_CALLOUT, up_message(), left.x, y, left.w, TH->danger, AS_AL_LEFT, 3);
    else if (up_notes()[0] && (st == UP_AVAILABLE || st == UP_DOWNLOADING || st == UP_READY)) {
        as_txt(AS_T_LABEL, "What's new", left.x, y, TH->text, AS_AL_LEFT);
        y += as_txt_h(AS_T_LABEL) + AS_HALF;
        draw_notes(up_notes(), left.x, y, left.w, as_bottom(left));
    }

    /* actions */
    char check_d[96], dl_d[120], inst_d[160], size[32] = "";
    if (up_size() > 0) fmt_mb(size, sizeof size, up_size());
    snprintf(check_d, sizeof check_d, "%s", st == UP_CHECKING ? "Checking\xE2\x80\xA6" : "Ask GitHub for the newest release");
    if (st == UP_DOWNLOADING) snprintf(dl_d, sizeof dl_d, "Downloading %s\xE2\x80\xA6", size);
    else if (st == UP_READY) snprintf(dl_d, sizeof dl_d, "Downloaded and checked (%s)", size);
    else if (st == UP_AVAILABLE || st == UP_DL_FAILED) snprintf(dl_d, sizeof dl_d, "%s  \xC2\xB7  %s", up_latest(), size[0] ? size : "VPK");
    else snprintf(dl_d, sizeof dl_d, "Nothing newer to download");
    snprintf(inst_d, sizeof inst_d, "Opens VitaShell with the update saved as %s", up_file());
    AsRowSpec rows[] = {
        { as_icon_refresh, "Check for updates", check_d, NULL, AS_ACC_NONE },
        { as_icon_download, "Download update", dl_d, NULL, AS_ACC_NONE },
        { as_icon_check, "Install update", inst_d, NULL, AS_ACC_CHEVRON },
        { as_icon_clock, "Check at start-up", "Tell me when a new version is out", NULL, AS_ACC_TOGGLE },
    };
    rows[0].disabled = st == UP_CHECKING || st == UP_DOWNLOADING;
    rows[1].disabled = !(st == UP_AVAILABLE || st == UP_DL_FAILED);
    rows[1].selected = st == UP_AVAILABLE;
    rows[2].disabled = st != UP_READY;
    rows[2].selected = st == UP_READY;
    rows[3].on = vn_setting_on("update.auto", 1);
    int r = vn_list(as_id("vn.updates"), body, rows, 4, &p->list, input, NULL);
    if (st == UP_DOWNLOADING) as_spinner(as_right(body) - AS_U(4), body.y + AS_H_ROW_DETAIL + AS_HALF + AS_H_ROW_DETAIL / 2, AS_U(2), TH->text2);
    if (r == 0) up_check(0);
    else if (r == 1) up_download();
    else if (r == 2) { p->dlg = DLG_INSTALL; p->dlg_focus = 1; }
    else if (r == 3) settings_set("update.auto", rows[3].on ? "0" : "1");
    if (input && as_pressed(AS_BACK)) vn_pop();
    hints2("Select", NULL, 0);
    /* not destructive: a plain confirm */
    float open = as_spring(as_id("vn.up.dlg"), p->dlg == DLG_INSTALL ? 1.f : 0.f, AS_SPRING_GLIDE);
    if (open > 0.01f) {
        char b[300];
        snprintf(b, sizeof b, "VitaNuvio closes and VitaShell opens. Go to ux0: \xE2\x80\xBA data, select VitaNuvio-update.vpk and press Cross to install. Your settings and lists are kept.");
        AsDialog d = { "Install the update?", b, "Not now", "Open VitaShell", false, p->dlg_focus };
        int res = -1;
        bool fresh = p->dlg == DLG_INSTALL && !p->dlg_shown;
        if (p->dlg == DLG_INSTALL) {
            p->dlg_shown = 1;
            if (!fresh) {
                if (as_nav(AS_LEFT)) p->dlg_focus = 0;
                if (as_nav(AS_RIGHT)) p->dlg_focus = 1;
                if (as_pressed(AS_CONFIRM)) res = p->dlg_focus;
                if (as_pressed(AS_BACK)) res = 0;
            }
            d.focus = p->dlg_focus;
            as_input_consume();
        }
        int t = as_dialog(as_id("vn.up.dialog"), &d, open);
        if (t >= 0 && p->dlg == DLG_INSTALL && !fresh) res = t;
        if (res >= 0) { p->dlg = DLG_NONE; p->dlg_shown = 0; if (res == 1) up_launch_installer(); }
    }
}

/* ------------------------------------------------------------------ support / donate */

static void frame_donate(Page *p) {
    page_frame_begin(p, "Support VitaNuvio", NULL);
    bool input = page_input(p);
    AsRect body = as_frame_body();
    /* the QR code on a white card, scannable with a phone */
    AsRect card = as_rect(body.x, body.y, AS_U(30), AS_U(30));
    as_elevation(card, AS_R_LG, AS_ELEV_2);
    vn_qr(VN_DONATE_URL, card);
    as_txt(AS_T_META, "Scan with your phone's camera", as_cx(card), as_bottom(card) + AS_U(1), TH->text2, AS_AL_CENTER);
    float x = as_right(card) + AS_U(5), w = as_right(body) - x, y = body.y;
    as_txt(AS_T_TITLE, "Thank you for using VitaNuvio", x, y, TH->text, AS_AL_LEFT);
    y += as_txt_h(AS_T_TITLE) + AS_U(1);
    y += as_txt_wrap(AS_T_CALLOUT, "VitaNuvio is free and always will be. If it brings your Vita back to life, a donation helps support my family and pays for new features, fixes and testing on real hardware.",
                     x, y, w, TH->text2, AS_AL_LEFT, 5);
    y += AS_U(2);
    as_txt(AS_T_META, "Donate with PayPal", x, y, TH->text3, AS_AL_LEFT);
    y += as_txt_h(AS_T_META);
    as_txt(AS_T_DISPLAY, "paypal.me/IsraelSQlr", x, y, TH->accent_text, AS_AL_LEFT);
    y += as_txt_h(AS_T_DISPLAY) + AS_U(2);
    AsRowSpec rows[] = {
        { as_icon_heart, "Open PayPal in the browser", "paypal.me/IsraelSQlr", NULL, AS_ACC_CHEVRON },
        { as_icon_star, "Star VitaNuvio on GitHub", "Helps others find it", NULL, AS_ACC_CHEVRON },
    };
    int r = vn_list(as_id("vn.donate"), as_rect(x - AS_U(2), y, w + AS_U(2), as_bottom(body) - y), rows, 2, &p->list, input, NULL);
    if (r == 0) vn_open_url(VN_DONATE_URL);
    else if (r == 1) vn_open_url(VN_REPO_URL);
    if (input && as_pressed(AS_BACK)) vn_pop();
    hints2("Open", NULL, 0);
}

static void frame_credits(Page *p) {
    page_frame_begin(p, "Credits", "Thank you");
    bool input = page_input(p);
    AsRowSpec rows[] = {
        { as_icon_star, "dadcapgamer", "Astro UI kit, Cutscene player findings, Mixtape & EmuStation design", NULL, AS_ACC_NONE },
        { as_icon_film, "Nuvio", "The app that inspired VitaNuvio, and its public sync API", NULL, AS_ACC_NONE },
        { as_icon_grid, "Stremio", "The add-on protocol and the Cinemeta add-on", NULL, AS_ACC_NONE },
        { as_icon_list, "OpenSubtitles", "Subtitles through the OpenSubtitles v3 add-on", NULL, AS_ACC_NONE },
        { as_icon_gamepad, "VitaSDK and its contributors", "The toolchain behind Vita homebrew", NULL, AS_ACC_NONE },
        { as_icon_folder, "TheFloW", "VitaShell and HENkaku", NULL, AS_ACC_NONE },
        { as_icon_display, "SDL2, SDL2_ttf, FreeType, HarfBuzz", "Graphics, input and text", NULL, AS_ACC_NONE },
        { as_icon_image, "libwebp, stb_image, NanoSVG", "Google, Sean Barrett, Mikko Mononen", NULL, AS_ACC_NONE },
        { as_icon_grid, "QR Code generator", "Project Nayuki", NULL, AS_ACC_NONE },
        { as_icon_info, "Figtree and Mage Icons", "Erik Kennedy; mageicons.com", NULL, AS_ACC_NONE },
    };
    vn_list(as_id("vn.credits"), as_frame_body(), rows, (int)AS_LEN(rows), &p->list, input, NULL);
    if (input && as_pressed(AS_BACK)) vn_pop();
    AsHint h[] = { { AS_UP, AS_DOWN, "Scroll" }, { AS_BACK, 0, "Back" } };
    as_hints(as_frame_hints(), h, 2);
}

/* ------------------------------------------------------------------ screen plumbing */

static void page_frame(VnScreen *s) {
    Page *p = (Page *)s;
    switch (p->kind) {
    case P_ACCOUNT: frame_account(p); break;
    case P_ADDONS: frame_addons(p); break;
    case P_COLLECTIONS: frame_collections(p); break;
    case P_COLLECTION: frame_collection(p); break;
    case P_FOLDER: frame_folder(p); break;
    case P_HOME: frame_home(p); break;
    case P_PLAYER: frame_player(p); break;
    case P_APPEARANCE: frame_appearance(p); break;
    case P_ABOUT: frame_about(p); break;
    case P_CREDITS: frame_credits(p); break;
    case P_UPDATES: frame_updates(p); break;
    case P_DONATE: frame_donate(p); break;
    case P_QR: frame_qr(p); break;
    case P_LAYOUT: frame_layout(p); break;
    }
}

static void page_resume(VnScreen *s) {
    Page *p = (Page *)s;
    if (p->kind == P_HOME) p->ncats = vn_home_catalogs(p->cats, MAX_HOME_CATS);
}

static void page_destroy(VnScreen *s) {
    Page *p = (Page *)s;
    vn_choice_free(&p->choice);
    memset(p->pass, 0, sizeof p->pass);
    if (p->icon) as_image_free(p->icon);
}

static VnScreen *page_create(int kind) {
    Page *p = calloc(1, sizeof(Page));
    if (!p) return NULL;
    p->base.frame = page_frame;
    p->base.resume = page_resume;
    p->base.destroy = page_destroy;
    p->kind = kind;
    if (kind == P_HOME) p->ncats = vn_home_catalogs(p->cats, MAX_HOME_CATS);
    if (kind == P_ACCOUNT) {
        const char *e = settings_get("acct.email");
        if (e && !account_signed_in()) snprintf(p->email, sizeof p->email, "%s", e);
    }
    if (kind == P_QR) account_qr_start();
    if (kind == P_UPDATES && up_state() != UP_READY && up_state() != UP_DOWNLOADING && up_state() != UP_AVAILABLE) up_check(1);
    if (kind == P_ABOUT) {
#ifdef __vita__
        p->icon = as_image_load("app0:sce_sys/icon0.png", 256);
#else
        const char *ip = getenv("VN_ICON");
        p->icon = ip ? as_image_load(ip, 256) : NULL;
#endif
        if (up_state() != UP_READY && up_state() != UP_DOWNLOADING) up_check(1);
    }
    return &p->base;
}

VnScreen *scr_updates_create(void) { return page_create(P_UPDATES); }

#include "account.h"
#include "vn.h"
#include "common.h"
#include "jobs.h"
#include "store.h"
#include "sync.h"
#include "collections.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __vita__
#include <psp2/kernel/rng.h>
#endif

#define SYNC_INTERVAL_MS (5 * 60 * 1000)
#define PUSH_DEBOUNCE_MS 3000
#define MAX_PUSH 300

int g_local_version = 0;

static Session g_s;
static SyncState g_state = SYNC_IDLE;
static char g_msg[160];
static uint64_t g_last_ok = 0, g_last_attempt = 0, g_push_at = 0;
static int g_running = 0;
static ApiProfile *g_profiles = NULL;
static int g_nprofiles = 0;
static int g_session_gen = 0;  /* bumps on sign-in / sign-out / profile switch */

/* ------------------------------------------------------------------ */
/* persistence                                                        */

static void save_session(void) {
    char num[32];
    settings_set("acct.access", g_s.access_token ? g_s.access_token : "");
    settings_set("acct.refresh", g_s.refresh_token ? g_s.refresh_token : "");
    settings_set("acct.email", g_s.email ? g_s.email : "");
    settings_set("acct.user", g_s.user_id ? g_s.user_id : "");
    snprintf(num, sizeof(num), "%" PRIu64, g_s.expires_at);
    settings_set("acct.exp", num);
    snprintf(num, sizeof(num), "%d", g_s.profile > 0 ? g_s.profile : 1);
    settings_set("acct.profile", num);
}

static const char *nonempty(const char *s) { return (s && *s) ? s : NULL; }

static void make_nonce(char *out, size_t n);

void account_init(void) {
    memset(&g_s, 0, sizeof(g_s));
    g_s.access_token = xstrdup(nonempty(settings_get("acct.access")));
    g_s.refresh_token = xstrdup(nonempty(settings_get("acct.refresh")));
    g_s.email = xstrdup(nonempty(settings_get("acct.email")));
    g_s.user_id = xstrdup(nonempty(settings_get("acct.user")));
    const char *e = settings_get("acct.exp");
    g_s.expires_at = e ? strtoull(e, NULL, 10) : 0;
    const char *p = settings_get("acct.profile");
    g_s.profile = p ? atoi(p) : 1;
    if (g_s.profile < 1 || g_s.profile > 6) g_s.profile = 1;
    /* stable installation id for p_origin_client_id */
    const char *cid = settings_get("acct.client_id");
    if (!cid || !*cid) {
        char nonce[48], id[64];
        make_nonce(nonce, sizeof nonce);
        snprintf(id, sizeof id, "vitanuvio-%.16s", nonce);
        settings_set("acct.client_id", id);
        cid = settings_get("acct.client_id");
    }
    api_set_client_id(cid);
    if (session_valid(&g_s)) g_push_at = now_ms() + 1500; /* sync shortly after start */
}

int account_signed_in(void) { return session_valid(&g_s); }
const char *account_email(void) { return g_s.email ? g_s.email : ""; }
int account_profile(void) { return g_s.profile > 0 ? g_s.profile : 1; }
SyncState account_sync_state(void) { return g_state; }
const char *account_sync_message(void) { return g_msg; }
uint64_t account_last_sync(void) { return g_last_ok; }

const char *account_profile_name(void) {
    for (int i = 0; i < g_nprofiles; i++)
        if (g_profiles[i].index == account_profile()) return g_profiles[i].name;
    return account_profile() == 1 ? "Main" : "Profile";
}

int account_profile_count(void) { return g_nprofiles; }

const char *account_profile_name_at(int i, int *index_out) {
    if (i < 0 || i >= g_nprofiles) return NULL;
    if (index_out) *index_out = g_profiles[i].index;
    return g_profiles[i].name;
}

/* ------------------------------------------------------------------ */
/* sign in / out                                                      */

typedef struct {
    char *email, *password;
    int create;
    Session result;
    int ok;
    char err[160];
    AccountCallback cb;
    void *ud;
} SignInJob;

static void signin_work(void *ud) {
    SignInJob *j = ud;
    j->ok = api_sign_in(j->email, j->password, j->create, &j->result, j->err, sizeof(j->err)) == 0;
    if (j->password) { memset(j->password, 0, strlen(j->password)); }
}

static void signin_done(void *ud) {
    SignInJob *j = ud;
    if (j->ok) {
        session_clear(&g_s);
        g_s = j->result;
        g_s.profile = 1;
        memset(&j->result, 0, sizeof(j->result));
        g_session_gen++;
        save_session();
        settings_set("acct.bootstrap", "1");
        api_profiles_free(g_profiles, g_nprofiles);
        g_profiles = NULL;
        g_nprofiles = 0;
        account_sync_now();
    }
    if (j->cb) j->cb(j->ok, j->ok ? "Signed in" : j->err, j->ud);
    session_clear(&j->result);
    free(j->email);
    free(j->password);
    free(j);
}

void account_sign_in(const char *email, const char *password, int create, AccountCallback cb, void *ud) {
    SignInJob *j = calloc(1, sizeof(SignInJob));
    if (!j) { if (cb) cb(0, "Out of memory", ud); return; }
    j->email = xstrdup(email);
    j->password = xstrdup(password);
    j->create = create;
    j->cb = cb;
    j->ud = ud;
    jobs_submit(signin_work, signin_done, j);
}

static void signout_work(void *ud) {
    Session *s = ud;
    api_sign_out(s);
}

static void signout_done(void *ud) {
    Session *s = ud;
    session_clear(s);
    free(s);
}

void account_sign_out(void) {
    if (!account_signed_in()) return;
    Session *copy = calloc(1, sizeof(Session));
    if (copy) {
        session_copy(copy, &g_s);
        jobs_submit(signout_work, signout_done, copy);
    }
    session_clear(&g_s);
    g_session_gen++;
    save_session();
    settings_set("acct.bootstrap", "0");
    settings_set("acct.addons_dirty", "0");
    settings_set("acct.libcursor", "");
    api_profiles_free(g_profiles, g_nprofiles);
    g_profiles = NULL;
    g_nprofiles = 0;
    g_state = SYNC_IDLE;
    g_msg[0] = '\0';
    g_last_ok = 0;
}

/* ------------------------------------------------------------------ QR sign-in */

static QrState g_qr = QR_IDLE;
static QrSession g_qs;
static char g_qr_nonce[48], g_qr_msg[160];
static uint64_t g_qr_next_poll, g_qr_expires;   /* now_ms() based */
static int g_qr_busy, g_qr_gen;

QrState account_qr_state(void) { return g_qr; }
const char *account_qr_url(void) { return g_qs.url ? g_qs.url : ""; }
const char *account_qr_code(void) { return g_qs.user_code ? g_qs.user_code : ""; }
const char *account_qr_link(void) { return g_qs.link ? g_qs.link : "nuvio.tv/link"; }
const char *account_qr_message(void) { return g_qr_msg; }
int account_qr_seconds_left(void) {
    if (!g_qr_expires) return -1;
    uint64_t now = now_ms();
    return now >= g_qr_expires ? 0 : (int)((g_qr_expires - now) / 1000);
}

static void make_nonce(char *out, size_t n) {
    unsigned char b[24];
    static const char A[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
#ifdef __vita__
    if (sceKernelGetRandomNumber(b, sizeof b) < 0)
#else
    FILE *f = fopen("/dev/urandom", "rb");
    size_t got = f ? fread(b, 1, sizeof b, f) : 0;
    if (f) fclose(f);
    if (got != sizeof b)
#endif
        for (size_t i = 0; i < sizeof b; i++) b[i] = (unsigned char)(rand() ^ (int)(now_ms() >> (i % 8)));
    /* base64url without padding, as the Nuvio app sends */
    size_t o = 0;
    for (size_t i = 0; i + 2 < sizeof b && o + 4 < n; i += 3) {
        unsigned v = (unsigned)b[i] << 16 | (unsigned)b[i + 1] << 8 | b[i + 2];
        out[o++] = A[v >> 18 & 63]; out[o++] = A[v >> 12 & 63]; out[o++] = A[v >> 6 & 63]; out[o++] = A[v & 63];
    }
    out[o] = 0;
}

typedef struct { int gen; char nonce[48]; QrSession qs; int ok; char err[160]; } QrStartJob;

static void qrstart_work(void *ud) {
    QrStartJob *j = ud;
    j->ok = api_qr_start(j->nonce, "PS Vita (VitaNuvio)", &j->qs, j->err, sizeof j->err) == 0;
}

static void qrstart_done(void *ud) {
    QrStartJob *j = ud;
    g_qr_busy = 0;
    if (j->gen == g_qr_gen && g_qr == QR_STARTING) {
        if (j->ok) {
            qr_session_clear(&g_qs);
            g_qs = j->qs;
            memset(&j->qs, 0, sizeof j->qs);
            g_qr = QR_WAITING;
            g_qr_msg[0] = 0;
            g_qr_next_poll = now_ms() + (uint64_t)g_qs.interval * 1000;
            uint64_t exp = iso8601_to_epoch(g_qs.expires_at), wall = (uint64_t)(epoch_ms() / 1000);
            g_qr_expires = exp > wall ? now_ms() + (exp - wall) * 1000 : now_ms() + 600000;
        } else {
            g_qr = QR_FAILED;
            snprintf(g_qr_msg, sizeof g_qr_msg, "%s", j->err);
        }
    }
    qr_session_clear(&j->qs);
    free(j);
}

void account_qr_start(void) {
    if (g_qr_busy) return;
    g_qr_gen++;
    qr_session_clear(&g_qs);
    g_qr_expires = 0;
    make_nonce(g_qr_nonce, sizeof g_qr_nonce);
    QrStartJob *j = calloc(1, sizeof(QrStartJob));
    if (!j) return;
    j->gen = g_qr_gen;
    snprintf(j->nonce, sizeof j->nonce, "%s", g_qr_nonce);
    g_qr = QR_STARTING;
    g_qr_busy = 1;
    jobs_submit(qrstart_work, qrstart_done, j);
}

void account_qr_stop(void) {
    g_qr_gen++;
    g_qr = QR_IDLE;
    qr_session_clear(&g_qs);
    memset(g_qr_nonce, 0, sizeof g_qr_nonce);
}

typedef struct { int gen; char code[96], nonce[48], status[32]; int interval, ok; } QrPollJob;

static void qrpoll_work(void *ud) {
    QrPollJob *j = ud;
    j->ok = api_qr_poll(j->code, j->nonce, j->status, sizeof j->status, &j->interval) == 0;
}

typedef struct { int gen; char code[96], nonce[48]; Session s; int ok; char err[160]; } QrExchJob;

static void qrexch_work(void *ud) {
    QrExchJob *j = ud;
    j->ok = api_qr_exchange(j->code, j->nonce, &j->s, j->err, sizeof j->err) == 0;
}

static void qrexch_done(void *ud) {
    QrExchJob *j = ud;
    g_qr_busy = 0;
    if (j->gen == g_qr_gen && g_qr == QR_EXCHANGING) {
        if (j->ok) {
            /* same as an email sign-in from here on */
            session_clear(&g_s);
            g_s = j->s;
            g_s.profile = 1;
            memset(&j->s, 0, sizeof j->s);
            g_session_gen++;
            save_session();
            settings_set("acct.bootstrap", "1");
            api_profiles_free(g_profiles, g_nprofiles);
            g_profiles = NULL;
            g_nprofiles = 0;
            g_qr = QR_DONE;
            qr_session_clear(&g_qs);
            account_sync_now();
        } else {
            g_qr = QR_FAILED;
            snprintf(g_qr_msg, sizeof g_qr_msg, "%s", j->err);
        }
    }
    session_clear(&j->s);
    memset(j->nonce, 0, sizeof j->nonce);
    free(j);
}

static void qrpoll_done(void *ud) {
    QrPollJob *j = ud;
    g_qr_busy = 0;
    if (j->gen == g_qr_gen && g_qr == QR_WAITING) {
        if (j->interval >= 2) g_qs.interval = j->interval;
        g_qr_next_poll = now_ms() + (uint64_t)g_qs.interval * 1000;
        if (j->ok && !strcmp(j->status, "approved")) {
            QrExchJob *x = calloc(1, sizeof(QrExchJob));
            if (x) {
                x->gen = g_qr_gen;
                snprintf(x->code, sizeof x->code, "%s", g_qs.device_code);
                snprintf(x->nonce, sizeof x->nonce, "%s", g_qr_nonce);
                g_qr = QR_EXCHANGING;
                g_qr_busy = 1;
                jobs_submit(qrexch_work, qrexch_done, x);
            }
        } else if (j->ok && (!strcmp(j->status, "expired") || !strcmp(j->status, "used") || !strcmp(j->status, "cancelled"))) {
            g_qr = QR_EXPIRED;
            snprintf(g_qr_msg, sizeof g_qr_msg, !strcmp(j->status, "cancelled") ? "The sign-in was cancelled on your phone" : "This code has expired");
        }
        /* pending, or a failed poll: keep waiting until it expires */
    }
    free(j);
}

static void qr_tick(void) {
    if (g_qr != QR_WAITING || g_qr_busy) return;
    uint64_t now = now_ms();
    if (g_qr_expires && now >= g_qr_expires) { g_qr = QR_EXPIRED; snprintf(g_qr_msg, sizeof g_qr_msg, "This code has expired"); return; }
    if (now < g_qr_next_poll) return;
    QrPollJob *j = calloc(1, sizeof(QrPollJob));
    if (!j) return;
    j->gen = g_qr_gen;
    snprintf(j->code, sizeof j->code, "%s", g_qs.device_code ? g_qs.device_code : "");
    snprintf(j->nonce, sizeof j->nonce, "%s", g_qr_nonce);
    g_qr_busy = 1;
    jobs_submit(qrpoll_work, qrpoll_done, j);
}

void account_set_profile(int index) {
    if (index < 1 || index > 6 || index == g_s.profile) return;
    g_s.profile = index;
    g_session_gen++;
    save_session();
    /* treat like a fresh sign-in for this profile: adopt its add-ons */
    settings_set("acct.bootstrap", "2");
    settings_set("acct.libcursor", "");
    account_sync_now();
}

void account_changed(void) {
    if (account_signed_in()) g_push_at = now_ms() + PUSH_DEBOUNCE_MS;
}

void account_addons_changed(void) {
    if (!account_signed_in()) return;
    settings_set("acct.addons_dirty", "1");
    g_push_at = now_ms() + PUSH_DEBOUNCE_MS;
}

/* ------------------------------------------------------------------ */
/* sync job                                                           */

typedef struct {
    int gen;
    Session s;
    int bootstrap;      /* 0 none, 1 first sign-in (merge), 2 profile switch (adopt) */
    int addons_dirty;
    /* local snapshot to push */
    ApiAddon *local_addons;
    int nlocal_addons;
    ApiProgress *push_prog;
    int npush_prog;
    ApiLibraryItem *lib_add, *lib_del;
    int nlib_add, nlib_del;
    int nops;           /* pending ops covered by this push */
    /* results */
    int ok;
    char err[160];
    int adopt_addons;   /* replace local add-ons with remote list */
    ApiAddon *remote_addons;
    int nremote_addons;
    int addons_pushed;
    ApiProgress *remote_prog;
    int nremote_prog;
    int prog_ok;
    int prog_pushed;
    ApiLibraryItem *remote_lib;     /* snapshot (bootstrap, or when deltas aren't available) */
    int nremote_lib;
    int lib_ok;
    int lib_snapshot;               /* pull the whole library this time */
    long lib_cursor_in, lib_cursor_out;
    int lib_cursor_ok;
    ApiLibraryEvent *lib_events;    /* changes since the cursor */
    int nlib_events, lib_events_ok;
    int ops_pushed;
    ApiWatched *watched;
    int nwatched;
    int watched_ok;
    ApiProfile *profiles;
    int nprofiles;
    char *coll_push;        /* local collections to push (NULL = nothing to push) */
    int coll_pushed;
    char *coll_remote;      /* pulled collections */
} SyncJob;

static int same_addons(const ApiAddon *a, int na, const ApiAddon *b, int nb) {
    if (na != nb) return 0;
    for (int i = 0; i < na; i++)
        if (strcmp(a[i].url, b[i].url) != 0) return 0;
    return 1;
}

static void sync_work(void *ud) {
    SyncJob *j = ud;
    Session *s = &j->s;
    if (!s->access_token || s->expires_at < (uint64_t)(epoch_ms() / 1000) + 60) {
        if (api_refresh(s, j->err, sizeof(j->err)) != 0) {
            if (!j->err[0]) snprintf(j->err, sizeof(j->err), "Session expired. Sign in again");
            return;
        }
    }

    /* profiles (for the account screen) */
    api_pull_profiles(s, &j->profiles, &j->nprofiles);

    /* add-ons */
    ApiAddon *remote = NULL;
    int nremote = 0;
    int have_remote = api_pull_addons(s, &remote, &nremote) == 0;
    if (have_remote) {
        /* keep enabled ones only, in server order */
        int k = 0;
        for (int i = 0; i < nremote; i++) {
            if (remote[i].enabled) remote[k++] = remote[i];
            else { free(remote[i].url); free(remote[i].name); }
        }
        nremote = k;
        int push_local = 0;
        if (j->bootstrap == 1) push_local = (nremote == 0 && j->nlocal_addons > 0);
        else if (j->bootstrap == 2) push_local = 0;
        else push_local = j->addons_dirty;
        if (push_local) {
            j->addons_pushed = api_push_addons(s, j->local_addons, j->nlocal_addons) == 0;
        } else if (nremote > 0 && !same_addons(remote, nremote, j->local_addons, j->nlocal_addons)) {
            j->adopt_addons = 1;
            j->remote_addons = remote;
            j->nremote_addons = nremote;
            remote = NULL;
        } else if (nremote == 0 && j->bootstrap == 2) {
            /* empty profile: keep local list but don't overwrite */
        }
    }
    api_addons_free(remote, remote ? nremote : 0);

    /* library: push local mutations, then pull */
    int lib_push_ok = 1;
    if (j->nlib_add) lib_push_ok &= api_upsert_library(s, j->lib_add, j->nlib_add) == 0;
    if (j->nlib_del) lib_push_ok &= api_delete_library(s, j->lib_del, j->nlib_del) == 0;
    j->ops_pushed = lib_push_ok;

    /* progress: push dirty, then pull */
    j->prog_pushed = j->npush_prog > 0 && api_push_progress(s, j->push_prog, j->npush_prog) == 0;
    j->prog_ok = api_pull_progress(s, &j->remote_prog, &j->nremote_prog) == 0;
    /* library, as the API documents it: bootstrap = capture the cursor, pull the snapshot, then
     * apply the changes made since the cursor; afterwards only the changes (delta) are pulled */
    if (j->lib_snapshot) {
        long cur = 0;
        int have_cursor = api_library_cursor(s, &cur) == 0;
        j->lib_ok = api_pull_library(s, &j->remote_lib, &j->nremote_lib) == 0;
        if (j->lib_ok && have_cursor) {
            long max = cur;
            j->lib_events_ok = api_pull_library_delta(s, cur, &j->lib_events, &j->nlib_events, &max) == 0;
            j->lib_cursor_out = j->lib_events_ok ? max : cur;
            j->lib_cursor_ok = 1;
        }
    } else {
        long max = j->lib_cursor_in;
        j->lib_events_ok = api_pull_library_delta(s, j->lib_cursor_in, &j->lib_events, &j->nlib_events, &max) == 0;
        if (j->lib_events_ok) { j->lib_cursor_out = max; j->lib_cursor_ok = 1; j->lib_ok = 1; }
        else {   /* deltas unavailable: fall back to the snapshot, bootstrap again next time */
            j->lib_ok = api_pull_library(s, &j->remote_lib, &j->nremote_lib) == 0;
            j->lib_snapshot = j->lib_ok;
        }
    }
    j->watched_ok = api_pull_watched(s, &j->watched, &j->nwatched) == 0;
    /* collections: push local edits (full replace), then pull */
    if (j->coll_push) j->coll_pushed = api_push_collections(s, j->coll_push) == 0;
    if (api_pull_collections(s, &j->coll_remote) != 0) { free(j->coll_remote); j->coll_remote = NULL; }
    j->ok = j->prog_ok || j->lib_ok;
    if (!j->ok) snprintf(j->err, sizeof(j->err), "Couldn't reach Nuvio. Will retry");
}

static void fill_missing_info(void);

static void sync_done(void *ud) {
    SyncJob *j = ud;
    g_running = 0;
    int current = j->gen == g_session_gen && account_signed_in();
    if (current) {
        if (j->s.refreshed) {
            free(g_s.access_token); free(g_s.refresh_token);
            g_s.access_token = xstrdup(j->s.access_token);
            g_s.refresh_token = xstrdup(j->s.refresh_token);
            g_s.expires_at = j->s.expires_at;
            save_session();
        }
        if (j->profiles) {
            api_profiles_free(g_profiles, g_nprofiles);
            g_profiles = j->profiles;
            g_nprofiles = j->nprofiles;
            j->profiles = NULL;
            j->nprofiles = 0;
        }
        if (j->addons_pushed || j->adopt_addons || (j->bootstrap && j->ok))
            settings_set("acct.addons_dirty", "0");
        if (j->adopt_addons) {
            char *urls[MAX_ADDONS];
            int n = 0;
            for (int i = 0; i < j->nremote_addons && n < MAX_ADDONS; i++) urls[n++] = j->remote_addons[i].url;
            app_addons_set_urls(urls, n);
        }
        if (j->ops_pushed) library_pending_drop(j->nops);
        for (int i = 0; j->prog_pushed && i < j->npush_prog; i++)
            progress_mark_clean(j->push_prog[i].video_id, j->push_prog[i].last_watched);
        if (j->prog_ok) {
            for (int i = j->nremote_prog - 1; i >= 0; i--) { /* oldest first so newest ends up on top */
                ApiProgress *p = &j->remote_prog[i];
                progress_merge_remote(p->video_id, p->content_id, p->content_type, p->season, p->episode,
                                      p->position, p->duration, p->last_watched);
            }
        }
        progress_save();
        if (j->lib_ok) {
            if (j->lib_snapshot) {
                int n = j->nremote_lib;
                LibraryItem *items = calloc((size_t)(n > 0 ? n : 1), sizeof(LibraryItem));
                for (int i = 0; items && i < n; i++) {
                    items[i].id = j->remote_lib[i].content_id;
                    items[i].type = j->remote_lib[i].content_type;
                    items[i].name = j->remote_lib[i].name;
                    items[i].poster = j->remote_lib[i].poster;
                    items[i].meta = j->remote_lib[i].meta;   /* borrowed; freed with remote_lib */
                }
                if (items) library_replace_items(items, n);
                free(items);
            }
            for (int i = 0; j->lib_events_ok && i < j->nlib_events; i++) {   /* oldest first */
                ApiLibraryItem *it = &j->lib_events[i].item;
                LibraryItem li = { it->content_id, it->content_type, it->name, it->poster, 0, it->meta };
                library_apply(&li, j->lib_events[i].remove);
            }
            if (j->lib_events_ok) library_save();
            if (j->lib_cursor_ok) {
                char v[64];
                snprintf(v, sizeof v, "%d:%ld", j->s.profile > 0 ? j->s.profile : 1, j->lib_cursor_out);
                settings_set("acct.libcursor", v);
            }
        }
        if (j->watched_ok) {
            char **keys = calloc((size_t)(j->nwatched > 0 ? j->nwatched : 1), sizeof(char *));
            int nk = 0;
            for (int i = 0; keys && i < j->nwatched; i++) {
                ApiWatched *w = &j->watched[i];
                keys[nk++] = (w->season >= 0 && w->episode >= 0)
                                 ? str_printf("%s_s%de%d", w->content_id, w->season, w->episode)
                                 : xstrdup(w->content_id);
            }
            if (keys) watched_replace(keys, nk);
            for (int i = 0; i < nk; i++) free(keys[i]);
            free(keys);
        }
        if (j->coll_pushed) coll_mark_pushed(j->coll_push);
        if (j->coll_remote) coll_replace(j->coll_remote, j->bootstrap == 2);
        if (j->ok) {
            if (j->bootstrap) settings_set("acct.bootstrap", "0");
            g_state = SYNC_OK;
            g_last_ok = now_ms();
            snprintf(g_msg, sizeof(g_msg), "Synced");
        } else {
            g_state = SYNC_ERROR;
            snprintf(g_msg, sizeof(g_msg), "%s", j->err[0] ? j->err : "Sync failed");
            if (strstr(g_msg, "Sign in again")) account_sign_out();
        }
        g_local_version++;
        fill_missing_info();
    }
    session_clear(&j->s);
    api_addons_free(j->local_addons, j->nlocal_addons);
    api_addons_free(j->remote_addons, j->nremote_addons);
    api_progress_free(j->push_prog, j->npush_prog);
    api_progress_free(j->remote_prog, j->nremote_prog);
    api_library_free(j->lib_add, j->nlib_add);
    api_library_free(j->lib_del, j->nlib_del);
    api_library_free(j->remote_lib, j->nremote_lib);
    api_library_events_free(j->lib_events, j->nlib_events);
    api_watched_free(j->watched, j->nwatched);
    api_profiles_free(j->profiles, j->nprofiles);
    free(j->coll_push);
    free(j->coll_remote);
    free(j);
}

void account_sync_now(void) {
    if (!account_signed_in() || g_running) return;
    SyncJob *j = calloc(1, sizeof(SyncJob));
    if (!j) return;
    j->gen = g_session_gen;
    session_copy(&j->s, &g_s);
    const char *b = settings_get("acct.bootstrap");
    j->bootstrap = b ? atoi(b) : 0;
    const char *ad = settings_get("acct.addons_dirty");
    j->addons_dirty = ad && atoi(ad);

    /* add-ons */
    if (g_naddons > 0) j->local_addons = calloc((size_t)g_naddons, sizeof(ApiAddon));
    for (int i = 0; j->local_addons && i < g_naddons; i++) {
        j->local_addons[i].url = xstrdup(g_addons[i]->manifest_url);
        j->local_addons[i].name = xstrdup(g_addons[i]->loaded ? g_addons[i]->name : NULL);
        j->local_addons[i].enabled = 1;
        j->local_addons[i].sort_order = i;
        j->nlocal_addons++;
    }

    /* progress to push: dirty entries (all entries on first sign-in) */
    const Progress *dirty[MAX_PUSH];
    int nd = progress_dirty_list(dirty, MAX_PUSH);
    if (nd > 0) j->push_prog = calloc((size_t)nd, sizeof(ApiProgress));
    for (int i = 0; j->push_prog && i < nd; i++) {
        const Progress *p = dirty[i];
        ApiProgress *a = &j->push_prog[j->npush_prog++];
        a->content_id = xstrdup(p->meta_id);
        a->content_type = xstrdup(p->type);
        a->video_id = xstrdup(p->video_id);
        a->season = a->episode = -1;
        video_id_episode(p->video_id, &a->season, &a->episode);
        a->position = p->position_ms;
        a->duration = p->duration_ms;
        a->last_watched = p->last_watched ? p->last_watched : epoch_ms();
    }

    /* library: pending ops, plus the whole local library on first sign-in */
    const LibraryOp *ops;
    int nops = library_pending(&ops);
    const LibraryItem *all[500];
    int nall = j->bootstrap == 1 ? library_list(all, 500) : 0;
    j->lib_add = calloc((size_t)(nops + nall + 1), sizeof(ApiLibraryItem));
    j->lib_del = calloc((size_t)(nops + 1), sizeof(ApiLibraryItem));
    if (j->lib_add && j->lib_del) {
        for (int i = 0; i < nall; i++) {
            ApiLibraryItem *x = &j->lib_add[j->nlib_add++];
            x->content_id = xstrdup(all[i]->id);
            x->content_type = xstrdup(all[i]->type);
            x->name = xstrdup(all[i]->name);
            x->poster = xstrdup(all[i]->poster);
            libmeta_copy(&x->meta, &all[i]->meta);
            x->added_at = all[i]->meta.added_at ? all[i]->meta.added_at : (uint64_t)epoch_ms();
        }
        for (int i = 0; i < nops; i++) {
            ApiLibraryItem *x = ops[i].add ? &j->lib_add[j->nlib_add++] : &j->lib_del[j->nlib_del++];
            x->content_id = xstrdup(ops[i].id);
            x->content_type = xstrdup(ops[i].type);
            x->name = xstrdup(ops[i].name);
            x->poster = xstrdup(ops[i].poster);
            libmeta_copy(&x->meta, &ops[i].meta);
            x->added_at = ops[i].meta.added_at ? ops[i].meta.added_at : ops[i].at;
        }
        j->nops = nops;
    }

    /* library cursor for this profile ("profile:event_id"); none, or a fresh sign-in / profile switch = bootstrap */
    {
        const char *c = settings_get("acct.libcursor");
        int prof = 0;
        long cur = -1;
        if (c && sscanf(c, "%d:%ld", &prof, &cur) == 2 && prof == (j->s.profile > 0 ? j->s.profile : 1) && cur >= 0 && !j->bootstrap)
            j->lib_cursor_in = cur;
        else j->lib_snapshot = 1;
    }

    /* collections: push only local edits; a profile switch adopts the server copy */
    if (coll_dirty() && j->bootstrap != 2) j->coll_push = coll_dump();

    g_running = 1;
    g_state = SYNC_RUNNING;
    snprintf(g_msg, sizeof(g_msg), "Syncing...");
    g_last_attempt = now_ms();
    g_push_at = 0;
    jobs_submit(sync_work, sync_done, j);
}

void account_tick(void) {
    qr_tick();
    if (!account_signed_in() || g_running) return;
    uint64_t now = now_ms();
    if (g_push_at && now >= g_push_at) { account_sync_now(); return; }
    uint64_t base = g_last_ok > g_last_attempt ? g_last_ok : g_last_attempt;
    if (base && now - base > SYNC_INTERVAL_MS) account_sync_now();
}

/* ------------------------------------------------------------------ */
/* names/posters for entries that came from the server                */

typedef struct {
    char *type, *id;
    AddonRef refs[MAX_ADDONS];
    int nrefs;
    Meta *meta;
} InfoJob;

static void info_work(void *ud) {
    InfoJob *j = ud;
    for (int i = 0; i < j->nrefs && !j->meta; i++) {
        Addon stub;
        addonref_stub(&j->refs[i], &stub);
        j->meta = addon_fetch_meta(&stub, j->type, j->id);
    }
}

static void info_done(void *ud) {
    InfoJob *j = ud;
    if (j->meta) {
        progress_set_info(j->id, j->meta->name, j->meta->poster);
        progress_save();
        g_local_version++;
    }
    meta_free(j->meta);
    for (int i = 0; i < j->nrefs; i++) addonref_free(&j->refs[i]);
    free(j->type);
    free(j->id);
    free(j);
}

static void fill_missing_info(void) {
    const Progress *list[20];
    int n = progress_continue_list(list, 20);
    for (int i = 0; i < n; i++) {
        const Progress *p = list[i];
        if (p->poster && p->name && strcmp(p->name, p->meta_id) != 0) continue;
        InfoJob *j = calloc(1, sizeof(InfoJob));
        if (!j) return;
        j->type = xstrdup(p->type);
        j->id = xstrdup(p->meta_id);
        for (int k = 0; k < g_naddons; k++)
            if (addon_supports(g_addons[k], "meta", p->type, p->meta_id))
                j->refs[j->nrefs++] = addonref_make(g_addons[k]);
        if (j->nrefs == 0) { free(j->type); free(j->id); free(j); continue; }
        jobs_submit(info_work, info_done, j);
    }
}

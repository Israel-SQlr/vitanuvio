/* Host-side tests for the portable core (JSON, add-on protocol, storage,
 * HTTP range reader). Networking is replaced by fixtures / an in-memory
 * "server" with fault injection. */
#include "../src/core/addon.h"
#include "../src/core/subs.h"
#include "../src/core/audio_boost.h"
#include "../src/core/common.h"
#include "../src/core/json.h"
#include "../src/core/net.h"
#include "../src/core/reader.h"
#include "../src/core/store.h"
#include "../src/core/sync.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_fail = 0, g_pass = 0;
#define CHECK(c) do { if (c) g_pass++; else { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_STR(a, b) do { const char *a_ = (a), *b_ = (b); \
    if (a_ && b_ && strcmp(a_, b_) == 0) g_pass++; \
    else { g_fail++; printf("FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, a_ ? a_ : "(null)", b_ ? b_ : "(null)"); } } while (0)

/* ------------------------------------------------------------------ */
/* stub network                                                       */

static const char *FIX = "tests/fixtures/";
static char g_last_url[1024];

int net_init(void) { return 0; }
void net_fini(void) {}
int net_is_connected(void) { return 1; }

int http_get(const char *url, const HttpHeader *hdrs, int nhdrs, char **out, size_t *out_len, size_t max_len) {
    (void)hdrs; (void)nhdrs; (void)max_len;
    snprintf(g_last_url, sizeof(g_last_url), "%s", url);
    struct { const char *url, *file; } map[] = {
        { "https://v3-cinemeta.strem.io/manifest.json", "manifest.json" },
        { "https://v3-cinemeta.strem.io/catalog/movie/top.json", "catalog_movie_top.json" },
        { "https://v3-cinemeta.strem.io/catalog/movie/top/search=batman.json", "search.json" },
        { "https://v3-cinemeta.strem.io/meta/series/tt0903747.json", "meta_series.json" },
        { "https://v3-cinemeta.strem.io/meta/movie/tt0111161.json", "meta_movie.json" },
        { "https://streams.example/stream/movie/tt0111161.json", "../streams_sample.json" },
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (strcmp(map[i].url, url) == 0) {
            char path[512];
            snprintf(path, sizeof(path), "%s%s", FIX, map[i].file);
            *out = file_read_all(path, out_len);
            return *out ? 200 : -1;
        }
    }
    *out = NULL;
    return 404;
}

/* fake Nuvio API */
static char g_last_body[8192];
static char g_last_auth[1024];
static int g_rpc_401_once = 0;
static int g_refresh_calls = 0;

int http_request(const char *method, const char *url, const HttpHeader *hdrs, int nhdrs,
                 const char *body, size_t body_len, char **out, size_t *out_len, size_t max_len) {
    if (!strcmp(method, "GET") && !strstr(url, "api.nuvio.tv")) return http_get(url, hdrs, nhdrs, out, out_len, max_len);
    snprintf(g_last_url, sizeof(g_last_url), "%s", url);
    snprintf(g_last_body, sizeof(g_last_body), "%.*s", (int)(body ? body_len : 0), body ? body : "");
    g_last_auth[0] = 0;
    int have_key = 0;
    for (int i = 0; i < nhdrs; i++) {
        if (!strcmp(hdrs[i].name, "Authorization")) snprintf(g_last_auth, sizeof(g_last_auth), "%s", hdrs[i].value);
        if (!strcmp(hdrs[i].name, "apikey") && !strcmp(hdrs[i].value, NUVIO_API_KEY)) have_key = 1;
    }
    const char *resp = "";
    int st = 404;
    if (!have_key) { st = 401; resp = "{\"message\":\"No API key\"}"; }
    else if (strstr(url, "/auth/v1/token?grant_type=password")) {
        if (strstr(body, "\"password\":\"right-pass\"")) {
            st = 200;
            resp = "{\"access_token\":\"AT1\",\"token_type\":\"bearer\",\"expires_in\":3600,"
                   "\"refresh_token\":\"RT1\",\"user\":{\"id\":\"u1\",\"email\":\"me@example.com\"}}";
        } else { st = 400; resp = "{\"error\":\"invalid_grant\",\"error_description\":\"Invalid login credentials\"}"; }
    } else if (strstr(url, "/auth/v1/token?grant_type=refresh_token")) {
        g_refresh_calls++;
        st = 200;
        resp = "{\"access_token\":\"AT2\",\"expires_in\":3600,\"refresh_token\":\"RT2\"}";
    } else if (strstr(url, "/rest/v1/")) {
        if (g_rpc_401_once) { g_rpc_401_once = 0; st = 401; resp = "{\"message\":\"JWT expired\"}"; }
        else if (strstr(url, "rpc/sync_pull_watch_progress")) {
            st = 200;
            resp = "[{\"content_id\":\"tt0903747\",\"content_type\":\"series\",\"video_id\":\"tt0903747:2:3\","
                   "\"season\":2,\"episode\":3,\"position\":600000,\"duration\":2800000,\"last_watched\":1900000000000},"
                   "{\"content_id\":\"tt0111161\",\"content_type\":\"movie\",\"video_id\":\"tt0111161\",\"season\":null,"
                   "\"episode\":null,\"position\":5000,\"duration\":8000000,\"last_watched\":1000}]";
        } else if (strstr(url, "rest/v1/addons?")) {
            st = 200;
            resp = "[{\"url\":\"https://a.example/manifest.json\",\"name\":\"A\",\"enabled\":true,\"sort_order\":0},"
                   "{\"url\":\"https://b.example/manifest.json\",\"name\":\"B\",\"enabled\":false,\"sort_order\":1}]";
        } else if (strstr(url, "rpc/sync_pull_library_delta")) {
            st = 200;
            resp = "[{\"event_id\":482,\"operation\":\"upsert\",\"content_id\":\"tmdb:550\",\"content_type\":\"movie\",\"name\":\"Fight Club\","
                   "\"poster\":\"p550\",\"poster_shape\":\"POSTER\",\"background\":\"b550\",\"description\":\"An insomniac\",\"release_info\":\"1999\","
                   "\"imdb_rating\":8.8,\"genres\":[\"Drama\",\"Thriller\"],\"addon_base_url\":\"https://catalog.example.com\",\"added_at\":1711600000000},"
                   "{\"event_id\":483,\"operation\":\"delete\",\"content_id\":\"tt1\",\"content_type\":\"movie\",\"name\":\"One\",\"poster\":null,"
                   "\"genres\":[],\"added_at\":2}]";
        } else if (strstr(url, "rpc/sync_get_library_delta_cursor")) {
            st = 200;
            resp = "481";
        } else if (strstr(url, "rpc/sync_pull_library")) {
            st = 200;
            resp = "[{\"content_id\":\"tt1\",\"content_type\":\"movie\",\"name\":\"One\",\"poster\":\"p1\",\"added_at\":2,"
                   "\"background\":\"b1\",\"description\":\"First\",\"release_info\":\"2001\",\"imdb_rating\":7.5,"
                   "\"genres\":[\"Action\"],\"addon_base_url\":\"https://cat.example\",\"poster_shape\":\"POSTER\"}]";
        } else if (strstr(url, "rpc/sync_pull_watched_items")) {
            st = 200;
            resp = "[{\"content_id\":\"tt0903747\",\"content_type\":\"series\",\"season\":1,\"episode\":1}]";
        } else if (strstr(url, "rpc/sync_pull_profiles")) {
            st = 200;
            resp = "[{\"profile_index\":1,\"name\":\"Main\",\"avatar_color_hex\":\"#1E88E5\"},{\"profile_index\":2,\"name\":\"Kids\"}]";
        } else if (strstr(url, "rpc/")) { st = 204; resp = ""; }
    }
    *out = xstrdup(resp);
    if (out_len) *out_len = strlen(resp);
    return st;
}

/* in-memory range server */
static uint8_t *g_blob;
static uint64_t g_blob_len;
static int g_honor_range = 1;
static int g_fault_every = 0;      /* fail a read every N reads (0 = never) */
static int g_read_counter = 0;
static int g_opens = 0;
static int g_slow_us = 0;
static pthread_mutex_t g_srv_mtx = PTHREAD_MUTEX_INITIALIZER;

struct HttpStream { uint64_t pos; int aborted; }; /* aborted accessed atomically */

HttpStream *hs_open(const char *url, const HttpHeader *hdrs, int nhdrs, uint64_t offset,
                    int *status_out, uint64_t *total_out, uint64_t *start_out) {
    (void)url; (void)hdrs; (void)nhdrs;
    pthread_mutex_lock(&g_srv_mtx);
    g_opens++;
    pthread_mutex_unlock(&g_srv_mtx);
    HttpStream *s = calloc(1, sizeof(*s));
    if (g_honor_range) { s->pos = offset; *status_out = 206; *start_out = offset; }
    else { s->pos = 0; *status_out = 200; *start_out = 0; }
    *total_out = g_blob_len;
    return s;
}

int hs_read(HttpStream *s, void *buf, size_t len) {
    if (__atomic_load_n(&s->aborted, __ATOMIC_ACQUIRE)) return -1;
    if (g_slow_us) usleep(g_slow_us);
    pthread_mutex_lock(&g_srv_mtx);
    int n = ++g_read_counter;
    pthread_mutex_unlock(&g_srv_mtx);
    if (g_fault_every && n % g_fault_every == 0) return -1;
    if (s->pos >= g_blob_len) return 0;
    size_t chunk = 7000 + (size_t)(n % 13) * 1000; /* uneven short reads */
    if (len > chunk) len = chunk;
    if (len > g_blob_len - s->pos) len = (size_t)(g_blob_len - s->pos);
    memcpy(buf, g_blob + s->pos, len);
    s->pos += len;
    return (int)len;
}

void hs_abort(HttpStream *s) { if (s) __atomic_store_n(&s->aborted, 1, __ATOMIC_RELEASE); }
void hs_close(HttpStream *s) { free(s); }

/* ------------------------------------------------------------------ */

static void test_json(void) {
    const char *t = "{\"a\":1.5,\"b\":\"x\\n\\u00e9\\ud83d\\ude00\\\"\",\"c\":[true,false,null,{}],\"d\":-2e3}";
    JNode *r = json_parse(t, strlen(t));
    CHECK(r != NULL);
    CHECK(json_num(r, "a", 0) == 1.5);
    CHECK_STR(json_str(r, "b"), "x\n\xc3\xa9\xf0\x9f\x98\x80\"");
    CHECK(json_arr(r, "c") && json_arr(r, "c")->len == 4);
    CHECK(json_num(r, "d", 0) == -2000);
    CHECK(json_str(r, "missing") == NULL);
    json_free(r);
    const char *bad[] = { "{", "{\"a\":}", "[1,2", "\"abc", "{\"a\" 1}", "tru", "[1,]x", "{\"a\":\"\\q\"}", "" };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        JNode *b = json_parse(bad[i], strlen(bad[i]));
        CHECK(b == NULL);
        json_free(b);
    }
    /* deep nesting must not overflow the stack */
    char deep[4001];
    memset(deep, '[', 2000);
    memset(deep + 2000, ']', 2000);
    deep[4000] = 0;
    JNode *d = json_parse(deep, 4000);
    CHECK(d == NULL);
    json_free(d);
    char *e = json_escape("a\"b\\c\n\x01");
    CHECK_STR(e, "\"a\\\"b\\\\c\\n\\u0001\"");
    free(e);
}

static void test_urls(void) {
    char *u;
    u = addon_normalize_url("  stremio://torrentio.strem.fun/manifest.json ");
    CHECK_STR(u, "https://torrentio.strem.fun/manifest.json"); free(u);
    u = addon_normalize_url("example.com/addon/");
    CHECK_STR(u, "https://example.com/addon/manifest.json"); free(u);
    u = addon_normalize_url("http://x.y/cfg=abc/manifest.json?key=1");
    CHECK_STR(u, "http://x.y/cfg=abc/manifest.json?key=1"); free(u);
    u = addon_normalize_url("https://x.y/a?k=1");
    CHECK_STR(u, "https://x.y/a/manifest.json?k=1"); free(u);
    u = addon_normalize_url("   ");
    CHECK(u == NULL);
    u = addon_base_from_manifest("https://x.y/cfg/manifest.json?key=1");
    CHECK_STR(u, "https://x.y/cfg"); free(u);
    u = url_encode_component("tt123:1:2 a/b", 1);
    CHECK_STR(u, "tt123:1:2%20a%2Fb"); free(u);
}

static Addon *load_cinemeta(void) {
    Addon *a = addon_new("https://v3-cinemeta.strem.io/manifest.json");
    CHECK(addon_fetch_manifest(a) == 0);
    return a;
}

static void test_manifest_catalog_meta(void) {
    Addon *a = load_cinemeta();
    CHECK(a->loaded);
    CHECK_STR(a->name, "Cinemeta");
    CHECK_STR(a->base_url, "https://v3-cinemeta.strem.io");
    CHECK(addon_supports(a, "meta", "series", "tt0903747"));
    CHECK(addon_supports(a, "meta", "movie", "tt0111161"));
    CHECK(!addon_supports(a, "meta", "movie", "kitsu:1"));
    CHECK(!addon_supports(a, "stream", "movie", "tt0111161"));
    CHECK(!addon_supports(a, "meta", "channel", "tt1"));
    int home = 0, search = 0;
    for (int i = 0; i < a->ncats; i++) {
        AddonCatalog *c = &a->cats[i];
        if (!c->requires_other_extra && !c->search_required) home++;
        if (c->supports_search && !c->requires_other_extra) search++;
        if (!strcmp(c->id, "year")) CHECK(c->requires_other_extra);
        if (!strcmp(c->id, "year")) CHECK(c->genre_required && c->ngenres == (strcmp(c->type, "movie") ? 67 : 107) && !c->other_required);
        if (!strcmp(c->id, "top")) CHECK(c->supports_genre && !c->genre_required && c->supports_skip && c->ngenres > 10);
        if (!strcmp(c->id, "last-videos")) CHECK(c->other_required && !c->supports_genre);
        if (!strcmp(c->id, "top")) CHECK(c->supports_search && !c->search_required);
    }
    printf("  cinemeta: %d catalogs, %d on home, %d searchable\n", a->ncats, home, search);
    CHECK(home == 4);
    CHECK(search == 2);

    char *u = addon_resource_url(a, "stream", "series", "tt0903747:1:2", NULL);
    CHECK_STR(u, "https://v3-cinemeta.strem.io/stream/series/tt0903747:1:2.json"); free(u);

    AddonCatalog *top = NULL;
    for (int i = 0; i < a->ncats; i++)
        if (!strcmp(a->cats[i].id, "top") && !strcmp(a->cats[i].type, "movie")) top = &a->cats[i];
    CHECK(top != NULL);
    MetaList ml;
    CHECK(addon_fetch_catalog(a, top, NULL, &ml) == 0);
    CHECK(ml.count > 10);
    printf("  top movies: %d items, first \"%s\" poster=%s\n", ml.count, ml.items[0].name,
           ml.items[0].poster ? "yes" : "no");
    for (int i = 0; i < ml.count; i++) CHECK(ml.items[i].id && ml.items[i].name);
    metalist_free(&ml);
    CHECK(addon_fetch_catalog(a, top, "search=batman", &ml) == 0);
    CHECK(ml.count > 0);
    metalist_free(&ml);

    Meta *m = addon_fetch_meta(a, "series", "tt0903747");
    CHECK(m != NULL);
    if (m) {
        printf("  series: %s, %d videos, release=%s rating=%s\n", m->name, m->nvideos, m->release, m->rating);
        CHECK(m->nvideos > 50);
        int sorted = 1, specials_last = 1, seen_special = 0;
        for (int i = 1; i < m->nvideos; i++) {
            Video *p = &m->videos[i - 1], *c = &m->videos[i];
            if (p->season == 0) seen_special = 1;
            if (seen_special && c->season != 0) specials_last = 0;
            if (p->season != 0 && c->season != 0 &&
                (c->season < p->season || (c->season == p->season && c->episode < p->episode))) sorted = 0;
        }
        CHECK(sorted);
        CHECK(specials_last);
        CHECK(m->videos[0].id && strchr(m->videos[0].id, ':'));
        meta_free(m);
    }
    m = addon_fetch_meta(a, "movie", "tt0111161");
    CHECK(m && m->name && m->nvideos == 0 && m->description);
    if (m) printf("  movie: %s (%s) genres=%s\n", m->name, m->release, m->genres);
    meta_free(m);
    CHECK(addon_fetch_meta(a, "movie", "tt0000000") == NULL);
    addon_free(a);

    CHECK(addon_parse_manifest(addon_new("x"), "{bad", 4) != 0); /* leak acceptable in test */
}

static void test_streams(void) {
    Addon a;
    memset(&a, 0, sizeof(a));
    a.base_url = "https://streams.example";
    a.name = "Sample";
    a.loaded = 1;
    StreamList l;
    CHECK(addon_fetch_streams(&a, "movie", "tt0111161", &l) == 0);
    CHECK(l.count == 4);
    CHECK(l.hidden_unsupported == 3);
    StreamList all;
    memset(&all, 0, sizeof(all));
    streams_append(&all, &l);
    streams_sort(&all);
    CHECK(all.count == 4);
    /* 720p x264 mp4 first, 480p mp4 second, unknown, then x265 mkv last */
    CHECK(all.items[0].compat == COMPAT_LIKELY && all.items[0].quality == 720);
    CHECK(all.items[1].compat == COMPAT_LIKELY && all.items[1].quality == 480);
    CHECK(all.items[2].compat == COMPAT_UNKNOWN);
    CHECK(all.items[3].compat == COMPAT_UNLIKELY);
    CHECK(all.items[0].nhdr == 2);
    CHECK_STR(all.items[0].hdr_names[0], "Referer");
    CHECK_STR(all.items[2].title, "Some stream");
    for (int i = 0; i < all.count; i++) printf("  stream[%d] compat=%d q=%d %s\n", i, all.items[i].compat,
                                               all.items[i].quality, all.items[i].url);
    streamlist_free(&all);
}

static void test_store(void) {
    char cmd[600];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", DATA_DIR);
    system(cmd);
    char **urls;
    int n = store_load_addon_urls(&urls);
    CHECK(n == 1 && strcmp(urls[0], DEFAULT_ADDON_URL) == 0);
    for (int i = 0; i < n; i++) free(urls[i]);
    free(urls);
    char *save[] = { "https://a/manifest.json", "https://b/manifest.json" };
    CHECK(store_save_addon_urls(save, 2) == 0);
    n = store_load_addon_urls(&urls);
    CHECK(n == 2 && !strcmp(urls[1], "https://b/manifest.json"));
    for (int i = 0; i < n; i++) free(urls[i]);
    free(urls);

    progress_load();
    progress_update("tt1", "tt1", "movie", "Movie \"One\"", "http://p/1.jpg", NULL, 120000, 6000000);
    progress_update("tt2:1:1", "tt2", "series", "Show", NULL, "S1E1", 5000000, 5100000);  /* finished */
    progress_update("tt2:1:2", "tt2", "series", "Show", NULL, "S1E2", 60000, 5100000);
    progress_update("tt3", "tt3", "movie", "Short", NULL, NULL, 10000, 6000000);          /* < 30s */
    progress_save();
    progress_free_all();
    progress_load();
    const Progress *p = progress_get("tt1");
    CHECK(p && p->position_ms == 120000 && !strcmp(p->name, "Movie \"One\""));
    const Progress *list[10];
    int c = progress_continue_list(list, 10);
    CHECK(c == 2);
    if (c == 2) {
        CHECK_STR(list[0]->video_id, "tt2:1:2"); /* newest first */
        CHECK_STR(list[1]->video_id, "tt1");
    }
    CHECK(progress_latest_for_meta("tt2") && !strcmp(progress_latest_for_meta("tt2")->video_id, "tt2:1:2"));
    /* update existing with its own strings (aliasing) */
    p = progress_get("tt1");
    progress_update(p->video_id, p->meta_id, p->type, p->name, p->poster, p->episode_label, 130000, 6000000);
    CHECK(progress_get("tt1")->position_ms == 130000);
    for (int i = 0; i < 250; i++) {
        char id[32];
        snprintf(id, sizeof(id), "x%d", i);
        progress_update(id, id, "movie", "n", NULL, NULL, 40000, 100000);
    }
    CHECK(progress_get("x249") != NULL);
    CHECK(progress_get("tt1") == NULL); /* oldest evicted */
    progress_free_all();
}

/* ------------------------------------------------------------------ */

static int verify_reads(Reader *r, int iterations, unsigned seed) {
    uint8_t *buf = malloc(300000);
    int ok = 1;
    for (int i = 0; i < iterations && ok; i++) {
        seed = seed * 1103515245u + 12345u;
        uint64_t pos;
        uint32_t len;
        if (i % 4 == 0) { /* random jump */
            pos = ((uint64_t)seed * 7919u) % g_blob_len;
        } else {          /* mostly sequential like a demuxer */
            static uint64_t seq = 0;
            seq = (seq + 50000) % g_blob_len;
            pos = seq;
        }
        len = 1 + (seed >> 8) % 299999;
        int n = reader_read(r, buf, pos, len);
        uint32_t expect = (pos + len > g_blob_len) ? (uint32_t)(g_blob_len - pos) : len;
        if (n != (int)expect || memcmp(buf, g_blob + pos, expect) != 0) {
            printf("  mismatch at pos=%llu len=%u got=%d expect=%u\n", (unsigned long long)pos, len, n, expect);
            ok = 0;
        }
    }
    free(buf);
    return ok;
}

static void *quit_later(void *arg) {
    usleep(200000);
    reader_signal_quit((Reader *)arg);
    return NULL;
}

static void test_reader(void) {
    g_blob_len = 20 * 1024 * 1024 + 12345;
    g_blob = malloc(g_blob_len);
    for (uint64_t i = 0; i < g_blob_len; i++) g_blob[i] = (uint8_t)((i * 2654435761u) >> 13);
    char err[256];

    g_honor_range = 1; g_fault_every = 0;
    Reader *r = reader_open("http://x/v.mp4", NULL, NULL, 0, err, sizeof(err));
    CHECK(r != NULL);
    CHECK(reader_size(r) == g_blob_len);
    CHECK(verify_reads(r, 400, 1));
    uint8_t b[16];
    CHECK(reader_read(r, b, g_blob_len, 16) == 0);         /* EOF */
    CHECK(reader_read(r, b, g_blob_len - 4, 16) == 4);     /* tail */
    reader_release(r);
    usleep(300000);
    printf("  range server: %d opens\n", g_opens);

    g_opens = 0;
    g_fault_every = 37; /* transient network errors -> retries */
    r = reader_open("http://x/v.mp4", NULL, NULL, 0, err, sizeof(err));
    CHECK(r != NULL);
    CHECK(verify_reads(r, 200, 7));
    reader_release(r);
    usleep(300000);
    printf("  faulty server: %d opens (reconnects)\n", g_opens);

    g_fault_every = 0;
    g_honor_range = 0; /* server ignores Range: reader must skip forward */
    r = reader_open("http://x/v.mp4", NULL, NULL, 0, err, sizeof(err));
    CHECK(r != NULL);
    CHECK(verify_reads(r, 40, 3));
    reader_release(r);
    usleep(300000);
    g_honor_range = 1;

    /* quit while a read is blocked on a slow network */
    g_slow_us = 20000;
    r = reader_open("http://x/v.mp4", NULL, NULL, 0, err, sizeof(err));
    pthread_t t;
    pthread_create(&t, NULL, quit_later, r);
    uint8_t *big = malloc(4 * 1024 * 1024);
    int n = reader_read(r, big, 15 * 1024 * 1024, 4 * 1024 * 1024);
    pthread_join(t, NULL);
    CHECK(n < 4 * 1024 * 1024); /* returned early instead of hanging */
    free(big);
    reader_release(r);
    g_slow_us = 0;
    usleep(300000); /* let detached fetchers exit before freeing the blob */
    free(g_blob);
}

static void test_sync(void) {
    char err[200] = "";
    Session s;
    memset(&s, 0, sizeof(s));
    CHECK(api_sign_in("me@example.com", "wrong", 0, &s, err, sizeof(err)) != 0);
    CHECK_STR(err, "Invalid login credentials");
    CHECK(api_sign_in("me@example.com", "right-pass", 0, &s, err, sizeof(err)) == 0);
    CHECK_STR(s.access_token, "AT1");
    CHECK_STR(s.refresh_token, "RT1");
    CHECK_STR(s.user_id, "u1");
    CHECK(s.profile == 1);
    CHECK(strstr(g_last_body, "\"email\":\"me@example.com\"") != NULL);

    ApiAddon *ad; int nad;
    CHECK(api_pull_addons(&s, &ad, &nad) == 0);
    CHECK(nad == 2 && !strcmp(ad[0].url, "https://a.example/manifest.json") && ad[1].enabled == 0);
    CHECK(strstr(g_last_url, "addons?select=*&profile_id=eq.1&order=sort_order") != NULL);
    CHECK_STR(g_last_auth, "Bearer AT1");
    CHECK(api_push_addons(&s, ad, nad) == 0);
    JNode *b = json_parse(g_last_body, strlen(g_last_body));
    CHECK(b && json_num(b, "p_profile_id", 0) == 1 && json_arr(b, "p_addons") && json_arr(b, "p_addons")->len == 2);
    json_free(b);
    api_addons_free(ad, nad);

    /* expired token -> transparent refresh + retry */
    g_rpc_401_once = 1;
    ApiProgress *pr; int np;
    CHECK(api_pull_progress(&s, &pr, &np) == 0);
    CHECK(g_refresh_calls == 1);
    CHECK_STR(s.access_token, "AT2");
    CHECK(s.refreshed);
    CHECK(np == 2 && pr[0].season == 2 && pr[0].episode == 3 && pr[1].season == -1);
    CHECK(api_push_progress(&s, pr, np) == 0);
    b = json_parse(g_last_body, strlen(g_last_body));
    JNode *ents = json_arr(b, "p_entries");
    CHECK(ents && ents->len == 2);
    if (ents) {
        CHECK(json_num(ents->child, "season", -1) == 2);
        CHECK(json_get(ents->child->next, "season") == NULL); /* movies omit season */
        CHECK(json_num(ents->child, "last_watched", 0) == 1900000000000.0);
    }
    json_free(b);
    CHECK(strstr(g_last_url, "rpc/sync_push_watch_progress") != NULL);

    ApiLibraryItem *li; int nl;
    CHECK(api_pull_library(&s, &li, &nl) == 0 && nl == 1 && !strcmp(li[0].name, "One"));
    CHECK(nl == 1 && li[0].meta.background && !strcmp(li[0].meta.background, "b1") && li[0].meta.imdb_rating == 7.5);
    CHECK(nl == 1 && li[0].meta.genres_json && !strcmp(li[0].meta.genres_json, "[\"Action\"]"));
    CHECK(nl == 1 && li[0].meta.addon_base_url && !strcmp(li[0].meta.addon_base_url, "https://cat.example"));
    api_set_client_id("vitanuvio-test1");
    CHECK(api_delete_library(&s, li, nl) == 0);
    b = json_parse(g_last_body, strlen(g_last_body));
    CHECK(b && json_arr(b, "p_keys") && !strcmp(json_str(b, "p_origin_client_id") ? json_str(b, "p_origin_client_id") : "", "vitanuvio-test1"));
    CHECK(b && json_arr(b, "p_keys") && !json_get(json_arr(b, "p_keys")->child, "name"));   /* keys only */
    json_free(b);
    /* upserts carry every field and only movies / series */
    ApiLibraryItem up[2];
    memset(up, 0, sizeof up);
    up[0] = li[0];
    up[1].content_id = "chan1"; up[1].content_type = "channel"; up[1].name = "A channel";
    libmeta_init(&up[1].meta);
    CHECK(api_upsert_library(&s, up, 2) == 0);
    b = json_parse(g_last_body, strlen(g_last_body));
    JNode *items = b ? json_arr(b, "p_items") : NULL;
    CHECK(items && items->len == 1);
    CHECK(items && json_str(items->child, "background") && !strcmp(json_str(items->child, "background"), "b1"));
    CHECK(items && json_arr(items->child, "genres") && json_num(items->child, "imdb_rating", 0) == 7.5);
    CHECK(items && json_str(items->child, "addon_base_url") && json_str(items->child, "release_info") && json_str(items->child, "description"));
    json_free(b);
    CHECK(strstr(g_last_url, "rpc/sync_push_library_items") != NULL);
    api_library_free(li, nl);
    long cur = 0;
    CHECK(api_library_cursor(&s, &cur) == 0 && cur == 481);
    ApiLibraryEvent *ev; int nev; long maxev = 0;
    CHECK(api_pull_library_delta(&s, 481, &ev, &nev, &maxev) == 0 && nev == 2 && maxev == 483);
    CHECK(nev == 2 && !ev[0].remove && ev[1].remove && !strcmp(ev[0].item.content_id, "tmdb:550"));
    CHECK(nev == 2 && ev[0].item.meta.genres_json && strstr(ev[0].item.meta.genres_json, "Thriller"));
    api_library_events_free(ev, nev);

    ApiWatched *w; int nw;
    CHECK(api_pull_watched(&s, &w, &nw) == 0 && nw == 1 && w[0].episode == 1);
    api_watched_free(w, nw);
    ApiProfile *pf; int npf;
    CHECK(api_pull_profiles(&s, &pf, &npf) == 0 && npf == 2 && !strcmp(pf[1].name, "Kids"));
    api_profiles_free(pf, npf);
    api_progress_free(pr, np);

    /* ownership moved out but count left behind must not crash (post-login crash) */
    api_profiles_free(NULL, 3);
    api_addons_free(NULL, 2);
    api_progress_free(NULL, 2);
    api_library_free(NULL, 2);
    api_watched_free(NULL, 2);
    g_pass++;

    char *m = api_error_message(NULL, -5);
    CHECK(m && strstr(m, "Wi-Fi"));
    free(m);
    session_clear(&s);
}

static void test_store_sync(void) {
    int se = 0, ep = 0;
    CHECK(video_id_episode("tt0903747:2:13", &se, &ep) && se == 2 && ep == 13);
    CHECK(!video_id_episode("tt0903747", &se, &ep));
    CHECK(!video_id_episode("kitsu:123", &se, &ep));
    CHECK(video_id_episode("kitsu:123:1:4", &se, &ep) && se == 1 && ep == 4);

    progress_free_all();
    progress_update("tt9:1:1", "tt9", "series", "Nine", NULL, "S1E1", 100000, 200000);
    const Progress *d[10];
    CHECK(progress_dirty_list(d, 10) == 1);
    uint64_t lw = progress_get("tt9:1:1")->last_watched;
    progress_mark_clean("tt9:1:1", lw);
    CHECK(progress_dirty_list(d, 10) == 0);
    /* older remote entry must not overwrite newer local one */
    CHECK(progress_merge_remote("tt9:1:1", "tt9", "series", 1, 1, 5000, 200000, 1) == 0);
    CHECK(progress_get("tt9:1:1")->position_ms == 100000);
    CHECK(progress_merge_remote("tt9:1:1", "tt9", "series", 1, 1, 150000, 200000, lw + 1000) == 1);
    CHECK(progress_get("tt9:1:1")->position_ms == 150000 && !progress_get("tt9:1:1")->dirty);
    CHECK(progress_merge_remote("tt8", "tt8", "movie", -1, -1, 60000, 900000, lw + 5000) == 1);
    CHECK(progress_get("tt8")->episode_label == NULL);
    progress_set_info("tt8", "Eight", "http://p/8.jpg");
    CHECK_STR(progress_get("tt8")->name, "Eight");
    progress_set_next_up("tt9:1:2", "tt9", "series", "Nine", NULL, "S1E2");
    CHECK(progress_get("tt9:1:2")->next_up && progress_dirty_list(d, 10) == 0);
    progress_free_all();

    library_load();
    library_toggle("tt100", "movie", "Hundred", NULL);
    library_toggle("tt101", "movie", "HundredOne", NULL);
    library_toggle("tt100", "movie", "Hundred", NULL); /* remove -> op collapses */
    const LibraryOp *ops;
    int n = library_pending(&ops);
    CHECK(n == 2);
    LibraryItem snap[2];
    memset(snap, 0, sizeof snap);
    snap[0].id = "srv1"; snap[0].type = "movie"; snap[0].name = "S";
    libmeta_init(&snap[0].meta);
    snap[0].meta.background = "bg1"; snap[0].meta.genres_json = "[\"Drama\"]"; snap[0].meta.imdb_rating = 6.5;
    snap[0].meta.addon_base_url = "https://cat.example"; snap[0].meta.added_at = 1700000000000ULL;
    snap[1].id = "tt100"; snap[1].type = "movie"; snap[1].name = "H";
    libmeta_init(&snap[1].meta);
    library_replace_items(snap, 2);
    CHECK(library_has("srv1") && library_has("tt101") && !library_has("tt100")); /* pending ops re-applied */
    /* a server event for an item with an unpushed local change is ignored */
    LibraryItem evi = { "tt101", "movie", "Changed", NULL, 0, { 0 } };
    libmeta_init(&evi.meta);
    library_apply(&evi, 1);
    CHECK(library_has("tt101"));
    library_pending_drop(n);
    CHECK(library_pending(&ops) == 0);
    library_apply(&evi, 1);
    CHECK(!library_has("tt101"));
    library_save();
    library_load();
    const LibraryItem *g1 = library_get("srv1");
    CHECK(g1 && g1->meta.background && !strcmp(g1->meta.background, "bg1") && g1->meta.imdb_rating == 6.5);
    CHECK(g1 && g1->meta.genres_json && !strcmp(g1->meta.genres_json, "[\"Drama\"]") && g1->meta.added_at == 1700000000000ULL);
    CHECK(g1 && g1->meta.addon_base_url && !strcmp(g1->meta.addon_base_url, "https://cat.example"));
    char *gj = genres_csv_to_json("Drama, Sci-Fi ,Thriller");
    CHECK(gj && !strcmp(gj, "[\"Drama\",\"Sci-Fi\",\"Thriller\"]"));
    free(gj);
    library_free_all();

    watched_load();
    watched_add("tt5", 1, 2);
    CHECK(watched_has("tt5", 1, 2) && !watched_has("tt5", 1, 3));
    char *keys[] = { "tt6" };
    watched_replace(keys, 1);
    CHECK(watched_has("tt6", -1, -1) && watched_has("tt5", 1, 2));

    settings_load();
    settings_set("a", "1");
    settings_set("b", "two \"quoted\"");
    settings_set("a", "3");
    settings_free_all();
    settings_load();
    CHECK_STR(settings_get("a"), "3");
    CHECK_STR(settings_get("b"), "two \"quoted\"");
    settings_free_all();
}

static void test_audio_boost(void) {
    int16_t in[] = { 0, 1000, -1000, 12000, -12000, 20000, -20000, 32767, -32768 };
    int16_t out[9];
    audio_boost_apply(in, out, 9, 100);
    CHECK(memcmp(in, out, sizeof(in)) == 0);           /* 100% is untouched */
    audio_boost_apply(in, out, 9, 200);
    CHECK(out[1] == 2000 && out[2] == -2000);           /* linear below the knee */
    CHECK(out[3] == 24000 && out[4] == -24000);
    CHECK(out[5] == 24000 + (40000 - 24000) / 4);       /* compressed above the knee */
    CHECK(out[7] <= 32767 && out[8] >= -32768);
    int mono = 1;
    for (int i = 1; i < 9; i++) /* larger input never gives smaller output magnitude */
        if (in[i] > 0 && in[i - 1] >= 0 && in[i] > in[i - 1] && out[i] < out[i - 1]) mono = 0;
    CHECK(mono);
    audio_boost_apply(in, out, 9, 300);
    for (int i = 0; i < 9; i++) CHECK(out[i] >= -32767 && out[i] <= 32767);
}


static void test_iso8601(void) {
    CHECK(iso8601_to_epoch("1970-01-01T00:00:00Z") == 0);
    CHECK(iso8601_to_epoch("2026-12-05T21:40:00Z") == 1796506800ULL);
    CHECK(iso8601_to_epoch("2026-12-05T23:40:00+02:00") == 1796506800ULL);
    CHECK(iso8601_to_epoch("2026-12-05T21:40:00.123456+00:00") == 1796506800ULL);
    CHECK(iso8601_to_epoch("nonsense") == 0);
}

static void test_subs(void) {
    const char *list = "{\"subtitles\":[{\"id\":\"1\",\"url\":\"https://s.example/1.srt\",\"lang\":\"eng\"},"
                       "{\"id\":\"2\",\"url\":\"ftp://bad\",\"lang\":\"spa\"},{\"id\":\"3\",\"url\":\"https://s.example/3.vtt\"}]}";
    SubTrack *t = NULL;
    int n = subs_parse_list(list, strlen(list), "OpenSubtitles", &t, 0);
    CHECK(n == 2);
    CHECK(n == 2 && !strcmp(t[0].lang, "eng") && !strcmp(t[1].lang, "und") && !strcmp(t[0].addon, "OpenSubtitles"));
    subs_free_list(t, n);
    CHECK(!strcmp(subs_lang_name("eng"), "English") && subs_lang_name("xx") == NULL);

    const char *srt = "\xEF\xBB\xBF" "1\r\n00:00:01,500 --> 00:00:03,000\r\n<i>Hello</i> there\r\n  second line \r\n\r\n"
                      "2\r\n00:00:05,000 --> 00:00:06,250\r\n{\\an8}Top\r\n\r\n";
    SubCue *c = NULL;
    n = subs_parse_cues(srt, strlen(srt), &c);
    CHECK(n == 2);
    CHECK(n == 2 && c[0].start_ms == 1500 && c[0].end_ms == 3000 && !strcmp(c[0].text, "Hello there\nsecond line"));
    CHECK(n == 2 && !strcmp(c[1].text, "Top") && c[1].end_ms == 6250);
    CHECK(subs_at(c, n, 2000) == &c[0] && subs_at(c, n, 4000) == NULL && subs_at(c, n, 5000) == &c[1] && subs_at(c, n, 0) == NULL);
    subs_free_cues(c, n);

    const char *vtt = "WEBVTT\n\nNOTE comment\n\n00:01.000 --> 00:02.500 align:start\nShort form\n\n01:00:00.000 --> 01:00:01.000\nLong\n";
    n = subs_parse_cues(vtt, strlen(vtt), &c);
    CHECK(n == 2 && c[0].start_ms == 1000 && c[0].end_ms == 2500 && c[1].start_ms == 3600000);
    subs_free_cues(c, n);

    const char latin[] = "1\n00:00:01,000 --> 00:00:02,000\nCaf\xE9 \x93ok\x94\n";
    n = subs_parse_cues(latin, strlen(latin), &c);
    CHECK(n == 1 && !strcmp(c[0].text, "Caf\xC3\xA9 \xE2\x80\x9Cok\xE2\x80\x9D"));
    subs_free_cues(c, n);
    CHECK(subs_parse_cues("garbage", 7, &c) == 0);
}

int main(void) {
    printf("json\n");      test_json();
    printf("urls\n");      test_urls();
    printf("addon\n");     test_manifest_catalog_meta();
    printf("streams\n");   test_streams();
    printf("subs\n");      test_subs();
    printf("iso8601\n");   test_iso8601();
    printf("store\n");     test_store();
    printf("sync\n");      test_sync();
    printf("store-sync\n"); test_store_sync();
    printf("audio\n");     test_audio_boost();
    printf("reader\n");    test_reader();
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}

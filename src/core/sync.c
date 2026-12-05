#include "sync.h"
#include "common.h"
#include "json.h"
#include "net.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MAX_RESP (8 * 1024 * 1024)
static char g_client_id[64] = "vitanuvio";
#define CLIENT_ID g_client_id
void api_set_client_id(const char *id) { if (id && *id) snprintf(g_client_id, sizeof g_client_id, "%s", id); }

void session_copy(Session *dst, const Session *src) {
    memset(dst, 0, sizeof(*dst));
    dst->access_token = xstrdup(src->access_token);
    dst->refresh_token = xstrdup(src->refresh_token);
    dst->email = xstrdup(src->email);
    dst->user_id = xstrdup(src->user_id);
    dst->expires_at = src->expires_at;
    dst->profile = src->profile;
}

void session_clear(Session *s) {
    free(s->access_token); free(s->refresh_token); free(s->email); free(s->user_id);
    memset(s, 0, sizeof(*s));
}

int session_valid(const Session *s) {
    return s && s->refresh_token && *s->refresh_token;
}

char *api_error_message(const char *body, int status) {
    JNode *r = body ? json_parse(body, strlen(body)) : NULL;
    const char *keys[] = { "error_description", "msg", "message", "error" };
    for (int i = 0; r && i < 4; i++) {
        const char *m = json_str(r, keys[i]);
        if (m && *m) {
            char *out = xstrdup(m);
            json_free(r);
            return out;
        }
    }
    json_free(r);
    if (status == 400 || status == 401) return xstrdup("Wrong email or password");
    if (status == 429) return xstrdup("Too many attempts. Try again in a minute");
    if (status < 0) return xstrdup("Can't reach the Nuvio server. Check your Wi-Fi");
    return str_printf("Server error (%d)", status);
}

/* ------------------------------------------------------------------ */
/* auth                                                               */

static int parse_session(const char *body, Session *out) {
    JNode *r = json_parse(body, strlen(body));
    const char *at = json_str(r, "access_token");
    const char *rt = json_str(r, "refresh_token");
    if (!at || !rt) { json_free(r); return -1; }
    free(out->access_token);
    free(out->refresh_token);
    out->access_token = xstrdup(at);
    out->refresh_token = xstrdup(rt);
    double exp_in = json_num(r, "expires_in", 3600);
    double exp_at = json_num(r, "expires_at", 0);
    time_t now = time(NULL);
    out->expires_at = exp_at > 0 ? (uint64_t)exp_at : (uint64_t)now + (uint64_t)exp_in;
    JNode *u = json_get(r, "user");
    if (u) {
        if (json_str(u, "email")) { free(out->email); out->email = xstrdup(json_str(u, "email")); }
        if (json_str(u, "id")) { free(out->user_id); out->user_id = xstrdup(json_str(u, "id")); }
    }
    json_free(r);
    return 0;
}

static int auth_post(const char *path, const char *body, char **resp) {
    char *url = str_printf("%s/auth/v1/%s", NUVIO_API_BASE, path);
    HttpHeader h[] = { { "apikey", NUVIO_API_KEY }, { "Content-Type", "application/json" } };
    size_t len = 0;
    int st = http_request("POST", url, h, 2, body, strlen(body), resp, &len, MAX_RESP);
    free(url);
    return st;
}

int api_sign_in(const char *email, const char *password, int create_account, Session *out,
                char *err, int errlen) {
    char *e = json_escape(email), *p = json_escape(password);
    char *body = str_printf("{\"email\":%s,\"password\":%s}", e, p);
    free(e);
    /* scrub the password copy */
    if (p) { memset(p, 0, strlen(p)); free(p); }
    char *resp = NULL;
    int st = auth_post(create_account ? "signup" : "token?grant_type=password", body, &resp);
    memset(body, 0, strlen(body));
    free(body);
    int ok = -1;
    if (st >= 200 && st < 300 && resp) {
        if (parse_session(resp, out) == 0) {
            if (!out->email) out->email = xstrdup(email);
            if (out->profile <= 0) out->profile = 1;
            ok = 0;
        } else if (create_account) {
            snprintf(err, (size_t)errlen, "Account created. Confirm your email, then sign in");
        } else {
            snprintf(err, (size_t)errlen, "Unexpected response from server");
        }
    } else {
        char *m = api_error_message(resp, st);
        snprintf(err, (size_t)errlen, "%s", m ? m : "Sign-in failed");
        free(m);
    }
    free(resp);
    return ok;
}

int api_refresh(Session *s, char *err, int errlen) {
    if (!session_valid(s)) return -1;
    char *rt = json_escape(s->refresh_token);
    char *body = str_printf("{\"refresh_token\":%s}", rt);
    free(rt);
    char *resp = NULL;
    int st = auth_post("token?grant_type=refresh_token", body, &resp);
    free(body);
    int ok = -1;
    if (st >= 200 && st < 300 && resp && parse_session(resp, s) == 0) {
        s->refreshed = 1;
        ok = 0;
    } else if (err) {
        char *m = api_error_message(resp, st);
        snprintf(err, (size_t)errlen, "%s", m ? m : "Session expired");
        free(m);
    }
    free(resp);
    return ok;
}

void api_sign_out(Session *s) {
    if (!s->access_token) return;
    char *url = str_printf("%s/auth/v1/logout", NUVIO_API_BASE);
    char *auth = str_printf("Bearer %s", s->access_token);
    HttpHeader h[] = { { "apikey", NUVIO_API_KEY }, { "Authorization", auth } };
    char *resp = NULL;
    http_request("POST", url, h, 2, "", 0, &resp, NULL, 65536);
    free(resp);
    free(url);
    free(auth);
}

/* ------------------------------------------------------------------ */
/* authenticated requests with transparent token refresh              */

static int ensure_fresh(Session *s) {
    time_t now = time(NULL);
    if (s->access_token && s->expires_at > (uint64_t)now + 60) return 0;
    return api_refresh(s, NULL, 0);
}

/* method "POST" with path "rpc/<fn>" or "GET" with a table query path */
static int rest_call(Session *s, const char *method, const char *path, const char *body, char **resp) {
    *resp = NULL;
    if (ensure_fresh(s) != 0 && !s->access_token) return 401;
    for (int attempt = 0; attempt < 2; attempt++) {
        char *url = str_printf("%s/rest/v1/%s", NUVIO_API_BASE, path);
        char *auth = str_printf("Bearer %s", s->access_token ? s->access_token : "");
        HttpHeader h[] = { { "apikey", NUVIO_API_KEY }, { "Authorization", auth },
                           { "Content-Type", "application/json" }, { "Accept", "application/json" } };
        size_t len = 0;
        int st = http_request(method, url, h, 4, body, body ? strlen(body) : 0, resp, &len, MAX_RESP);
        free(url);
        free(auth);
        if (st == 401 && attempt == 0) {
            free(*resp);
            *resp = NULL;
            if (api_refresh(s, NULL, 0) != 0) return 401;
            continue;
        }
        return st;
    }
    return 401;
}

static int ok_status(int st) { return st >= 200 && st < 300; }

static JNode *rpc_json(Session *s, const char *fn, const char *body, int *status) {
    char *path = str_printf("rpc/%s", fn);
    char *resp = NULL;
    int st = rest_call(s, "POST", path, body ? body : "{}", &resp);
    free(path);
    if (status) *status = st;
    JNode *r = NULL;
    if (ok_status(st) && resp) r = json_parse(resp, strlen(resp));
    free(resp);
    return r;
}

static int rpc_void(Session *s, const char *fn, const char *body) {
    char *path = str_printf("rpc/%s", fn);
    char *resp = NULL;
    int st = rest_call(s, "POST", path, body, &resp);
    free(path);
    free(resp);
    return ok_status(st) ? 0 : -1;
}

static int opt_int(const JNode *o, const char *k) {
    JNode *n = json_get(o, k);
    return (n && n->type == J_NUM) ? (int)n->num : -1;
}

/* ------------------------------------------------------------------ */

int api_pull_profiles(Session *s, ApiProfile **out, int *count) {
    *out = NULL;
    *count = 0;
    JNode *r = rpc_json(s, "sync_pull_profiles", "{}", NULL);
    if (!r || r->type != J_ARR) { json_free(r); return -1; }
    if (r->len > 0) *out = calloc((size_t)r->len, sizeof(ApiProfile));
    for (JNode *p = r->child; p && *out; p = p->next) {
        int idx = opt_int(p, "profile_index");
        if (idx < 1) continue;
        ApiProfile *ap = &(*out)[(*count)++];
        ap->index = idx;
        ap->name = xstrdup(json_str(p, "name") ? json_str(p, "name") : "Profile");
        ap->color = xstrdup(json_str(p, "avatar_color_hex"));
    }
    json_free(r);
    return 0;
}

void api_profiles_free(ApiProfile *p, int n) {
    if (!p) return;
    for (int i = 0; i < n; i++) { free(p[i].name); free(p[i].color); }
    free(p);
}

int api_pull_addons(Session *s, ApiAddon **out, int *count) {
    *out = NULL;
    *count = 0;
    char *path = str_printf("addons?select=*&profile_id=eq.%d&order=sort_order", s->profile > 0 ? s->profile : 1);
    char *resp = NULL;
    int st = rest_call(s, "GET", path, NULL, &resp);
    free(path);
    JNode *r = (ok_status(st) && resp) ? json_parse(resp, strlen(resp)) : NULL;
    free(resp);
    if (!r || r->type != J_ARR) { json_free(r); return -1; }
    if (r->len > 0) *out = calloc((size_t)r->len, sizeof(ApiAddon));
    for (JNode *a = r->child; a && *out; a = a->next) {
        const char *url = json_str(a, "url");
        if (!url) continue;
        ApiAddon *x = &(*out)[(*count)++];
        x->url = xstrdup(url);
        x->name = xstrdup(json_str(a, "name"));
        x->enabled = json_bool(a, "enabled", 1);
        x->sort_order = opt_int(a, "sort_order");
    }
    json_free(r);
    return 0;
}

int api_push_addons(Session *s, const ApiAddon *addons, int count) {
    StrBuf b = { 0 };
    sb_printf(&b, "{\"p_profile_id\":%d,\"p_addons\":[", s->profile > 0 ? s->profile : 1);
    for (int i = 0; i < count; i++) {
        char *u = json_escape(addons[i].url), *n = json_escape(addons[i].name ? addons[i].name : "");
        sb_printf(&b, "%s{\"url\":%s,\"name\":%s,\"enabled\":%s,\"sort_order\":%d}", i ? "," : "", u, n,
                  addons[i].enabled ? "true" : "false", i);
        free(u);
        free(n);
    }
    sb_append(&b, "]}");
    int r = b.s ? rpc_void(s, "sync_push_addons", b.s) : -1;
    sb_free(&b);
    return r;
}

void api_addons_free(ApiAddon *a, int n) {
    if (!a) return;
    for (int i = 0; i < n; i++) { free(a[i].url); free(a[i].name); }
    free(a);
}

int api_pull_progress(Session *s, ApiProgress **out, int *count) {
    *out = NULL;
    *count = 0;
    char *body = str_printf("{\"p_profile_id\":%d,\"p_limit\":200}", s->profile > 0 ? s->profile : 1);
    JNode *r = rpc_json(s, "sync_pull_watch_progress", body, NULL);
    free(body);
    if (!r || r->type != J_ARR) { json_free(r); return -1; }
    if (r->len > 0) *out = calloc((size_t)r->len, sizeof(ApiProgress));
    for (JNode *e = r->child; e && *out; e = e->next) {
        const char *cid = json_str(e, "content_id"), *vid = json_str(e, "video_id");
        if (!cid) continue;
        ApiProgress *p = &(*out)[(*count)++];
        p->content_id = xstrdup(cid);
        p->content_type = xstrdup(json_str(e, "content_type") ? json_str(e, "content_type") : "movie");
        p->video_id = xstrdup(vid ? vid : cid);
        p->season = opt_int(e, "season");
        p->episode = opt_int(e, "episode");
        p->position = (uint64_t)json_num(e, "position", 0);
        p->duration = (uint64_t)json_num(e, "duration", 0);
        p->last_watched = (uint64_t)json_num(e, "last_watched", 0);
    }
    json_free(r);
    return 0;
}

int api_push_progress(Session *s, const ApiProgress *e, int count) {
    if (count <= 0) return 0;
    StrBuf b = { 0 };
    sb_printf(&b, "{\"p_profile_id\":%d,\"p_entries\":[", s->profile > 0 ? s->profile : 1);
    for (int i = 0; i < count; i++) {
        char *c = json_escape(e[i].content_id), *t = json_escape(e[i].content_type), *v = json_escape(e[i].video_id);
        sb_printf(&b, "%s{\"content_id\":%s,\"content_type\":%s,\"video_id\":%s", i ? "," : "", c, t, v);
        if (e[i].season >= 0 && e[i].episode >= 0)
            sb_printf(&b, ",\"season\":%d,\"episode\":%d", e[i].season, e[i].episode);
        sb_printf(&b, ",\"position\":%" PRIu64 ",\"duration\":%" PRIu64 ",\"last_watched\":%" PRIu64 "}",
                  e[i].position, e[i].duration, e[i].last_watched);
        free(c); free(t); free(v);
    }
    sb_append(&b, "]}");
    int r = b.s ? rpc_void(s, "sync_push_watch_progress", b.s) : -1;
    sb_free(&b);
    return r;
}

void api_progress_free(ApiProgress *p, int n) {
    if (!p) return;
    for (int i = 0; i < n; i++) { free(p[i].content_id); free(p[i].content_type); free(p[i].video_id); }
    free(p);
}

static void lib_item_read(const JNode *e, ApiLibraryItem *it) {
    memset(it, 0, sizeof(*it));
    it->content_id = xstrdup(json_str(e, "content_id"));
    it->content_type = xstrdup(json_str(e, "content_type") ? json_str(e, "content_type") : "movie");
    it->name = xstrdup(json_str(e, "name"));
    it->poster = xstrdup(json_str(e, "poster"));
    it->added_at = (uint64_t)json_num(e, "added_at", 0);
    LibMeta *m = &it->meta;
    libmeta_init(m);
    m->background = xstrdup(json_str(e, "background"));
    m->description = xstrdup(json_str(e, "description"));
    m->release_info = xstrdup(json_str(e, "release_info"));
    m->addon_base_url = xstrdup(json_str(e, "addon_base_url"));
    m->poster_shape = xstrdup(json_str(e, "poster_shape"));
    JNode *g = json_get(e, "genres");
    if (g && g->type == J_ARR) m->genres_json = json_dump(g);
    JNode *r = json_get(e, "imdb_rating");
    m->imdb_rating = r && r->type == J_NUM ? r->num : -1;
    m->added_at = it->added_at;
}

int api_pull_library(Session *s, ApiLibraryItem **out, int *count) {
    *out = NULL;
    *count = 0;
    int cap = 0;
    for (int offset = 0; offset < 5000; offset += 500) {
        char *body = str_printf("{\"p_profile_id\":%d,\"p_limit\":500,\"p_offset\":%d}",
                                s->profile > 0 ? s->profile : 1, offset);
        JNode *r = rpc_json(s, "sync_pull_library", body, NULL);
        free(body);
        if (!r || r->type != J_ARR) { json_free(r); return offset == 0 ? -1 : 0; }
        int page = r->len;
        if (*count + page > cap) {
            int nc = *count + page;
            ApiLibraryItem *n = realloc(*out, sizeof(ApiLibraryItem) * (size_t)(nc > 0 ? nc : 1));
            if (!n) { json_free(r); return -1; }
            *out = n;
            cap = nc;
        }
        for (JNode *e = r->child; e; e = e->next) {
            if (!json_str(e, "content_id")) continue;
            lib_item_read(e, &(*out)[(*count)++]);
        }
        json_free(r);
        if (page < 500) break;
    }
    return 0;
}

int api_library_cursor(Session *s, long *cursor) {
    char *body = str_printf("{\"p_profile_id\":%d}", s->profile > 0 ? s->profile : 1);
    JNode *r = rpc_json(s, "sync_get_library_delta_cursor", body, NULL);
    free(body);
    if (!r) return -1;
    JNode *v = r->type == J_ARR ? r->child : r;
    int ok = -1;
    if (v && v->type == J_NUM) { *cursor = (long)v->num; ok = 0; }
    else if (v && v->type == J_OBJ && v->child && v->child->type == J_NUM) { *cursor = (long)v->child->num; ok = 0; }
    json_free(r);
    return ok;
}

int api_pull_library_delta(Session *s, long since, ApiLibraryEvent **out, int *count, long *max_event) {
    *out = NULL;
    *count = 0;
    *max_event = since;
    int cap = 0;
    for (int pages = 0; pages < 50; pages++) {
        char *body = str_printf("{\"p_profile_id\":%d,\"p_since_event_id\":%ld,\"p_limit\":500}",
                                s->profile > 0 ? s->profile : 1, *max_event);
        JNode *r = rpc_json(s, "sync_pull_library_delta", body, NULL);
        free(body);
        if (!r || r->type != J_ARR) { json_free(r); if (pages == 0) { api_library_events_free(*out, *count); *out = NULL; *count = 0; return -1; } return 0; }
        int page = r->len;
        if (*count + page > cap) {
            int nc = *count + page;
            ApiLibraryEvent *n = realloc(*out, sizeof(ApiLibraryEvent) * (size_t)(nc > 0 ? nc : 1));
            if (!n) { json_free(r); return -1; }
            *out = n;
            cap = nc;
        }
        for (JNode *e = r->child; e; e = e->next) {
            if (!json_str(e, "content_id")) continue;
            ApiLibraryEvent *ev = &(*out)[(*count)++];
            lib_item_read(e, &ev->item);
            ev->event_id = (long)json_num(e, "event_id", 0);
            const char *op = json_str(e, "operation");
            ev->remove = op && !strcmp(op, "delete");
            if (ev->event_id > *max_event) *max_event = ev->event_id;
        }
        json_free(r);
        if (page < 500) break;
    }
    return 0;
}

void api_library_events_free(ApiLibraryEvent *e, int n) {
    if (!e) return;
    for (int i = 0; i < n; i++) {
        free(e[i].item.content_id); free(e[i].item.content_type); free(e[i].item.name); free(e[i].item.poster);
        libmeta_free(&e[i].item.meta);
    }
    free(e);
}

static int library_type_ok(const char *t) { return t && (!strcmp(t, "movie") || !strcmp(t, "series")); }

/* Upserts carry every field (the server replaces the whole row); deletes only the identity.
 * The library only knows movies and series; batches of at most 500, like Nuvio's own clients. */
static int push_library(Session *s, const char *fn, const char *field, const ApiLibraryItem *items,
                        int count, int full) {
    int ok = 0;
    for (int start = 0; start < count; start += 500) {
        int end = start + 500 < count ? start + 500 : count, n = 0;
        StrBuf b = { 0 };
        sb_printf(&b, "{\"p_profile_id\":%d,\"p_origin_client_id\":\"%s\",\"%s\":[", s->profile > 0 ? s->profile : 1,
                  CLIENT_ID, field);
        for (int i = start; i < end; i++) {
            if (!items[i].content_id || !library_type_ok(items[i].content_type)) continue;
            char *c = json_escape(items[i].content_id), *t = json_escape(items[i].content_type);
            sb_printf(&b, "%s{\"content_id\":%s,\"content_type\":%s", n++ ? "," : "", c, t);
            if (full) {
                if (items[i].name) { char *nm = json_escape(items[i].name); sb_printf(&b, ",\"name\":%s", nm); free(nm); }
                if (items[i].poster) { char *p = json_escape(items[i].poster); sb_printf(&b, ",\"poster\":%s", p); free(p); }
                LibMeta m;
                libmeta_copy(&m, &items[i].meta);
                if (!m.poster_shape) m.poster_shape = xstrdup("POSTER");
                if (!m.added_at) m.added_at = items[i].added_at ? items[i].added_at : (uint64_t)epoch_ms();
                library_meta_json(&b, &m);
                libmeta_free(&m);
            }
            sb_append(&b, "}");
            free(c); free(t);
        }
        sb_append(&b, "]}");
        if (n && b.s && rpc_void(s, fn, b.s) != 0) ok = -1;
        sb_free(&b);
    }
    return ok;
}

int api_upsert_library(Session *s, const ApiLibraryItem *items, int count) {
    return push_library(s, "sync_push_library_items", "p_items", items, count, 1);
}

int api_delete_library(Session *s, const ApiLibraryItem *keys, int count) {
    return push_library(s, "sync_delete_library_items", "p_keys", keys, count, 0);
}

void api_library_free(ApiLibraryItem *l, int n) {
    if (!l) return;
    for (int i = 0; i < n; i++) {
        free(l[i].content_id); free(l[i].content_type); free(l[i].name); free(l[i].poster);
        libmeta_free(&l[i].meta);
    }
    free(l);
}

int api_pull_watched(Session *s, ApiWatched **out, int *count) {
    *out = NULL;
    *count = 0;
    char *body = str_printf("{\"p_profile_id\":%d,\"p_page\":1,\"p_page_size\":2000}", s->profile > 0 ? s->profile : 1);
    JNode *r = rpc_json(s, "sync_pull_watched_items", body, NULL);
    free(body);
    if (!r || r->type != J_ARR) { json_free(r); return -1; }
    if (r->len > 0) *out = calloc((size_t)r->len, sizeof(ApiWatched));
    for (JNode *e = r->child; e && *out; e = e->next) {
        const char *cid = json_str(e, "content_id");
        if (!cid) continue;
        ApiWatched *w = &(*out)[(*count)++];
        w->content_id = xstrdup(cid);
        w->content_type = xstrdup(json_str(e, "content_type") ? json_str(e, "content_type") : "movie");
        w->season = opt_int(e, "season");
        w->episode = opt_int(e, "episode");
    }
    json_free(r);
    return 0;
}

void api_watched_free(ApiWatched *w, int n) {
    if (!w) return;
    for (int i = 0; i < n; i++) { free(w[i].content_id); free(w[i].content_type); }
    free(w);
}

/* ------------------------------------------------------------------ collections */

int api_pull_collections(Session *s, char **json_out) {
    *json_out = NULL;
    char *body = str_printf("{\"p_profile_id\":%d}", s->profile > 0 ? s->profile : 1);
    JNode *r = rpc_json(s, "sync_pull_collections", body, NULL);
    free(body);
    if (!r) return -1;
    JNode *row = r->type == J_ARR ? r->child : r->type == J_OBJ ? r : NULL;
    JNode *c = row ? json_get(row, "collections_json") : NULL;
    if (c && c->type == J_STR && c->str) {   /* some servers return the blob as a string */
        JNode *p = json_parse(c->str, strlen(c->str));
        *json_out = p && p->type == J_ARR ? json_dump(p) : xstrdup("[]");
        json_free(p);
    } else *json_out = c && c->type == J_ARR ? json_dump(c) : xstrdup("[]");
    json_free(r);
    return *json_out ? 0 : -1;
}

int api_push_collections(Session *s, const char *json_array) {
    char *body = str_printf("{\"p_profile_id\":%d,\"p_collections_json\":%s}", s->profile > 0 ? s->profile : 1,
                            json_array && *json_array ? json_array : "[]");
    int r = rpc_void(s, "sync_push_collections", body);
    free(body);
    return r;
}

/* ------------------------------------------------------------------ QR sign-in */

#define QR_LINK_BASE "https://nuvio.tv/link"
#define QR_LEGACY_BASE "https://nuvio.tv/tv-login"

static int anon_post(const char *path, const char *body, char **resp) {
    char *url = str_printf("%s%s", NUVIO_API_BASE, path);
    HttpHeader h[] = { { "apikey", NUVIO_API_KEY }, { "Content-Type", "application/json" }, { "Accept", "application/json" } };
    size_t len = 0;
    int st = http_request("POST", url, h, 3, body, strlen(body), resp, &len, MAX_RESP);
    free(url);
    return st;
}

void qr_session_clear(QrSession *q) {
    free(q->device_code); free(q->user_code); free(q->url); free(q->link); free(q->expires_at);
    memset(q, 0, sizeof(*q));
}

int api_qr_start(const char *nonce, const char *device_name, QrSession *out, char *err, int errlen) {
    memset(out, 0, sizeof(*out));
    char *n = json_escape(nonce), *d = json_escape(device_name ? device_name : "PS Vita");
    char *body = str_printf("{\"p_device_nonce\":%s,\"p_redirect_base_url\":\"" QR_LINK_BASE "\",\"p_device_type\":\"tv\",\"p_device_name\":%s}", n, d);
    char *resp = NULL;
    int st = anon_post("/rest/v1/rpc/start_device_login_session", body, &resp);
    free(body);
    int ok = -1;
    JNode *r = st >= 200 && st < 300 && resp ? json_parse(resp, strlen(resp)) : NULL;
    JNode *row = r && r->type == J_ARR ? r->child : r;
    if (row && json_str(row, "device_code") && json_str(row, "verification_uri_complete")) {
        out->device_code = xstrdup(json_str(row, "device_code"));
        out->user_code = xstrdup(json_str(row, "user_code") ? json_str(row, "user_code") : json_str(row, "device_code"));
        out->url = xstrdup(json_str(row, "verification_uri_complete"));
        out->link = xstrdup(json_str(row, "verification_uri") ? json_str(row, "verification_uri") : QR_LINK_BASE);
        out->expires_at = xstrdup(json_str(row, "expires_at"));
        out->interval = (int)json_num(row, "poll_interval_seconds", 3);
        ok = 0;
    } else if (resp && str_icontains(resp, "could not find the function")) {
        /* older servers: the original TV login session */
        json_free(r);
        r = NULL;
        free(resp);
        resp = NULL;
        body = str_printf("{\"p_device_nonce\":%s,\"p_redirect_base_url\":\"" QR_LEGACY_BASE "\",\"p_device_name\":%s}", n, d);
        st = anon_post("/rest/v1/rpc/start_tv_login_session", body, &resp);
        free(body);
        r = st >= 200 && st < 300 && resp ? json_parse(resp, strlen(resp)) : NULL;
        row = r && r->type == J_ARR ? r->child : r;
        if (row && json_str(row, "code") && json_str(row, "web_url")) {
            out->device_code = xstrdup(json_str(row, "code"));
            out->user_code = xstrdup(json_str(row, "code"));
            out->url = xstrdup(json_str(row, "web_url"));
            out->link = xstrdup(QR_LEGACY_BASE);
            out->expires_at = xstrdup(json_str(row, "expires_at"));
            out->interval = (int)json_num(row, "poll_interval_seconds", 3);
            ok = 0;
        }
    }
    if (ok != 0) {
        char *m = api_error_message(resp, st);
        snprintf(err, (size_t)errlen, "%s", m ? m : "Couldn't start QR sign-in");
        free(m);
    }
    if (out->interval < 2) out->interval = 2;
    json_free(r);
    free(resp);
    free(n);
    free(d);
    return ok;
}

int api_qr_poll(const char *code, const char *nonce, char *status, int status_len, int *interval) {
    char *c = json_escape(code), *n = json_escape(nonce);
    char *body = str_printf("{\"p_code\":%s,\"p_device_nonce\":%s}", c, n);
    free(c);
    free(n);
    char *resp = NULL;
    int st = anon_post("/rest/v1/rpc/poll_tv_login_session", body, &resp);
    free(body);
    int ok = -1;
    JNode *r = st >= 200 && st < 300 && resp ? json_parse(resp, strlen(resp)) : NULL;
    JNode *row = r && r->type == J_ARR ? r->child : r;
    if (row && json_str(row, "status")) {
        snprintf(status, (size_t)status_len, "%s", json_str(row, "status"));
        int iv = (int)json_num(row, "poll_interval_seconds", 0);
        if (iv > 0 && interval) *interval = iv < 2 ? 2 : iv;
        ok = 0;
    } else if (resp && str_icontains(resp, "expired")) {
        snprintf(status, (size_t)status_len, "expired");
        ok = 0;
    }
    json_free(r);
    free(resp);
    return ok;
}

int api_qr_exchange(const char *code, const char *nonce, Session *out, char *err, int errlen) {
    char *c = json_escape(code), *n = json_escape(nonce);
    char *body = str_printf("{\"code\":%s,\"device_nonce\":%s}", c, n);
    free(c);
    free(n);
    char *resp = NULL;
    int st = anon_post("/functions/v1/tv-logins-exchange", body, &resp);
    free(body);
    int ok = -1;
    if (st >= 200 && st < 300 && resp && parse_session(resp, out) == 0) {
        if (out->profile <= 0) out->profile = 1;
        ok = 0;
    } else {
        char *m = api_error_message(resp, st);
        snprintf(err, (size_t)errlen, "%s", m ? m : "Couldn't finish signing in");
        free(m);
    }
    free(resp);
    return ok;
}

/* "2026-12-05T21:40:00.123+00:00" / "...Z" -> seconds since 1970 (UTC) */
uint64_t iso8601_to_epoch(const char *s) {
    int y, mo, d, h = 0, mi = 0, se = 0;
    if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) < 3) return 0;
    /* days from civil (Howard Hinnant) */
    y -= mo <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    long yoe = y - era * 400;
    long doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    long days = era * 146097 + doe - 719468;
    long t = days * 86400L + h * 3600L + mi * 60L + se;
    const char *z = s + strcspn(s, "+Z");   /* timezone offset */
    if (*z == '+' || (*z == '-' && z > s + 10)) {
        int oh = 0, om = 0;
        sscanf(z + 1, "%d:%d", &oh, &om);
        t -= (*z == '+' ? 1 : -1) * (oh * 3600L + om * 60L);
    }
    return t > 0 ? (uint64_t)t : 0;
}

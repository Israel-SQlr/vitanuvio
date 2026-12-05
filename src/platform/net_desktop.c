/* Desktop networking (preview build): libcurl. Lets the desktop build load real
 * add-on catalogs, metadata and artwork so screenshots match the device. The
 * streaming reader used by the Vita's hardware player is not available here. */
#include "../core/net.h"
#include "../core/common.h"

#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char *buf;
    size_t len, cap, max;
    int too_big;
} Sink;

static size_t on_data(char *p, size_t sz, size_t n, void *ud) {
    Sink *s = ud;
    size_t add = sz * n;
    if (s->len + add + 1 > s->max) { s->too_big = 1; return 0; }
    if (s->len + add + 1 > s->cap) {
        size_t nc = s->cap ? s->cap * 2 : 65536;
        while (nc < s->len + add + 1) nc *= 2;
        char *nb = realloc(s->buf, nc);
        if (!nb) return 0;
        s->buf = nb;
        s->cap = nc;
    }
    memcpy(s->buf + s->len, p, add);
    s->len += add;
    s->buf[s->len] = '\0';
    return add;
}

int net_init(void) {
    return curl_global_init(CURL_GLOBAL_DEFAULT) == CURLE_OK ? 0 : -1;
}

void net_fini(void) {
    curl_global_cleanup();
}

int net_is_connected(void) { return 1; }

int http_request(const char *method, const char *url, const HttpHeader *hdrs, int nhdrs,
                 const char *body, size_t body_len, char **out, size_t *out_len, size_t max_len) {
    *out = NULL;
    if (out_len) *out_len = 0;
    CURL *c = curl_easy_init();
    if (!c) return -1;
    Sink s = { 0 };
    s.max = max_len + 1;
    struct curl_slist *list = NULL;
    for (int i = 0; i < nhdrs; i++) {
        if (!hdrs[i].name || !hdrs[i].value) continue;
        char *h = str_printf("%s: %s", hdrs[i].name, hdrs[i].value);
        if (h) { list = curl_slist_append(list, h); free(h); }
    }
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_USERAGENT, USER_AGENT);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 40L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &s);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    if (list) curl_easy_setopt(c, CURLOPT_HTTPHEADER, list);
    if (method && strcmp(method, "GET") != 0) {
        curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body ? body : "");
        curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long)(body ? body_len : 0));
    }
    CURLcode rc = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(list);
    curl_easy_cleanup(c);
    if (rc != CURLE_OK || s.too_big) {
        free(s.buf);
        return s.too_big ? -2 : -1;
    }
    if (!s.buf) s.buf = xstrdup("");
    *out = s.buf;
    if (out_len) *out_len = s.len;
    return (int)status;
}

int http_get(const char *url, const HttpHeader *hdrs, int nhdrs, char **out, size_t *out_len, size_t max_len) {
    return http_request("GET", url, hdrs, nhdrs, NULL, 0, out, out_len, max_len);
}

/* The hardware video player only exists on the Vita. */
HttpStream *hs_open(const char *url, const HttpHeader *hdrs, int nhdrs, uint64_t offset,
                    int *status_out, uint64_t *total_out, uint64_t *start_out) {
    (void)url; (void)hdrs; (void)nhdrs; (void)offset;
    *status_out = -1;
    *total_out = *start_out = 0;
    return NULL;
}
int hs_read(HttpStream *s, void *buf, size_t len) { (void)s; (void)buf; (void)len; return -1; }
void hs_abort(HttpStream *s) { (void)s; }
void hs_close(HttpStream *s) { (void)s; }

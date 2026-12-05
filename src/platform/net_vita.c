/* Networking on the PS Vita using the system SceHttp/SceSsl modules. */
#include "net.h"
#include "common.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/libssl.h>
#include <psp2/net/http.h>
#include <psp2/net/net.h>
#include <psp2/net/netctl.h>
#include <psp2/sysmodule.h>

#define NET_POOL_SIZE  (1 * 1024 * 1024)
#define SSL_POOL_SIZE  (512 * 1024)
#define HTTP_POOL_SIZE (2 * 1024 * 1024)

static int g_tmpl = -1;
static void *g_net_mem = NULL;

int net_init(void) {
    sceSysmoduleLoadModule(SCE_SYSMODULE_NET);
    g_net_mem = malloc(NET_POOL_SIZE);
    SceNetInitParam p;
    p.memory = g_net_mem;
    p.size = NET_POOL_SIZE;
    p.flags = 0;
    sceNetInit(&p); /* may already be initialised: ignore */
    sceNetCtlInit();
    sceSysmoduleLoadModule(SCE_SYSMODULE_SSL);
    sceSysmoduleLoadModule(SCE_SYSMODULE_HTTPS);
    sceSslInit(SSL_POOL_SIZE);
    if (sceHttpInit(HTTP_POOL_SIZE) < 0) return -1;
    /* The Vita's root CA store is from ~2016 and lacks most modern roots
     * (e.g. Let's Encrypt ISRG Root X1), so strict verification breaks most
     * add-ons. Traffic is still encrypted. */
    sceHttpsDisableOption(SCE_HTTPS_FLAG_SERVER_VERIFY);
    g_tmpl = sceHttpCreateTemplate(USER_AGENT, SCE_HTTP_VERSION_1_1, SCE_TRUE);
    if (g_tmpl < 0) return -1;
    sceHttpSetConnectTimeOut(g_tmpl, 15 * 1000 * 1000);
    sceHttpSetSendTimeOut(g_tmpl, 20 * 1000 * 1000);
    sceHttpSetRecvTimeOut(g_tmpl, 20 * 1000 * 1000);
    sceHttpSetResolveTimeOut(g_tmpl, 5 * 1000 * 1000);
    sceHttpSetAutoRedirect(g_tmpl, SCE_TRUE);
    sceHttpSetResponseHeaderMaxSize(g_tmpl, 16 * 1024);
    return 0;
}

void net_fini(void) {
    if (g_tmpl >= 0) sceHttpDeleteTemplate(g_tmpl);
    g_tmpl = -1;
    sceHttpTerm();
    sceSslTerm();
    sceNetCtlTerm();
    sceNetTerm();
    free(g_net_mem);
    g_net_mem = NULL;
}

int net_is_connected(void) {
    int state = 0;
    if (sceNetCtlInetGetState(&state) < 0) return 0;
    return state == SCE_NETCTL_STATE_CONNECTED;
}

static int method_id(const char *m) {
    if (!m || !strcmp(m, "GET")) return SCE_HTTP_METHOD_GET;
    if (!strcmp(m, "POST")) return SCE_HTTP_METHOD_POST;
    if (!strcmp(m, "HEAD")) return SCE_HTTP_METHOD_HEAD;
    if (!strcmp(m, "PUT")) return SCE_HTTP_METHOD_PUT;
    if (!strcmp(m, "DELETE")) return SCE_HTTP_METHOD_DELETE;
    return SCE_HTTP_METHOD_GET;
}

/* Creates connection + request and sends it. Returns 0 or negative error. */
static int open_request_ex(const char *method, const char *url, const HttpHeader *hdrs, int nhdrs,
                           const char *range, const char *body, size_t body_len,
                           int *conn_out, int *req_out) {
    *conn_out = *req_out = -1;
    if (g_tmpl < 0) return -1;
    int conn = sceHttpCreateConnectionWithURL(g_tmpl, url, SCE_TRUE);
    if (conn < 0) return conn;
    int req = sceHttpCreateRequestWithURL(conn, method_id(method), url, body ? body_len : 0);
    if (req < 0) {
        sceHttpDeleteConnection(conn);
        return req;
    }
    for (int i = 0; i < nhdrs; i++) {
        if (hdrs[i].name && hdrs[i].value)
            sceHttpAddRequestHeader(req, hdrs[i].name, hdrs[i].value, SCE_HTTP_HEADER_OVERWRITE);
    }
    if (range) sceHttpAddRequestHeader(req, "Range", range, SCE_HTTP_HEADER_OVERWRITE);
    *conn_out = conn;
    *req_out = req;
    int r = sceHttpSendRequest(req, body, body ? (unsigned)body_len : 0);
    if (r < 0) return r;
    return 0;
}

static int open_request(const char *url, const HttpHeader *hdrs, int nhdrs,
                        const char *range, int *conn_out, int *req_out) {
    return open_request_ex("GET", url, hdrs, nhdrs, range, NULL, 0, conn_out, req_out);
}

static void close_request(int conn, int req) {
    if (req >= 0) sceHttpDeleteRequest(req);
    if (conn >= 0) sceHttpDeleteConnection(conn);
}

int http_get(const char *url, const HttpHeader *hdrs, int nhdrs,
             char **out, size_t *out_len, size_t max_len) {
    return http_request("GET", url, hdrs, nhdrs, NULL, 0, out, out_len, max_len);
}

int http_request(const char *method, const char *url, const HttpHeader *hdrs, int nhdrs,
                 const char *body, size_t body_len, char **out, size_t *out_len, size_t max_len) {
    *out = NULL;
    if (out_len) *out_len = 0;
    int conn, req;
    int r = open_request_ex(method, url, hdrs, nhdrs, NULL, body, body_len, &conn, &req);
    if (r < 0) {
        close_request(conn, req);
        return r;
    }
    int status = 0;
    r = sceHttpGetStatusCode(req, &status);
    if (r < 0) {
        close_request(conn, req);
        return r;
    }
    size_t cap = 64 * 1024, len = 0;
    unsigned long long clen = 0;
    if (sceHttpGetResponseContentLength(req, &clen) >= 0 && clen > 0 && clen < max_len)
        cap = (size_t)clen + 1;
    char *buf = malloc(cap);
    if (!buf) {
        close_request(conn, req);
        return -1;
    }
    for (;;) {
        if (len + 16 * 1024 + 1 > cap) {
            size_t ncap = cap * 2;
            if (ncap > max_len + 1) ncap = max_len + 1;
            if (ncap <= len + 1) { /* too large */
                free(buf);
                close_request(conn, req);
                return -2;
            }
            char *nb = realloc(buf, ncap);
            if (!nb) {
                free(buf);
                close_request(conn, req);
                return -1;
            }
            buf = nb;
            cap = ncap;
        }
        int rd = sceHttpReadData(req, buf + len, (unsigned)(cap - len - 1));
        if (rd < 0) {
            free(buf);
            close_request(conn, req);
            return rd;
        }
        if (rd == 0) break;
        len += (size_t)rd;
    }
    buf[len] = '\0';
    close_request(conn, req);
    *out = buf;
    if (out_len) *out_len = len;
    return status;
}

struct HttpStream {
    int conn;
    int req;
};

/* Parse "bytes 100-200/1234" */
static void parse_content_range(const char *v, unsigned vlen, uint64_t *start, uint64_t *total) {
    char tmp[128];
    if (vlen >= sizeof(tmp)) vlen = sizeof(tmp) - 1;
    memcpy(tmp, v, vlen);
    tmp[vlen] = '\0';
    unsigned long long a = 0, b = 0, t = 0;
    if (sscanf(tmp, "bytes %llu-%llu/%llu", &a, &b, &t) == 3) {
        *start = a;
        *total = t;
    } else if (sscanf(tmp, "bytes %llu-%llu/*", &a, &b) == 2) {
        *start = a;
    }
}

HttpStream *hs_open(const char *url, const HttpHeader *hdrs, int nhdrs, uint64_t offset,
                    int *status_out, uint64_t *total_out, uint64_t *start_out) {
    char range[64];
    snprintf(range, sizeof(range), "bytes=%" PRIu64 "-", offset);
    *status_out = 0;
    *total_out = 0;
    *start_out = 0;
    int conn, req;
    int r = open_request(url, hdrs, nhdrs, range, &conn, &req);
    if (r < 0) {
        close_request(conn, req);
        *status_out = r;
        return NULL;
    }
    int status = 0;
    if (sceHttpGetStatusCode(req, &status) < 0 || (status != 200 && status != 206)) {
        close_request(conn, req);
        *status_out = status ? status : -1;
        return NULL;
    }
    *status_out = status;
    unsigned long long clen = 0;
    int have_len = sceHttpGetResponseContentLength(req, &clen) >= 0;
    if (status == 206) {
        char *hdr = NULL;
        unsigned hsize = 0;
        uint64_t start = offset, total = 0;
        if (sceHttpGetAllResponseHeaders(req, &hdr, &hsize) >= 0 && hdr) {
            const char *val = NULL;
            unsigned vlen = 0;
            if (sceHttpParseResponseHeader(hdr, hsize, "Content-Range", &val, &vlen) >= 0 && val)
                parse_content_range(val, vlen, &start, &total);
        }
        if (total == 0 && have_len) total = start + clen;
        *start_out = start;
        *total_out = total;
    } else {
        *start_out = 0;
        *total_out = have_len ? clen : 0;
    }
    HttpStream *s = calloc(1, sizeof(HttpStream));
    if (!s) {
        close_request(conn, req);
        return NULL;
    }
    s->conn = conn;
    s->req = req;
    return s;
}

int hs_read(HttpStream *s, void *buf, size_t len) {
    if (!s) return -1;
    if (len > 0x7FFFFFFF) len = 0x7FFFFFFF;
    return sceHttpReadData(s->req, buf, (unsigned)len);
}

void hs_abort(HttpStream *s) {
    if (s) sceHttpAbortRequest(s->req);
}

void hs_close(HttpStream *s) {
    if (!s) return;
    close_request(s->conn, s->req);
    free(s);
}

/* Small, strict-enough JSON DOM parser for add-on responses. */
#include "json.h"
#include "common.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *p;
    const char *end;
    int depth;
} Parser;

#define MAX_DEPTH 96

static JNode *parse_value(Parser *ps);

static void skip_ws(Parser *ps) {
    while (ps->p < ps->end) {
        char c = *ps->p;
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') ps->p++;
        else break;
    }
}

static JNode *new_node(JType t) {
    JNode *n = calloc(1, sizeof(JNode));
    if (n) n->type = t;
    return n;
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int read_hex4(Parser *ps, unsigned *out) {
    if (ps->end - ps->p < 4) return 0;
    unsigned v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hexval(ps->p[i]);
        if (h < 0) return 0;
        v = (v << 4) | (unsigned)h;
    }
    ps->p += 4;
    *out = v;
    return 1;
}

static void put_utf8(char **o, unsigned cp) {
    char *w = *o;
    if (cp < 0x80) *w++ = (char)cp;
    else if (cp < 0x800) {
        *w++ = (char)(0xC0 | (cp >> 6));
        *w++ = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        *w++ = (char)(0xE0 | (cp >> 12));
        *w++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *w++ = (char)(0x80 | (cp & 0x3F));
    } else {
        *w++ = (char)(0xF0 | (cp >> 18));
        *w++ = (char)(0x80 | ((cp >> 12) & 0x3F));
        *w++ = (char)(0x80 | ((cp >> 6) & 0x3F));
        *w++ = (char)(0x80 | (cp & 0x3F));
    }
    *o = w;
}

/* Parses a string starting at the opening quote. Returns malloc'd UTF-8. */
static char *parse_string_raw(Parser *ps) {
    if (ps->p >= ps->end || *ps->p != '"') return NULL;
    ps->p++;
    const char *start = ps->p;
    /* find closing quote to size the buffer (escapes only shrink) */
    const char *q = start;
    while (q < ps->end && *q != '"') {
        if (*q == '\\') q++;
        q++;
    }
    if (q >= ps->end) return NULL;
    char *out = malloc((size_t)(q - start) + 1);
    if (!out) return NULL;
    char *o = out;
    while (ps->p < ps->end && *ps->p != '"') {
        char c = *ps->p++;
        if (c != '\\') { *o++ = c; continue; }
        if (ps->p >= ps->end) goto fail;
        char e = *ps->p++;
        switch (e) {
            case '"': *o++ = '"'; break;
            case '\\': *o++ = '\\'; break;
            case '/': *o++ = '/'; break;
            case 'b': *o++ = '\b'; break;
            case 'f': *o++ = '\f'; break;
            case 'n': *o++ = '\n'; break;
            case 'r': *o++ = '\r'; break;
            case 't': *o++ = '\t'; break;
            case 'u': {
                unsigned cp;
                if (!read_hex4(ps, &cp)) goto fail;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    unsigned lo;
                    if (ps->end - ps->p >= 6 && ps->p[0] == '\\' && ps->p[1] == 'u') {
                        ps->p += 2;
                        if (!read_hex4(ps, &lo)) goto fail;
                        if (lo >= 0xDC00 && lo <= 0xDFFF)
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                        else cp = 0xFFFD;
                    } else cp = 0xFFFD;
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    cp = 0xFFFD;
                }
                /* \uXXXX is 6 input bytes, output at most 4: always fits */
                put_utf8(&o, cp);
                break;
            }
            default: goto fail;
        }
    }
    if (ps->p >= ps->end) goto fail;
    ps->p++; /* closing quote */
    *o = '\0';
    return out;
fail:
    free(out);
    return NULL;
}

static JNode *parse_container(Parser *ps, int is_obj) {
    if (++ps->depth > MAX_DEPTH) return NULL;
    JNode *n = new_node(is_obj ? J_OBJ : J_ARR);
    if (!n) return NULL;
    ps->p++; /* '{' or '[' */
    JNode *last = NULL;
    skip_ws(ps);
    char close = is_obj ? '}' : ']';
    if (ps->p < ps->end && *ps->p == close) {
        ps->p++;
        ps->depth--;
        return n;
    }
    for (;;) {
        char *key = NULL;
        skip_ws(ps);
        if (is_obj) {
            key = parse_string_raw(ps);
            if (!key) goto fail;
            skip_ws(ps);
            if (ps->p >= ps->end || *ps->p != ':') { free(key); goto fail; }
            ps->p++;
        }
        JNode *v = parse_value(ps);
        if (!v) { free(key); goto fail; }
        v->key = key;
        if (last) last->next = v; else n->child = v;
        last = v;
        n->len++;
        skip_ws(ps);
        if (ps->p >= ps->end) goto fail;
        if (*ps->p == ',') { ps->p++; continue; }
        if (*ps->p == close) { ps->p++; break; }
        goto fail;
    }
    ps->depth--;
    return n;
fail:
    json_free(n);
    return NULL;
}

static JNode *parse_value(Parser *ps) {
    skip_ws(ps);
    if (ps->p >= ps->end) return NULL;
    char c = *ps->p;
    if (c == '{') return parse_container(ps, 1);
    if (c == '[') return parse_container(ps, 0);
    if (c == '"') {
        char *s = parse_string_raw(ps);
        if (!s) return NULL;
        JNode *n = new_node(J_STR);
        if (!n) { free(s); return NULL; }
        n->str = s;
        return n;
    }
    if (c == 't' && ps->end - ps->p >= 4 && !memcmp(ps->p, "true", 4)) {
        ps->p += 4;
        JNode *n = new_node(J_BOOL);
        if (n) n->b = 1;
        return n;
    }
    if (c == 'f' && ps->end - ps->p >= 5 && !memcmp(ps->p, "false", 5)) {
        ps->p += 5;
        return new_node(J_BOOL);
    }
    if (c == 'n' && ps->end - ps->p >= 4 && !memcmp(ps->p, "null", 4)) {
        ps->p += 4;
        return new_node(J_NULL);
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        char buf[64];
        size_t i = 0;
        while (ps->p < ps->end && i < sizeof(buf) - 1) {
            char d = *ps->p;
            if ((d >= '0' && d <= '9') || d == '-' || d == '+' || d == '.' || d == 'e' || d == 'E') {
                buf[i++] = d;
                ps->p++;
            } else break;
        }
        buf[i] = '\0';
        char *endp;
        double v = strtod(buf, &endp);
        if (endp == buf) return NULL;
        JNode *n = new_node(J_NUM);
        if (n) n->num = v;
        return n;
    }
    return NULL;
}

JNode *json_parse(const char *text, size_t len) {
    if (!text) return NULL;
    Parser ps = { text, text + len, 0 };
    /* skip UTF-8 BOM */
    if (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
        (unsigned char)text[2] == 0xBF)
        ps.p += 3;
    JNode *root = parse_value(&ps);
    if (!root) return NULL;
    skip_ws(&ps);
    if (ps.p < ps.end && *ps.p != '\0') { json_free(root); return NULL; }
    return root;
}

void json_free(JNode *n) {
    while (n) {
        JNode *next = n->next;
        json_free(n->child);
        free(n->key);
        free(n->str);
        free(n);
        n = next;
    }
}

JNode *json_get(const JNode *obj, const char *key) {
    if (!obj || obj->type != J_OBJ || !key) return NULL;
    for (JNode *c = obj->child; c; c = c->next)
        if (c->key && strcmp(c->key, key) == 0) return c;
    return NULL;
}

const char *json_str(const JNode *obj, const char *key) {
    JNode *n = json_get(obj, key);
    return (n && n->type == J_STR) ? n->str : NULL;
}

double json_num(const JNode *obj, const char *key, double def) {
    JNode *n = json_get(obj, key);
    if (!n) return def;
    if (n->type == J_NUM) return n->num;
    if (n->type == J_STR && n->str) {
        char *e;
        double v = strtod(n->str, &e);
        if (e != n->str) return v;
    }
    return def;
}

int json_bool(const JNode *obj, const char *key, int def) {
    JNode *n = json_get(obj, key);
    return (n && n->type == J_BOOL) ? n->b : def;
}

JNode *json_arr(const JNode *obj, const char *key) {
    JNode *n = json_get(obj, key);
    return (n && n->type == J_ARR) ? n : NULL;
}

char *json_escape(const char *s) {
    if (!s) s = "";
    size_t n = strlen(s);
    char *out = malloc(n * 6 + 3);
    if (!out) return NULL;
    char *o = out;
    *o++ = '"';
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        if (c == '"') { *o++ = '\\'; *o++ = '"'; }
        else if (c == '\\') { *o++ = '\\'; *o++ = '\\'; }
        else if (c == '\n') { *o++ = '\\'; *o++ = 'n'; }
        else if (c == '\r') { *o++ = '\\'; *o++ = 'r'; }
        else if (c == '\t') { *o++ = '\\'; *o++ = 't'; }
        else if (c < 0x20) { o += snprintf(o, 7, "\\u%04x", c); }
        else *o++ = (char)c;
    }
    *o++ = '"';
    *o = '\0';
    return out;
}

/* ------------------------------------------------------------------ building + writing */

JNode *json_new(JType t) { return new_node(t); }

JNode *json_new_str(const char *v) {
    JNode *n = new_node(J_STR);
    if (n) n->str = xstrdup(v ? v : "");
    return n;
}

static void dump(const JNode *n, StrBuf *b) {
    switch (n->type) {
    case J_NULL: sb_append(b, "null"); break;
    case J_BOOL: sb_append(b, n->b ? "true" : "false"); break;
    case J_NUM: {
        char t[64];
        if (n->num == (double)(long long)n->num && n->num < 9e15 && n->num > -9e15) snprintf(t, sizeof t, "%lld", (long long)n->num);
        else snprintf(t, sizeof t, "%.17g", n->num);
        sb_append(b, t);
        break;
    }
    case J_STR: { char *e = json_escape(n->str ? n->str : ""); sb_append(b, e ? e : "\"\""); free(e); break; }
    case J_ARR:
    case J_OBJ: {
        sb_append(b, n->type == J_ARR ? "[" : "{");
        int first = 1;
        for (const JNode *c = n->child; c; c = c->next) {
            if (!first) sb_append(b, ",");
            first = 0;
            if (n->type == J_OBJ) {
                char *k = json_escape(c->key ? c->key : "");
                sb_append(b, k ? k : "\"\"");
                free(k);
                sb_append(b, ":");
            }
            dump(c, b);
        }
        sb_append(b, n->type == J_ARR ? "]" : "}");
        break;
    }
    }
}

char *json_dump(const JNode *n) {
    if (!n) return xstrdup("null");
    StrBuf b = { 0 };
    dump(n, &b);
    return b.s ? b.s : xstrdup("");
}

JNode *json_set_node(JNode *obj, const char *key, JNode *val) {
    if (!obj || obj->type != J_OBJ || !val) { json_free(val); return NULL; }
    free(val->key);
    val->key = xstrdup(key);
    JNode **pp = &obj->child;
    while (*pp) {
        if ((*pp)->key && !strcmp((*pp)->key, key)) {
            val->next = (*pp)->next;
            (*pp)->next = NULL;
            json_free(*pp);
            *pp = val;
            return val;
        }
        pp = &(*pp)->next;
    }
    *pp = val;
    obj->len++;
    return val;
}

void json_set_str(JNode *obj, const char *key, const char *val) { json_set_node(obj, key, json_new_str(val)); }

void json_set_bool(JNode *obj, const char *key, int val) {
    JNode *n = new_node(J_BOOL);
    if (n) n->b = val ? 1 : 0;
    json_set_node(obj, key, n);
}

void json_append(JNode *arr, JNode *val) {
    if (!arr || arr->type != J_ARR || !val) { json_free(val); return; }
    JNode **pp = &arr->child;
    while (*pp) pp = &(*pp)->next;
    *pp = val;
    arr->len++;
}

JNode *json_at(const JNode *arr, int i) {
    if (!arr || (arr->type != J_ARR && arr->type != J_OBJ) || i < 0) return NULL;
    JNode *c = arr->child;
    while (c && i--) c = c->next;
    return c;
}

static JNode *unlink_at(JNode *arr, int i) {
    if (!arr || i < 0) return NULL;
    JNode **pp = &arr->child;
    while (*pp && i--) pp = &(*pp)->next;
    JNode *n = *pp;
    if (!n) return NULL;
    *pp = n->next;
    n->next = NULL;
    arr->len--;
    return n;
}

void json_remove_at(JNode *arr, int i) { json_free(unlink_at(arr, i)); }

void json_move(JNode *arr, int from, int to) {
    if (!arr || from == to || to < 0 || to >= arr->len) return;
    JNode *n = unlink_at(arr, from);
    if (!n) return;
    JNode **pp = &arr->child;
    while (*pp && to--) pp = &(*pp)->next;
    n->next = *pp;
    *pp = n;
    arr->len++;
}

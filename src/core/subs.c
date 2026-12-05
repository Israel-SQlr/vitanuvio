/* Subtitle track lists (Stremio "subtitles" resource) and SRT / WebVTT parsing. */
#include "subs.h"
#include "common.h"
#include "json.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

int subs_parse_list(const char *json, size_t len, const char *addon, SubTrack **out, int count) {
    JNode *root = json_parse(json, len);
    if (!root) return count;
    JNode *arr = json_arr(root, "subtitles");
    if (arr) {
        int add = 0;
        for (JNode *c = arr->child; c; c = c->next) add++;
        SubTrack *t = realloc(*out, sizeof(SubTrack) * (size_t)(count + add + 1));
        if (t) {
            *out = t;
            for (JNode *c = arr->child; c; c = c->next) {
                const char *url = json_str(c, "url");
                if (!url || !(str_starts_with(url, "http://") || str_starts_with(url, "https://"))) continue;
                SubTrack *s = &t[count++];
                s->url = xstrdup(url);
                s->id = xstrdup(json_str(c, "id"));
                s->lang = xstrdup(json_str(c, "lang") ? json_str(c, "lang") : "und");
                s->addon = xstrdup(addon);
            }
        }
    }
    json_free(root);
    return count;
}

void subs_free_list(SubTrack *t, int n) {
    for (int i = 0; i < n; i++) { free(t[i].id); free(t[i].url); free(t[i].lang); free(t[i].addon); }
    free(t);
}

/* ---------------------------------------------------------------- text helpers */

static int valid_utf8(const unsigned char *s, size_t n) {
    size_t i = 0;
    while (i < n) {
        unsigned c = s[i];
        int k = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (k < 0) return 0;
        for (int j = 1; j <= k; j++) if (i + j >= n || (s[i + j] & 0xC0) != 0x80) return 0;
        i += (size_t)k + 1;
    }
    return 1;
}

/* CP1252 -> UTF-8 (the common encoding of non-UTF-8 SRT files) */
static char *cp1252_to_utf8(const unsigned char *s, size_t n) {
    static const uint16_t HI[32] = { 0x20AC, 0, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017D, 0,
                                     0, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0, 0x017E, 0x0178 };
    char *out = malloc(n * 3 + 1), *o = out;
    if (!out) return NULL;
    for (size_t i = 0; i < n; i++) {
        unsigned c = s[i];
        if (c >= 0x80 && c < 0xA0) c = HI[c - 0x80] ? HI[c - 0x80] : '?';
        if (c < 0x80) *o++ = (char)c;
        else if (c < 0x800) { *o++ = (char)(0xC0 | (c >> 6)); *o++ = (char)(0x80 | (c & 0x3F)); }
        else { *o++ = (char)(0xE0 | (c >> 12)); *o++ = (char)(0x80 | ((c >> 6) & 0x3F)); *o++ = (char)(0x80 | (c & 0x3F)); }
    }
    *o = 0;
    return out;
}

/* "01:02:03,456" / "02:03.456" -> ms; returns chars used or 0 */
static int parse_ts(const char *p, uint32_t *ms) {
    int v[4] = { 0, 0, 0, 0 }, nv = 0;
    const char *s = p;
    while (nv < 3) {
        if (!isdigit((unsigned char)*s)) return 0;
        int x = 0;
        while (isdigit((unsigned char)*s)) { x = x * 10 + (*s - '0'); s++; }
        v[nv++] = x;
        if (*s == ':') { s++; continue; }
        if (*s == ',' || *s == '.') {
            s++;
            int f = 0, fd = 0;
            while (isdigit((unsigned char)*s)) { if (fd < 3) { f = f * 10 + (*s - '0'); fd++; } s++; }
            while (fd < 3) { f *= 10; fd++; }
            v[3] = f;
            break;
        }
        return 0;
    }
    uint32_t h = 0, m, sec;
    if (nv == 3) { h = (uint32_t)v[0]; m = (uint32_t)v[1]; sec = (uint32_t)v[2]; }
    else if (nv == 2) { m = (uint32_t)v[0]; sec = (uint32_t)v[1]; }
    else return 0;
    *ms = ((h * 60 + m) * 60 + sec) * 1000 + (uint32_t)v[3];
    return (int)(s - p);
}

/* drop <i>, </font ...>, {\an8} and similar markup; trim each line */
static char *clean_text(const char *s, size_t n) {
    char *out = malloc(n + 1), *o = out;
    if (!out) return NULL;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '<') { const char *e = memchr(s + i, '>', n - i); if (e) { i = (size_t)(e - s); continue; } }
        if (s[i] == '{' && i + 1 < n && s[i + 1] == '\\') { const char *e = memchr(s + i, '}', n - i); if (e) { i = (size_t)(e - s); continue; } }
        if (s[i] == '\r') continue;
        *o++ = s[i];
    }
    *o = 0;
    /* collapse blank lines / trailing spaces */
    char *r = out, *w = out;
    int line_start = 1;
    while (*r) {
        if (line_start) while (*r == ' ' || *r == '\t') r++;
        if (*r == '\n') {
            while (w > out && (w[-1] == ' ' || w[-1] == '\t')) w--;
            if (w > out && w[-1] != '\n') *w++ = '\n';
            r++;
            line_start = 1;
            continue;
        }
        if (!*r) break;
        line_start = 0;
        *w++ = *r++;
    }
    while (w > out && (w[-1] == '\n' || w[-1] == ' ')) w--;
    *w = 0;
    return out;
}

static int cue_cmp(const void *a, const void *b) {
    const SubCue *x = a, *y = b;
    return x->start_ms < y->start_ms ? -1 : x->start_ms > y->start_ms;
}

int subs_parse_cues(const char *text, size_t len, SubCue **out) {
    *out = NULL;
    if (!text || !len) return 0;
    const unsigned char *u = (const unsigned char *)text;
    if (len >= 3 && u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF) { text += 3; len -= 3; u += 3; }
    char *conv = NULL;
    if (!valid_utf8(u, len)) { conv = cp1252_to_utf8(u, len); if (!conv) return 0; text = conv; len = strlen(conv); }

    int cap = 256, n = 0;
    SubCue *cues = malloc(sizeof(SubCue) * (size_t)cap);
    if (!cues) { free(conv); return 0; }
    const char *p = text, *end = text + len;
    while (p < end) {
        /* find the next timing line: "<ts> --> <ts>" */
        const char *eol = memchr(p, '\n', (size_t)(end - p));
        const char *le = eol ? eol : end;
        const char *arrow = NULL;
        for (const char *q = p; q + 3 <= le; q++) if (q[0] == '-' && q[1] == '-' && q[2] == '>') { arrow = q; break; }
        if (!arrow) { p = eol ? eol + 1 : end; continue; }
        const char *a = p;
        while (a < arrow && (*a == ' ' || *a == '\t')) a++;
        uint32_t t0, t1;
        const char *b = arrow + 3;
        while (b < le && (*b == ' ' || *b == '\t')) b++;
        if (!parse_ts(a, &t0) || !parse_ts(b, &t1)) { p = eol ? eol + 1 : end; continue; }
        /* text runs until a blank line */
        const char *ts = eol ? eol + 1 : end, *te = ts;
        while (te < end) {
            const char *nl = memchr(te, '\n', (size_t)(end - te));
            const char *line_end = nl ? nl : end;
            const char *k = te;
            while (k < line_end && (*k == ' ' || *k == '\r' || *k == '\t')) k++;
            if (k == line_end) break;   /* blank */
            te = nl ? nl + 1 : end;
        }
        char *body = clean_text(ts, (size_t)(te - ts));
        if (body && *body && t1 > t0) {
            if (n == cap) {
                SubCue *g = realloc(cues, sizeof(SubCue) * (size_t)(cap *= 2));
                if (!g) { free(body); break; }
                cues = g;
            }
            cues[n].start_ms = t0;
            cues[n].end_ms = t1;
            cues[n].text = body;
            n++;
        } else free(body);
        p = te;
    }
    free(conv);
    if (!n) { free(cues); return 0; }
    qsort(cues, (size_t)n, sizeof(SubCue), cue_cmp);
    *out = cues;
    return n;
}

void subs_free_cues(SubCue *c, int n) {
    for (int i = 0; i < n; i++) free(c[i].text);
    free(c);
}

const SubCue *subs_at(const SubCue *c, int n, uint64_t ms) {
    int lo = 0, hi = n - 1, best = -1;
    while (lo <= hi) {   /* last cue starting at or before ms */
        int mid = (lo + hi) / 2;
        if (c[mid].start_ms <= ms) { best = mid; lo = mid + 1; } else hi = mid - 1;
    }
    /* overlapping cues: walk back a little for one still showing */
    for (int i = best; i >= 0 && i > best - 4; i--)
        if (ms < c[i].end_ms) return &c[i];
    return NULL;
}

const char *subs_lang_name(const char *code) {
    static const char *const M[][2] = {
        { "eng", "English" }, { "en", "English" }, { "spa", "Spanish" }, { "es", "Spanish" }, { "spn", "Spanish (LatAm)" }, { "ea", "Spanish (LatAm)" },
        { "fre", "French" }, { "fra", "French" }, { "fr", "French" }, { "ger", "German" }, { "deu", "German" }, { "de", "German" },
        { "ita", "Italian" }, { "it", "Italian" }, { "por", "Portuguese" }, { "pt", "Portuguese" }, { "pob", "Portuguese (BR)" }, { "pt-br", "Portuguese (BR)" },
        { "jpn", "Japanese" }, { "ja", "Japanese" }, { "kor", "Korean" }, { "ko", "Korean" }, { "chi", "Chinese" }, { "zho", "Chinese" }, { "zh", "Chinese" },
        { "rus", "Russian" }, { "ru", "Russian" }, { "hin", "Hindi" }, { "ara", "Arabic" }, { "ar", "Arabic" }, { "tur", "Turkish" }, { "tr", "Turkish" },
        { "pol", "Polish" }, { "pl", "Polish" }, { "dut", "Dutch" }, { "nld", "Dutch" }, { "nl", "Dutch" }, { "swe", "Swedish" }, { "sv", "Swedish" },
        { "nor", "Norwegian" }, { "dan", "Danish" }, { "fin", "Finnish" }, { "gre", "Greek" }, { "ell", "Greek" }, { "heb", "Hebrew" },
        { "hun", "Hungarian" }, { "cze", "Czech" }, { "ces", "Czech" }, { "rum", "Romanian" }, { "ron", "Romanian" }, { "bul", "Bulgarian" },
        { "hrv", "Croatian" }, { "srp", "Serbian" }, { "ukr", "Ukrainian" }, { "zul", "Zulu" }, { "afr", "Afrikaans" }, { "tha", "Thai" },
        { "vie", "Vietnamese" }, { "ind", "Indonesian" }, { "may", "Malay" }, { "msa", "Malay" }, { "per", "Persian" }, { "fas", "Persian" },
    };
    if (!code) return NULL;
    for (size_t i = 0; i < sizeof(M) / sizeof(M[0]); i++) if (!strcasecmp(code, M[i][0])) return M[i][1];
    return NULL;
}

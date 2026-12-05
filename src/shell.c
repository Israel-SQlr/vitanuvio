/* App shell: screen stack, toasts, shared top bar, text input. */
#include "vn.h"

#include <SDL.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ screen stack */

#define MAX_STACK 12
static VnScreen *g_stack[MAX_STACK];
static int g_n = 0, g_pops = 0;
static VnScreen *g_replace;
static int g_exit;

static void close_screen(VnScreen *s) {
    s->closed = 1;
    if (s->refs <= 0) {
        if (s->destroy) s->destroy(s);
        free(s);
    }
}

void vn_push(VnScreen *s) {
    if (!s) return;
    if (g_n >= MAX_STACK) { close_screen(s); return; }
    g_stack[g_n++] = s;
    as_input_consume();   /* the press that opened it must not act on the new screen */
}

void vn_pop(void) { g_pops++; }

void vn_replace(int npop, VnScreen *s) {
    if (!s) return;
    if (g_replace) vn_push(g_replace);
    g_pops += npop;
    g_replace = s;
}

VnScreen *vn_top(void) { return g_n ? g_stack[g_n - 1] : NULL; }

void vn_end_frame(void) {
    int popped = 0;
    while (g_pops > 0 && g_n > 1) {
        close_screen(g_stack[--g_n]);
        g_pops--;
        popped = 1;
    }
    g_pops = 0;
    if (g_replace) {
        VnScreen *r = g_replace;
        g_replace = NULL;
        vn_push(r);
        return;
    }
    if (popped && g_n > 0 && g_stack[g_n - 1]->resume) g_stack[g_n - 1]->resume(g_stack[g_n - 1]);
}

void vn_screen_retain(VnScreen *s) { s->refs++; }

int vn_screen_release(VnScreen *s) {
    s->refs--;
    if (s->closed) {
        if (s->refs <= 0) {
            if (s->destroy) s->destroy(s);
            free(s);
        }
        return 0;
    }
    return 1;
}

void vn_toast(const char *msg) { as_toast_show(AS_TOAST_INFO, msg); }
void vn_toast_ok(const char *msg) { as_toast_show(AS_TOAST_SUCCESS, msg); }
void vn_toast_err(const char *msg) { as_toast_show(AS_TOAST_ERROR, msg); }
void vn_request_exit(void) { g_exit = 1; }
int vn_should_exit(void) { return g_exit; }

/* "○  Title · meta" on the left of the top bar, status on the right. The back
 * glyph is tappable (it presses Back). */
void vn_back_title(AsRect bar, const char *title, const char *meta) {
    float cx = bar.x + AS_GLYPH / 2, cy = as_cy(bar);
    as_glyph(AS_BACK, cx, cy, AS_GLYPH);
    if (as_touch_item(as_id("vn.back"), as_rect(bar.x - 8, bar.y, 220, bar.h), 0) == AS_G_TAP) as_input_inject(AS_BACK);
    float x = bar.x + AS_GLYPH + AS_U(2);
    float tw = as_txt_fit(AS_T_HEADING, title ? title : "", x, cy - as_txt_h(AS_T_HEADING) / 2, 520, TH->text, AS_AL_LEFT);
    if (meta && *meta) {
        float mx = x + tw + AS_U(2);
        as_txt_fit(AS_T_META, meta, mx, cy - as_txt_h(AS_T_META) / 2, as_right(bar) - mx - 140, TH->text2, AS_AL_LEFT);
    }
    vn_status(as_right(bar), cy);
}

/* Clock, battery percentage and battery icon, right-aligned at (right, cy). */
void vn_status(float right, float cy) {
    bool chg = false;
    int pct = as_battery_percent(&chg);
    float x = right - 27;   /* 24 px battery + its nub */
    as_battery(x, cy, pct, chg);
    if (pct >= 0) {
        char p[8];
        snprintf(p, sizeof p, "%d%%", pct);
        x -= AS_HALF;
        AsColor c = chg ? TH->success : pct <= 15 ? TH->danger : TH->text2;
        x -= as_txt_w(AS_T_META, p);
        as_txt(AS_T_META, p, x, cy - as_txt_h(AS_T_META) / 2, c, AS_AL_LEFT);
    }
    char clock[16];
    int h, m;
    as_local_time(&h, &m);
    if (as_clock_24h()) snprintf(clock, sizeof clock, "%02d:%02d", h, m);
    else snprintf(clock, sizeof clock, "%d:%02d", h % 12 ? h % 12 : 12, m);
    as_txt(AS_T_LABEL, clock, x - AS_U(2), cy - as_txt_h(AS_T_LABEL) / 2, TH->text2, AS_AL_RIGHT);
}

/* ------------------------------------------------------------------ text input */

static struct {
    int active, shown;
    TextCb cb;
    void *ud;
    char buf[1024];
    int got;            /* any text arrived */
    int done;           /* desktop: Enter pressed */
    int cancel;         /* desktop: Escape */
    char title[128];
    int password;
} T;

static void utf8_pop(char *s) {
    size_t n = strlen(s);
    if (!n) return;
    n--;
    while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    s[n] = '\0';
}

static int SDLCALL text_watch(void *ud, SDL_Event *e) {
    (void)ud;
    if (!T.active) return 0;
    if (e->type == SDL_TEXTINPUT) {
        size_t l = strlen(T.buf), add = strlen(e->text.text);
        if (l + add < sizeof(T.buf)) memcpy(T.buf + l, e->text.text, add + 1);
        T.got = 1;
    } else if (e->type == SDL_KEYDOWN) {
        SDL_Keycode k = e->key.keysym.sym;
        if (k == SDLK_BACKSPACE) utf8_pop(T.buf);
#ifndef __vita__
        else if (k == SDLK_RETURN || k == SDLK_KP_ENTER) T.done = 1;
        else if (k == SDLK_ESCAPE) T.cancel = 1;
#endif
    }
    return 0;
}

void vn_text_init(void) {
    SDL_AddEventWatch(text_watch, NULL);
}

int vn_text_active(void) { return T.active; }

static void finish(const char *text) {
    TextCb cb = T.cb;
    void *ud = T.ud;
    SDL_StopTextInput();
    T.active = 0;
    T.cb = NULL;
    if (cb) cb(text, ud);
    memset(T.buf, 0, sizeof(T.buf));   /* don't keep typed passwords around */
}

void vn_text_open(const char *title, const char *initial, int password, TextCb cb, void *ud) {
    if (T.active) return;
    memset(&T, 0, sizeof(T));
    T.active = 1;
    T.cb = cb;
    T.ud = ud;
    T.password = password;
    snprintf(T.title, sizeof(T.title), "%s", title ? title : "");
#ifdef __vita__
    (void)initial;   /* SDL's Vita keyboard always opens empty */
#else
    snprintf(T.buf, sizeof(T.buf), "%s", initial ? initial : "");
#endif
#ifndef __vita__
    /* desktop screenshots: VN_TEXT answers the keyboard immediately */
    const char *auto_text = getenv("VN_TEXT");
    if (auto_text) { snprintf(T.buf, sizeof(T.buf), "%s", auto_text); T.done = 1; return; }
#endif
    SDL_StartTextInput();
}

void vn_text_pump(void) {
    if (!T.active) return;
#ifdef __vita__
    SDL_Window *w = SDL_RenderGetWindow(as_gfx_renderer());
    int shown = w ? SDL_IsScreenKeyboardShown(w) : 0;
    if (shown) T.shown = 1;
    if (T.shown && !shown) { finish(T.got ? T.buf : NULL); return; }
    if (!T.shown && !SDL_IsTextInputActive()) { finish(NULL); return; }
    as_input_consume();   /* the system keyboard owns the controls */
#else
    if (T.done) { char tmp[1024]; snprintf(tmp, sizeof(tmp), "%s", T.buf); finish(tmp); return; }
    if (T.cancel) { finish(NULL); return; }
    /* desktop: a simple typing card over the screen */
    as_scrim(0.7f);
    AsRect card = as_center(as_screen(), 600, 168);
    as_card(card);
    as_txt(AS_T_HEADING, T.title, card.x + 24, card.y + 20, TH->text, AS_AL_LEFT);
    AsRect field = as_rect(card.x + 24, card.y + 64, card.w - 48, 48);
    as_surface(field, AS_R_MD, AS_SUNKEN, 0);
    char shown_txt[1100];
    if (T.password) { size_t n = strlen(T.buf); memset(shown_txt, '*', n < 64 ? n : 64); shown_txt[n < 64 ? n : 64] = 0; }
    else snprintf(shown_txt, sizeof(shown_txt), "%s", T.buf);
    as_txt_mid(AS_T_BODY, shown_txt[0] ? shown_txt : " ", as_inset_xy(field, 16, 0), TH->text, AS_AL_LEFT);
    as_txt(AS_T_META, "Type, then Enter to confirm or Esc to cancel", card.x + 24, card.y + 124, TH->text3, AS_AL_LEFT);
    as_input_consume();
#endif
}

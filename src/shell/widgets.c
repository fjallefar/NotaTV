/* NotaTV shell - dialogs: on-screen keyboard, confirm, choice list, power menu */
#include "tv.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void overlay_dim(float a) { fill_rect(0, 0, UI_W, UI_H, RGBA(0, 0, 0, (uint8_t)(170 * a))); }

/* ================= On-screen keyboard =================
   Like Apple TV: no window - a band at the top of the screen with the title, the text field and ONE row of
   characters you move along with left/right. Holding left/right speeds up the longer it is held (by time, not by
   the number of repeats, so CEC remotes and USB keyboards move equally fast). Below the row: the character sets
   (abc / ABC / 123), Space, Delete, Clear and Done. */
typedef struct {
    char title[128];
    char text[1024];
    bool password, show_pw;
    bool typed; /* typed with a physical keyboard: Enter = Done */
    bool nav;   /* the on-screen keys were moved over with the arrows since then: Enter presses the key in focus */
    int set;    /* KB_SET_* */
    int row;    /* 0 = the characters, 1 = the buttons */
    int col[2]; /* focus in each row (remembered when going up/down, like Apple TV) */
    /* holding left/right */
    int hold_dir;
    double hold_t0, last_move; /* last_move: the last left/right (some TVs send a held key as new presses) */
    int hold_moved, hold_base;
    char fkey[96]; /* stable addresses for focus_amt: [0..79] characters, [80..] buttons */
    bool grid;       /* the grid keyboard (cfg kb_style=grid) */
    bool shift;      /* grid: capitals */
    int grow, gcol;  /* grid: focus */
    KbDone cb;
    void *ud;
    int id; /* keyboard_info (the phone page) */
} Kb;

enum { KB_SET_LO, KB_SET_HI, KB_SET_SYM, KB_SETS };
/* the Danish row has æøå; - _ . @ are on the letter rows too, so an e-mail address can be typed without switching */
static const char *kb_set_da[KB_SETS] = {"abcdefghijklmnopqrstuvwxyzæøå-_.@", "ABCDEFGHIJKLMNOPQRSTUVWXYZÆØÅ-_.@",
                                         "1234567890.@-_/:?&=#%+~!,;'\"()[]{}<>*$|\\^`"};
static const char *kb_set_en[KB_SETS] = {"abcdefghijklmnopqrstuvwxyz-_.@", "ABCDEFGHIJKLMNOPQRSTUVWXYZ-_.@",
                                         "1234567890.@-_/:?&=#%+~!,;'\"()[]{}<>*$|\\^`"};
enum { KB_B_LO, KB_B_HI, KB_B_SYM, KB_B_SPACE, KB_B_DEL, KB_B_CLEAR, KB_B_DONE, KB_BUTTONS };
#define KB_CELL 50.0f
#define KB_M 120.0f /* side margin */
/* speed while holding: starts at KB_V0 characters/s, grows by KB_ACC per second up to KB_VMAX
   (a to å: about 1 s) */
#define KB_V0 10.0
#define KB_ACC 30.0
#define KB_VMAX 45.0
#define KB_HOLD_DELAY 0.6 /* s of holding before it speeds up */
static Screen *kb_screen;
static int kb_serial; /* a new id for each keyboard (the phone page clears its field) */

static int utf8_len(const char *s) {
    int n = 0;
    while (*s) { if ((*s & 0xC0) != 0x80) n++; s++; }
    return n;
}

static const char *utf8_at(const char *s, int idx, int *bytes) {
    int i = 0;
    while (*s) {
        int l = 1;
        unsigned char c = (unsigned char)*s;
        if (c >= 0xF0) l = 4; else if (c >= 0xE0) l = 3; else if (c >= 0xC0) l = 2;
        if (i == idx) { *bytes = l; return s; }
        s += l;
        i++;
    }
    *bytes = 0;
    return NULL;
}

static const char *kb_chars(const Kb *k) { return (kb_layout_da() ? kb_set_da : kb_set_en)[k->set]; }
static int kb_row_len(const Kb *k, int r) { return r == 0 ? utf8_len(kb_chars(k)) : KB_BUTTONS; }

static void kb_append(Kb *k, const char *s) {
    size_t a = strlen(k->text), b = strlen(s);
    if (a + b < sizeof k->text - 1) memcpy(k->text + a, s, b + 1);
}

static void kb_backspace(Kb *k) {
    size_t n = strlen(k->text);
    while (n > 0) {
        n--;
        if (((unsigned char)k->text[n] & 0xC0) != 0x80) break;
    }
    k->text[n] = 0;
}

static void kb_set(Kb *k, int set) {
    if (set == k->set) return;
    int old = kb_row_len(k, 0);
    k->set = set;
    int n = kb_row_len(k, 0);
    /* the same place in the row: a in abc -> A in ABC; from or to 123 the relative position */
    if (old != n) k->col[0] = k->col[0] * n / (old ? old : 1);
    if (k->col[0] >= n) k->col[0] = n - 1;
}

static void kb_finish(Screen *s, bool ok) {
    Kb *k = s->st;
    KbDone cb = k->cb;
    void *ud = k->ud;
    char *txt = ok ? str_dup(k->text) : NULL;
    kb_screen = NULL;
    app_pop();
    if (cb) cb(ud, txt);
    free(txt);
}

static void kb_destroy(Screen *s) {
    if (kb_screen == s) kb_screen = NULL;
    free(s->st);
    free(s);
}

static const char *kb_button_label(const Kb *k, int i) {
    (void)k;
    switch (i) {
    case KB_B_LO: return "abc";
    case KB_B_HI: return "ABC";
    case KB_B_SYM: return "123#";
    case KB_B_SPACE: return T("Space");
    case KB_B_DEL: return T("Delete");
    case KB_B_CLEAR: return T("Clear");
    default: return T("Done");
    }
}

static void kb_draw(Screen *s) {
    Kb *k = s->st;
    float a = s->anim;
    /* the screen below stays visible, dimmed; the band at the top is dark so the text stands out */
    overlay_dim(a);
    fill_rect(0, 0, UI_W, 520, bg_fade(.98f * a));
    fill_vgrad(0, 520, UI_W, 200, bg_fade(.98f * a), bg_fade(0));
    float fw = UI_W - 2 * KB_M;
    text_draw(F_BOLD, 40, KB_M, 64, C_TEXT, AL_LEFT, k->title);

    /* text field */
    float fy = 132, fh = 84;
    fill_rrect(KB_M, fy, fw, fh, 18, RGBA(255, 255, 255, 22));
    char shown[1100];
    if (k->password && !k->show_pw) {
        int n = utf8_len(k->text), i;
        for (i = 0; i < n && i < 200; i++) memcpy(shown + i * 3, "•", 3);
        shown[i * 3] = 0;
    } else snprintf(shown, sizeof shown, "%s", k->text);
    float tw = text_width(F_REG, 34, shown), maxw = fw - 60;
    clip_push(KB_M + 24, fy, maxw + 12, fh);
    float tx = KB_M + 28 + (tw > maxw ? maxw - tw : 0);
    text_draw(F_REG, 34, tx, fy + 21, C_TEXT, AL_LEFT, shown);
    if (((int)(app_time() * 2)) % 2 == 0) fill_rect(tx + tw + 3, fy + 18, 3, 48, C_ACCENT);
    clip_pop();
    if (!k->text[0]) text_draw(F_REG, 28, KB_M + 36, fy + 25, C_TEXT3, AL_LEFT, T("Use the remote, a keyboard or your phone"));

    /* the character row: centered when it fits, otherwise it glides so the focused character stays in view */
    const char *chars = kb_chars(k);
    int n = utf8_len(chars);
    float rw = n * KB_CELL, ry = 262, rh = 76;
    float off;
    if (rw <= fw) off = (fw - rw) / 2;
    else {
        float want = fw / 2 - (k->col[0] + 0.5f) * KB_CELL;
        if (want > 0) want = 0;
        if (want < fw - rw) want = fw - rw;
        off = slide_to(&k->fkey[95], want);
    }
    clip_push(KB_M - 10, ry - 20, fw + 20, rh + 40);
    /* one highlight that glides along the row (several fading ones look messy when the row moves fast) */
    float hx = 0, hw = KB_CELL + 10;
    if (k->row == 0) {
        hx = slide_to(&k->fkey[94], k->col[0] * KB_CELL) + KB_M + off - 5;
        draw_glow(hx, ry, hw, rh, 16, 18, C_FOCUS, 0.35f * a);
        fill_rrect(hx, ry, hw, rh, 16, color_alpha(C_FOCUS, a));
    }
    const char *p = chars;
    for (int c = 0; c < n; c++) {
        int bl;
        utf8_at(p, 0, &bl);
        char buf[8] = {0};
        memcpy(buf, p, bl);
        p += bl;
        float x = KB_M + off + c * KB_CELL;
        if (x + KB_CELL < KB_M - 10 || x > KB_M + fw + 10) continue;
        float cx = x + KB_CELL / 2;
        bool under = k->row == 0 && cx > hx && cx < hx + hw;
        bool on = k->row == 0 && k->col[0] == c;
        text_draw(F_SEMI, on ? 42 : 36, cx, ry + (on ? 13 : 16), under ? C_INK : C_TEXT2, AL_CENTER, buf);
    }
    clip_pop();
    /* fades at the edges show there is more to the side */
    if (rw > fw) {
        if (off < -1) fill_hgrad(KB_M - 10, ry - 4, 60, rh + 8, bg_fade(.92f), bg_fade(0));
        if (off > fw - rw + 1) fill_hgrad(KB_M + fw - 50, ry - 4, 60, rh + 8, bg_fade(0), bg_fade(.92f));
    }

    /* the buttons: the character sets, then Space, Delete, Clear, Done */
    float bw[KB_BUTTONS], total = 0, gap = 14, by = 372, bh = 62;
    for (int i = 0; i < KB_BUTTONS; i++) {
        bw[i] = text_width(F_SEMI, 28, kb_button_label(k, i)) + 60;
        if (bw[i] < 110) bw[i] = 110;
        if (i == KB_B_SPACE && bw[i] < 260) bw[i] = 260;
        total += bw[i] + (i ? gap : 0);
    }
    total += gap * 2; /* extra space between the sets and the rest */
    float bx = UI_W / 2 - total / 2;
    for (int i = 0; i < KB_BUTTONS; i++) {
        if (i == KB_B_SPACE) bx += gap * 2;
        bool on = k->row == 1 && k->col[1] == i && !keybar_focused();
        float f = focus_amt(&k->fkey[80 + i], on);
        bool cur = i <= KB_B_SYM && k->set == i;
        Color bg = i == KB_B_DONE ? C_SURFACE2 : cur ? RGBA(255, 255, 255, 70) : RGBA(255, 255, 255, 26);
        float grow = 6 * f;
        fill_rrect(bx - grow / 2, by - grow / 2, bw[i] + grow, bh + grow, bh / 2, bg);
        if (f > 0.01f) {
            draw_glow(bx - grow / 2, by - grow / 2, bw[i] + grow, bh + grow, bh / 2, 16, C_FOCUS, 0.35f * f * a);
            fill_rrect(bx - grow / 2, by - grow / 2, bw[i] + grow, bh + grow, bh / 2, color_alpha(C_FOCUS, f * a));
        }
        text_draw(F_SEMI, 28, bx + bw[i] / 2, by + 14, f > 0.5f ? C_INK : C_TEXT, AL_CENTER, kb_button_label(k, i));
        bx += bw[i] + gap;
    }

    if (k->password) draw_keybar(KB_M, 470, NULL, NULL, k->show_pw ? T("Hide password") : T("Show password"), NULL, NULL);
    const char *ip = app_ip();
    if (ip[0]) {
        char hint[160];
        snprintf(hint, sizeof hint, T("Type from your phone: http://%s"), ip);
        text_draw(F_REG, 24, UI_W - KB_M, 480, C_TEXT3, AL_RIGHT, hint);
    }
}

/* left/right in the character row. A press moves one (and wraps around); a held key moves faster the longer it is
   held and stops at the ends */
static void kb_move(Kb *k, int dir, bool repeat) {
    int n = kb_row_len(k, k->row), *c = &k->col[k->row];
    double now = app_time();
    /* remotes send a held key in different ways: as repeats (USB/Bluetooth, and CEC with key releases via the
       software repeat in input.c) or as new presses without "repeat" (some TVs over CEC, e.g. LG: every ~0.25 s).
       The same arrow again within HOLD_GAP therefore also counts as held, so every TV gets the same speed */
    if (!repeat && dir == k->hold_dir && now - k->last_move < HOLD_GAP) repeat = true;
    k->last_move = now;
    if (!repeat || dir != k->hold_dir) {
        k->hold_dir = dir;
        k->hold_t0 = -1;
        k->hold_moved = 0;
        k->hold_base = -1;
        *c = (*c + dir + n) % n;
        return;
    }
    int steps = 1;
    if (k->row == 0) {
        if (k->hold_t0 < 0) { k->hold_t0 = now; k->hold_moved = 0; } /* the first repeat: the hold starts here */
        /* the first KB_HOLD_DELAY: one character per press (quick single presses never jump), then faster and faster */
        double t = now - k->hold_t0 - KB_HOLD_DELAY;
        if (t < 0) {
            k->hold_moved++;
        } else {
            double tmax = (KB_VMAX - KB_V0) / KB_ACC, dist;
            if (t < tmax) dist = KB_V0 * t + 0.5 * KB_ACC * t * t;
            else dist = KB_V0 * tmax + 0.5 * KB_ACC * tmax * tmax + KB_VMAX * (t - tmax);
            if (k->hold_base < 0) k->hold_base = k->hold_moved;
            int target = k->hold_base + 1 + (int)dist;
            steps = target - k->hold_moved;
            if (steps <= 0) return;
            k->hold_moved = target;
        }
    }
    *c += dir * steps;
    if (*c < 0) *c = 0;
    if (*c > n - 1) *c = n - 1;
}

static bool kb_input(Screen *s, const InputEvent *ev) {
    Kb *k = s->st;
    switch (ev->a) { /* the arrows move over the on-screen keys: from then on Enter presses the key in focus */
    case A_UP: case A_DOWN: case A_LEFT: case A_RIGHT:
        k->nav = true;
        break;
    default: break;
    }
    if (ev->a != A_LEFT && ev->a != A_RIGHT) k->hold_dir = 0;
    switch (ev->a) {
    case A_UP:
        if (k->row > 0) k->row--;
        break;
    case A_DOWN:
        if (k->row == 0) k->row = 1;
        else return false; /* bottom row: the key bar (Show password) */
        break;
    case A_LEFT: kb_move(k, -1, ev->repeat); break;
    case A_RIGHT: kb_move(k, 1, ev->repeat); break;
    case A_OK:
        /* "repeat" also covers two quick OK presses (CEC sends no key release, see HOLD_GAP), so it must never drop a
           letter: letters, space and backspace repeat like a real keyboard. The other buttons ignore it. */
        if (ev->repeat && k->row == 1 && k->col[1] != KB_B_SPACE && k->col[1] != KB_B_DEL) return true;
        /* Enter after typing on a physical keyboard = Done - but not when the arrows chose an on-screen key since
           (e.g. @ picked with the arrows and Enter: that key is pressed) */
        if (ev->ch == '\n' && k->typed && !k->nav) { kb_finish(s, true); return true; }
        if (k->row == 0) {
            int bl;
            const char *ch = utf8_at(kb_chars(k), k->col[0], &bl);
            char buf[8] = {0};
            if (ch) memcpy(buf, ch, bl);
            kb_append(k, buf);
        } else {
            switch (k->col[1]) {
            case KB_B_LO: case KB_B_HI: case KB_B_SYM: kb_set(k, k->col[1]); break;
            case KB_B_SPACE: kb_append(k, " "); break;
            case KB_B_DEL: kb_backspace(k); break;
            case KB_B_CLEAR: k->text[0] = 0; break;
            case KB_B_DONE: kb_finish(s, true); return true;
            }
        }
        break;
    case A_BACKSPACE: kb_backspace(k); break;
    case A_YELLOW: k->show_pw = !k->show_pw; break;
    case A_CHAR: case A_DIGIT: {
        k->typed = true; /* also the number keys of a keyboard: Enter after them is Done */
        k->nav = false;
        char buf[8] = {0};
        uint32_t c = ev->ch;
        if (c < 0x80) buf[0] = (char)c;
        else if (c < 0x800) { buf[0] = 0xC0 | (c >> 6); buf[1] = 0x80 | (c & 0x3F); }
        else if (c < 0x10000) { buf[0] = 0xE0 | (c >> 12); buf[1] = 0x80 | ((c >> 6) & 0x3F); buf[2] = 0x80 | (c & 0x3F); }
        else if (c < 0x110000) { buf[0] = 0xF0 | (c >> 18); buf[1] = 0x80 | ((c >> 12) & 0x3F); buf[2] = 0x80 | ((c >> 6) & 0x3F); buf[3] = 0x80 | (c & 0x3F); }
        kb_append(k, buf);
        break;
    }
    case A_PLAYPAUSE: kb_finish(s, true); return true;
    case A_BACK: kb_finish(s, false); return true;
    case A_HOME: kb_finish(s, false); return false;
    default: return false;
    }
    return true;
}

/* ---- the grid keyboard (Settings → Language and subtitles → On-screen keyboard: Grid): every key at once in a
   window, as before 1.0.33 ---- */
/* the Danish keyboard has æøå; the English one has ' and ( ) in those places */
static const char *kb_rows_lo_da[] = {"1234567890", "qwertyuiopå", "asdfghjklæø", "zxcvbnm-_.@", ":/?&=#%+~!,"};
static const char *kb_rows_hi_da[] = {"1234567890", "QWERTYUIOPÅ", "ASDFGHJKLÆØ", "ZXCVBNM-_.@", ":/?&=#%+~!,"};
static const char *kb_rows_lo_en[] = {"1234567890", "qwertyuiop'", "asdfghjkl()", "zxcvbnm-_.@", ":/?&=#%+~!,"};
static const char *kb_rows_hi_en[] = {"1234567890", "QWERTYUIOP\"", "ASDFGHJKL[]", "ZXCVBNM-_.@", ":/?&=#%+~!,"};
#define kb_rows_lo (kb_layout_da() ? kb_rows_lo_da : kb_rows_lo_en)
#define kb_rows_hi (kb_layout_da() ? kb_rows_hi_da : kb_rows_hi_en)
#define KB_ROWS 5
#define KB_SPECIAL 5 /* last row: shift, space, delete, clear, ok */
static void kbg_draw(Screen *s) {
    Kb *k = s->st;
    overlay_dim(s->anim);
    float pw = 1240, ph = 770, px = UI_W / 2 - pw / 2, py = UI_H / 2 - ph / 2 + 20;
    draw_panel(px, py, pw, ph, 32, 1);
    text_draw(F_BOLD, 34, px + 50, py + 38, C_TEXT, AL_LEFT, k->title);
    /* tekstfelt */
    fill_rrect(px + 50, py + 100, pw - 100, 78, 14, C_INK);
    char shown[1100];
    if (k->password && !k->show_pw) {
        int n = utf8_len(k->text);
        int i;
        for (i = 0; i < n && i < 200; i++) memcpy(shown + i * 3, "•", 3);
        shown[i * 3] = 0;
    } else snprintf(shown, sizeof shown, "%s", k->text);
    float tw = text_width(F_REG, 32, shown);
    float maxw = pw - 140;
    clip_push(px + 70, py + 100, maxw + 10, 78);
    float tx = px + 70 + (tw > maxw ? maxw - tw : 0);
    text_draw(F_REG, 32, tx, py + 120, C_TEXT, AL_LEFT, shown);
    if (((int)(app_time() * 2)) % 2 == 0) fill_rect(tx + tw + 3, py + 118, 3, 42, C_ACCENT);
    clip_pop();
    if (!k->text[0]) text_draw(F_REG, 26, px + 70, py + 124, C_TEXT3, AL_LEFT, T("Use the remote, a keyboard or your phone"));

    const char **rows = k->shift ? kb_rows_hi : kb_rows_lo;
    float key = 84, gap = 10, ky = py + 210;
    for (int r = 0; r < KB_ROWS; r++) {
        int n = utf8_len(rows[r]);
        float rw = n * key + (n - 1) * gap;
        float kx = UI_W / 2 - rw / 2;
        for (int c = 0; c < n; c++) {
            int bl;
            const char *ch = utf8_at(rows[r], c, &bl);
            char buf[8] = {0};
            memcpy(buf, ch, bl);
            bool f = k->grow == r && k->gcol == c;
            float x = kx + c * (key + gap), y = ky + r * (key * 0.78f + gap);
            fill_rrect(x, y, key, key * 0.78f, 12, f ? C_FOCUS : C_SURFACE);
            text_draw(F_SEMI, 30, x + key / 2, y + 14, f ? C_INK : C_TEXT, AL_CENTER, buf);
        }
    }
    static const char *sp[KB_SPECIAL] = {"ABC", N_("Space"), N_("Delete"), N_("Clear"), N_("Done")};
    float sw[KB_SPECIAL] = {170, 380, 170, 140, 190};
    float total = 0;
    for (int i = 0; i < KB_SPECIAL; i++) total += sw[i] + (i ? gap : 0);
    float sx = UI_W / 2 - total / 2, sy = ky + KB_ROWS * (key * 0.78f + gap) + 6;
    for (int i = 0; i < KB_SPECIAL; i++) {
        bool f = k->grow == KB_ROWS && k->gcol == i;
        Color bg = i == 4 ? C_SURFACE2 : C_SURFACE;
        if (i == 0 && k->shift) bg = C_SURFACE2;
        fill_rrect(sx, sy, sw[i], key * 0.78f, 12, f ? C_FOCUS : bg);
        const char *lbl = T(sp[i]);
        if (i == 0) lbl = k->shift ? "abc" : "ABC";
        text_draw(F_SEMI, 26, sx + sw[i] / 2, sy + 17, f ? C_INK : C_TEXT, AL_CENTER, lbl);
        sx += sw[i] + gap;
    }
    if (k->password) draw_keybar(px + 50, py + ph - 56, NULL, NULL, k->show_pw ? T("Hide password") : T("Show password"), NULL, NULL);
    char hint[160];
    const char *ip = app_ip();
    if (ip[0]) {
        snprintf(hint, sizeof hint, T("Type from your phone: http://%s"), ip);
        text_draw(F_REG, 22, px + pw - 50, py + ph - 52, C_TEXT3, AL_RIGHT, hint);
    }
}
static int kbg_row_len(Kb *k, int r) {
    if (r == KB_ROWS) return KB_SPECIAL;
    return utf8_len((k->shift ? kb_rows_hi : kb_rows_lo)[r]);
}
static bool kbg_input(Screen *s, const InputEvent *ev) {
    Kb *k = s->st;
    switch (ev->a) { /* the arrows move over the on-screen keys: from then on Enter presses the key in focus */
    case A_UP: case A_DOWN: case A_LEFT: case A_RIGHT:
        k->nav = true;
        break;
    default: break;
    }
    switch (ev->a) {
    case A_UP:
        if (k->grow > 0) {
            int old = kbg_row_len(k, k->grow);
            k->grow--;
            k->gcol = k->gcol * kbg_row_len(k, k->grow) / (old ? old : 1);
        }
        break;
    case A_DOWN:
        if (k->grow < KB_ROWS) {
            int old = kbg_row_len(k, k->grow);
            k->grow++;
            k->gcol = k->gcol * kbg_row_len(k, k->grow) / (old ? old : 1);
        } else return false; /* bottom row: the key bar (Show password) */
        break;
    case A_LEFT: k->gcol = (k->gcol + kbg_row_len(k, k->grow) - 1) % kbg_row_len(k, k->grow); break;
    case A_RIGHT: k->gcol = (k->gcol + 1) % kbg_row_len(k, k->grow); break;
    case A_OK:
        /* "repeat" also covers two quick OK presses (CEC sends no key release, see HOLD_GAP), so it must never drop a
           letter: letters, space and backspace repeat like a real keyboard. Only Shift, Clear and Done ignore it. */
        if (ev->repeat && k->grow == KB_ROWS && k->gcol != 1 && k->gcol != 2) return true;
        /* Enter after typing on a physical keyboard = Done - but not when the arrows chose an on-screen key since
           (e.g. @ picked with the arrows and Enter: that key is pressed) */
        if (ev->ch == '\n' && k->typed && !k->nav) { kb_finish(s, true); return true; }
        if (k->grow < KB_ROWS) {
            int bl;
            const char *ch = utf8_at((k->shift ? kb_rows_hi : kb_rows_lo)[k->grow], k->gcol, &bl);
            char buf[8] = {0};
            memcpy(buf, ch, bl);
            kb_append(k, buf);
        } else {
            switch (k->gcol) {
            case 0: k->shift = !k->shift; break;
            case 1: kb_append(k, " "); break;
            case 2: kb_backspace(k); break;
            case 3: k->text[0] = 0; break;
            case 4: kb_finish(s, true); return true;
            }
        }
        break;
    case A_BACKSPACE: kb_backspace(k); break;
    case A_YELLOW: k->show_pw = !k->show_pw; break;
    case A_CHAR: case A_DIGIT: {
        k->typed = true; /* also the number keys of a keyboard: Enter after them is Done */
        k->nav = false;
        char buf[8] = {0};
        uint32_t c = ev->ch;
        if (c < 0x80) buf[0] = (char)c;
        else if (c < 0x800) { buf[0] = 0xC0 | (c >> 6); buf[1] = 0x80 | (c & 0x3F); }
        else if (c < 0x10000) { buf[0] = 0xE0 | (c >> 12); buf[1] = 0x80 | ((c >> 6) & 0x3F); buf[2] = 0x80 | (c & 0x3F); }
        else if (c < 0x110000) { buf[0] = 0xF0 | (c >> 18); buf[1] = 0x80 | ((c >> 12) & 0x3F); buf[2] = 0x80 | ((c >> 6) & 0x3F); buf[3] = 0x80 | (c & 0x3F); }
        kb_append(k, buf);
        break;
    }
    case A_PLAYPAUSE: kb_finish(s, true); return true;
    case A_BACK: kb_finish(s, false); return true;
    case A_HOME: kb_finish(s, false); return false;
    default: return false;
    }
    return true;
}

void keyboard_open(const char *title, const char *initial, bool password, KbDone cb, void *ud) {
    Screen *s = xcalloc(1, sizeof *s);
    Kb *k = xcalloc(1, sizeof *k);
    snprintf(k->title, sizeof k->title, "%s", title);
    if (initial) snprintf(k->text, sizeof k->text, "%s", initial);
    k->password = password;
    k->cb = cb;
    k->ud = ud;
    k->col[1] = KB_B_DONE;
    k->grid = !strcmp(cfg_get("kb_style", "row"), "grid");
    k->grow = 1;
    s->name = "keyboard";
    s->st = k;
    s->draw = k->grid ? kbg_draw : kb_draw;
    s->input = k->grid ? kbg_input : kb_input;
    s->destroy = kb_destroy;
    s->overlay = true;
    kb_screen = s;
    k->id = ++kb_serial;
    if (!input_evdev_active()) SDL_StartTextInput(SDL_GetKeyboardFocus());
    app_push(s);
}

void keyboard_inject_ex(const char *text, int mode) {
    if (!kb_screen || app_top() != kb_screen) {
        if (mode != 1) app_toast(T("Open a text field on the TV first"));
        return;
    }
    Kb *k = kb_screen->st;
    snprintf(k->text, sizeof k->text, "%s", text);
    if (mode == 2) kb_finish(kb_screen, true);
    else if (mode == 0) app_toast(T("Text received from phone"));
}
void keyboard_inject(const char *text) { keyboard_inject_ex(text, 0); }

int keyboard_info(char *title, size_t n, bool *password) {
    if (!kb_screen || app_top() != kb_screen) return 0;
    Kb *k = kb_screen->st;
    snprintf(title, n, "%s", k->title);
    *password = k->password;
    return k->id;
}

/* ================= Confirm dialog ================= */
typedef struct {
    char title[128], msg[1500], yes[64], no[64];
    int sel, lines; /* lines: the message, measured at the first draw (0 = not yet) */
    ConfirmDone cb;
    void *ud;
} Confirm;

static void confirm_draw(Screen *s) {
    Confirm *c = s->st;
    overlay_dim(s->anim);
    if (!c->lines) c->lines = 1 + text_draw_wrap(F_REG, 26, 0, -2000, 780, 16, 36, C_TEXT2, c->msg);
    int more = c->lines - 1 > 4 ? c->lines - 1 - 4 : 0; /* a long message: the card grows with it */
    float pw = 900, ph = 380 + more * 36, px = UI_W / 2 - pw / 2, py = UI_H / 2 - ph / 2;
    draw_panel(px, py, pw, ph, 32, 1);
    text_draw_clip(F_BOLD, 36, UI_W / 2, py + 44, pw - 60, C_TEXT, AL_CENTER, c->title);
    text_draw_wrap(F_REG, 26, px + 60, py + 110, pw - 120, 16, 36, C_TEXT2, c->msg);
    const char *lbl[2] = {c->yes, c->no};
    draw_buttons(UI_W / 2, py + ph - 112, lbl, c->no[0] ? 2 : 1, c->sel); /* no = "": one button (a message) */
}

static bool confirm_input(Screen *s, const InputEvent *ev) {
    Confirm *c = s->st;
    if (ev->a == A_LEFT || ev->a == A_RIGHT) { if (c->no[0]) c->sel ^= 1; return true; }
    if (ev->a == A_OK && ev->repeat) return true;
    if (ev->a == A_OK || ev->a == A_BACK || ev->a == A_HOME) { /* Home: no, and then home */
        bool yes = ev->a == A_OK && c->sel == 0;
        ConfirmDone cb = c->cb;
        void *ud = c->ud;
        app_pop();
        if (cb) cb(ud, yes);
        return ev->a != A_HOME;
    }
    return true;
}

void confirm_open(const char *title, const char *msg, const char *yes, const char *no, ConfirmDone cb, void *ud) {
    Screen *s = calloc(1, sizeof *s);
    Confirm *c = xcalloc(1, sizeof *c);
    snprintf(c->title, sizeof c->title, "%s", title);
    snprintf(c->msg, sizeof c->msg, "%s", msg ? msg : "");
    snprintf(c->yes, sizeof c->yes, "%s", yes ? yes : T("Yes"));
    snprintf(c->no, sizeof c->no, "%s", no ? no : T("Cancel"));
    c->sel = c->no[0] ? 1 : 0; /* safe choice by default */
    c->cb = cb;
    c->ud = ud;
    s->name = "confirm";
    s->st = c;
    s->draw = confirm_draw;
    s->input = confirm_input;
    s->overlay = true;
    app_push(s);
}

void confirm_dismiss(ConfirmDone cb) {
    Screen *s = app_top();
    if (s && s->input == confirm_input && ((Confirm *)s->st)->cb == cb) app_pop();
}

/* ================= What's new: a short summary and a few points, then two buttons ================= */
#define NOTES_MAX 8
typedef struct {
    char kicker[64], title[128], summary[300], points[NOTES_MAX][200], yes[64], no[64];
    int n, sel;
    float body_h; /* height of summary + points, measured when drawn (the card follows it) */
    ConfirmDone cb;
    void *ud;
} Notes;

static void notes_draw(Screen *s) {
    Notes *c = s->st;
    overlay_dim(s->anim);
    float pw = 1080, body = c->body_h > 0 ? c->body_h : 120;
    float ph = 60 + 34 + 60 + 30 + body + 40 + 72 + 60, px = UI_W / 2 - pw / 2, py = UI_H / 2 - ph / 2 + 30 * (1 - s->anim);
    draw_panel(px, py, pw, ph, 32, 1);
    float x = px + 70, w = pw - 140, y = py + 60;
    text_draw(F_SEMI, 24, x, y, C_ACCENT, AL_LEFT, c->kicker);
    text_draw_clip(F_BOLD, 44, x, y + 34, w, C_TEXT, AL_LEFT, c->title);
    y += 34 + 60 + 30;
    float y0 = y;
    if (c->summary[0]) y += text_draw_wrap(F_REG, 30, x, y, w, 3, 42, C_TEXT, c->summary) * 42 + 18;
    for (int i = 0; i < c->n; i++) {
        fill_circle(x + 8, y + 19, 5, C_ACCENT);
        y += text_draw_wrap(F_REG, 26, x + 32, y, w - 32, 2, 36, C_TEXT2, c->points[i]) * 36 + 10;
    }
    c->body_h = y - y0;
    const char *lbl[2] = {c->yes, c->no};
    draw_buttons(UI_W / 2, py + ph - 60 - 72, lbl, c->no[0] ? 2 : 1, c->sel);
}

static bool notes_input(Screen *s, const InputEvent *ev) {
    Notes *c = s->st;
    if (buttons_nav(&c->sel, c->no[0] ? 2 : 1, ev)) return true;
    if (ev->a == A_OK && ev->repeat) return true;
    if (ev->a == A_OK || ev->a == A_BACK || ev->a == A_HOME) { /* Home: no, and then home */
        bool yes = ev->a == A_OK && c->sel == 0;
        ConfirmDone cb = c->cb;
        void *ud = c->ud;
        app_pop();
        if (cb) cb(ud, yes);
        return ev->a != A_HOME;
    }
    return true;
}

void notes_open(const char *kicker, const char *title, const char *summary, const char *const *points, int n,
                const char *yes, const char *no, ConfirmDone cb, void *ud) {
    Screen *s = calloc(1, sizeof *s);
    Notes *c = xcalloc(1, sizeof *c);
    snprintf(c->kicker, sizeof c->kicker, "%s", kicker ? kicker : "");
    snprintf(c->title, sizeof c->title, "%s", title ? title : "");
    snprintf(c->summary, sizeof c->summary, "%s", summary ? summary : "");
    for (int i = 0; i < n && c->n < NOTES_MAX; i++)
        if (points[i] && *points[i]) snprintf(c->points[c->n++], sizeof c->points[0], "%s", points[i]);
    snprintf(c->yes, sizeof c->yes, "%s", yes ? yes : "OK");
    snprintf(c->no, sizeof c->no, "%s", no ? no : "");
    c->cb = cb;
    c->ud = ud;
    s->name = "notes";
    s->st = c;
    s->draw = notes_draw;
    s->input = notes_input;
    s->overlay = true;
    app_push(s);
}

/* ================= Next-up: "next episode" countdown (auto-advance) ================= */
typedef struct {
    char *poster, *title, *subtitle;
    double deadline;
    NextUpDone cb;
    void *ud;
} NextUp;

static void nextup_finish(Screen *s, bool play) {
    NextUp *n = s->st;
    NextUpDone cb = n->cb;
    void *ud = n->ud;
    app_close(s); /* frees n */
    if (cb) cb(ud, play);
}

static void nextup_update(Screen *s, float dt) {
    (void)dt;
    NextUp *n = s->st;
    /* only on top: under e.g. the Power menu the countdown waits (it would close the menu instead) */
    if (app_top() == s && app_time() >= n->deadline) nextup_finish(s, true);
}

static void nextup_draw(Screen *s) {
    NextUp *n = s->st;
    double left = n->deadline - app_time();
    int secs = left > 0 ? (int)left + (left > (int)left ? 1 : 0) : 0;
    float w = 760, h = 250, x = UI_W - w - 60, y = UI_H - h - 60;
    y += 40 * (1 - s->anim); /* rises in from below */
    draw_panel(x, y, w, h, 28, 1);
    if (n->poster) img_draw_cover(img_get(n->poster), x + 24, y + 24, 136, 202, 10, 1);
    float tx = x + 190, ty = y + 30;
    text_draw(F_SEMI, 26, tx, ty, C_TEXT2, AL_LEFT, T("Next episode"));
    text_draw_clip(F_BOLD, 38, tx, ty + 44, w - 230, C_TEXT, AL_LEFT, n->title ? n->title : "");
    text_draw_clip(F_REG, 26, tx, ty + 96, w - 230, C_TEXT2, AL_LEFT, n->subtitle ? n->subtitle : "");
    char c[40];
    snprintf(c, sizeof c, T("Starts in %d s"), secs);
    text_draw(F_SEMI, 30, tx, y + h - 44, C_ACCENT, AL_LEFT, c);
    text_draw(F_REG, 24, tx, y + h - 84, C_TEXT3, AL_LEFT, T("OK: play now · Back: cancel"));
}

static bool nextup_input(Screen *s, const InputEvent *ev) {
    if ((ev->a == A_OK || ev->a == A_PLAY || ev->a == A_PLAYPAUSE) && !ev->repeat) { nextup_finish(s, true); return true; }
    if (ev->a == A_BACK) { nextup_finish(s, false); return true; }
    return ev->a != A_HOME; /* swallow other keys while the countdown is up */
}

static void nextup_destroy(Screen *s) {
    NextUp *n = s->st;
    free(n->poster);
    free(n->title);
    free(n->subtitle);
    free(n);
    free(s);
}

void nextup_open(const char *poster, const char *title, const char *subtitle, int seconds, NextUpDone cb, void *ud) {
    Screen *s = xcalloc(1, sizeof *s);
    NextUp *n = xcalloc(1, sizeof *n);
    n->poster = str_dup(poster);
    n->title = str_dup(title);
    n->subtitle = str_dup(subtitle);
    n->deadline = app_time() + (seconds > 0 ? seconds : 10);
    n->cb = cb;
    n->ud = ud;
    s->name = "nextup";
    s->st = n;
    s->update = nextup_update;
    s->draw = nextup_draw;
    s->input = nextup_input;
    s->destroy = nextup_destroy;
    s->overlay = true;
    app_push(s);
}

/* ================= Valgliste ================= */
typedef struct {
    char title[128];
    char **items;
    int n, sel, scroll;
    ChoiceDone cb;
    void *ud;
} Choice;

static void choice_draw(Screen *s) {
    Choice *c = s->st;
    overlay_dim(s->anim);
    int vis = c->n < 9 ? c->n : 9;
    /* "Title\nexplanation": the second line is a short explanation under the title */
    char head[128];
    snprintf(head, sizeof head, "%s", c->title);
    char *sub = strchr(head, '\n');
    if (sub) *sub++ = 0;
    float top = sub ? 150 : 110;
    float pw = 860, ph = top + 40 + vis * 72, px = UI_W / 2 - pw / 2, py = UI_H / 2 - ph / 2;
    draw_panel(px, py, pw, ph, 32, 1);
    float tw = pw - 100 - (c->n > vis ? 230 : 0);
    text_draw_clip(F_BOLD, 34, px + 50, py + 40, tw, C_TEXT, AL_LEFT, head);
    if (sub) text_draw_clip(F_REG, 24, px + 50, py + 92, pw - 100, C_TEXT2, AL_LEFT, sub);
    if (c->sel < c->scroll) c->scroll = c->sel;
    if (c->sel >= c->scroll + vis) c->scroll = c->sel - vis + 1;
    float hy = slide_to(c, py + top + (c->sel - c->scroll) * 72); /* the pill glides to the chosen row */
    draw_selection(px + 30, hy, pw - 60, 64, 1);
    for (int i = 0; i < vis; i++) {
        int idx = c->scroll + i;
        float y = py + top + i * 72;
        float ov = 1 - fabsf(y - hy) / 72;
        text_draw_clip(F_SEMI, 28, px + 60, y + 15, pw - 120, color_mix(C_TEXT, C_INK, ov < 0 ? 0 : ov), AL_LEFT, c->items[idx]);
    }
    if (c->n > vis) {
        char pos[48];
        snprintf(pos, sizeof pos, T("%d / %d   ·   ← → pages"), c->sel + 1, c->n);
        text_draw(F_REG, 22, px + pw - 50, py + 48, C_TEXT3, AL_RIGHT, pos);
    }
}

static void choice_destroy(Screen *s) {
    Choice *c = s->st;
    for (int i = 0; i < c->n; i++) free(c->items[i]);
    free(c->items);
    free(c);
    free(s);
}

static bool choice_input(Screen *s, const InputEvent *ev) {
    Choice *c = s->st;
    if (ev->a == A_UP) { c->sel = (c->sel + c->n - 1) % c->n; return true; }
    if (ev->a == A_DOWN) { c->sel = (c->sel + 1) % c->n; return true; }
    /* long lists (e.g. countries): left/right and CH-/CH+ jump a page */
    if (ev->a == A_LEFT || ev->a == A_CHUP) { c->sel = c->sel > 9 ? c->sel - 9 : 0; return true; }
    if (ev->a == A_RIGHT || ev->a == A_CHDOWN) { c->sel = c->sel + 9 < c->n ? c->sel + 9 : c->n - 1; return true; }
    if (ev->a == A_CHAR && ev->ch > ' ' && ev->ch < 128) { /* keyboard: jump to the first item with that letter */
        int ch = ev->ch | 0x20;
        for (int k = 1; k <= c->n; k++) {
            int i = (c->sel + k) % c->n;
            if ((c->items[i][0] | 0x20) == ch) { c->sel = i; break; }
        }
        return true;
    }
    if (ev->a == A_OK && ev->repeat) return true;
    if (ev->a == A_OK || ev->a == A_BACK || ev->a == A_HOME) { /* Home: nothing chosen, and then home */
        int r = ev->a == A_OK ? c->sel : -1;
        ChoiceDone cb = c->cb;
        void *ud = c->ud;
        app_pop();
        if (cb) cb(ud, r);
        return ev->a != A_HOME;
    }
    return true;
}

void choice_open(const char *title, const char *const *items, int n, int sel, ChoiceDone cb, void *ud) {
    if (n <= 0) return;
    Screen *s = xcalloc(1, sizeof *s);
    Choice *c = xcalloc(1, sizeof *c);
    snprintf(c->title, sizeof c->title, "%s", title);
    c->items = xcalloc(n, sizeof(char *));
    for (int i = 0; i < n; i++) c->items[i] = str_dup(items[i]);
    c->n = n;
    c->sel = sel >= 0 && sel < n ? sel : 0;
    c->cb = cb;
    c->ud = ud;
    s->name = "choice";
    s->st = c;
    s->draw = choice_draw;
    s->input = choice_input;
    s->destroy = choice_destroy;
    s->overlay = true;
    app_push(s);
}

/* ================= Power ================= */
static void power_cb(void *ud, int idx) {
    (void)ud;
    switch (idx) {
    case 0: run_cmd("%s/power sleep &", helper_path()); break;
    case 1: run_cmd("%s/power reboot &", helper_path()); break;
    case 2: run_cmd("%s/power poweroff &", helper_path()); break;
    default: break;
    }
}

static Screen *power_menu; /* the open Power menu (not opened twice; other choice lists do not stop it) */
void power_menu_open(void) {
    if (quick_open) { quick_open(); return; } /* the quick panel has Sleep / Restart / Power off too */
    Screen *t = app_top();
    if (t && t == power_menu && t->name && !strcmp(t->name, "choice")) return;
    static const char *items[3];
    items[0] = T("Sleep (fast start)"); items[1] = T("Restart"); items[2] = T("Power off");
    choice_open(T("Power"), items, 3, 0, power_cb, NULL);
    power_menu = app_top();
}

/* ================= Sidemenu ================= */
void side_init(SideMenu *m, const char *title, IconId logo, Color accent) {
    memset(m, 0, sizeof *m);
    snprintf(m->title, sizeof m->title, "%s", title);
    m->logo = logo;
    m->accent = accent;
}

void side_clear(SideMenu *m) { m->n = 0; }

int side_add(SideMenu *m, const char *label, IconId icon, bool gap_before) {
    if (m->n >= 40) return -1;
    SideItem *it = &m->items[m->n];
    snprintf(it->label, sizeof it->label, "%s", label);
    it->icon = icon;
    it->gap_before = gap_before;
    return m->n++;
}

void side_open(SideMenu *m) {
    m->open = true;
    m->sel = m->active >= 0 && m->active < m->n ? m->active : 0; /* no active item (-1): the first */
}

void side_update(SideMenu *m, float dt) {
    m->t = anim_to(m->t, m->open ? 1 : 0, dt, 16);
    if (m->sel >= m->n) m->sel = m->n ? m->n - 1 : 0;
    /* scroll if there are many items */
    float item_h = 72, top = 190, maxh = UI_H - top - 50;
    float gaps = 0;
    for (int i = 0; i < m->n; i++) gaps += m->items[i].gap_before ? 28 : 0;
    float total = m->n * item_h + gaps, target = 0;
    if (total > maxh) {
        float pos = m->sel * item_h;
        target = pos - maxh / 2;
        if (target < 0) target = 0;
        if (target > total - maxh) target = total - maxh;
    }
    m->scroll = anim_to(m->scroll, target, dt, 14);
}

void side_draw(SideMenu *m) {
    float t = m->t;
    float w = SIDE_W + (SIDE_OPEN_W - SIDE_W) * t;
    /* dim the content when the menu is open */
    if (t > 0.01f) fill_rect(0, 0, UI_W, UI_H, RGBA(0, 0, 0, (uint8_t)(150 * t)));
    fill_hgrad(0, 0, w + 60 * t, UI_H, bg_fade(.92f + .08f * t), bg_fade(.92f * t));
    fill_rect(0, 0, w, UI_H, bg_fade(.78f + .22f * t));
    float cx = SIDE_W / 2;
    draw_icon(m->logo, cx, 82, 40, m->accent);
    if (t > 0.05f) {
        clip_push(0, 0, w, UI_H);
        text_draw(F_BOLD, 34, SIDE_W - 6, 58, color_alpha(C_TEXT, t), AL_LEFT, m->title);
        if (m->subtitle[0]) text_draw_clip(F_REG, 22, SIDE_W - 6, 104, SIDE_OPEN_W - SIDE_W - 20, color_alpha(C_TEXT3, t), AL_LEFT, m->subtitle);
        clip_pop();
    }
    float item_h = 72, top = 190;
    clip_push(0, top - 10, w, UI_H - top - 30);
    float y = top - m->scroll, pw = w - 36;
    /* the focus bar glides to the chosen row while the menu is open (where the rows are first) */
    float sy = y;
    for (int i = 0; i < m->n && i <= m->sel; i++) { if (m->items[i].gap_before) sy += 28; if (i < m->sel) sy += item_h; }
    float hy = slide_to(m, sy);
    if (m->open && m->n) draw_selection(18, hy, pw, 62, t < .3f ? t / .3f : 1);
    for (int i = 0; i < m->n; i++) {
        SideItem *it = &m->items[i];
        if (it->gap_before) y += 28;
        bool act = i == m->active;
        float ov = m->open ? 1 - fabsf(y - hy) / item_h : 0;
        if (ov < 0) ov = 0;
        if (act && ov < .99f) fill_rrect(10, y + 9, 4, 44, 2, color_alpha(C_TEXT, 1 - ov));
        Color c = color_mix(act ? C_TEXT : (m->open ? C_TEXT : C_TEXT2), C_INK, ov);
        draw_icon(it->icon, cx, y + 31, 28, c);
        if (t > 0.05f) {
            clip_push(SIDE_W - 10, y, w - SIDE_W - 10, 62);
            text_draw_clip(F_SEMI, 26, SIDE_W - 6, y + 15, SIDE_OPEN_W - SIDE_W - 40, color_alpha(c, t), AL_LEFT, it->label);
            clip_pop();
        }
        y += item_h;
    }
    clip_pop();
}

bool side_input(SideMenu *m, const InputEvent *ev, int *activated) {
    *activated = -1;
    if (!m->open) return false;
    switch (ev->a) {
    case A_UP: if (m->sel > 0) m->sel--; return true;
    case A_DOWN: if (m->sel < m->n - 1) m->sel++; return true;
    case A_RIGHT: case A_BACK: m->open = false; return true;
    case A_OK:
        *activated = m->sel;
        m->open = false;
        return true;
    case A_HOME: m->open = false; return false;
    default: return true;
    }
}

/* ================= Ratings ================= */
float draw_ratings(float x, float y, int rt_critic, int rt_audience, int imdb10) {
    char buf[32];
    if (imdb10 >= 0) {
        fill_rrect(x, y, 78, 40, 8, RGB(245, 197, 24));
        text_draw(F_BOLD, 22, x + 39, y + 7, RGB(0, 0, 0), AL_CENTER, "IMDb");
        snprintf(buf, sizeof buf, "%d.%d", imdb10 / 10, imdb10 % 10);
        num_text(buf);
        x += 90;
        x += text_draw(F_SEMI, 28, x, y + 3, C_TEXT, AL_LEFT, buf) + 36;
    }
    if (rt_critic >= 0) {
        bool fresh = rt_critic >= 60;
        float cx = x + 20, cy = y + 22;
        if (fresh) {
            fill_circle(cx, cy, 17, RGB(250, 50, 10));
            fill_tri(cx - 8, cy - 18, cx + 8, cy - 18, cx, cy - 8, RGB(0, 160, 60));
        } else {
            fill_circle(cx, cy, 16, RGB(10, 190, 80));
            fill_circle(cx - 12, cy - 8, 6, RGB(10, 190, 80));
            fill_circle(cx + 13, cy + 7, 6, RGB(10, 190, 80));
        }
        snprintf(buf, sizeof buf, "%d%%", rt_critic);
        x += 48;
        x += text_draw(F_SEMI, 28, x, y + 3, C_TEXT, AL_LEFT, buf) + 36;
    }
    if (rt_audience >= 0) {
        /* popcorn-spand */
        float cx = x + 20;
        fill_rrect(cx - 13, y + 18, 26, 22, 4, rt_audience >= 60 ? RGB(250, 50, 10) : RGB(120, 120, 120));
        for (int i = 0; i < 3; i++) fill_circle(cx - 9 + i * 9, y + 14, 7, RGB(255, 236, 170));
        snprintf(buf, sizeof buf, "%d%%", rt_audience);
        x += 48;
        x += text_draw(F_SEMI, 28, x, y + 3, C_TEXT, AL_LEFT, buf) + 36;
    }
    return x;
}

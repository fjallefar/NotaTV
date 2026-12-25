/* What the apps for requesting movies and series (Seerr, Flimmer) draw alike: how far a title is, its poster, the page
 * before you are signed in, and the choice of seasons. Built into each app that includes it - the apps do not need each
 * other, and each has its own colour, texts, server and sign-in. */
#ifndef NOTA_REQUEST_UI_H
#define NOTA_REQUEST_UI_H
#include "tv.h"
#include "vendor/cJSON.h"
#include <math.h>

/* how far a title or a season is (the numbers are Seerr's own); below ST_PENDING it can be requested */
enum { ST_NONE, ST_UNKNOWN, ST_PENDING, ST_PROCESSING, ST_PARTIAL, ST_AVAILABLE };
static const char *status_text(int st) {
    switch (st) {
    case ST_PENDING: return T("Requested");
    case ST_PROCESSING: return T("Processing");
    case ST_PARTIAL: return T("Partly available");
    case ST_AVAILABLE: return T("Available");
    default: return NULL;
    }
}
static Color status_color(int st, Color accent) { return st >= ST_PARTIAL ? C_OK : accent; }

/* a poster with its status, title and a line below; key: what the focus animation follows; rank: 0 = none */
static void poster_card(const void *key, float x, float y, float w, float h, bool f, const char *url, const char *title,
                        const char *sub, int status, int rank, Color accent) {
    float fa = ui_focus(key, f), sc = 1 + 0.07f * fa, ww = w * sc, hh = h * sc, xx = x - (ww - w) / 2, yy = y - (hh - h) / 2;
    ui_focus_under(xx, yy, ww, hh, 14, fa);
    fill_rrect(xx, yy, ww, hh, 14, C_SURFACE);
    if (!img_draw_cover(img_get(url), xx, yy, ww, hh, 14, 1))
        text_draw_wrap(F_SEMI, 24, xx + 16, yy + 20, ww - 32, 4, 30, C_TEXT2, title);
    const char *st = status_text(status);
    if (st) {
        float bw = text_width(F_BOLD, 18, st) + 20;
        fill_rrect(xx + 10, yy + 10, bw, 30, 15, status_color(status, accent));
        text_draw(F_BOLD, 18, xx + 10 + bw / 2, yy + 15, C_TEXT, AL_CENTER, st);
    }
    if (rank > 0) {
        char rk[8];
        snprintf(rk, sizeof rk, "%d", rank);
        fill_rrect(xx + ww - 58, yy + hh - 58, 48, 48, 12, RGB(229, 9, 20));
        text_draw(F_BOLD, 28, xx + ww - 34, yy + hh - 51, C_TEXT, AL_CENTER, rk);
    }
    ui_focus_over(xx, yy, ww, hh, 14, fa);
    text_draw_clip(F_SEMI, 22, x, y + h + 14, w, f ? C_TEXT : C_TEXT2, AL_LEFT, title);
    text_draw_clip(F_REG, 20, x, y + h + 42, w, C_TEXT3, AL_LEFT, sub);
}

/* rows of posters (280 apart, 250 wide) or a grid of them: the row in focus right below the info area, its poster in view */
static void shelf_update(bool grid, int row, int col, float *sy, float *sx, int n_rows, float dt) {
    float ty = !grid ? row * 530.0f : row <= 0 ? 0 : row * 480.0f - 200, avail = UI_W - (SIDE_W + 60) - 120;
    *sy = anim_to(*sy, ty, dt, 12);
    for (int r = 0; r < n_rows && !grid; r++) {
        float sel = r == row ? col * 280.0f : 0;
        sx[r] = anim_to(sx[r], sel > avail - 250 ? sel - (avail - 250) : 0, dt, 12);
    }
}

/* the page before the sign-in: an icon, a title and a text (title NULL: a spinner and the text), and its buttons */
static void setup_page(float cx, IconId icon, Color accent, const char *title, const char *text, const char **b, int nb, int sel) {
    draw_icon(icon, cx, 300, 120, accent);
    if (!title) {
        draw_spinner(cx, 520, 30, C_TEXT);
        text_draw(F_REG, 26, cx, 580, C_TEXT2, AL_CENTER, text);
        return;
    }
    text_draw(F_BOLD, 42, cx, 430, C_TEXT, AL_CENTER, title);
    text_wrap_centered(F_REG, 28, cx - 520, 500, 1040, 6, 40, C_TEXT2, text);
    draw_buttons(cx, 780, b, nb, sel);
    text_draw(F_REG, 22, cx, UI_H - 70, C_TEXT3, AL_CENTER, T("Left (from the first button): menu"));
}

/* a rounded button with an icon on the detail page; returns where the next one goes */
static float pill_button(float x, float y, const char *label, IconId ic, bool f, Color bg_off) {
    float w = text_width(F_SEMI, 28, label) + 110;
    Color fg = f ? RGB(10, 10, 10) : C_TEXT;
    if (f) ui_focus_under(x, y, w, 76, 38, 1);
    fill_rrect(x, y, w, 76, 38, f ? C_FOCUS : bg_off);
    draw_icon(ic, x + 42, y + 38, 26, fg);
    text_draw(F_SEMI, 28, x + 70, y + 20, fg, AL_LEFT, label);
    if (f) ui_focus_over(x, y, w, 76, 38, 1);
    return x + w + 24;
}

/* ---------- the seasons of a series, and the list where they are chosen ---------- */
#define SEASONS_MAX 64
typedef struct {
    int n, num[SEASONS_MAX], st[SEASONS_MAX], eps[SEASONS_MAX]; /* number, ST_* and episodes of each */
    bool open, pick[SEASONS_MAX];
    int sel; /* 0 = all seasons, then one line each, the last one is the button */
    float scroll;
} Seasons;
static void season_add(Seasons *p, int num, int st, int eps) {
    if (num <= 0 || p->n >= SEASONS_MAX) return; /* season 0 = specials: not offered */
    p->num[p->n] = num;
    p->eps[p->n] = eps;
    p->st[p->n++] = st;
}
static bool season_free(const Seasons *p, int i) { return p->st[i] < ST_PENDING; }
static int seasons_picked(const Seasons *p) {
    int n = 0;
    for (int i = 0; i < p->n; i++) n += p->pick[i];
    return n;
}
/* every season that can be requested is picked (false: there is none, or they all were already) */
static bool seasons_all(const Seasons *p, bool *any) {
    bool all = true;
    *any = false;
    for (int i = 0; i < p->n; i++) if (season_free(p, i)) { *any = true; if (!p->pick[i]) all = false; }
    return all && *any;
}
static void seasons_open(Seasons *p) {
    for (int i = 0; i < p->n; i++) p->pick[i] = season_free(p, i);
    if (!seasons_picked(p)) { app_toast("%s", T("All seasons are already requested or available")); return; }
    p->open = true;
    p->sel = 0;
    p->scroll = 0;
}
/* the picked ones as [1, 2] in the request */
static void seasons_json(const Seasons *p, cJSON *o) {
    cJSON *arr = cJSON_AddArrayToObject(o, "seasons");
    for (int i = 0; i < p->n; i++) if (p->pick[i]) cJSON_AddItemToArray(arr, cJSON_CreateNumber(p->num[i]));
}
/* the picked ones were requested; true = some can still be requested */
static bool seasons_sent(Seasons *p, int st) {
    bool rest = false;
    for (int i = 0; i < p->n; i++) {
        if (p->pick[i]) p->st[i] = st;
        rest |= season_free(p, i);
    }
    return rest;
}
static void seasons_update(Seasons *p, float dt) {
    float t = fminf(p->sel - 7, p->n + 2 - 10) * 66.0f; /* ten lines fit: never past the last one */
    p->scroll = anim_to(p->scroll, t > 0 ? t : 0, dt, 14);
}
/* a key while the list is open; true = send the request now */
static bool seasons_input(Seasons *p, const InputEvent *ev) {
    int rows = p->n + 2;
    if (ev->a == A_UP && p->sel > 0) p->sel--;
    else if (ev->a == A_DOWN && p->sel < rows - 1) p->sel++;
    else if (ev->a == A_BACK) p->open = false;
    if (ev->a != A_OK || ev->repeat) return false;
    if (p->sel == 0) { /* all that can still be requested, or none */
        bool any, all = seasons_all(p, &any);
        for (int i = 0; i < p->n; i++) p->pick[i] = season_free(p, i) && !all;
        return false;
    }
    if (p->sel < rows - 1) {
        int i = p->sel - 1;
        if (season_free(p, i)) p->pick[i] = !p->pick[i];
        return false;
    }
    if (!seasons_picked(p)) { app_toast("%s", T("Select at least one season")); return false; }
    p->open = false;
    return true;
}
static void seasons_draw(const Seasons *p, Color accent) {
    int rows = p->n + 2, picked = seasons_picked(p);
    float rh = 66, pw = 760, vis = rows < 10 ? rows : 10, ph = 130 + vis * rh, px = (UI_W - pw) / 2, py = (UI_H - ph) / 2;
    fill_rect(0, 0, UI_W, UI_H, RGBA(0, 0, 0, 170));
    draw_shadow(px, py, pw, ph, 24, 30, 1);
    fill_rrect(px, py, pw, ph, 24, C_SURFACE2);
    text_draw(F_BOLD, 34, px + 40, py + 30, C_TEXT, AL_LEFT, T("Choose seasons"));
    clip_push(px, py + 100, pw, vis * rh);
    for (int r = 0; r < rows; r++) {
        float y = py + 100 + r * rh - p->scroll;
        if (y < py + 100 - rh || y > py + ph) continue;
        bool f = p->sel == r, last = r == rows - 1;
        char t[64], info[48] = "";
        if (f) fill_rrect(px + 16, y + 4, pw - 32, rh - 8, 14, last ? C_FOCUS : RGBA(255, 255, 255, 30));
        if (last) {
            if (!picked) snprintf(t, sizeof t, "%s", T("Select at least one season"));
            else snprintf(t, sizeof t, picked == 1 ? T("Request %d season") : T("Request %d seasons"), picked);
            text_draw(F_SEMI, 28, px + pw / 2, y + 16, f ? RGB(10, 10, 10) : C_TEXT, AL_CENTER, t);
            continue;
        }
        int i = r - 1;
        bool any, can = r == 0 || season_free(p, i), on = r == 0 ? seasons_all(p, &any) : p->pick[i] || !can;
        float bx = px + 44, by = y + rh / 2 - 16;
        if (on) {
            fill_rrect(bx, by, 32, 32, 8, can ? C_FOCUS : status_color(p->st[i], accent));
            draw_icon(ICON_CHECK, bx + 16, by + 16, 20, can ? RGB(10, 10, 10) : C_TEXT);
        } else stroke_rrect(bx, by, 32, 32, 8, 3, can ? C_TEXT : C_TEXT3);
        if (r == 0) snprintf(t, sizeof t, "%s", T("All seasons"));
        else snprintf(t, sizeof t, T("Season %d"), p->num[i]);
        text_draw(F_SEMI, 28, bx + 56, y + 16, can ? C_TEXT : C_TEXT3, AL_LEFT, t);
        if (r > 0) {
            const char *st = status_text(p->st[i]);
            if (st) snprintf(info, sizeof info, "%s", st);
            else if (p->eps[i]) snprintf(info, sizeof info, T("%d episodes"), p->eps[i]);
        }
        text_draw(F_REG, 24, px + pw - 44, y + 20, C_TEXT3, AL_RIGHT, info);
    }
    clip_pop();
}
#endif

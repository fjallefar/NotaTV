/* Sound that plays while other things are on the screen (Music, Radio): the small box in the top bar with the cover and
 * what plays, and the slow movement that protects OLED screens. Built into each app that includes it. */
#ifndef NOTA_NOW_PLAYING_H
#define NOTA_NOW_PLAYING_H
#include "tv.h"
#include <math.h>

/* ---------- burn-in protection: the same screen can stand for hours, so nothing may stand still ---------- */
/* a slow orbit of at most amp x 0.7*amp px, under 0.5 px/s. Drawn with gfx_drift it glides (fractions of a pixel);
   on an older NotaTV without it, it is rounded to whole pixels */
static void oled_offset(float amp, float px, float py, float *ox, float *oy) {
    float t = (float)app_time();
    *ox = amp * sinf(t * 6.2831853f / px);
    *oy = amp * 0.7f * sinf(t * 6.2831853f / py + 1);
}
/* everything drawn until view_shift(0, 0) is moved (the clip rectangles move along) */
static void view_shift(int ox, int oy) {
    SDL_Rect v = {ox, oy, UI_W, UI_H};
    SDL_SetRenderViewport(gfx_renderer(), ox || oy ? &v : NULL);
}

/* three small bars that dance while it plays */
static void play_bars(float x, float base, float a, bool moving, Color c) {
    double now = app_time();
    for (int i = 0; i < 3; i++) {
        float bh = moving ? 6 + 14 * (0.5f + 0.5f * sinf((float)now * (5.0f + i * 1.3f) + i * 1.7f)) : 5;
        fill_rrect(x + i * 8, base - bh, 4, bh, 2, color_alpha(c, a));
    }
}

/* the box in the top bar, left of the clock. Called every frame; want: it should be there. It shows itself brightly when
   key changes (a new song), then steps back */
typedef struct { float vis, bright; double changed; char key[520]; } NowBox;
#define NOW_BOX_LEFT 700 /* it does not go further left than this (the greeting / the screen's title is there) */
static void now_box(NowBox *b, bool want, const char *key, const char *title, const char *sub, bool playing, bool moving,
                    bool oled, Color accent, void (*cover)(float x, float y, float size, float a)) {
    Screen *t = app_top();
    double now = app_time();
    char k[sizeof b->key];
    snprintf(k, sizeof k, "%s", key);
    if (strcmp(k, b->key) || (want && b->vis < 0.01f)) { memcpy(b->key, k, sizeof k); b->changed = now; }
    float target = now - b->changed < 8 ? 1 : oled ? 0.55f : 0.72f;
    if (!playing) target *= 0.8f;
    b->vis += ((want ? 1 : 0) - b->vis) * 0.12f;
    b->bright += (target - b->bright) * 0.05f;
    if (b->vis < 0.01f) return;
    float vis = b->vis, a = vis * b->bright, h = 64, cov = 48;
    float textw = fminf(300, fmaxf(text_width(F_SEMI, 22, title), text_width(F_REG, 18, sub))), w = 8 + cov + 14 + textw + 18 + 20 + 18;
    /* the home screen (network icon, key hint) and Live TV (status text) have things there, so it goes further left */
    bool busy_bar = t && t->name && (!strcmp(t->name, "home") || !strcmp(t->name, "iptv"));
    float right = busy_bar ? UI_W - 560 : UI_W - 96 - text_width(F_SEMI, 34, "00:00") - 32;
    /* other overlays (Tesla's cars on the home screen) may already be in the bar: then it goes left of them. Without room
       (it would reach the greeting/title) it shrinks to the cover and the bars, and as a last resort it goes below the bar */
    float avail = app_overlay_place ? app_overlay_place(right, 0) : right, row_y = 49;
    if (avail - w < NOW_BOX_LEFT) { textw = -18; w = 8 + cov + 14 + 20 + 18; } /* bars right after the cover */
    bool row2 = avail - w < NOW_BOX_LEFT;
    if (row2) { avail = right; row_y = 49 + h + 16; }
    float x = row2 || !app_overlay_place ? avail - w : app_overlay_place(avail, w * vis) - w * (1 - vis), y = row_y - (1 - vis) * 14;
    float ox = 0, oy = 0;
    bool drift = false;
    if (oled) { /* the box moves a little too (with its shadow) */
        oled_offset(6, 149, 109, &ox, &oy);
        drift = gfx_drift_begin && gfx_drift_begin(x - 24, y - 20, w + 48, h + 48);
        if (!drift) { x += lroundf(ox); y += lroundf(oy); }
    }
    draw_shadow(x, y, w, h, h / 2, 18, 0.6f * a);
    fill_rrect(x, y, w, h, h / 2, RGBA(18, 20, 28, (uint8_t)(215 * a)));
    stroke_rrect(x, y, w, h, h / 2, 1, RGBA(255, 255, 255, (uint8_t)(22 * a)));
    cover(x + 8, y + 8, cov, a);
    float tx = x + 8 + cov + 14;
    if (textw > 0) {
        text_draw_clip(F_SEMI, 22, tx, y + 9, textw, color_alpha(C_TEXT, a), AL_LEFT, title);
        text_draw_clip(F_REG, 18, tx, y + 36, textw, color_alpha(C_TEXT2, a), AL_LEFT, sub);
    }
    play_bars(tx + textw + 18, y + h / 2 + 10, a, moving, accent);
    if (drift) gfx_drift_end(ox, oy);
}
#endif

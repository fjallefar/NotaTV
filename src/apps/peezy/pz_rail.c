/* Peezy: the browse rail - Plezy's TV home layout 1:1 (docs/plan-peezy.md "Design"), drawn our way:
 *   spotlight: the focused title's backdrop over the whole screen, its logo/title, metadata and summary at the
 *   bottom left above the rows;
 *   one active row at a time at the bottom (title strip, cards, the next row's title peeking in below), the
 *   focused card kept in the middle.
 * Used by the home screen and search (scale 1) and a library's Recommended tab (scale 0.8, as Plezy's compact rail).
 * The shared card (pz_draw_tile_ex) and info block (pz_draw_info) live here too. */
#include "pz.h"
#include <math.h>

/* measures (px at 1920x1080, scale 1) */
#define GAP 10.0f
#define TALL_W 213.0f
#define TALL_H 320.0f
#define WIDE_W 378.0f
#define WIDE_H 213.0f
#define LABEL_H 61.0f
#define STRIP_H 51.0f
#define PEEK_H 34.0f
#define INFO_R 1094.0f

static float card_w(const PzRail *r, const PzRow *w) { return (w->landscape ? WIDE_W : TALL_W) * r->scale; }
static float card_h(const PzRail *r, const PzRow *w) { return (w->landscape ? WIDE_H : TALL_H) * r->scale; }
static float rail_top(const PzRail *r) { return UI_H - 14.0f - PEEK_H - (TALL_H * r->scale + LABEL_H + 46.0f) - STRIP_H - 20.0f; }
static float rail_view(const PzRail *r) { return UI_W - r->x0 - 40; }

void pz_rail_init(PzRail *r, float x0, float scale) {
    memset(r, 0, sizeof *r);
    r->x0 = x0;
    r->scale = scale;
}

static void free_rows(PzRow *rows, int n) {
    for (int i = 0; i < n; i++) pz_row_free(&rows[i]);
    free(rows);
}

void pz_rail_set(PzRail *r, PzRow *rows, int n) {
    /* keep the focus on the same row/title when the rows come back (after playback) */
    char keep_row[160] = "", keep_id[80] = "";
    if (r->nrows && r->row < r->nrows) {
        PzRow *w = &r->rows[r->row];
        snprintf(keep_row, sizeof keep_row, "%s", w->title);
        if (r->col[r->row] < w->n && w->it[r->col[r->row]].id) snprintf(keep_id, sizeof keep_id, "%s", w->it[r->col[r->row]].id);
    }
    free_rows(r->rows, r->nrows);
    r->rows = rows;
    r->nrows = n > 64 ? 64 : n;
    for (int i = r->nrows; i < n; i++) pz_row_free(&rows[i]);
    int row = 0;
    memset(r->col, 0, sizeof r->col);
    for (int k = 0; k < r->nrows && keep_row[0]; k++)
        if (!strcmp(r->rows[k].title, keep_row)) {
            row = k;
            for (int i = 0; i < r->rows[k].n && keep_id[0]; i++) if (r->rows[k].it[i].id && !strcmp(r->rows[k].it[i].id, keep_id)) r->col[k] = i;
            break; /* two servers may have a row with the same name: the first */
        }
    r->row = row;
}

void pz_rail_clear(PzRail *r) {
    free_rows(r->rows, r->nrows);
    r->rows = NULL;
    r->nrows = 0;
    r->row = 0;
    free(r->spot_art);
    r->spot_art = NULL;
    backdrop_reset(&r->bg);
    if (r->has_spot) pz_item_free(&r->spot);
    r->has_spot = false;
    r->spot_key[0] = r->want_key[0] = 0;
}

PzItem *pz_rail_focused(PzRail *r) {
    if (!r->nrows || r->row >= r->nrows) return NULL;
    PzRow *w = &r->rows[r->row];
    int c = r->col[r->row];
    return c >= 0 && c < w->n ? &w->it[c] : NULL;
}

void pz_rail_update(PzRail *r, float dt) {
    r->slide = anim_to(r->slide, 0, dt, 14);
    /* the focused card stays in the middle of the rail (clamped at the ends) */
    for (int k = 0; k < r->nrows; k++) {
        PzRow *w = &r->rows[k];
        float ext = card_w(r, w) + GAP * r->scale, content = w->n * ext - GAP * r->scale, view = rail_view(r);
        float target = (r->col[k] + 0.5f) * ext - view / 2, maxs = content - view;
        if (maxs < 0) maxs = 0;
        target = target < 0 ? 0 : target > maxs ? maxs : target;
        r->sx[k] = anim_to(r->sx[k], target, dt, 12);
    }
    /* spotlight: follows the focus after it settles (150 ms) */
    PzItem *f = pz_rail_focused(r);
    char key[160] = "";
    if (f) snprintf(key, sizeof key, "%d|%s", f->srv, f->id ? f->id : "");
    if (strcmp(key, r->want_key)) { snprintf(r->want_key, sizeof r->want_key, "%s", key); r->spot_t = app_time(); }
    if (f && strcmp(key, r->spot_key) && app_time() - r->spot_t > 0.15) {
        snprintf(r->spot_key, sizeof r->spot_key, "%s", key);
        if (r->has_spot) pz_item_free(&r->spot);
        r->spot = pz_item_copy(f);
        r->has_spot = true;
        free(r->spot_art);
        r->spot_art = str_dup(f->backdrop ? f->backdrop : f->thumb);
    }
    /* the neighbours' backdrops are fetched ahead */
    if (r->nrows && r->row < r->nrows) {
        PzRow *w = &r->rows[r->row];
        for (int d = -1; d <= 2; d++) {
            int c = r->col[r->row] + d;
            if (d && c >= 0 && c < w->n && w->it[c].backdrop) img_get(w->it[c].backdrop);
        }
    }
}

/* a backdrop and its scrims (Plezy: horizontal 86 % -> 32 % -> 0, vertical black 45 % -> 0 at 38 %, then the
   background color 0 -> 96 % at the bottom) */
void pz_paint_backdrop(Image *im, void *ud) {
    (void)ud;
    if (im) fill_rect(0, 0, UI_W, UI_H, C_BG);
    else draw_background();
    if (im) img_draw_cover(im, 0, 0, UI_W, UI_H, 0, 1);
    fill_hgrad(0, 0, UI_W * 0.56f, UI_H, bg_fade(0.86f), bg_fade(0.32f));
    fill_hgrad(UI_W * 0.56f, 0, UI_W * 0.44f, UI_H, bg_fade(0.32f), bg_fade(0));
    fill_vgrad(0, 0, UI_W, UI_H * 0.38f, RGBA(0, 0, 0, 115), RGBA(0, 0, 0, 0));
    fill_vgrad(0, UI_H * 0.38f, UI_W, UI_H * 0.62f, bg_fade(0), bg_fade(0.96f));
}
void pz_rail_draw_bg(PzRail *r) {
    if (!r->has_spot) { draw_background(); return; }
    backdrop_draw(&r->bg, r->spot_art ? r->spot_art : "", r->spot_art ? img_get(r->spot_art) : NULL, pz_paint_backdrop, NULL, RGBA(0, 0, 0, 0));
}

/* the line under the title: "Movie • ★ 7.8 • PG-13 • 2021" */
static void meta_line(const PzItem *it, char *m, size_t n) {
    m[0] = 0;
    const char *kind = it->type == PT_MOVIE ? T("Movie") : it->type == PT_SHOW || it->type == PT_SEASON ? T("TV Show")
                     : it->type == PT_EPISODE ? T("Episode") : it->playlist ? T("Playlist") : it->type == PT_FOLDER ? T("Collection") : "";
    char ep[80] = "";
    if (it->type == PT_EPISODE && it->season > 0) snprintf(ep, sizeof ep, T("S%d E%d"), it->season, it->episode);
    const char *parts[6];
    char score[24] = "", year[12] = "";
    int np = 0;
    if (*kind) parts[np++] = kind;
    if (ep[0]) parts[np++] = ep;
    if (it->score10 > 0) { snprintf(score, sizeof score, "★ %d.%d", it->score10 / 10, it->score10 % 10); num_text(score); parts[np++] = score; }
    if (it->rating) parts[np++] = it->rating;
    if (it->year > 0) { snprintf(year, sizeof year, "%d", it->year); parts[np++] = year; }
    for (int i = 0; i < np; i++) {
        if (i) strncat(m, "  •  ", n - strlen(m) - 1);
        strncat(m, parts[i], n - strlen(m) - 1);
    }
}

/* title (logo or text), metadata and summary at the bottom left of [top, bottom]; returns the top it used */
float pz_draw_info(const PzItem *it, float x, float y_bottom, float a, int lines, bool compact) {
    float w = INFO_R - x, gap = compact ? 17 : 27, fs_t = compact ? 61 : 92, fs_m = compact ? 27 : 31, fs_s = compact ? 31 : 34;
    float lh = fs_s * 1.45f, logo_h = compact ? 163 : 230;
    char t[256], sub[256], meta[300];
    pz_label(it, t, sizeof t, sub, sizeof sub);
    meta_line(it, meta, sizeof meta);
    const char *summary = it->summary && *it->summary ? it->summary : NULL;
    if (summary) { /* the lines it really takes (an estimate: the block sits right above the rows, as in Plezy) */
        int need = (int)ceilf(text_width(F_REG, fs_s, summary) * 1.08f / w);
        if (need < lines) lines = need < 1 ? 1 : need;
    }
    float sum_h = summary ? lines * lh : 0;
    float y = y_bottom - sum_h - (summary ? gap : 0) - fs_m - gap;
    /* the title above: a logo if there is one, else the name fitted to the width */
    bool logo = it->logo && draw_title_logo(it->logo, x, y - logo_h, fminf(884, w), logo_h, a);
    float top = y - logo_h;
    if (!logo) {
        float fs = fs_t;
        while (fs > 48 && text_width(F_BOLD, fs, t) > w) fs -= 4;
        text_draw_clip(F_BOLD, fs, x, y - fs * 1.15f, w, color_alpha(C_TEXT, a), AL_LEFT, t);
        top = y - fs * 1.15f;
    }
    text_draw_clip(F_SEMI, fs_m, x, y, w, color_alpha(C_TEXT, a), AL_LEFT, meta);
    if (summary) {
        y += fs_m + gap;
        char buf[1200];
        if (it->type == PT_EPISODE && it->title) snprintf(buf, sizeof buf, "%s - %s", it->title, summary);
        else snprintf(buf, sizeof buf, "%s", summary);
        text_draw_wrap(F_REG, fs_s, x, y, w, lines, lh, color_alpha(C_TEXT, a * 0.78f), buf);
    }
    return top;
}

/* a card: poster (or 16:9), progress/unwatched marks, title + subtitle under it */
void pz_draw_tile(const PzItem *it, float x, float y, float w, float h, bool landscape, bool f) {
    pz_draw_tile_ex(it, x, y, w, h, landscape, f, false);
}
void pz_draw_tile_ex(const PzItem *it, float x, float y, float w, float h, bool landscape, bool f, bool implied) {
    float fa = ui_focus(it, f), sc = 1 + 0.06f * fa, ww = w * sc, hh = h * sc, xx = x - (ww - w) / 2, yy = y - (hh - h) / 2;
    ui_focus_under(xx, yy, ww, hh, 12, fa);
    fill_rrect(xx, yy, ww, hh, 12, C_SURFACE);
    char t[256], sub[256];
    pz_label(it, t, sizeof t, sub, sizeof sub);
    if (it->type == PT_PERSON) snprintf(sub, sizeof sub, "%s", it->summary ? it->summary : ""); /* the role */
    else if (it->type == PT_FOLDER && it->children > 0) snprintf(sub, sizeof sub, it->children == 1 ? T("%d item") : T("%d items"), it->children);
    else if (implied && it->type == PT_EPISODE) {
        snprintf(t, sizeof t, "%s", it->title ? it->title : "");
        if (it->season > 0) snprintf(sub, sizeof sub, T("S%d E%d"), it->season, it->episode);
        else sub[0] = 0;
    }
    const char *u = landscape ? (it->thumb ? it->thumb : it->backdrop) : it->poster;
    if (!u || !img_draw_cover(img_get(u), xx, yy, ww, hh, 12, 1)) {
        if (it->type == PT_PERSON) { /* no photo: the initial */
            char ini[8] = "?";
            if (t[0]) { int k = 1; while (((unsigned char)t[k] & 0xC0) == 0x80) k++; snprintf(ini, sizeof ini, "%.*s", k, t); }
            text_draw(F_BOLD, hh * 0.4f, xx + ww / 2, yy + hh * 0.26f, C_TEXT3, AL_CENTER, ini);
        } else text_draw_wrap(F_SEMI, 24, xx + 14, yy + 18, ww - 28, 4, 30, C_TEXT2, t);
    }
    if (pz_is_video(it) && it->dur > 0 && it->pos > 0) {
        fill_rrect(xx + 10, yy + hh - 14, ww - 20, 6, 3, RGBA(0, 0, 0, 160));
        fill_rrect(xx + 10, yy + hh - 14, (ww - 20) * (float)fmin(1, it->pos / it->dur), 6, 3, PZ_ACCENT);
    } else if (pz_is_video(it) && !it->played && it->type != PT_OTHER) {
        fill_tri(xx + ww - 30, yy, xx + ww, yy, xx + ww, yy + 30, PZ_ACCENT);
    } else if (!pz_is_video(it) && it->type != PT_FOLDER && it->unwatched > 0) {
        char n[16];
        snprintf(n, sizeof n, "%d", it->unwatched);
        float bw = text_width(F_BOLD, 20, n) + 18;
        fill_rrect(xx + ww - bw - 8, yy + 8, bw, 30, 15, PZ_ACCENT);
        text_draw(F_BOLD, 20, xx + ww - bw / 2 - 8, yy + 12, RGB(20, 20, 20), AL_CENTER, n);
    }
    ui_focus_over(xx, yy, ww, hh, 12, fa);
    text_draw_clip(F_BOLD, 22, x, y + h + 12, w, f ? C_TEXT : C_TEXT2, AL_LEFT, t);
    if (sub[0]) text_draw_clip(F_REG, 19, x, y + h + 39, w, C_TEXT3, AL_LEFT, sub);
}

static IconId row_icon(const PzRow *r) {
    if (r->cont) return ICON_PLAY;
    if (r->n && r->it[0].type == PT_MOVIE) return ICON_FILM;
    if (r->n && (r->it[0].type == PT_SHOW || r->it[0].type == PT_EPISODE || r->it[0].type == PT_SEASON)) return ICON_TV;
    return ICON_STAR;
}

/* the row's title strip: icon, title, "• server" */
static void draw_strip(const PzRow *r, float x, float y, bool active, float a) {
    Color c = active ? C_TEXT : color_alpha(C_TEXT, 0.54f);
    c = color_alpha(c, a * (c.a / 255.0f));
    draw_icon(row_icon(r), x + 17, y + STRIP_H / 2, 34, c);
    float tx = x + 48;
    text_draw(active ? F_BOLD : F_SEMI, 31, tx, y + (STRIP_H - 38) / 2, c, AL_LEFT, r->title);
    const char *srv = r->srv >= 0 ? pz_server_label(r->srv) : "";
    if (*srv) {
        float sx = tx + text_width(active ? F_BOLD : F_SEMI, 31, r->title) + 14;
        Color sc = color_alpha(PZ_ACCENT, (active ? 0.7f : 0.4f) * a);
        text_draw(F_BOLD, 26, sx, y + (STRIP_H - 32) / 2, sc, AL_LEFT, "•");
        text_draw(F_BOLD, 26, sx + 22, y + (STRIP_H - 32) / 2, sc, AL_LEFT, srv);
    }
}

void pz_rail_draw(PzRail *r, bool focus) {
    if (!r->nrows) return;
    float top = rail_top(r);
    if (r->has_spot) pz_draw_info(&r->spot, r->x0 + 12, top - 14, 1, r->scale < 1 ? 3 : 4, r->scale < 1);
    PzRow *w = &r->rows[r->row];
    float x0 = r->x0, a = 1 - fminf(1, fabsf(r->slide) / 80);
    float y = top + 20 + r->slide;
    draw_strip(w, x0, y, true, a);
    float cy = y + STRIP_H + 8;
    clip_push(x0 - 29, cy - 30, UI_W - (x0 - 29), UI_H - (cy - 30));
    for (int i = 0; i < w->n; i++) {
        float x = x0 + i * (card_w(r, w) + GAP * r->scale) - r->sx[r->row];
        if (x > UI_W || x + card_w(r, w) < x0 - 29) continue;
        pz_draw_tile(&w->it[i], x, cy, card_w(r, w), card_h(r, w), w->landscape, focus && i == r->col[r->row]);
    }
    clip_pop();
    if (r->row + 1 < r->nrows) draw_strip(&r->rows[r->row + 1], x0, UI_H - 14 - PEEK_H - 8, false, a);
}

bool pz_rail_input(PzRail *r, const InputEvent *ev) {
    PzRow *w = r->nrows && r->row < r->nrows ? &r->rows[r->row] : NULL;
    int *c = w ? &r->col[r->row] : NULL;
    switch (ev->a) {
    case A_LEFT:
        if (c && *c > 0) { (*c)--; return true; }
        return false;
    case A_RIGHT:
        if (c && *c < w->n - 1) (*c)++;
        return true;
    case A_DOWN:
        if (r->row + 1 < r->nrows) { r->row++; r->slide = 60; }
        return true;
    case A_UP:
        if (r->row > 0) { r->row--; r->slide = -60; return true; }
        return false;
    case A_BACK:
        if (r->row > 0 || (c && *c > 0)) { r->row = 0; r->col[0] = 0; r->slide = -60; return true; }
        return false;
    case A_OK: case A_PLAY: case A_PLAYPAUSE: {
        PzItem *it = pz_rail_focused(r);
        if (!it || ev->repeat) return true;
        if (ev->a != A_OK && pz_is_video(it)) pz_play_item(it, true);
        else app_push(pz_detail_screen(it));
        return true;
    }
    case A_INFO: {
        PzItem *it = pz_rail_focused(r);
        if (it && !ev->repeat) pz_watch_menu(it, NULL);
        return true;
    }
    default: return false;
    }
}

/* Peezy: a library inside the main screen - Plezy's TV library 1:1 (libraries_screen + tabs/), drawn our way:
 *   the tabs at the top: Recommended, Browse, Collections, Playlists, Genres (Genres only when the library has
 *   some; a library on a Plex server shared with you: Browse and Playlists, as in Plezy);
 *   Recommended: the spotlight and one active row (pz_rail.c at 0.8, Plezy's compact rail);
 *   Browse: chips for sort and filter, a 7-column poster grid that loads the pages it shows (a jump far down
 *   loads only that part), and the A-Z bar on the right (Plex: jumps to the letter with /firstCharacter counts;
 *   Jellyfin/Emby: a first-letter filter, as Plezy and their web clients do);
 *   Collections and Playlists: poster grids; Genres: 16:9 tiles that open Browse filtered by the genre. */
#include "pz.h"
#include <math.h>

#define PAGE 98            /* 14 rows of 7 */
#define GAP 10.0f
#define LABEL_H 61.0f
#define TOP_Y 40.0f        /* the title and the tabs */
#define OPT_Y 112.0f       /* Browse: sort and filter chips */
#define ALPHA_W 34.0f      /* Plezy: 20 dp */

typedef enum { T_REC, T_BROWSE, T_COLL, T_PLAY, T_GENRE, T_COUNT } Tab;
enum { G_BROWSE, G_COLL, G_PLAY, G_GENRE, G_COUNT };
enum { Z_TABS, Z_OPTS, Z_BODY, Z_ALPHA };

typedef struct {
    PzItem *it;            /* cap slots; it[i].id == NULL: not loaded yet */
    int cap, total;
    unsigned char *pg;     /* per page: 0 = not asked, 1 = loading, 2 = here */
    bool known;            /* total known after the first page */
    bool again;            /* asked again: what is shown stays until the new pages come (the first one has the new total) */
    int err;               /* the first page failed: PZE_* (the error screen) */
    double hold;           /* a page failed: no new asks before this time (not in every frame) */
    int sel, cols, gen;
    float sy, cw, ch;
    bool wide;
} Grid;

struct PzLibView {
    PzLib lib;
    float x0;
    Tab tabs[T_COUNT];
    int ntabs, tab, tab_sel, opt_sel, zone;
    /* Recommended */
    PzRail rail;
    bool rec_loading, rec_loaded;
    int rec_gen, rec_err;
    int err_btn;           /* the error screen's focused button */
    /* the grids */
    Grid g[G_COUNT];
    PzQuery q;
    bool genres_loaded;
    /* A-Z */
    PzLetter *letters;
    int nletters;          /* -1: a filter (Jellyfin/Emby) */
    int alpha_sel, letters_gen;
};

static PzLibView *live; /* the open library (jobs check it is still there) */
static const char *const filter_letters = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ";

/* ---------- jobs ---------- */
enum { K_PAGE, K_ROWS, K_GENRES, K_LETTERS };
typedef struct {
    PzServer s;
    PzLib lib;
    PzQuery q;
    int kind, grid, page, gen;
    PzItem *it;
    int n, total;
    PzRow *rows;
    PzLetter *letters;
    int err;
} LJob;

static void lj_work(void *arg) {
    LJob *j = arg;
    const PzBackend *b = pz_backend(j->s.kind);
    int start = j->page * PAGE;
    pz_err = PZE_OK;
    switch (j->kind) {
    case K_ROWS: j->n = b->lib_rows(&j->s, j->lib.srv, &j->lib, &j->rows); break;
    case K_GENRES: j->n = b->genres(&j->s, j->lib.srv, &j->lib, &j->it); j->total = j->n; break;
    case K_LETTERS: j->n = b->letters(&j->s, &j->lib, &j->q, &j->letters); break;
    default:
        j->q.start = start;
        j->q.count = PAGE;
        if (j->grid == G_BROWSE) j->n = b->items(&j->s, j->lib.srv, &j->lib, &j->q, &j->it, &j->total);
        else if (j->grid == G_COLL) j->n = b->collections(&j->s, j->lib.srv, &j->lib, start, PAGE, &j->it, &j->total);
        else j->n = b->playlists(&j->s, j->lib.srv, &j->lib, start, PAGE, &j->it, &j->total);
    }
    j->err = pz_err;
}

static void grid_free(Grid *g) {
    pz_items_free(g->it, g->cap);
    free(g->pg);
    g->it = NULL;
    g->pg = NULL;
    g->cap = g->total = 0;
    g->known = g->again = false;
    g->err = PZE_OK;
}

/* fewer titles than before (e.g. "Unwatched only" after one was seen) */
static void grid_shrink(Grid *g, int n) {
    for (int i = n; i < g->cap; i++) pz_item_free(&g->it[i]);
    if (n < g->cap) g->cap = n;
    g->total = n;
}

static void grid_grow(Grid *g, int cap) {
    if (cap <= g->cap) return;
    g->it = xrealloc(g->it, sizeof *g->it * (size_t)cap);
    memset(g->it + g->cap, 0, sizeof *g->it * (size_t)(cap - g->cap));
    int np0 = (g->cap + PAGE - 1) / PAGE, np = (cap + PAGE - 1) / PAGE;
    g->pg = xrealloc(g->pg, (size_t)np + 1);
    memset(g->pg + np0, 0, (size_t)(np - np0) + 1);
    g->cap = cap;
}

static void tabs_build(PzLibView *v);

static void lj_done(void *arg) {
    LJob *j = arg;
    PzLibView *v = live;
    if (v && j->kind == K_ROWS && j->gen == v->rec_gen) {
        pz_rail_set(&v->rail, j->rows, j->n);
        j->rows = NULL;
        j->n = 0;
        v->rec_loading = false;
        v->rec_loaded = true;
        v->rec_err = v->rail.nrows ? PZE_OK : j->err;
    } else if (v && j->kind == K_LETTERS && j->gen == v->letters_gen) {
        free(v->letters);
        v->letters = j->letters;
        v->nletters = j->n;
        j->letters = NULL;
    } else if (v && (j->kind == K_PAGE || j->kind == K_GENRES) && j->gen == v->g[j->grid].gen) {
        Grid *g = &v->g[j->grid];
        if (j->kind == K_GENRES) v->genres_loaded = true;
        int start = j->page * PAGE;
        if (!j->n && j->err && j->page == 0 && !g->known && j->kind == K_PAGE) { /* nothing came: the error screen */
            g->err = j->err;
            free(g->pg);
            g->pg = NULL;
            pz_items_free(j->it, j->n);
            j->it = NULL;
            j->n = 0;
            explicit_bzero(&j->s, sizeof j->s);
            free(j);
            return;
        }
        int got = j->n;
        if (!g->known) { g->known = true; g->total = j->total; }
        else if (g->again && j->page == 0 && j->kind == K_PAGE && (got || !j->err)) {
            g->again = false;
            grid_shrink(g, j->total > got ? j->total : got);
        }
        else if (j->total > g->total) g->total = j->total;
        grid_grow(g, g->total > start + j->n ? g->total : start + j->n);
        for (int i = 0; i < j->n; i++) {
            pz_item_free(&g->it[start + i]);
            g->it[start + i] = j->it[i];
        }
        free(j->it);
        j->it = NULL;
        j->n = 0;
        if (g->pg) g->pg[j->page] = j->err && !got ? 0 : 2; /* failed: asked again when it is on screen again */
        if (j->err && !got) g->hold = app_time() + 5;
        if (j->kind == K_GENRES) tabs_build(v); /* Genres shows only when there are some */
    }
    if (j->kind == K_ROWS) for (int i = 0; i < j->n && j->rows; i++) pz_row_free(&j->rows[i]);
    else if (j->kind != K_LETTERS) pz_items_free(j->it, j->n);
    free(j->rows);
    free(j->letters);
    explicit_bzero(&j->s, sizeof j->s);
    free(j);
}

static bool srv_ok(PzLibView *v) { return v->lib.srv >= 0 && v->lib.srv < pz_nsrv; }

static void submit(PzLibView *v, int kind, int grid, int page, int gen) {
    if (!srv_ok(v)) return;
    LJob *j = xcalloc(1, sizeof *j);
    j->s = pz_srv[v->lib.srv];
    j->lib = v->lib;
    j->q = v->q;
    j->kind = kind;
    j->grid = grid;
    j->page = page;
    j->gen = gen;
    job_submit_q(JQ_SLOW, lj_work, lj_done, j);
}

/* the page holding item i (first page: before the total is known) */
static void grid_need(PzLibView *v, int gi, int i) {
    Grid *g = &v->g[gi];
    if (gi == G_GENRE) return;
    int p = i / PAGE;
    if (!g->known) {
        if (!g->pg) { g->pg = xcalloc(2, 1); g->pg[0] = 1; submit(v, K_PAGE, gi, 0, g->gen); }
        return;
    }
    if (i < 0 || i >= g->cap || g->pg[p] || app_time() < g->hold) return;
    g->pg[p] = 1;
    submit(v, K_PAGE, gi, p, g->gen);
}

static void grid_reset(PzLibView *v, int gi) {
    Grid *g = &v->g[gi];
    grid_free(g);
    g->gen = pz_serial();
    g->sel = 0;
    g->sy = 0;
    if (gi == G_GENRE) { v->genres_loaded = false; submit(v, K_GENRES, G_GENRE, 0, g->gen); }
    else grid_need(v, gi, 0);
}

static void letters_load(PzLibView *v) {
    v->letters_gen = pz_serial();
    if (v->lib.kind == PL_MUSIC) return;
    submit(v, K_LETTERS, 0, 0, v->letters_gen);
}

static void browse_reload(PzLibView *v) {
    grid_reset(v, G_BROWSE);
    letters_load(v);
}

static void rec_load(PzLibView *v) {
    v->rec_gen = pz_serial();
    v->rec_loading = true;
    submit(v, K_ROWS, 0, 0, v->rec_gen);
}

/* ---------- tabs ---------- */
static Tab cur_tab(PzLibView *v) { return v->tabs[v->tab < v->ntabs ? v->tab : 0]; }
static int grid_of(Tab t) { return t == T_BROWSE ? G_BROWSE : t == T_COLL ? G_COLL : t == T_PLAY ? G_PLAY : t == T_GENRE ? G_GENRE : -1; }
static const char *tab_name(Tab t) {
    switch (t) {
    case T_REC: return T("Recommended");
    case T_BROWSE: return T("Browse");
    case T_COLL: return T("Collections");
    case T_PLAY: return T("Playlists");
    default: return T("Genres");
    }
}

static void tabs_build(PzLibView *v) {
    Tab keep = v->ntabs ? cur_tab(v) : T_COUNT;
    bool shared = srv_ok(v) && pz_srv[v->lib.srv].kind == PZ_PLEX && !pz_srv[v->lib.srv].owned;
    v->ntabs = 0;
    for (int t = 0; t < T_COUNT; t++) {
        if (shared && t != T_BROWSE && t != T_PLAY) continue;
        if (t == T_GENRE && (!v->genres_loaded || !v->g[G_GENRE].total)) continue;
        v->tabs[v->ntabs++] = (Tab)t;
    }
    v->tab = 0;
    for (int i = 0; i < v->ntabs; i++) if (v->tabs[i] == (keep == T_COUNT ? (shared ? T_BROWSE : T_REC) : keep)) v->tab = i;
    if (v->tab_sel >= v->ntabs) v->tab_sel = v->tab;
}

/* the tab's content is fetched the first time it is shown */
static void tab_show(PzLibView *v) {
    Tab t = cur_tab(v);
    if (t == T_REC && !v->rec_loaded && !v->rec_loading) rec_load(v);
    int gi = grid_of(t);
    if (gi >= 0 && gi != G_GENRE && !v->g[gi].pg) grid_need(v, gi, 0);
}

/* ---------- Browse: sort and filter ---------- */
static const char *sort_name(PzSort s) {
    switch (s) {
    case PS_ADDED: return T("Recently added");
    case PS_YEAR: return T("Release year");
    case PS_RATING: return T("Rating");
    default: return T("Title");
    }
}
static void sort_cb(void *ud, int idx) {
    PzLibView *v = live;
    (void)ud;
    if (!v || idx < 0 || idx >= PS_COUNT) return;
    v->q.sort = (PzSort)idx;
    browse_reload(v);
}
static void genre_cb(void *ud, int idx) {
    PzLibView *v = live;
    (void)ud;
    if (!v || idx < 0) return;
    Grid *g = &v->g[G_GENRE];
    if (idx == 0) v->q.genre[0] = 0;
    else if (idx - 1 < g->cap && g->it[idx - 1].id) snprintf(v->q.genre, sizeof v->q.genre, "%s", g->it[idx - 1].id);
    browse_reload(v);
}
static const char *genre_label(PzLibView *v) {
    Grid *g = &v->g[G_GENRE];
    for (int i = 0; i < g->cap && v->q.genre[0]; i++)
        if (g->it[i].id && !strcmp(g->it[i].id, v->q.genre)) return g->it[i].title;
    return T("All genres");
}
#define NOPTS 4
static void opt_labels(PzLibView *v, const char *out[NOPTS], char *sort_buf, size_t n) {
    snprintf(sort_buf, n, T("Sort: %s"), sort_name(v->q.sort));
    out[0] = sort_buf;
    out[1] = v->q.unwatched ? T("Unwatched only") : T("All");
    out[2] = v->q.desc ? T("Reversed") : T("Normal order");
    out[3] = genre_label(v);
}
static void opt_press(PzLibView *v, int c) {
    if (c == 0) {
        const char *items[PS_COUNT];
        for (int i = 0; i < PS_COUNT; i++) items[i] = sort_name((PzSort)i);
        choice_open(T("Sort by"), items, PS_COUNT, v->q.sort, sort_cb, NULL);
    } else if (c == 1) { v->q.unwatched = !v->q.unwatched; browse_reload(v); }
    else if (c == 2) { v->q.desc = !v->q.desc; browse_reload(v); }
    else {
        Grid *g = &v->g[G_GENRE];
        if (!g->total) { app_toast(T("No genres in this library")); return; }
        const char **items = xcalloc((size_t)g->cap + 1, sizeof *items);
        items[0] = T("All genres");
        int sel = 0;
        for (int i = 0; i < g->cap; i++) {
            items[i + 1] = g->it[i].title ? g->it[i].title : "";
            if (g->it[i].id && !strcmp(g->it[i].id, v->q.genre)) sel = i + 1;
        }
        choice_open(T("Genre"), items, g->cap + 1, sel, genre_cb, NULL);
        free(items);
    }
}

/* ---------- A-Z ---------- */
/* the bar's letters in the order shown (Plex: the server's, reversed when the sort is) */
static int alpha_n(PzLibView *v) { return v->nletters < 0 ? 27 : v->nletters; }
static const char *alpha_ch(PzLibView *v, int i, char buf[8]) {
    if (v->nletters < 0) { buf[0] = filter_letters[i]; buf[1] = 0; return buf; }
    return v->letters[v->q.desc ? v->nletters - 1 - i : i].ch;
}
static int alpha_offset(PzLibView *v, int i) {
    int o = 0;
    for (int k = 0; k < i; k++) o += v->letters[v->q.desc ? v->nletters - 1 - k : k].count;
    return o;
}
static bool alpha_shown(PzLibView *v) {
    if (cur_tab(v) != T_BROWSE || v->lib.kind == PL_MUSIC) return false;
    Grid *g = &v->g[G_BROWSE];
    if (v->nletters < 0) return g->total >= 80 || v->q.letter[0];
    return v->nletters >= 6 && g->total >= 80 && v->q.sort == PS_TITLE;
}
/* the letter of the focused title (Plex), or the filter (Jellyfin/Emby) */
static int alpha_current(PzLibView *v) {
    if (v->nletters < 0) {
        const char *p = v->q.letter[0] ? strchr(filter_letters, v->q.letter[0]) : NULL;
        return p ? (int)(p - filter_letters) : -1;
    }
    int sel = v->g[G_BROWSE].sel, o = 0;
    for (int i = 0; i < v->nletters; i++) {
        o += v->letters[v->q.desc ? v->nletters - 1 - i : i].count;
        if (sel < o) return i;
    }
    return v->nletters - 1;
}
static void alpha_press(PzLibView *v, int i) {
    if (v->nletters < 0) {
        char c = filter_letters[i];
        if (v->q.letter[0] == c) v->q.letter[0] = 0; /* the active letter again: all titles */
        else { v->q.letter[0] = c; v->q.letter[1] = 0; }
        grid_reset(v, G_BROWSE);
        return;
    }
    Grid *g = &v->g[G_BROWSE];
    int o = alpha_offset(v, i);
    if (o >= g->cap) o = g->cap - 1;
    if (o < 0) return;
    g->sel = o;
    grid_need(v, G_BROWSE, o);
    v->zone = Z_BODY;
}

/* ---------- geometry ---------- */
static float grid_top(PzLibView *v) { return cur_tab(v) == T_BROWSE ? 200.0f : 150.0f; }
static void grid_geom(PzLibView *v, int gi) {
    Grid *g = &v->g[gi];
    float avail = UI_W - v->x0 - 40 - (gi == G_BROWSE ? ALPHA_W + 26 : 0);
    if (gi == G_GENRE) { /* Plezy: 16:9 tiles of at most 320 dp, 12 dp apart */
        g->cols = 4;
        g->wide = true;
        g->cw = (avail - 3 * 20.0f) / 4;
        g->ch = g->cw * 9 / 16;
    } else {
        g->cols = 7;
        g->wide = false;
        g->cw = (avail - 6 * GAP) / 7;
        g->ch = g->cw * 1.5f;
    }
}
static float pitch_x(Grid *g) { return g->cw + (g->wide ? 20.0f : GAP); }
static float pitch_y(Grid *g) { return g->ch + (g->wide ? 20.0f : LABEL_H + 26.0f); }

/* ---------- life ---------- */
PzLibView *pz_libview_new(const PzLib *lib, float x0) {
    PzLibView *v = xcalloc(1, sizeof *v);
    live = v;
    v->lib = *lib;
    v->x0 = x0;
    v->q.sort = lib->kind == PL_SHOWS ? PS_TITLE : PS_ADDED;
    v->nletters = 0;
    pz_rail_init(&v->rail, x0, 0.8f);
    for (int i = 0; i < G_COUNT; i++) grid_geom(v, i);
    tabs_build(v);
    v->tab_sel = v->tab;
    v->zone = Z_BODY;
    grid_reset(v, G_GENRE);
    letters_load(v);
    tab_show(v);
    return v;
}
void pz_libview_free(PzLibView *v) {
    if (!v) return;
    if (live == v) live = NULL;
    pz_rail_clear(&v->rail);
    for (int i = 0; i < G_COUNT; i++) grid_free(&v->g[i]);
    free(v->letters);
    free(v);
}
const PzLib *pz_libview_lib(const PzLibView *v) { return &v->lib; }

void pz_libview_reload(PzLibView *v) {
    live = v;
    if (v->rec_loaded) rec_load(v);
    /* the grids keep their place and what they show: the pages are asked again as they are needed */
    for (int gi = 0; gi < G_GENRE; gi++) {
        Grid *g = &v->g[gi];
        if (!g->pg) continue;
        if (!g->known || !g->cap) { /* nothing here yet, or empty */
            grid_free(g);
            g->gen = pz_serial();
            grid_need(v, gi, 0);
            continue;
        }
        g->gen = pz_serial();
        g->again = true;
        g->hold = 0;
        memset(g->pg, 0, (size_t)(g->cap + PAGE - 1) / PAGE);
        grid_need(v, gi, 0); /* the total; the pages on screen are asked by update */
    }
}

void pz_libview_marked(const PzItem *it, bool watched) {
    for (int gi = 0; live && gi < G_GENRE; gi++)
        for (int i = 0; i < live->g[gi].cap; i++) pz_item_marked(&live->g[gi].it[i], it, watched);
}

void pz_libview_update(PzLibView *v, float dt) {
    live = v;
    Tab t = cur_tab(v);
    if (t == T_REC) { pz_rail_update(&v->rail, dt); return; }
    int gi = grid_of(t);
    if (gi < 0) return;
    Grid *g = &v->g[gi];
    if (g->sel >= g->cap && g->cap) g->sel = g->cap - 1;
    int row = g->sel / g->cols;
    float view_h = UI_H - grid_top(v), py = pitch_y(g);
    float target = (row - 0.6f) * py;
    if (target < 0) target = 0;
    float maxs = ((g->cap + g->cols - 1) / g->cols) * py - view_h + 40;
    if (maxs < 0) maxs = 0;
    if (target > maxs) target = maxs;
    /* a long jump (A-Z) is not animated through hundreds of rows */
    if (fabsf(target - g->sy) > view_h * 3) g->sy = target - copysignf(view_h, target - g->sy);
    g->sy = anim_to(g->sy, target, dt, 12);
    /* the pages on screen and the next rows */
    if (g->known && gi != G_GENRE) {
        int first = (int)(g->sy / py) * g->cols, last = ((int)((g->sy + view_h) / py) + 3) * g->cols;
        for (int i = first; i < last && i < g->cap; i += PAGE / 2) grid_need(v, gi, i);
        if (last - 1 < g->cap) grid_need(v, gi, last - 1);
        grid_need(v, gi, g->sel);
    }
}

/* ---------- drawing ---------- */
/* a tab chip: the active tab is filled, the focused one lifted */
static float chip(float x, float y, const char *label, bool focused, bool active, const void *key) {
    float f = ui_focus(key, focused);
    float w = text_width(F_SEMI, 26, label) + 52, h = 54;
    float sc = 1 + 0.05f * f, bw = w * sc, bh = h * sc, bx = x + (w - bw) / 2, by = y + (h - bh) / 2;
    ui_focus_under(bx, by, bw, bh, bh / 2, f);
    Color bg = active ? color_alpha(C_TEXT, 0.22f) : RGBA(255, 255, 255, 26);
    fill_rrect(bx, by, bw, bh, bh / 2, color_mix(bg, C_FOCUS, f));
    text_draw(active ? F_BOLD : F_SEMI, 26, x + w / 2, y + 11, color_mix(active ? C_TEXT : C_TEXT2, RGB(10, 10, 10), f), AL_CENTER, label);
    ui_focus_over(bx, by, bw, bh, bh / 2, f);
    return x + w + 14;
}

static void draw_top(PzLibView *v, bool focus) {
    char title[200];
    const char *srv = pz_server_label(v->lib.srv);
    if (*srv) snprintf(title, sizeof title, "%s · %s", v->lib.title, srv);
    else snprintf(title, sizeof title, "%s", v->lib.title);
    float x = v->x0 + 12;
    text_draw_clip(F_BOLD, 40, x, TOP_Y + 3, 520, C_TEXT, AL_LEFT, title);
    x += fminf(520, text_width(F_BOLD, 40, title)) + 36;
    static char keys[T_COUNT];
    for (int i = 0; i < v->ntabs; i++)
        x = chip(x, TOP_Y, tab_name(v->tabs[i]), focus && v->zone == Z_TABS && v->tab_sel == i, i == v->tab, &keys[v->tabs[i]]);
    Grid *g = &v->g[G_BROWSE];
    if (cur_tab(v) == T_BROWSE) {
        const char *o[NOPTS];
        char sb[80];
        opt_labels(v, o, sb, sizeof sb);
        static char okeys[NOPTS];
        float ox = v->x0 + 12;
        for (int i = 0; i < NOPTS; i++) ox = chip(ox, OPT_Y, o[i], focus && v->zone == Z_OPTS && v->opt_sel == i, false, &okeys[i]);
        if (g->known) {
            char cnt[64];
            snprintf(cnt, sizeof cnt, g->total == 1 ? T("%d title") : T("%d titles"), g->total);
            text_draw(F_REG, 26, ox + 10, OPT_Y + 13, C_TEXT3, AL_LEFT, cnt);
        }
    }
}

/* a genre tile: its picture (or a color) with the name over it */
static void genre_tile(const PzItem *it, float x, float y, float w, float h, bool f, int i) {
    float fa = ui_focus(it, f), sc = 1 + 0.05f * fa, ww = w * sc, hh = h * sc, xx = x - (ww - w) / 2, yy = y - (hh - h) / 2;
    ui_focus_under(xx, yy, ww, hh, 12, fa);
    static const Color tints[] = {{58, 46, 120, 255}, {120, 52, 60, 255}, {40, 96, 92, 255}, {110, 82, 30, 255}, {50, 70, 130, 255}};
    fill_rrect(xx, yy, ww, hh, 12, tints[i % 5]);
    if (it->thumb && img_draw_cover(img_get(it->thumb), xx, yy, ww, hh, 12, 1))
        fill_rrect_vgrad(xx, yy, ww, hh, 12, RGBA(0, 0, 0, 40), RGBA(0, 0, 0, 170));
    text_draw_clip(F_BOLD, 34, xx + 22, yy + hh - 58, ww - 44, RGB(255, 255, 255), AL_LEFT, it->title ? it->title : "");
    ui_focus_over(xx, yy, ww, hh, 12, fa);
}

static void draw_grid(PzLibView *v, int gi, bool focus) {
    Grid *g = &v->g[gi];
    float top = grid_top(v), px = pitch_x(g), py = pitch_y(g);
    clip_push(v->x0 - 29, top - 40, UI_W - (v->x0 - 29), UI_H - (top - 40));
    int first = (int)(g->sy / py) - 1;
    if (first < 0) first = 0;
    for (int i = first * g->cols; i < g->cap; i++) {
        float x = v->x0 + (i % g->cols) * px, y = top + (i / g->cols) * py - g->sy;
        if (y > UI_H) break;
        bool f = focus && v->zone == Z_BODY && i == g->sel;
        if (gi == G_GENRE) genre_tile(&g->it[i], x, y, g->cw, g->ch, f, i);
        else if (g->it[i].id) pz_draw_tile(&g->it[i], x, y, g->cw, g->ch, false, f);
        else { /* not here yet */
            fill_rrect(x, y, g->cw, g->ch, 12, f ? color_alpha(C_TEXT, 0.18f) : C_SURFACE);
            fill_rrect(x, y + g->ch + 16, g->cw * 0.7f, 16, 8, C_SURFACE);
        }
    }
    clip_pop();
    if (!g->cap && g->err) { pz_draw_error(g->err, v->lib.srv, focus && v->zone == Z_BODY ? v->err_btn : -1); return; }
    if (!g->cap) {
        bool waiting = gi == G_GENRE ? !v->genres_loaded : !g->known;
        if (waiting) draw_spinner(v->x0 + (UI_W - v->x0) / 2, UI_H / 2 + 60, 30, C_TEXT);
        else if (gi == G_BROWSE)
            draw_empty(T("Nothing here"), v->q.unwatched || v->q.genre[0] || v->q.letter[0] ? T("Nothing matches the filter.") : T("This library is empty."));
        else if (gi == G_COLL) draw_empty(T("No collections"), T("This library has no collections."));
        else if (gi == G_PLAY) draw_empty(T("No playlists"), T("This server has no playlists yet."));
    }
}

static void draw_alpha(PzLibView *v, bool focus) {
    int n = alpha_n(v);
    if (!n) return;
    float top = grid_top(v), h = UI_H - top - 40, x = UI_W - 40 - ALPHA_W;
    float slot = fminf(h / n, 40), y0 = top + (h - slot * n) / 2;
    fill_rrect(x, y0 - 10, ALPHA_W, slot * n + 20, ALPHA_W / 2, color_alpha(C_BG, 0.7f));
    int cur = alpha_current(v);
    float fs = fminf(slot * 0.58f, 20);
    for (int i = 0; i < n; i++) {
        char b[8];
        const char *ch = alpha_ch(v, i, b);
        float cy = y0 + i * slot + slot / 2;
        bool f = focus && v->zone == Z_ALPHA && v->alpha_sel == i;
        float mark = fminf(slot - 2, 32);
        Color tc = C_TEXT2;
        if (f) { fill_circle(x + ALPHA_W / 2, cy, mark / 2 + 2, C_FOCUS); tc = RGB(10, 10, 10); }
        else if (i == cur) { fill_circle(x + ALPHA_W / 2, cy, mark / 2, color_alpha(PZ_ACCENT, 0.3f)); tc = PZ_ACCENT; }
        text_draw(f || i == cur ? F_BOLD : F_SEMI, fs, x + ALPHA_W / 2, cy - fs * 0.62f, tc, AL_CENTER, ch);
    }
}

void pz_libview_draw(PzLibView *v, bool focus) {
    Tab t = cur_tab(v);
    if (t == T_REC) {
        pz_rail_draw_bg(&v->rail);
        if (!v->rail.nrows) {
            if (v->rec_loading || !v->rec_loaded) draw_spinner(v->x0 + (UI_W - v->x0) / 2, UI_H / 2, 30, C_TEXT);
            else if (v->rec_err) pz_draw_error(v->rec_err, v->lib.srv, focus && v->zone == Z_BODY ? v->err_btn : -1);
            else draw_empty(T("Nothing here yet"), T("Nothing to recommend in this library yet."));
        }
        pz_rail_draw(&v->rail, focus && v->zone == Z_BODY);
    } else {
        draw_background();
        int gi = grid_of(t);
        if (gi >= 0) draw_grid(v, gi, focus);
        if (alpha_shown(v)) draw_alpha(v, focus);
    }
    draw_top(v, focus);
}

/* ---------- input ---------- */
static void tab_go(PzLibView *v, int i) {
    if (i < 0 || i >= v->ntabs || i == v->tab) return;
    v->tab = v->tab_sel = i;
    tab_show(v);
}

static bool grid_input(PzLibView *v, int gi, const InputEvent *ev) {
    Grid *g = &v->g[gi];
    int n = g->cap, c = g->cols;
    switch (ev->a) {
    case A_LEFT: if (g->sel % c) { g->sel--; return true; } return false;
    case A_RIGHT:
        if (g->sel % c < c - 1 && g->sel + 1 < n) g->sel++;
        else if (alpha_shown(v)) { v->zone = Z_ALPHA; v->alpha_sel = alpha_current(v) < 0 ? 0 : alpha_current(v); }
        return true;
    case A_UP:
        if (g->sel >= c) g->sel -= c;
        else v->zone = cur_tab(v) == T_BROWSE ? Z_OPTS : Z_TABS;
        return true;
    case A_DOWN:
        if (g->sel + c < n) g->sel += c;
        else if (g->sel / c < (n - 1) / c) g->sel = n - 1;
        return true;
    case A_OK: case A_PLAY: case A_PLAYPAUSE: {
        if (ev->repeat || g->sel >= n || !g->it[g->sel].id) return true;
        PzItem *it = &g->it[g->sel];
        if (gi == G_GENRE) { /* Browse with this genre */
            snprintf(v->q.genre, sizeof v->q.genre, "%s", it->id);
            v->q.letter[0] = 0;
            for (int i = 0; i < v->ntabs; i++) if (v->tabs[i] == T_BROWSE) tab_go(v, i);
            browse_reload(v);
            return true;
        }
        if (ev->a != A_OK && pz_is_video(it)) pz_play_item(it, true);
        else app_push(pz_detail_screen(it));
        return true;
    }
    case A_INFO:
        if (!ev->repeat && gi != G_GENRE && g->sel < n && g->it[g->sel].id) pz_watch_menu(&g->it[g->sel], NULL);
        return true;
    case A_BACK:
        if (g->sel >= c) { g->sel = 0; return true; }
        v->zone = Z_TABS;
        v->tab_sel = v->tab;
        return true;
    default: return false;
    }
}

bool pz_libview_input(PzLibView *v, const InputEvent *ev) {
    live = v;
    Tab t = cur_tab(v);
    if (v->zone == Z_TABS) {
        switch (ev->a) {
        case A_LEFT: if (v->tab_sel > 0) { tab_go(v, v->tab_sel - 1); return true; } return false;
        case A_RIGHT: if (v->tab_sel + 1 < v->ntabs) tab_go(v, v->tab_sel + 1); return true;
        case A_DOWN: case A_OK:
            if (ev->a == A_OK && ev->repeat) return true;
            v->zone = t == T_BROWSE ? Z_OPTS : Z_BODY;
            return true;
        case A_UP: return true;
        case A_BACK: return false;
        default: return false;
        }
    }
    if (v->zone == Z_OPTS) {
        if (ev->a == A_LEFT) { if (v->opt_sel > 0) { v->opt_sel--; return true; } return false; }
        if (ev->a == A_RIGHT) { if (v->opt_sel + 1 < NOPTS) v->opt_sel++; return true; }
        if (ev->a == A_UP || ev->a == A_BACK) { v->zone = Z_TABS; v->tab_sel = v->tab; return true; }
        if (ev->a == A_DOWN) { if (v->g[G_BROWSE].cap || v->g[G_BROWSE].err) v->zone = Z_BODY; return true; }
        if (ev->a == A_OK && !ev->repeat) { opt_press(v, v->opt_sel); return true; }
        return false;
    }
    if (v->zone == Z_ALPHA) {
        int n = alpha_n(v);
        if (!alpha_shown(v)) { v->zone = Z_BODY; return true; }
        switch (ev->a) {
        case A_UP: if (v->alpha_sel > 0) v->alpha_sel--; return true;
        case A_DOWN: if (v->alpha_sel + 1 < n) v->alpha_sel++; return true;
        case A_LEFT: case A_BACK: v->zone = Z_BODY; return true;
        case A_RIGHT: return true;
        case A_OK: if (!ev->repeat) alpha_press(v, v->alpha_sel); return true;
        default: return false;
        }
    }
    /* an error screen: its two buttons; Up and Back reach the tabs */
    int egi = grid_of(t);
    bool err_now = t == T_REC ? !v->rail.nrows && v->rec_loaded && v->rec_err : egi >= 0 && !v->g[egi].cap && v->g[egi].err;
    if (err_now) {
        if (buttons_nav(&v->err_btn, 2, ev)) return true;
        if (ev->a == A_OK && !ev->repeat) {
            int e = t == T_REC ? v->rec_err : v->g[egi].err;
            if (pz_error_button(e, v->lib.srv, v->err_btn)) {
                if (t == T_REC) { v->rec_err = PZE_OK; v->rec_loaded = false; rec_load(v); }
                else grid_reset(v, egi);
            }
            return true;
        }
        if (ev->a == A_UP || ev->a == A_BACK) { v->zone = Z_TABS; v->tab_sel = v->tab; return true; }
        return ev->a == A_DOWN;
    }
    if (t == T_REC) {
        if (pz_rail_input(&v->rail, ev)) return true;
        if (ev->a == A_UP || ev->a == A_BACK) { v->zone = Z_TABS; v->tab_sel = v->tab; return true; }
        return false;
    }
    int gi = grid_of(t);
    if (gi < 0) return false;
    if (!v->g[gi].cap) { /* empty or loading: up and back reach the tabs */
        if (ev->a == A_UP || ev->a == A_BACK) { v->zone = t == T_BROWSE && ev->a == A_UP ? Z_OPTS : Z_TABS; v->tab_sel = v->tab; return true; }
        return ev->a == A_DOWN || ev->a == A_RIGHT;
    }
    return grid_input(v, gi, ev);
}

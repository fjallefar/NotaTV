/* NotaTV shell - home screen */
#include "tv.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* the apps on the home screen: the installed ones from the app register (apps.c), in their order */
#define MAX_VIS 64
static const NotaApp *vis[MAX_VIS];
static int n_vis;
/* the user's own order (Green on a tile moves it) is kept in cfg home_order: "plex,iptv,...". Apps that are not
   in it (installed later) go right after the app before them in the default order, or first */
static int reg_index(const NotaApp *a) {
    for (int i = 0; i < app_count(); i++) if (app_at(i) == a) return i;
    return -1;
}
static void build_vis(void) {
    n_vis = 0;
    char ord[1024];
    snprintf(ord, sizeof ord, "%s", cfg_get("home_order", "")); /* copy: cfg_get's pointer can change */
    bool placed[MAX_VIS] = {0}; /* by register index (MAX_VIS >= the register's size) */
    for (char *sv = NULL, *id = strtok_r(ord, ",", &sv); id; id = strtok_r(NULL, ",", &sv)) {
        const NotaApp *a = app_find(id);
        int ri = a ? reg_index(a) : -1;
        if (ri < 0 || ri >= MAX_VIS || placed[ri] || !app_installed(a) || n_vis >= MAX_VIS) continue;
        placed[ri] = true;
        vis[n_vis++] = a;
    }
    for (int i = 0; i < app_count() && i < MAX_VIS && n_vis < MAX_VIS; i++) {
        const NotaApp *a = app_at(i);
        if (placed[i] || !app_installed(a)) continue;
        int at = 0; /* after the nearest app before it in the default order that is already on the home screen */
        for (int p = i - 1; p >= 0 && !at; p--)
            for (int k = 0; k < n_vis; k++) if (vis[k] == app_at(p)) { at = k + 1; break; }
        memmove(&vis[at + 1], &vis[at], (n_vis - at) * sizeof vis[0]);
        vis[at] = a;
        n_vis++;
        placed[i] = true;
    }
}

static void save_order(void) {
    char ord[1024] = "";
    size_t len = 0;
    for (int i = 0; i < n_vis; i++) {
        int w = snprintf(ord + len, sizeof ord - len, "%s%s", i ? "," : "", vis[i]->id);
        if (w < 0 || (size_t)w >= sizeof ord - len) break;
        len += w;
    }
    cfg_set("home_order", ord);
}

/* move the tile at from to place to (the others shift one step) */
static void move_tile(int from, int to) {
    if (from == to || from < 0 || to < 0 || from >= n_vis || to >= n_vis) return;
    const NotaApp *a = vis[from];
    if (from < to) memmove(&vis[from], &vis[from + 1], (to - from) * sizeof vis[0]);
    else memmove(&vis[to + 1], &vis[to], (from - to) * sizeof vis[0]);
    vis[to] = a;
}

/* app grid: up to 7 per row, left-aligned on the screen margin (the same edge as the header and the rows) */
#define MARGIN 54.0f
#define TILE_W 248.0f
#define TILE_H 156.0f
#define TILE_GAP 12.0f
#define TILE_PITCH 176.0f
#define TILE_R 14.0f
#define APPS_Y 524.0f
#define FADE_T 480.0f
static bool carousel(void) { return !strcmp(cfg_get("home_layout", "grid"), "carousel"); }
#define CAR_W 264.0f
#define CAR_H 194.0f
#define CAR_GAP 16.0f
#define CAR_GROW .76f
#define CAR_Y 810.0f
#define CONT_Y 1018.0f
static int grid_cols(void) {
    if (carousel()) return n_vis ? n_vis : 1; /* one row */
    return n_vis < 7 ? (n_vis ? n_vis : 1) : 7;
}
static int grid_rows(void) { return (n_vis + grid_cols() - 1) / grid_cols(); }

typedef struct {
    int row, col, col2;
    Spring foc[MAX_VIS];  /* focus per tile (0..1 with a small overshoot) */
    Spring foc2[64];      /* focus per item in the row below the apps */
    const NotaApp *fallback; /* Continue below apps without their own carousel row */
    float sx2; /* scroll in row 2 */
    float row_anim;
    float grid_anim; /* scroll for a fourth or later row */
    HomeItem *cont;
    int n_cont;
    const NotaApp *cont_app; /* the row below the apps follows the app in focus */
    bool keep_row;           /* moved down onto an app without a row: the row of the app above stays (see pick_cont_app) */
    double refreshed, fetched;
    /* "top shelf": a big image from the focused app behind the top (drawn in a layer) */
    char bg_url[512], prev_url[512], pend_url[512], bgl_key[600];
    double pend_t; /* when the focus reached the image in pend_url */
    float bg_fade, bgl_fade;
    Layer *bgl;
    bool moving;       /* move mode: the arrows move the focused tile, OK/Back ends it */
    /* on_edit: ↑ from the first row: the control center's button, or "Done" while editing.
       Edit mode ("Edit home screen" in the control center): OK on an app picks it up to move it, OK on the
       row below asks to remove the item, Back ends it. Green is a shortcut (LG CEC has no real "held OK") */
    bool on_edit, editing;
    float wiggle;
    float cscroll; /* carousel: how far the row has slid to the left */
} Home;

/* where tile i is: its center, size and corner radius */
typedef struct { float cx, cy, w, h, r; } TileGeo;
static float home_shift(const Home *h);
void home_overlay_limit(float x); /* main.c */

static TileGeo tile_geo(const Home *h, int i) {
    TileGeo g;
    float f = h->foc[i].x, fc = f < 0 ? 0 : f > 1 ? 1 : f;
    if (carousel()) {
        /* the tiles before i that are (partly) in focus push it to the right, so the big one never overlaps */
        float x = MARGIN - h->cscroll;
        for (int j = 0; j < i; j++) {
            float fj = h->foc[j].x;
            x += CAR_W + CAR_GAP + CAR_W * CAR_GROW * (fj < 0 ? 0 : fj > 1 ? 1 : fj);
        }
        g.w = CAR_W * (1 + CAR_GROW * fc);
        g.h = CAR_H + 30 * fc;
        g.cx = x + g.w / 2;
        g.cy = CAR_Y - home_shift(h);
        g.r = TILE_R;
        return g;
    }
    int cols = grid_cols(), r = i / cols, c = i % cols;
    float x0 = MARGIN + c * (TILE_W + TILE_GAP), y0 = APPS_Y + r * TILE_PITCH - home_shift(h);
    g.w = TILE_W + 4 * fc;
    g.h = TILE_H + 4 * fc;
    g.cx = x0 + TILE_W / 2;
    g.cy = y0 + TILE_H / 2;
    g.r = TILE_R;
    return g;
}
/* the top of the apps (the shelf text stops above it, "Edit home screen" sits on it) */
static float apps_top(void) { return carousel() ? CAR_Y - (CAR_H + 30) / 2 - 10 : APPS_Y; }
static float home_shift(const Home *h) { return h->row_anim * 350 + h->grid_anim; }

/* the home screen owns its own copies: Plex/IPTV can rebuild their lists at any time */
static void free_continue(Home *h) {
    for (int i = 0; i < h->n_cont; i++) {
        free(h->cont[i].title); free(h->cont[i].subtitle); free(h->cont[i].image); free(h->cont[i].key); free(h->cont[i].logo);
    }
    free(h->cont);
    h->cont = NULL;
    h->n_cont = 0;
}

static void copy_item(HomeItem *d, const HomeItem *s) {
    d->title = str_dup(s->title);
    d->subtitle = str_dup(s->subtitle);
    d->image = str_dup(s->image);
    d->key = str_dup(s->key);
    d->progress = s->progress;
    d->logo = str_dup(s->logo);
}

/* The row below the apps (an app's "Continue watching", "Recent channels" ...): only in the carousel (29/11, the
 * user). In the grid it was switched off 9/11 (no longer useful there under 3 rows of apps). */
static bool home_rows(void) { return carousel(); }
/* the apps' data is always fetched: the carousel shows the row, the grid's banner shows what you can continue */
static bool home_fetch(void) { return true; }

/* row 2 per app: title (NULL = no row) */
static const char *cont_title(const NotaApp *a) {
    return home_rows() && a && a->row ? T(a->row_title ? a->row_title : a->name) : NULL;
}

/* Prefer the app's own row. Keep the current row stable while the user is in it,
   even when another service finishes refreshing its recommendations. */
static bool app_visible(const NotaApp *app) {
    for (int i = 0; i < n_vis; i++) if (vis[i] == app) return true;
    return false;
}
static const NotaApp *pick_cont_app(const Home *h) {
    if (!n_vis) return NULL;
    const NotaApp *a = vis[h->col];
    if (h->row && h->cont_app && app_visible(h->cont_app)) return h->cont_app;
    if (a->row) return a;
    if (h->keep_row && cont_title(h->cont_app) && app_visible(h->cont_app)) return h->cont_app;
    if (carousel() && h->fallback && app_visible(h->fallback)) return h->fallback;
    return a;
}

static bool str_same(const char *a, const char *b) { return a == b || (a && b && !strcmp(a, b)); }
static bool item_same(const HomeItem *a, const HomeItem *b) {
    return str_same(a->title, b->title) && str_same(a->subtitle, b->subtitle) && str_same(a->image, b->image) &&
           str_same(a->key, b->key) && str_same(a->logo, b->logo) && a->progress == b->progress;
}

/* removed from the row (Green on an item): kept in <data>/home-hidden.txt as app, progress, place, title, subtitle.
 * An item comes back by itself when you watch it again: its progress changes, or it becomes the first in the row.
 * Cleared on every sign-out (wipe_session_traces) and when the app is uninstalled. */
#define MAX_HID 64
typedef struct { char app[32]; double prog; int idx; char *title, *sub; } Hidden;
static Hidden hid[MAX_HID];
static int n_hid = -1; /* -1 = not loaded yet */
static void hid_path(char *p, size_t n) { snprintf(p, n, "%s/home-hidden.txt", data_dir()); }
static void hid_load(void) {
    if (n_hid >= 0) return;
    n_hid = 0;
    char p[512], line[1024];
    hid_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return;
    while (n_hid < MAX_HID && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        char *sv, *app = strtok_r(line, "\t", &sv), *pr = strtok_r(NULL, "\t", &sv), *ix = strtok_r(NULL, "\t", &sv);
        char *ti = strtok_r(NULL, "\t", &sv), *su = strtok_r(NULL, "\t", &sv);
        if (!app || !pr || !ix || !ti) continue;
        Hidden *e = &hid[n_hid++];
        snprintf(e->app, sizeof e->app, "%s", app);
        e->prog = atof(pr);
        e->idx = atoi(ix);
        e->title = str_dup(ti);
        e->sub = su && strcmp(su, "-") ? str_dup(su) : NULL;
    }
    fclose(f);
}
static void hid_save(void) {
    char p[512], t[520];
    hid_path(p, sizeof p);
    if (n_hid <= 0) { unlink(p); return; }
    snprintf(t, sizeof t, "%s.tmp", p);
    FILE *f = fopen(t, "w");
    if (!f) return;
    for (int i = 0; i < n_hid; i++)
        fprintf(f, "%s\t%.4f\t%d\t%s\t%s\n", hid[i].app, hid[i].prog, hid[i].idx, hid[i].title, hid[i].sub && *hid[i].sub ? hid[i].sub : "-");
    fclose(f);
    rename(t, p);
}
/* no tabs or line breaks in what is saved */
static char *hid_clean(const char *s) {
    char *d = str_dup(s ? s : "");
    for (char *c = d; *c; c++) if (*c == '\t' || *c == '\n' || *c == '\r') *c = ' ';
    return d;
}
static int hid_find(const char *app, const HomeItem *it) {
    char *t = hid_clean(it->title), *u = hid_clean(it->subtitle);
    int r = -1;
    for (int i = 0; i < n_hid && r < 0; i++)
        if (!strcmp(hid[i].app, app) && !strcmp(hid[i].title, t) && !strcmp(hid[i].sub ? hid[i].sub : "", u)) r = i;
    free(t); free(u);
    return r;
}
static void hid_del(int i) {
    free(hid[i].title); free(hid[i].sub);
    memmove(&hid[i], &hid[i + 1], (n_hid - i - 1) * sizeof hid[0]);
    n_hid--;
}
static void hid_add(const char *app, const HomeItem *it, int idx) {
    hid_load();
    if (hid_find(app, it) >= 0) return;
    if (n_hid == MAX_HID) hid_del(0); /* the oldest goes */
    Hidden *e = &hid[n_hid++];
    snprintf(e->app, sizeof e->app, "%s", app);
    e->prog = it->progress;
    e->idx = idx;
    char *t = hid_clean(it->title), *u = hid_clean(it->subtitle);
    e->title = t;
    e->sub = *u ? u : (free(u), NULL);
    hid_save();
}
/* sign-out / uninstall (called from wipe_session_traces and app_uninstall); app NULL = all apps */
void home_hidden_forget(const char *app) {
    hid_load();
    for (int i = n_hid - 1; i >= 0; i--) if (!app || !strcmp(hid[i].app, app)) hid_del(i);
    hid_save();
}

/* Indexed by the loaded app, independently of the user's tile order. */
typedef struct { const NotaApp *app; HomePreviewFn read; HomePreview data; } PreviewSlot;
static PreviewSlot previews[MAX_VIS];

static PreviewSlot *preview_for(const NotaApp *a) {
    for (int i = 0; i < MAX_VIS; i++) {
        if (!previews[i].app) previews[i].app = a;
        if (previews[i].app == a) return &previews[i];
    }
    return NULL;
}
void app_set_preview(const char *id, HomePreviewFn fn) {
    const NotaApp *a = id ? app_find(id) : NULL;
    PreviewSlot *slot = a ? preview_for(a) : NULL;
    if (slot) slot->read = fn;
}

/* Snapshot only on entry or refresh. Never hold pointers into an app's mutable row. */
static void refresh_previews(Home *h) {
    hid_load();
    h->fallback = NULL;
    for (int i = 0; i < n_vis; i++) {
        const NotaApp *a = vis[i];
        PreviewSlot *slot = preview_for(a);
        if (!slot) continue;
        HomePreview *p = &slot->data;
        memset(p, 0, sizeof *p);
        if (slot->read) slot->read(p);
        if (!a->row || p->image[0]) continue;
        HomeItem *items = NULL;
        int n = a->row(&items);
        for (int j = 0; items && j < n && j < 64; j++) {
            if (n_hid && hid_find(a->id, &items[j]) >= 0) continue;
            if (!h->fallback && a->row_open && a->shelf_label && !(a->flags & APP_ROW_LOGOS)) h->fallback = a;
            const char *image = items[j].image;
            if (image && strlen(image) < sizeof p->image) snprintf(p->image, sizeof p->image, "%s", image);
            break;
        }
    }
}

static void collect_continue(Home *h) {
    const NotaApp *app = pick_cont_app(h);
    HomeItem *all = NULL;
    int nall = home_fetch() && app && app->row ? app->row(&all) : 0;
    if (!all) nall = 0;
    /* leave out what was removed from the row - unless it has been watched again since */
    hid_load();
    const HomeItem *a[64];
    int na = 0;
    bool dirty = false;
    for (int i = 0; i < nall && na < 64; i++) {
        int k = n_hid ? hid_find(app->id, &all[i]) : -1;
        if (k >= 0) {
            if (fabs(all[i].progress - hid[k].prog) > 0.01 || (i == 0 && hid[k].idx > 0)) { hid_del(k); dirty = true; } /* watched again */
            else { if (i != hid[k].idx) { hid[k].idx = i; dirty = true; } continue; }
        }
        a[na++] = &all[i];
    }
    if (dirty) hid_save();
    if (app == h->cont_app && na == h->n_cont && h->cont) { /* every 2 s: nothing to copy when nothing changed */
        bool same = true;
        for (int i = 0; i < na && same; i++) same = item_same(&h->cont[i], a[i]);
        if (same) return;
    }
    free_continue(h);
    h->cont_app = app;
    h->cont = xcalloc(na + 1, sizeof(HomeItem));
    for (int i = 0; i < na; i++) copy_item(&h->cont[h->n_cont++], a[i]);
    if (h->col2 >= h->n_cont) h->col2 = h->n_cont ? h->n_cont - 1 : 0;
    if (h->n_cont == 0 && h->row == 1) h->row = 0;
}

/* After the update with the carousel (STATUS 105): boxes set up before it are asked once on the home screen.
   Try / Keep the grid answer for good; Later (or Back) asks again the next time the box starts. */
static bool layout_asked; /* this run */
static double home_since; /* when the home screen was last opened or came back */
static void layout_offer_done(void *ud, int idx) {
    (void)ud;
    if (idx == 0) { cfg_set("home_layout", "carousel"); cfg_set_int("home_layout_offered", 1); }
    else if (idx == 1) { cfg_set("home_layout", "grid"); cfg_set_int("home_layout_offered", 1); }
}
static void layout_offer(Screen *s, double since) {
    if (layout_asked || app_top() != s || since < 1.5) return;
    if (!cfg_int("setup_done", 0) || cfg_int("home_layout_offered", 0)) return;
    if (getenv("TVSHELL_SCRIPT") && !getenv("TVSHELL_LAYOUT_TEST")) return; /* headless UI tests: not in the way */
    layout_asked = true;
    const char *items[] = {T("Try the carousel"), T("Keep the grid"), T("Later")};
    choice_open(T("New: the apps as a carousel\nOne row where the app in focus is the biggest."),
                items, 3, 0, layout_offer_done, NULL);
}

static void home_enter(Screen *s) {
    Home *h = s->st;
    if (h->moving) save_order();
    h->moving = h->on_edit = h->editing = false;
    /* Never cross-fade a previous account's backdrop after returning from an app. */
    h->bg_url[0] = h->prev_url[0] = h->bgl_key[0] = 0;
    build_vis();
    if (h->col >= n_vis) h->col = 0;
    for (int i = 0; i < n_vis; i++) if (home_fetch() && vis[i]->row_refresh) vis[i]->row_refresh();
    refresh_previews(h);
    if (!carousel()) h->row = 0;
    collect_continue(h);
    h->refreshed = h->fetched = app_time();
    home_since = app_time();
}

static void home_resume(Screen *s) { home_enter(s); }

static void home_update(Screen *s, float dt) {
    Home *h = s->st;
    static int seen_gen = -1;
    if (seen_gen != apps_gen()) { /* apps installed/uninstalled meanwhile (e.g. downloaded in the background) */
        seen_gen = apps_gen();
        if (h->moving) save_order(); /* keep what has been moved so far */
        build_vis();
        if (h->col >= n_vis) h->col = 0;
        refresh_previews(h);
        collect_continue(h);
    }
    layout_offer(s, app_time() - home_since);
    if (h->moving || h->editing) h->wiggle += dt;
    for (int i = 0; i < n_vis; i++)
        spring_to(&h->foc[i], (h->row == 0 && h->col == i && !h->moving && !h->on_edit) || (h->moving && h->col == i) ? 1 : 0, dt, SPRING_SNAPPY);
    for (int i = 0; i < 64; i++)
        spring_to(&h->foc2[i], h->row == 1 && h->col2 == i ? 1 : 0, dt, SPRING_SNAPPY);
    h->row_anim = anim_to(h->row_anim, (float)h->row, dt, 12);
    { /* Keep all three rows visible until a fourth row needs the space */
        int r = n_vis ? h->col / grid_cols() : 0;
        float need = !carousel() && h->row == 0 && r > 2 ? (r - 2) * TILE_PITCH : 0;
        h->grid_anim = anim_to(h->grid_anim, need, dt, 12);
    }
    if (carousel() && n_vis) { /* slide so the app in focus stays on screen, near the middle once the row is long */
        float pitch = CAR_W + CAR_GAP, big = CAR_W * (1 + CAR_GROW);
        float total = n_vis * pitch - CAR_GAP + CAR_W * CAR_GROW, view = UI_W - 2 * MARGIN;
        float t = h->col * pitch - (view - big) / 2, maxs = total - view;
        if (maxs < 0) maxs = 0;
        h->cscroll = anim_to(h->cscroll, t < 0 ? 0 : t > maxs ? maxs : t, dt, 12);
    } else h->cscroll = 0;
    if (h->row == 0 && h->cont_app != pick_cont_app(h)) { h->col2 = 0; h->sx2 = 0; collect_continue(h); }
    h->bg_fade = anim_to(h->bg_fade, 1, dt, 6);
    /* the rows are fetched when the home screen opens and after playback (enter/resume); while it stays open they
       are fetched again every 5 minutes - not while nobody uses the box (screensaver, the box left on) */
    if (app_time() - h->refreshed > 2) {
        if (app_time() - h->fetched > 300 && app_time() - input_last_activity() < 600) {
            for (int i = 0; i < n_vis; i++) if (home_fetch() && vis[i]->row_refresh) vis[i]->row_refresh();
            h->fetched = app_time();
        }
        refresh_previews(h);
        collect_continue(h);
        h->refreshed = app_time();
    }
    float target = 0;
    float iw = 420, gap = 32; /* the row below the apps */
    float sel_x = h->col2 * (iw + gap);
    if (sel_x - target > UI_W - 2 * MARGIN - iw) target = sel_x - (UI_W - 2 * MARGIN - iw);
    h->sx2 = anim_to(h->sx2, target, dt, 12);
}

static const char *scene(const char *id) {
    static const char *const names[] = {
        "iptv", "channels", "plex", "drtv", "youtube", "twitch", "seerr", "music",
        "weather", "electricity", "games", "retro", "cameras", "immich", "media", "radio"
    };
    static const char *const art[] = {
        "scene-00", "scene-01", "scene-02", "scene-03", "scene-04", "scene-05", "scene-06", "scene-07",
        "scene-08", "scene-09", "scene-10", "scene-11", "scene-12", "scene-13", "scene-14", "scene-15"
    };
    for (unsigned i = 0; i < sizeof names / sizeof *names; i++)
        if (!strcmp(id, names[i])) return art[i];
    if (!strcmp(id, "jellyfin")) return art[13];
    if (!strcmp(id, "flimmer")) return art[6];
    if (!strcmp(id, "tv2")) return art[0];
    if (!strcmp(id, "peezy")) return art[5];
    if (!strcmp(id, "homeassistant")) return art[12];
    if (!strcmp(id, "tesla")) return art[2];
    return NULL;
}

Image *home_art(const char *name) {
    if (!name) return NULL;
    char path[512];
    snprintf(path, sizeof path, "%s/home/%s.jpg", asset_dir(), name);
    return img_get(path);
}

/* Both Settings and the first-run guide draw the real arrangement in miniature. */
void draw_layout_sample(float x, float y, float w, float h, bool car, float focus, float a) {
    float light = focus * a;
    focus_under(x, y, w, h, 22, light);
    fill_rrect(x, y, w, h, 22, color_alpha(C_SURFACE, a));
    img_draw_cover(home_art("coast"), x, y, w, h, 22, a);
    fill_rrect_vgrad(x, y, w, h, 22, bg_fade(0), bg_fade(a));
    float gap = w * .011f, small = (w * .93f - 6 * gap) / (car ? 8.5f : 7);
    for (int row = 0; row < (car ? 1 : 3); row++) {
        float xx = x + w * .035f;
        for (int col = 0; col < (row == 2 ? 5 : 7); col++) {
            bool big = car && col == 3;
            float ww = small * (big ? 2.5f : 1), hh = h * (car ? big ? .23f : .18f : .13f);
            float yy = y + h * (car ? .78f : .57f + row * .15f) - hh / 2;
            if (big) draw_glow(xx, yy, ww, hh, 9, 24, C_FOCUS, light);
            fill_rrect_vgrad(xx, yy, ww, hh, 9, color_alpha(C_SURFACE2, a), color_alpha(C_BG2, a));
            if (big) {
                fill_rrect(xx, yy, ww, hh, 9, color_alpha(C_FOCUS, .32f * light));
                focus_over(xx, yy, ww, hh, 9, light);
            }
            xx += ww + gap;
        }
    }
    stroke_rrect(x, y, w, h, 22, 1.5f, color_alpha(C_TEXT2, .4f * a));
    focus_over(x, y, w, h, 22, light);
}

static const HomePreview *tile_preview(const NotaApp *a) {
    static const HomePreview empty;
    PreviewSlot *slot = preview_for(a);
    return slot ? &slot->data : &empty;
}

static void draw_tile(const NotaApp *a, float x, float y, float w, float h, float f, bool car) {
    const HomePreview *p = tile_preview(a);
    bool number = *p->value, expanded = car && w > 398 && number;
    bool logo = (a->flags & APP_ROW_LOGOS) || !strcmp(a->id, "radio");
    float r = TILE_R;
    focus_under(x, y, w, h, r, f);
    fill_rrect_vgrad(x, y, w, h, r, color_mix(C_SURFACE2, C_APP(a), .15f * f), C_BG2);
    bool art = false;
    if (*p->image) {
        if (logo) art = img_draw(img_get_logo(p->image), x + w * .19f, y + 10, w * .62f, h - 68, 6, 1);
        else art = img_draw_cover(img_get(p->image), x, y, w, h, r, 1);
    }
    if (!art && (car || !number)) {
        const char *name = scene(a->id);
        if (name) art = img_draw_cover(home_art(name), x, y, w, h, r, 1);
    }
    if (art) {
        float wash = (car ? .22f : .54f) * (1 - f);
        fill_rrect_vgrad(x, y, w, h, r, bg_fade(wash), color_alpha(C_INK, logo ? .60f : .86f));
    } else if (!(a->flags & APP_SYSTEM) && !number) {
        /* Unknown packages and missing art still have an individual mark. */
        const char *name = T(a->name);
        int n = *name ? 1 : 0;
        while (n < 4 && (name[n] & 0xc0) == 0x80) n++;
        char initial[5] = {0};
        memcpy(initial, name, n);
        text_draw(F_BOLD, 76, x + 20, y + 10, color_alpha(C_TEXT2, .62f), AL_LEFT, initial);
    }
    stroke_rrect(x, y, w, h, r, 1.5f, color_alpha(C_TEXT2, .23f));
    focus_over(x, y, w, h, r, f);
    Color ink = color_mix(C_TEXT, C_FOCUS, f);
    float pad = expanded ? 36 : 20;
    text_draw_clip(expanded ? F_BOLD : F_SEMI, expanded ? 38 : 30, x + pad,
                   expanded ? y + 28 : y + h - 52, w - 2 * pad, ink, AL_LEFT, T(a->name));
    if (!number) return;
    bool hours = expanded && p->next[0][0];
    float available = w - 2 * pad - (hours ? 140 : 0);
    float size = expanded ? 132 : 80;
    if (text_width(F_REG, size, p->value) > available) size = 52;
    if (text_width(F_REG, size, p->value) > available) size = 38;
    text_draw_clip(F_REG, size, x + pad, y + (expanded ? 138 : (h - 48) / 2) - size / 2,
                   available, ink, AL_LEFT, p->value);
    if (hours) {
        fill_rect(x + w - 166, y + 84, 1, 108, color_alpha(C_TEXT2, .55f));
        for (int j = 0; j < 3; j++)
            text_draw_clip(F_REG, 26, x + w - 28, y + 82 + 37 * j, 126, C_TEXT, AL_RIGHT, p->next[j]);
    }
}

static void draw_shelf(Home *h, const NotaApp *a) {
    bool car = carousel();
    float x = 68, y = car ? 204 : 170;
    const HomePreview *p = tile_preview(a);
    if (*p->headline) {
        text_draw(F_REG, 34, x, y, C_TEXT2, AL_LEFT, T(a->name));
        text_draw_clip(F_REG, 92, x - 3, y + 48, 1320, C_TEXT, AL_LEFT, p->headline);
        text_draw_clip(F_REG, 34, x, y + 158, 1280, C_TEXT2, AL_LEFT, p->detail);
        return;
    }
    if (a->draw_shelf && a->draw_shelf(x, y)) return; /* the app's own (e.g. what is playing in Music) */
    /* No live summary yet. Keep the description useful before sign-in. */
    text_draw_clip(F_REG, 88, x - 3, y + 16, 1350, C_TEXT, AL_LEFT, T(a->name));
    text_draw_wrap(F_REG, 34, x, y + 122, 1100, 2, 42, C_TEXT2, T(a->desc));
    if (!strcmp(a->id, "settings")) {
        char info[160];
        const char *ip = app_ip();
        snprintf(info, sizeof info, "NotaTV %s   ·   %s", TV_VERSION, ip[0] ? ip : T("No network connection"));
        text_draw(F_REG, 26, x, y + 222, C_TEXT3, AL_LEFT, info);
    }
    int nu = !strcmp(a->id, "appstore") ? appcat_updates() : 0;
    if (nu > 0) {
        char t[96];
        snprintf(t, sizeof t, nu == 1 ? T("1 app has an update") : T("%d apps have an update"), nu);
        text_draw(F_SEMI, 26, x, y + 222, C_ACCENT, AL_LEFT, t);
    }
}

static void home_draw(Screen *s) {
    Home *h = s->st;
    if (!n_vis) { draw_background(); draw_topbar("NotaTV"); return; }
    const NotaApp *focus_app = vis[h->col], *fa = focus_app;
    /* top shelf: Plex/YouTube show what you can continue (follows the choice in the row) */
    char want[512] = "";
    HomeItem *shelf_it = NULL;
    if ((h->cont_app == focus_app || h->row) && h->n_cont && !h->cont_app->draw_shelf) {
        shelf_it = &h->cont[h->row == 1 && h->col2 < h->n_cont ? h->col2 : 0];
        if (shelf_it->image && strlen(shelf_it->image) < sizeof want) snprintf(want, sizeof want, "%s", shelf_it->image);
    }
    const HomePreview *p = tile_preview(fa);
    if (!shelf_it && !want[0] && *p->image && !(fa->flags & APP_ROW_LOGOS) && strcmp(fa->id, "radio"))
        snprintf(want, sizeof want, "%s", p->image);
    const char *fallback = scene(fa->id);
    if (!fallback || !strcmp(fa->id, "weather")) fallback = "coast";
    if (!want[0]) snprintf(want, sizeof want, "%s/home/%s.jpg", asset_dir(), fallback);
    /* Let quick key repeats pass without opening a new backdrop for each tile. */
    if (strcmp(want, h->pend_url)) { snprintf(h->pend_url, sizeof h->pend_url, "%s", want); h->pend_t = app_time(); }
    if (!h->bg_url[0] || (strcmp(want, h->bg_url) && app_time() - h->pend_t >= .15)) {
        snprintf(h->prev_url, sizeof h->prev_url, "%s", h->bg_url);
        snprintf(h->bg_url, sizeof h->bg_url, "%s", want);
        h->bg_fade = 0;
    }
    bool car = carousel();
    float top_h = car ? 774 : 554;
    Image *ni = img_get(h->bg_url);
    if (img_state(ni) == IMG_FAILED) ni = home_art(fallback);
    bool ready = img_state(ni) == IMG_READY;
    if (!ready) h->bg_fade = 0;
    float fade = h->bg_fade;
    if (!h->bgl) { h->bgl = layer_new(UI_W, UI_H); layer_set_opaque(h->bgl, true); }
    char key[600];
    snprintf(key, sizeof key, "%s|%d|%s|%d", h->bg_url, ready, fa->id, car);
    bool settled = fade > .995f && h->bgl_fade > .995f;
    if ((!layer_valid(h->bgl) || strcmp(key, h->bgl_key) || !settled) && layer_begin(h->bgl)) {
        draw_background();
        if (fade < .995f && h->prev_url[0])
            img_draw_cover(img_get(h->prev_url), 0, 0, UI_W, top_h, 0, 1);
        bool drawn = img_draw_cover(ni, 0, 0, UI_W, top_h, 0, fade);
        /* Keep the title legible even on white posters. The coast has a dark sky already. */
        bool weather = !strcmp(fa->id, "weather");
        if (weather) fill_hgrad(0, 0, 780, top_h, C_BG, bg_fade(0));
        else {
            fill_hgrad(0, 0, 1150, top_h, C_BG, bg_fade(.66f));
            fill_hgrad(1150, 0, 700, top_h, bg_fade(.66f), bg_fade(0));
        }
        fill_vgrad(0, 0, UI_W, 185, bg_fade(.55f), bg_fade(0));
        fill_vgrad(0, top_h - 172, UI_W, 172, bg_fade(0), C_BG);
        fill_rect(0, top_h, UI_W, UI_H - top_h, C_BG);
        layer_end(h->bgl);
        snprintf(h->bgl_key, sizeof h->bgl_key, "%s", key);
        h->bgl_fade = drawn ? fade : 0;
    }
    if (layer_valid(h->bgl)) layer_draw(h->bgl, 0, 0, 1);
    else draw_background();
    draw_topbar("NotaTV");
    home_overlay_limit(370);
    const char *ip = app_ip();
    if (!ip[0]) draw_icon(ICON_WIFI, UI_W - 330, 82, 34, C_DANGER); /* only when there is no network */
    { /* the button for the control center by the clock: ↑ from the first row of apps */
        float f = focus_amt("home_cc", h->on_edit && !h->editing), fc = f < 0 ? 0 : f > 1 ? 1 : f;
        float cx = UI_W - 250, cy = 79, r = 29 * (1 + 0.06f * f);
        if (fc > 0.01f) draw_shadow(cx - r, cy - r, 2 * r, 2 * r, r, 16, fc);
        fill_circle(cx, cy, r, color_mix(bg_fade(.60f), C_FOCUS, fc));
        Color g = color_mix(C_TEXT, C_INK, fc); /* two sliders */
        fill_rrect(cx - 14, cy - 8.5f, 28, 3, 1.5f, g);
        fill_rrect(cx - 14, cy + 5.5f, 28, 3, 1.5f, g);
        fill_circle(cx + 6, cy - 7, 5.5f, g);
        fill_circle(cx - 6, cy + 7, 5.5f, g);
    }
    if (h->editing && !h->moving) { /* "Done", reached with ↑ from the first row of apps */
        const char *l = T("Done");
        float right = carousel() ? UI_W - MARGIN : MARGIN + grid_cols() * (TILE_W + TILE_GAP) - TILE_GAP; /* over the apps' right edge */
        float w = text_width(F_SEMI, 24, l) + 48, bx = right - w, by = car ? apps_top() - 78 - home_shift(h) : APPS_Y - 66; /* grid: in the banner's corner */
        if (!car) fill_rrect(bx, by, w, 50, 25, bg_fade(.85f)); /* readable on top of the banner's image */
        draw_chips(bx, by, &l, 1, h->on_edit ? 0 : -1);
        text_draw(F_REG, 22, bx - 24, by + 12, C_TEXT2, AL_RIGHT,
                      h->row == 1 ? T("OK removes it from the row  ·  Back: done") : T("OK picks up the app to move it  ·  Back: done"));
    }

    float shift = home_shift(h);
    float shelf_bottom = car ? apps_top() - 20 - shift : FADE_T; /* nothing from the banner reaches the rows */
    clip_push(0, 150, UI_W, shelf_bottom > 150 ? shelf_bottom - 150 : 0);
    bool shelf_vis = h->row_anim < 0.2f; /* the row below the apps scrolls up over the top */
    if (shelf_vis && shelf_it) { /* big image behind: the title of what you can continue */
        float x = 68, y = car ? 210 : 160;
        text_draw(F_BOLD, 24, x, y, C_TEXT2, AL_LEFT,
                  T(fa->shelf_label ? fa->shelf_label : fa->name));
        int tl = text_draw_wrap(F_BOLD, 60, x, y + 40, 1100, 2, 70, C_TEXT, shelf_it->title ? shelf_it->title : "");
        float sy = y + 40 + tl * 70 + 10;
        if (shelf_it->subtitle) { text_draw_clip(F_REG, 30, x, sy, 1100, C_TEXT2, AL_LEFT, shelf_it->subtitle); sy += 50; }
        if (shelf_it->progress > 0) {
            fill_rrect(x, sy + 6, 420, 6, 3, RGBA(255, 255, 255, 60));
            fill_rrect(x, sy + 6, 420 * (float)shelf_it->progress, 6, 3, C_TEXT);
        }
    } else if (shelf_vis) draw_shelf(h, focus_app);
    clip_pop();

    /* At rest the previous row ends 20 px above the grid. Keep that strip clear. */
    float grid_clip = h->grid_anim > 1 ? APPS_Y - 18 : FADE_T;
    if (!car) clip_push(0, grid_clip, UI_W, UI_H - grid_clip);
    int focus_i = -1; /* the focused tile is drawn last, on top of its neighbours */
    for (int pass = 0; pass < 2; pass++)
    for (int i = 0; i < n_vis; i++) {
        const NotaApp *a = vis[i];
        float f = h->foc[i].x, fc = f < 0 ? 0 : f > 1 ? 1 : f;
        bool top = fc > 0.02f && (focus_i < 0 || focus_i == i);
        if (pass == 0 && top) { focus_i = i; continue; }
        if (pass == 1 && i != focus_i) continue;
        TileGeo tg = tile_geo(h, i);
        if (tg.cy - tg.h > UI_H || tg.cy + tg.h + 60 < (car ? 0 : FADE_T) || tg.cx + tg.w / 2 < 0 || tg.cx - tg.w / 2 > UI_W) continue;
        float w = tg.w, hh = tg.h, cx = tg.cx, cy = tg.cy;
        float x = cx - w / 2, y = cy - hh / 2;
        bool mv = h->moving && i == h->col;
        if (mv) y -= 10 + 4 * sinf(h->wiggle * 6); /* picked up: lifted and bobbing */
        bool ready = h->editing && !h->moving && !h->on_edit && h->row == 0 && i == h->col; /* edit mode: this one can be picked up */
        if (ready) x += 2.5f * sinf(h->wiggle * 11); /* a small shake */
        draw_tile(a, x, y, w, hh, fc, car);
        if (mv) stroke_rrect(x - 5, y - 5, w + 10, hh + 10, TILE_R + 5, 3, C_ACCENT);
        else if (ready) stroke_rrect(x - 5, y - 5, w + 10, hh + 10, TILE_R + 5, 3, color_alpha(C_ACCENT, 0.55f + 0.4f * sinf(h->wiggle * 4)));
        if (!strcmp(a->id, "appstore") && appcat_updates() > 0) { /* updates waiting: a small badge with the count */
            char nb[8];
            snprintf(nb, sizeof nb, "%d", appcat_updates());
            float bs = 40, bx = x + w - bs * 0.7f, by = y - bs * 0.3f;
            float bw = bs + (strlen(nb) > 1 ? text_width(F_BOLD, 24, nb) - 14 : 0);
            fill_rrect(bx - (bw - bs) / 2, by, bw, bs, bs / 2, C_ACCENT);
            text_draw(F_BOLD, 24, bx + bs / 2, by + 7, C_INK, AL_CENTER, nb);
        }
    }
    if (!car) clip_pop();

    if (h->moving) {
        text_draw(F_REG, 26, UI_W / 2, car ? UI_H - 70 : APPS_Y - 70, C_TEXT, AL_CENTER, T("Move with the arrows · OK when you are done"));
        return;
    }
    if (home_rows() && h->n_cont > 0) {
        /* carousel: under the names of the big tiles; it peeks in at the bottom until you move down to it */
        float ry = CONT_Y - shift;
        text_draw(F_SEMI, 30, MARGIN, ry - 48, h->row == 1 ? C_TEXT : C_TEXT2, AL_LEFT, cont_title(h->cont_app));
        clip_push(0, ry - 20, UI_W, 420);
        float iw = 420, ih = 236, gap2 = 32;
        for (int i = 0; i < h->n_cont; i++) {
            HomeItem *it = &h->cont[i];
            float x = MARGIN + i * (iw + gap2) - h->sx2, y = ry;
            if (x > UI_W || x + iw < 0) continue;
            bool f = h->row == 1 && h->col2 == i;
            float fs = i < 64 ? h->foc2[i].x : (f ? 1 : 0), fc = fs < 0 ? 0 : fs > 1 ? 1 : fs;
            float sc = 1 + 0.07f * fs;
            float w = iw * sc, hh = ih * sc;
            float xx = x - (w - iw) / 2, yy = y - (hh - ih) / 2 - 4 * fs;
            focus_under(xx, yy, w, hh, 18, fc);
            bool logo = h->cont_app && (h->cont_app->flags & APP_ROW_LOGOS); /* channel logos: cleaned, on the dark card */
            fill_rrect(xx, yy, w, hh, 18, logo ? color_mix(C_SURFACE, C_SURFACE2, fc) : C_SURFACE);
            Image *im = logo ? img_get_logo(it->image) : img_get(it->image);
            if (logo ? !img_draw(im, xx + w * 0.2f, yy + hh * 0.16f, w * 0.6f, hh * 0.42f, 12, 1) : !img_draw_cover(im, xx, yy, w, hh, 18, 1)) {
                /* no logo (none, still loading or not readable): the name on a logo card, otherwise the app's icon */
                if (logo && it->title && *it->title)
                    text_draw_wrap(F_BOLD, 34, xx + 28, yy + hh / 2 - 44, w - 56, 2, 42, C_TEXT2, it->title);
                else draw_icon(h->cont_app ? h->cont_app->icon : ICON_TV, xx + w / 2, yy + hh / 2 - 20, 70, C_TEXT3);
            }
            if (it->progress > 0) {
                fill_rrect(xx + 14, yy + hh - 16, w - 28, 6, 3, RGBA(0, 0, 0, 150));
                fill_rrect(xx + 14, yy + hh - 16, (w - 28) * (float)it->progress, 6, 3, C_TEXT);
            }
            if (!logo && fc < 0.99f) fill_rrect(xx, yy, w, hh, 18, RGBA(0, 0, 0, (uint8_t)(70 * (1 - fc)))); /* only the focused one is bright */
            stroke_rrect(xx, yy, w, hh, 18, 1.5f, RGBA(255, 255, 255, (uint8_t)(18 + 40 * fc)));
            focus_over(xx, yy, w, hh, 18, fc);
            /* title under the tile (like in Plex) - no text on the image */
            text_draw_clip(F_SEMI, 25, x, y + ih + 16, iw, f ? C_TEXT : C_TEXT2, AL_LEFT, it->title ? it->title : "");
            if (it->subtitle) text_draw_clip(F_REG, 22, x, y + ih + 48, iw, C_TEXT3, AL_LEFT, it->subtitle);
        }
        clip_pop();
    }
}

/* Green on an item in the row below the apps: remove it from the row (until it is watched again) */
static Home *rm_home;
static HomeItem rm_item;
static char rm_app[32];
static int rm_idx;
static void remove_cb(void *ud, bool yes) {
    (void)ud;
    if (yes && rm_home) {
        hid_add(rm_app, &rm_item, rm_idx);
        free_continue(rm_home); /* collected again without it */
        refresh_previews(rm_home);
        collect_continue(rm_home);
        rm_home->bg_url[0] = rm_home->prev_url[0] = 0;
    }
    free(rm_item.title); free(rm_item.subtitle);
    rm_item = (HomeItem){0};
}
static void remove_ask(Home *h) {
    const HomeItem *it = &h->cont[h->col2];
    free(rm_item.title); free(rm_item.subtitle);
    rm_item = (HomeItem){str_dup(it->title), str_dup(it->subtitle), NULL, NULL, it->progress, NULL};
    snprintf(rm_app, sizeof rm_app, "%s", h->cont_app->id);
    /* its place in the app's own list (the row on screen leaves out what is removed) */
    HomeItem *all = NULL;
    int nall = h->cont_app->row ? h->cont_app->row(&all) : 0;
    rm_idx = h->col2;
    for (int i = 0; all && i < nall; i++)
        if (str_same(all[i].title, it->title) && str_same(all[i].subtitle, it->subtitle)) { rm_idx = i; break; }
    rm_home = h;
    char title[256];
    snprintf(title, sizeof title, T("Remove \"%s\" from the row?"), it->title ? it->title : "");
    confirm_open(title, T("It comes back by itself when you watch it again."), T("Remove"), T("Cancel"), remove_cb, NULL);
}

static bool home_input(Screen *s, const InputEvent *ev) {
    Home *h = s->st;
    if (h->on_edit) { /* the "Edit home screen" button has focus */
        switch (ev->a) {
        case A_OK:
            if (ev->repeat) return true;
            h->on_edit = false;
            if (h->editing) h->editing = false;
            else quick_open();
            return true;
        case A_DOWN: case A_BACK: h->on_edit = false; return true;
        case A_HOME: h->on_edit = h->editing = false; return true;
        case A_LEFT: case A_RIGHT: case A_UP: return true;
        default: break;
        }
    }
    if (h->moving) { /* move mode: the arrows move the tile, OK/Back/Home put it down */
        int cols = grid_cols(), to = h->col;
        switch (ev->a) {
        case A_LEFT: to = h->col - 1; break;
        case A_RIGHT: to = h->col + 1; break;
        case A_UP: if (h->col >= cols) to = h->col - cols; break;
        case A_DOWN: if (h->col / cols + 1 < grid_rows()) to = h->col + cols < n_vis ? h->col + cols : n_vis - 1; break;
        case A_OK: case A_INFO: case A_BACK: case A_HOME:
            h->moving = false;
            save_order();
            return true;
        case A_MENU: return true;
        default: return false;
        }
        if (to >= 0 && to < n_vis && to != h->col) {
            move_tile(h->col, to);
            Spring f = h->foc[h->col]; h->foc[h->col] = h->foc[to]; h->foc[to] = f; /* the focus glow moves with it */
            h->col = to;
        }
        return true;
    }
    switch (ev->a) {
    case A_LEFT:
        if (h->row == 0) { h->col = n_vis ? (h->col + n_vis - 1) % n_vis : 0; h->keep_row = false; }
        else if (h->col2 > 0) h->col2--;
        return true;
    case A_RIGHT:
        if (h->row == 0) { h->col = n_vis ? (h->col + 1) % n_vis : 0; h->keep_row = false; }
        else if (h->col2 < h->n_cont - 1) h->col2++;
        return true;
    case A_DOWN:
        if (h->row == 0) {
            int cols = grid_cols();
            if (h->col / cols + 1 < grid_rows()) { h->col = h->col + cols < n_vis ? h->col + cols : n_vis - 1; h->keep_row = true; }
            else if (home_rows() && h->n_cont > 0) h->row = 1;
        }
        return true;
    case A_UP:
        if (h->row == 1) h->row = 0;
        else if (h->col >= grid_cols()) { h->col -= grid_cols(); h->keep_row = false; }
        else h->on_edit = true;
        return true;
    case A_OK:
        if (h->editing) { /* edit mode: pick up the app / remove the item instead of opening it */
            if (ev->repeat) return true;
            if (h->row == 0 && n_vis > 1) { h->moving = true; h->wiggle = 0; }
            else if (h->row == 1 && h->col2 < h->n_cont && h->cont_app) remove_ask(h);
            return true;
        }
        if (h->row == 0 && !n_vis) return true; /* no app on the home screen */
        if (h->row == 0) {
            /* the app grows out of its tile (and shrinks back into it on Back) */
            TileGeo tg = tile_geo(h, h->col);
            app_set_origin(tg.cx - tg.w / 2, tg.cy - tg.h / 2, tg.w, tg.h, tg.r);
            Screen *sc2 = vis[h->col]->open ? vis[h->col]->open() : NULL;
            if (sc2) stats_app_enter(vis[h->col]->id);
            if (sc2) app_push(sc2);
        } else if (h->col2 < h->n_cont && h->cont_app && h->cont_app->row_open) {
            float iw = 420, ih = 236, sc = 1.07f;
            float x = MARGIN + h->col2 * (iw + 32) - h->sx2, y = CONT_Y - home_shift(h);
            app_set_origin(x - iw * (sc - 1) / 2, y - ih * (sc - 1) / 2 - 4, iw * sc, ih * sc, 18);
            stats_app_enter(h->cont_app->id);
            h->cont_app->row_open(&h->cont[h->col2], h->col2);
        }
        return true;
    case A_INFO: /* green: pick up the tile to move it (LG CEC has no real "held OK", see STATUS) */
        if (h->row == 0 && n_vis > 1 && !ev->repeat) { h->moving = true; h->wiggle = 0; }
        else if (h->row == 1 && h->col2 < h->n_cont && h->cont_app && !ev->repeat) remove_ask(h);
        return true;
    case A_MENU:
        power_menu_open();
        return true;
    case A_BACK: case A_HOME:
        if (h->editing) { h->editing = false; if (ev->a == A_BACK) return true; }
        h->row = 0;
        h->col = 0;
        h->keep_row = false;
        return true;
    default:
        return false;
    }
}

static Home *home_st;
void home_begin_edit(void) { if (home_st) { home_st->editing = true; home_st->on_edit = false; } }

Screen *home_screen(void) {
    Screen *s = calloc(1, sizeof *s);
    s->name = "home";
    s->st = home_st = xcalloc(1, sizeof(Home));
    s->enter = home_enter;
    s->resume = home_resume;
    s->update = home_update;
    s->draw = home_draw;
    s->input = home_input;
    return s;
}

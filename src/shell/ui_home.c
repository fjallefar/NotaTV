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

/* the phone page shows the same apps in the same order */
const NotaApp *home_app_at(int i) { return i >= 0 && i < n_vis ? vis[i] : NULL; }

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

/* The look of the home screen (docs/plan-redesign.md, "07 Sidelys"): the app in focus decides the photograph behind
   everything and what is told about it. The apps are a list at the left with the text at the bottom right, or a grid
   (Settings -> Home screen -> Layout) with the text above it. The small picture is the app's own and never changes:
   that is how you find it. What the app has right now is shown large. */
#define LIST_X 83.0f       /* the small pictures' left edge */
#define NAME_X 353.0f
#define ROW_PITCH 115.5f
#define ROW_TOP 232.5f     /* center of the first row */
#define ROW_EXTRA 9.5f     /* air above and below the app in focus */
#define FOCUS_SLOT 3       /* a long list moves past the focus, which stays in the fourth place */
#define THUMB_W 239.0f
#define THUMB_H 95.0f
#define LIST_PANEL_X 634.0f
#define PANEL_X (grid ? LIST_X : LIST_PANEL_X)
#define PANEL_W (grid ? 1000.0f : 1200.0f)
#define PANEL_LABEL 761.0f /* centers of the lines at the bottom right */
#define PANEL_TITLE 834.0f
#define PANEL_BAR 902.0f
#define PANEL_LINE 958.0f
#define GRID_UP 566.0f     /* the same lines this much higher when the grid is below them */
#define GRID_COLS 6
#define GRID_TOP 446.0f
#define TILE_W 270.0f
#define TILE_H 146.0f
#define TILE_GAP 26.8f
#define TILE_PITCH 213.0f  /* the tile, its name and air */
static bool grid; /* read once per frame */
static float up(float y) { return grid ? y - GRID_UP : y; }

typedef struct {
    int row, col, col2;    /* row 1: the panel at the right has focus, col2 = the item in it */
    float pos;             /* the place in the list that is at the focus, follows col (wraps around) */
    HomeItem *cont;        /* what the app in focus can continue */
    int n_cont;
    const NotaApp *cont_app;
    double refreshed, fetched;
    /* the photograph behind everything */
    char bg_url[512], pend_url[512];
    int bg_gen;            /* forget_gen when bg was painted */
    double pend_t; /* when the focus reached the image in pend_url */
    Backdrop bg;
    bool bg_there;     /* the picture on screen belongs to the app (and title) in focus */
    float told;        /* 0..1: the text about it, which comes and goes together with the picture */
    bool moving;       /* move mode: the arrows move the app in focus, OK/Back ends it */
    /* Edit mode ("Edit home screen" in the control center): OK on an app picks it up to move it, OK on an item at the
       right asks to remove it, Back ends it. Green is a shortcut (LG CEC has no real "held OK") */
    bool editing;
    float wiggle;
    float scroll;      /* grid: rows scrolled past, animated */
} Home;

void home_overlay_limit(float x, float right); /* main.c */

/* a list longer than the screen goes round; a short one stands still and the focus moves in it */
static bool list_wraps(void) { return n_vis > 7; }
/* how many places row i is below the focus (negative: above) */
static float row_offset(const Home *h, int i) {
    float d = i - h->pos;
    if (list_wraps()) {
        d = fmodf(d, n_vis);
        if (d > n_vis / 2.0f) d -= n_vis;
        else if (d < -n_vis / 2.0f) d += n_vis;
    }
    return d;
}
typedef struct { float cy, f, a; } RowGeo; /* center, focus 0..1, opacity */
static RowGeo row_geo(const Home *h, int i) {
    float d = row_offset(h, i), side = d < -1 ? -1 : d > 1 ? 1 : d;
    RowGeo g;
    g.f = fabsf(d) < 1 ? 1 - fabsf(d) : 0;
    if (list_wraps()) {
        g.cy = ROW_TOP + (FOCUS_SLOT + d) * ROW_PITCH + ROW_EXTRA * (1 + side);
        float out = fabsf(d) - FOCUS_SLOT;
        g.a = out <= 0 ? 1 : out >= .8f ? 0 : 1 - out / .8f;
    } else {
        g.cy = ROW_TOP + i * ROW_PITCH + ROW_EXTRA * (1 + side);
        g.a = 1;
    }
    return g;
}

static int grid_rows(void) { return (n_vis + GRID_COLS - 1) / GRID_COLS; }
/* the row at the top: the one in focus is kept in the middle of the three on screen */
static float grid_target(const Home *h) {
    int last = grid_rows() - 3, first = h->col / GRID_COLS - 1;
    if (first > last) first = last;
    return first < 0 ? 0 : first;
}
static void tile_pos(const Home *h, int i, float *x, float *y) {
    *x = LIST_X + (i % GRID_COLS) * (TILE_W + TILE_GAP);
    *y = GRID_TOP + (i / GRID_COLS - h->scroll) * TILE_PITCH;
}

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
static int forget_gen; /* counted up at every sign-out and uninstall */
void home_hidden_forget(const char *app) {
    forget_gen++;
    again_forget(app);
    hid_load();
    for (int i = n_hid - 1; i >= 0; i--) if (!app || !strcmp(hid[i].app, app)) hid_del(i);
    hid_save();
}

/* Indexed by the loaded app, independently of the user's order. */
typedef struct {
    const NotaApp *app;
    HomePreviewFn read;
    HomePreview data;
    HomePanelFn fill;
    HomeChartFn chart;
    HomePanel panel;
    bool panel_ok;
} PreviewSlot;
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
void app_set_panel(const char *id, HomePanelFn fill, HomeChartFn chart) {
    const NotaApp *a = id ? app_find(id) : NULL;
    PreviewSlot *slot = a ? preview_for(a) : NULL;
    if (slot) { slot->fill = fill; slot->chart = chart; }
}
/* the home screen writes this app's number at the top itself, so its own overlay is left out there (main.c) */
bool home_has_status(const char *id) {
    for (int i = 0; i < MAX_VIS && previews[i].app; i++)
        if (previews[i].fill && !strcmp(previews[i].app->id, id)) return true;
    return false;
}

/* Settings -> Apps -> <app> -> "Show on the home screen": every app with a row has it */
bool home_row_on(const NotaApp *a) {
    if (!a || !a->row) return false;
    char key[48];
    snprintf(key, sizeof key, "home_row_%s", a->id);
    return cfg_int(key, !(a->flags & APP_ROW_ASK));
}
static void fetch_rows(void) {
    for (int i = 0; i < n_vis; i++) if (vis[i]->row_refresh && home_row_on(vis[i])) vis[i]->row_refresh();
}

/* Snapshot only on entry or refresh. Never hold pointers into an app's mutable row. */
static void refresh_previews(void) {
    hid_load();
    for (int i = 0; i < n_vis; i++) {
        const NotaApp *a = vis[i];
        PreviewSlot *slot = preview_for(a);
        if (!slot) continue;
        slot->panel = (HomePanel){.progress = -1, .mark = -1};
        slot->panel_ok = slot->fill && slot->fill(&slot->panel);
        HomePreview *p = &slot->data;
        memset(p, 0, sizeof *p);
        if (slot->read) slot->read(p);
        if (!home_row_on(a) || p->image[0]) continue;
        HomeItem *items = NULL;
        int n = a->row(&items);
        for (int j = 0; items && j < n && j < 64; j++) {
            if (n_hid && hid_find(a->id, &items[j]) >= 0) continue;
            const char *image = items[j].image;
            if (image && strlen(image) < sizeof p->image) snprintf(p->image, sizeof p->image, "%s", image);
            break;
        }
    }
}

/* the film you left with Home (again.c) comes first in its app's row, with its last frame as the picture */
#define AGAIN_KEY "home:again"
static bool is_again(const HomeItem *it) { return it->key && !strcmp(it->key, AGAIN_KEY); }
static bool again_item(const NotaApp *app, HomeItem *it) {
    const Again *g = again_get();
    if (!g || !app || strcmp(g->app, app->id)) return false;
    *it = (HomeItem){.title = g->title, .subtitle = g->subtitle, .image = g->still, .key = (char *)AGAIN_KEY,
                     .progress = g->dur > 0 ? g->pos / g->dur : 0};
    return true;
}

static void collect_continue(Home *h) {
    const NotaApp *app = n_vis ? vis[h->col] : NULL;
    HomeItem left;
    bool has_left = again_item(app, &left);
    HomeItem *all = NULL;
    int nall = home_row_on(app) ? app->row(&all) : 0;
    if (!all) nall = 0;
    /* leave out what was removed from the row - unless it has been watched again since */
    hid_load();
    const HomeItem *a[64];
    int na = 0;
    bool dirty = false;
    if (has_left) a[na++] = &left;
    for (int i = 0; i < nall && na < 64; i++) {
        /* the app has it too, with the place its server knows. In the row an episode is "Series · S1 E2" with its name
           below, in the player the other way round */
        if (has_left && ((str_same(all[i].title, left.title) && str_same(all[i].subtitle, left.subtitle)) ||
                         (str_same(all[i].title, left.subtitle) && str_same(all[i].subtitle, left.title)) ||
                         (str_same(all[i].title, left.title) && fabs(all[i].progress - left.progress) < .02))) {
            left.title = all[i].title;
            left.subtitle = all[i].subtitle;
            left.logo = all[i].logo;
            if (!left.image) left.image = all[i].image;
            continue;
        }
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

static void read_layout(void) { grid = !strcmp(cfg_get("home_view", "list"), "grid"); }
static void home_enter(Screen *s) {
    Home *h = s->st;
    read_layout();
    if (h->moving) save_order();
    h->moving = h->editing = false;
    if (h->bg_gen != forget_gen) { /* an account's picture never stays after a sign-out; otherwise it is there at once */
        h->bg_gen = forget_gen;
        h->bg_url[0] = 0;
        backdrop_reset(&h->bg);
    }
    build_vis();
    if (h->col >= n_vis) h->col = 0;
    fetch_rows();
    refresh_previews();
    h->pos = h->col;
    h->scroll = grid_target(h);
    collect_continue(h);
    h->refreshed = h->fetched = app_time();
}

static bool has_items(const Home *h);
static void show_again(Home *h) {
    for (int i = 0; i < n_vis; i++) if (again_get() && !strcmp(vis[i]->id, again_get()->app)) h->col = i;
    h->pos = h->col;
    h->scroll = grid_target(h);
    h->col2 = 0;
    collect_continue(h);
    h->row = again_get() && has_items(h);
    h->told = 1;
    h->bg.cut = true;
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
        refresh_previews();
        collect_continue(h);
    }
    if (h->moving || h->editing) h->wiggle += dt;
    if (n_vis) { /* the shortest way round */
        float d = row_offset(h, h->col);
        h->pos = h->col - anim_to(d, 0, dt, 14);
    }
    h->scroll = anim_to(h->scroll, grid_target(h), dt, 12);
    if (!h->bg.cut) h->told = anim_to(h->told, h->bg_there ? 1 : 0, dt, h->bg_there ? 9 : 22);
    if (h->row == 0 && h->cont_app != (n_vis ? vis[h->col] : NULL)) { h->col2 = 0; collect_continue(h); }
    /* the rows are fetched when the home screen opens and after playback (enter/resume); while it stays open they
       are fetched again every 5 minutes - not while nobody uses the box (screensaver, the box left on) */
    /* just after a fetch the answers are on their way: look more often, so the titles show as soon as they are here */
    if (app_time() - h->refreshed > (app_time() - h->fetched < 10 ? .4 : 2)) {
        if (app_time() - h->fetched > 300 && app_time() - input_last_activity() < 600) {
            fetch_rows();
            h->fetched = app_time();
        }
        refresh_previews();
        collect_continue(h);
        h->refreshed = app_time();
    }
}

Image *home_art(const char *name) {
    if (!name) return NULL;
    char path[512];
    snprintf(path, sizeof path, "%s/home/%s.jpg", asset_dir(), name);
    return img_get(path);
}

static const HomePreview *tile_preview(const NotaApp *a) {
    static const HomePreview empty;
    PreviewSlot *slot = preview_for(a);
    return slot ? &slot->data : &empty;
}

static Color ht(float a) { return color_alpha(HOME_TEXT, a); }
static float told = 1; /* Home.told while the text is drawn */
static Color pt(float a) { return ht(a * told); }
static Color hd(float a) { return color_alpha(HOME_DARK, a); }
/* one line of text with its middle at cy */
static float line(FontId f, float size, float x, float cy, float maxw, Color c, const char *s) {
    return text_draw_clip(f, size, x, cy - size * .5f, maxw, c, AL_LEFT, s);
}
static bool glyph(const char *name, float x, float cy, float w, float h, float a) {
    char path[512];
    snprintf(path, sizeof path, "%s/home/%s.png", asset_dir(), name);
    return img_draw(img_get(path), x, cy - h / 2, w, h, 0, a);
}
static const struct { const char *name; float w, h; } status_icons[] = {{"cloud", 38, 26}, {"bolt", 20, 30}, {"car", 48, 28}};
#define N_STATUS (int)(sizeof status_icons / sizeof status_icons[0])
/* returns the width */
static float status_icon(const char *name, float x, float cy, float a) {
    for (int i = 0; i < N_STATUS; i++)
        if (!strcmp(name, status_icons[i].name)) {
            char file[32];
            snprintf(file, sizeof file, "icon-%s", name);
            glyph(file, x, cy, status_icons[i].w, status_icons[i].h, a);
            return status_icons[i].w;
        }
    return 0;
}

/* The app's own photograph: assets/home/bg-<id>.jpg behind everything, thumb-<id>.jpg small. An app without them
   (new in the App Store) gets the coast. Asked for in every frame, so the file is looked for once per id. */
bool home_photo_id(const char *id, const char *kind, char *buf, size_t n) {
    static struct { char id[32]; bool has; } seen[MAX_VIS];
    static int n_seen;
    int i = 0;
    while (i < n_seen && strcmp(seen[i].id, id)) i++;
    if (i == n_seen) {
        if (n_seen == MAX_VIS) i = n_seen = 0;
        char path[512];
        snprintf(path, sizeof path, "%s/home/bg-%s.jpg", asset_dir(), id);
        snprintf(seen[i].id, sizeof seen[i].id, "%s", id);
        seen[i].has = access(path, R_OK) == 0;
        n_seen++;
    }
    if (seen[i].has) snprintf(buf, n, "%s-%s", kind, id);
    return seen[i].has;
}
const char *home_photo(const NotaApp *a, const char *kind, char *buf, size_t n) {
    if (!a || !home_photo_id(a->id, kind, buf, n)) snprintf(buf, n, "coast");
    return buf;
}

static bool thumbs_there; /* in the last frame */
bool home_pictures_there(void) { return thumbs_there; }
/* the small picture: always the app's own photograph. An app without one gets its icon on top of the coast */
static void draw_thumb(const NotaApp *a, float x, float y, float w, float h, float r, float alpha) {
    char name[64];
    bool own = home_photo_id(a->id, "thumb", name, sizeof name);
    if (!img_draw_cover(home_art(own ? name : "coast"), x, y, w, h, r, alpha)) {
        fill_rrect(x, y, w, h, r, color_alpha(C_SURFACE, alpha));
        thumbs_there = false;
    }
    if (!own) draw_icon(a->icon, x + w / 2, y + h / 2, h * .46f, ht(alpha));
}
/* updates waiting in the App Store: a small badge with the count */
static void draw_badge(const NotaApp *a, float x, float y, float w, float alpha) {
    int nu = !strcmp(a->id, "appstore") ? appcat_updates() : 0;
    if (nu <= 0) return;
    char nb[8];
    snprintf(nb, sizeof nb, "%d", nu);
    float bw = fmaxf(34, text_width(F_SANS_SEMI, 26, nb) + 18);
    fill_rrect(x + w - bw - 8, y + 8, bw, 34, 17, color_alpha(HOME_FOCUS, alpha));
    text_draw(F_SANS_SEMI, 26, x + w - bw / 2 - 8, y + 9, hd(alpha), AL_CENTER, nb);
}

static void draw_list(Home *h) {
    float dim = 1 - .45f * focus_amt("home_panel", h->row == 1);
    for (int pass = 0; pass < 3; pass++) /* the one in focus on top of its neighbours, then the names: the texts
                                            share one texture, so together they are one GPU call */
    for (int i = 0; i < n_vis; i++) {
        const NotaApp *a = vis[i];
        RowGeo g = row_geo(h, i);
        if ((pass < 2 && (g.f > .5f) != (pass == 1)) || g.a < .01f) continue;
        float f = g.f, alpha = g.a * (f > .5f ? 1 : dim);
        float w = THUMB_W + 36 * f, hh = THUMB_H + 20 * f, x = LIST_X - 8 * f, y = g.cy - hh / 2, r = 9 + 7 * f;
        if (h->moving && i == h->col) y -= 6 + 3 * sinf(h->wiggle * 6); /* picked up: lifted and bobbing */
        else if (h->editing && h->row == 0 && i == h->col) x += 2.5f * sinf(h->wiggle * 11); /* can be picked up */
        if (pass < 2) {
            draw_thumb(a, x, y, w, hh, r, alpha);
            if (f > .01f) stroke_rrect(x - 2, y - 2, w + 4, hh + 4, r + 2, 4.5f, color_alpha(HOME_FOCUS, f * alpha));
            continue;
        }
        line(f > .5f ? F_SANS_SEMI : F_SANS, 36 + 8 * f, NAME_X + 24 * f, g.cy, /* clear of the text at the bottom right */
             g.cy < 680 ? 440 : LIST_PANEL_X - NAME_X - 24 * f - 20, ht(alpha), T(a->name));
        draw_badge(a, x, y, w, alpha);
    }
}

static void draw_grid(Home *h) {
    float dim = 1 - .45f * focus_amt("home_panel", h->row == 1);
    for (int pass = 0; pass < 3; pass++) /* as in the list */
    for (int i = 0; i < n_vis; i++) {
        const NotaApp *a = vis[i];
        if (pass < 2 && (i == h->col) != (pass == 1)) continue;
        float x, y, f = focus_amt(a, i == h->col && h->row == 0), fc = f < 0 ? 0 : f > 1 ? 1 : f;
        tile_pos(h, i, &x, &y);
        float above = (GRID_TOP - y) / (TILE_PITCH * .5f); /* a row on its way out at the top fades away */
        float alpha = (above <= 0 ? 1 : above >= 1 ? 0 : 1 - above) * (i == h->col ? 1 : dim);
        if (alpha < .01f || y > UI_H) continue;
        float g = 7 * f, tx = x - g, ty = y - g * TILE_H / TILE_W, w = TILE_W + 2 * g, hh = TILE_H + 2 * g * TILE_H / TILE_W;
        if (h->moving && i == h->col) ty -= 6 + 3 * sinf(h->wiggle * 6);
        else if (h->editing && h->row == 0 && i == h->col) tx += 2.5f * sinf(h->wiggle * 11);
        if (pass < 2) {
            draw_thumb(a, tx, ty, w, hh, 14, alpha);
            if (fc > .01f) stroke_rrect(tx - 3, ty - 3, w + 6, hh + 6, 17, 4.5f, color_alpha(HOME_FOCUS, fc * alpha));
            continue;
        }
        text_draw_clip(fc > .5f ? F_SANS_SEMI : F_SANS, 30, x + 2, y + TILE_H + 13, TILE_W - 4,
                       ht(alpha * (.78f + .22f * fc)), AL_LEFT, T(a->name));
        draw_badge(a, tx, ty, w, alpha);
    }
}

/* "Right now · Electricity price", with an optional sign in front */
static void panel_label(const char *icon, const char *label, const char *app) {
    float x = PANEL_X;
    float w = icon && *icon ? status_icon(icon, x, up(PANEL_LABEL), told) : 0;
    if (w > 0) x += w + 18;
    char t[240];
    if (label && *label) snprintf(t, sizeof t, "%s  ·  %s", label, app);
    else snprintf(t, sizeof t, "%s", app);
    line(F_SANS, 33, x, up(PANEL_LABEL), PANEL_X + PANEL_W - x, pt(1), t);
}
static void panel_title(const char *title, const char *aside) {
    bool more = aside && *aside;
    float size = 121, room = PANEL_W - (more ? text_width(F_SANS, 36, aside) + 24 : 0);
    if (room < 500) room = 500;
    if (text_width(F_SERIF, size, title) > room) size = 96;
    if (text_width(F_SERIF, size, title) > room) size = 76;
    float w = text_draw_clip(F_SERIF, size, PANEL_X, up(PANEL_TITLE) - size * .5f, room, pt(1), AL_LEFT, title);
    if (more) line(F_SANS, 36, PANEL_X + w + 22, up(PANEL_TITLE) + 17, PANEL_W - w - 22, pt(1), aside);
}
static void panel_bar(float progress, float mark) {
    if (progress < 0) return;
    if (progress > 1) progress = 1;
    fill_rrect(PANEL_X, up(PANEL_BAR), 520, 12, 6, pt(.33f));
    if (progress > 0) fill_rrect(PANEL_X, up(PANEL_BAR), fmaxf(12, 520 * progress), 12, 6, color_alpha(HOME_FOCUS, told));
    if (mark > 0 && mark <= 1) fill_rect(PANEL_X + 520 * mark - 1.5f, up(PANEL_BAR) - 7, 3.5f, 26, pt(1));
}

/* what the app can continue: a film, an episode, a channel */
static bool has_items(const Home *h) { return h->n_cont > 0 && h->cont_app && (h->cont_app->row_open || is_again(&h->cont[0])); }
static void draw_item(Home *h, const NotaApp *a) {
    const HomeItem *it = &h->cont[h->col2 < h->n_cont ? h->col2 : 0];
    bool going = it->progress > 0;
    panel_label(NULL, is_again(it) ? T("Where you left it") : a->row_title ? T(a->row_title) : NULL, T(a->name));
    panel_title(it->title && *it->title ? it->title : T(a->name), NULL);
    if (going) panel_bar((float)it->progress, -1);
    float cy = going ? up(PANEL_LINE) : up(PANEL_BAR) + 20, x = PANEL_X;
    if (it->subtitle && *it->subtitle) x += line(F_SANS, 36, x, cy, 780, pt(1), it->subtitle) + 50;
    /* the button: → from the list, OK starts it */
    bool opens = (a->flags & APP_ROW_OPENS) && !is_again(it);
    const char *l = opens ? T("Show") : going ? T("Continue") : T("Play");
    float f = focus_amt("home_panel", h->row == 1), fc = f < 0 ? 0 : f > 1 ? 1 : f;
    float tw = text_width(F_SANS_SEMI, 32, l), w = tw + (opens ? 52 : 82), bh = 46;
    Color ink = color_alpha(C_INK, told);
    if (fc > .01f) stroke_rrect(x - 6, cy - bh / 2 - 6, w + 12, bh + 12, bh / 2 + 6, 3.5f, color_alpha(HOME_FOCUS, fc * told));
    fill_rrect(x, cy - bh / 2, w, bh, bh / 2, color_alpha(color_mix(RGB(255, 238, 219), HOME_FOCUS, fc), told));
    if (!opens) fill_tri(x + 26, cy - 11, x + 45, cy, x + 26, cy + 11, ink);
    line(F_SANS_SEMI, 32, x + (opens ? 26 : 58), cy, tw + 4, ink, l);
    if (h->row == 1 && h->n_cont > 1) { /* ← → through what you can continue */
        char n[32];
        snprintf(n, sizeof n, "%d / %d", h->col2 + 1, h->n_cont);
        line(F_SANS, 32, x + w + 34, cy, 200, pt(.8f), n);
    }
}

static void draw_panel_right(Home *h, const NotaApp *a) {
    PreviewSlot *slot = preview_for(a);
    if (slot && slot->panel_ok) {
        const HomePanel *p = &slot->panel;
        panel_label(p->icon, p->label, T(a->name));
        panel_title(p->title, p->aside);
        if (slot->chart) { if (told > .5f) slot->chart(grid ? UI_W - LIST_X - 758 : PANEL_X, grid ? 268 : 882, 758, 106); return; }
        panel_bar(p->progress, p->mark);
        float x = PANEL_X, cy = p->progress < 0 ? up(PANEL_BAR) + 12 : up(PANEL_LINE);
        if (*p->left) x += line(F_SANS, 36, x, cy, 700, pt(1), p->left) + 50;
        if (*p->right) line(F_SANS, 36, x, cy, PANEL_X + PANEL_W - x, pt(1), p->right);
        return;
    }
    if (has_items(h) && h->cont_app == a) { draw_item(h, a); return; }
    const HomePreview *p = tile_preview(a);
    if (*p->headline || *p->value) { /* an app from before app_set_panel */
        panel_label(NULL, NULL, T(a->name));
        panel_title(*p->headline ? p->headline : p->value, NULL);
        line(F_SANS, 36, PANEL_X, up(PANEL_BAR) + 12, PANEL_W, pt(1), p->detail);
        return;
    }
    if (a->draw_shelf && (told < .5f || a->draw_shelf(PANEL_X, up(742)))) return; /* the app's own (what is playing in Music) */
    /* Nothing to tell yet. Keep the description useful before sign-in. */
    panel_title(T(a->name), NULL);
    char info[160];
    const char *text = T(a->desc);
    int nu = !strcmp(a->id, "appstore") ? appcat_updates() : 0;
    if (!strcmp(a->id, "settings")) {
        const char *ip = app_ip();
        snprintf(info, sizeof info, "NotaTV %s   ·   %s", TV_VERSION, ip[0] ? ip : T("No network connection"));
        text = info;
    } else if (nu > 0) {
        snprintf(info, sizeof info, nu == 1 ? T("1 app has an update") : T("%d apps have an update"), nu);
        text = info;
    }
    text_draw_wrap(F_SANS, 36, PANEL_X, up(PANEL_BAR) - 6, 1000, 2, 44, pt(1), text);
}

/* the line at the top right: car, price, weather and the clock, on one baseline. The number of the app in focus is
   left out, it is large at the bottom right */
static void draw_status(const NotaApp *focus_app) {
    const float cy = 74;
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char clk[16];
    strftime(clk, sizeof clk, "%H:%M", &tm);
    float x = UI_W - 47 - text_width(F_SANS, 34, clk);
    line(F_SANS, 34, x, cy, 200, HOME_TEXT, clk);
    bool any = false;
    float left = x - 34;
    for (int k = 0; k < N_STATUS; k++)
        for (int i = 0; i < n_vis; i++) {
            PreviewSlot *slot = preview_for(vis[i]);
            if (!slot || !slot->panel_ok || !*slot->panel.status || strcmp(slot->panel.icon, status_icons[k].name)) continue;
            if (vis[i] == focus_app) continue;
            if (!any) { fill_rect(left, cy - 15, 1.5f, 31, ht(.6f)); any = true; }
            float tw = text_width(F_SANS, 34, slot->panel.status);
            left -= 37 + tw;
            line(F_SANS, 34, left, cy, tw + 4, HOME_TEXT, slot->panel.status);
            left -= 13 + status_icons[k].w;
            status_icon(status_icons[k].name, left, cy, 1);
        }
    if (!app_ip()[0]) { left -= 60; draw_icon(ICON_WIFI, left + 17, cy, 34, C_DANGER); } /* only without a network */
    home_overlay_limit(370, left - 30);
}

/* the photograph, with shadow where the texts are: they must be readable on a white poster too */
static void paint_backdrop(Image *im, void *ud) {
    if (!ud) fill_rect(0, 0, UI_W, UI_H, HOME_DARK); /* else only the shadow: a film is behind it */
    if (im) img_draw_cover(im, 0, 0, UI_W, UI_H, 0, 1);
    if (grid) {
        fill_hgrad(0, 0, 1250, UI_H, hd(.8f), hd(0));
        fill_vgrad(0, 210, UI_W, 300, hd(0), hd(.86f)); /* calm behind the pictures and their names */
        fill_vgrad(0, 510, UI_W, UI_H - 510, hd(.86f), hd(.96f));
    } else {
        fill_hgrad(0, 0, 326, UI_H, hd(.94f), hd(.82f));
        fill_hgrad(326, 0, 500, UI_H, hd(.82f), hd(0));
        fill_vgrad(0, 640, UI_W, UI_H - 640, hd(0), hd(.84f));
    }
    fill_vgrad(0, 0, UI_W, 170, hd(.6f), hd(0));
}
static bool over; /* the home screen over a running film (player.c) */
void home_over(bool on) { over = on; }
static void draw_backdrop(Home *h, const NotaApp *a) {
    if (over) { paint_backdrop(NULL, &over); h->bg_there = true; h->told = 1; return; }
    char want[512] = "", name[64];
    const char *fallback = home_photo(a, "bg", name, sizeof name);
    bool logo = (a->flags & APP_ROW_LOGOS) || !strcmp(a->id, "radio");
    const HomePreview *p = tile_preview(a);
    const char *image = has_items(h) && h->cont_app == a ? h->cont[h->col2 < h->n_cont ? h->col2 : 0].image : p->image;
    if (!logo && image && *image && strlen(image) < sizeof want) snprintf(want, sizeof want, "%s", image);
    else snprintf(want, sizeof want, "%s/home/%s.jpg", asset_dir(), fallback);
    /* Let quick key repeats pass without opening a new backdrop for each app. */
    if (strcmp(want, h->pend_url)) { snprintf(h->pend_url, sizeof h->pend_url, "%s", want); h->pend_t = app_time(); }
    if (!h->bg_url[0] || (strcmp(want, h->bg_url) && app_time() - h->pend_t >= .15)) snprintf(h->bg_url, sizeof h->bg_url, "%s", want);
    Image *im = img_get(h->bg_url);
    bool failed = img_state(im) == IMG_FAILED;
    char key[560];
    snprintf(key, sizeof key, "%s|%d", failed ? fallback : h->bg_url, grid);
    h->bg_there = backdrop_draw(&h->bg, key, failed ? home_art(fallback) : im, paint_backdrop, NULL, HOME_DARK) && !strcmp(want, h->bg_url);
}

/* where an arrow leads from the app in focus; -1 = nowhere. A long list goes round */
static int next_app(const Home *h, Action a) {
    if (!grid) {
        if (a != A_UP && a != A_DOWN) return -1;
        int to = h->col + (a == A_UP ? -1 : 1);
        if (list_wraps()) return (to + n_vis) % n_vis;
        return to < n_vis ? to : -1;
    }
    int at = h->col % GRID_COLS, to = -1;
    if (a == A_LEFT && at > 0) to = h->col - 1;
    if (a == A_RIGHT && at < GRID_COLS - 1 && h->col < n_vis - 1) to = h->col + 1;
    if (a == A_UP) to = h->col - GRID_COLS;
    if (a == A_DOWN && h->col / GRID_COLS < grid_rows() - 1) to = h->col + GRID_COLS < n_vis ? h->col + GRID_COLS : n_vis - 1;
    return to;
}
static void home_draw(Screen *s) {
    Home *h = s->st;
    read_layout();
    if (!n_vis) { draw_background(); draw_topbar("NotaTV"); home_overlay_limit(370, UI_W - 220); return; }
    const NotaApp *a = vis[h->col];
    thumbs_there = true;
    draw_backdrop(h, a);
    draw_brand(82, 53.75f, 1, 1);
    line(F_SANS, 50, 175, 79, 300, HOME_TEXT, "NotaTV");
    draw_status(a);
    if (grid) draw_grid(h);
    else draw_list(h);
    if (h->moving || (h->editing && h->row == 0)) {
        panel_title(T(a->name), NULL);
        line(F_SANS, 36, PANEL_X, up(PANEL_BAR + 12), PANEL_W, HOME_TEXT,
             h->moving ? T("Move with the arrows · OK when you are done") : T("OK picks up the app to move it  ·  Back: done"));
        return;
    }
    told = h->told;
    draw_panel_right(h, a);
    told = 1;
    /* the photographs next to this one are ready when you get there */
    if (h->bg_there && backdrop_fade(&h->bg) > .9f) {
        static const Action way[] = {A_UP, A_DOWN, A_LEFT, A_RIGHT};
        char name[64];
        for (int i = 0; i < 4; i++) {
            int to = next_app(h, way[i]);
            if (to >= 0) home_art(home_photo(vis[to], "bg", name, sizeof name));
        }
        if (has_items(h) && h->cont_app == a) for (int i = h->col2 - 1; i <= h->col2 + 1; i++)
            if (i >= 0 && i < h->n_cont && h->cont[i].image && *h->cont[i].image) img_get(h->cont[i].image);
    }
    if (h->editing) line(F_SANS, 32, PANEL_X, grid ? 148 : 1022, PANEL_W, ht(.85f), T("OK removes it from the row  ·  Back: done"));
}

/* Green on an item at the right: remove it (until it is watched again) */
static Home *rm_home;
static HomeItem rm_item;
static char rm_app[32];
static int rm_idx;
static void remove_cb(void *ud, bool yes) {
    (void)ud;
    if (yes && rm_home) {
        hid_add(rm_app, &rm_item, rm_idx);
        free_continue(rm_home); /* collected again without it */
        refresh_previews();
        collect_continue(rm_home);
        rm_home->bg_url[0] = 0;
    }
    free(rm_item.title); free(rm_item.subtitle);
    rm_item = (HomeItem){0};
}
static void remove_ask(Home *h) {
    const HomeItem *it = &h->cont[h->col2];
    if (is_again(it)) { again_forget(NULL); collect_continue(h); return; }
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

static bool can_continue(const Home *h) {
    PreviewSlot *slot = preview_for(vis[h->col]);
    return has_items(h) && h->cont_app == vis[h->col] && !(slot && slot->panel_ok);
}

static bool home_input(Screen *s, const InputEvent *ev) {
    Home *h = s->st;
    if (!n_vis) { /* no app on the home screen */
        if (ev->a == A_MENU) power_menu_open();
        return ev->a == A_MENU || ev->a == A_OK || ev->a == A_BACK || ev->a == A_HOME;
    }
    if (h->moving) { /* move mode: the arrows move the app, OK/Back/Home put it down */
        switch (ev->a) {
        case A_UP: case A_DOWN: case A_LEFT: case A_RIGHT: {
            int to = next_app(h, ev->a);
            if (to < 0) return true;
            move_tile(h->col, to);
            h->col = to;
            return true;
        }
        case A_OK: case A_INFO: case A_BACK: case A_HOME:
            h->moving = false;
            save_order();
            return true;
        case A_MENU: return true;
        default: return false;
        }
    }
    bool panel = h->row == 1 && has_items(h) && h->col2 < h->n_cont;
    switch (ev->a) {
    case A_UP: case A_DOWN: case A_LEFT: case A_RIGHT: {
        /* The apps and the text belong side by side: in the list the text is to the right, in the grid above. The
           control center is on the other side of the list, and above the text of the grid. */
        Action to_text = grid ? A_UP : A_RIGHT, back = grid ? A_DOWN : A_LEFT;
        if (h->row == 1) {
            if (ev->a == A_LEFT && h->col2 > 0) h->col2--;
            else if (ev->a == A_RIGHT) { if (h->col2 < h->n_cont - 1) h->col2++; }
            else if (grid && ev->a == A_UP) { if (!h->editing && !ev->repeat) quick_open(); }
            else {
                h->row = 0;
                if (ev->a != back) { int to = next_app(h, ev->a); if (to >= 0) h->col = to; }
            }
            return true;
        }
        int to = next_app(h, ev->a);
        if (to >= 0) h->col = to;
        else if (ev->repeat) return true;
        else if (ev->a == to_text && can_continue(h)) { h->row = 1; h->col2 = 0; }
        else if (ev->a == (grid ? A_UP : A_LEFT) && !h->editing) quick_open(); /* the control center */
        return true;
    }
    case A_OK:
        if (h->editing) { /* edit mode: pick up the app / remove the item instead of opening it */
            if (ev->repeat) return true;
            if (panel) remove_ask(h);
            else if (n_vis > 1) { h->moving = true; h->wiggle = 0; }
            return true;
        }
        if (panel) {
            if (is_again(&h->cont[h->col2])) { again_play(); return true; }
            again_forget(NULL);
            app_set_origin(PANEL_X, up(PANEL_BAR + 32), 240, 46, 23);
            stats_app_enter(h->cont_app->id);
            h->cont_app->row_open(&h->cont[h->col2], h->col2);
        } else {
            again_forget(NULL);
            /* the app grows out of its picture (and shrinks back into it on Back) */
            if (grid) {
                float x, y;
                tile_pos(h, h->col, &x, &y);
                app_set_origin(x, y, TILE_W, TILE_H, 14);
            } else {
                RowGeo g = row_geo(h, h->col);
                app_set_origin(LIST_X - 8, g.cy - (THUMB_H + 20) / 2, THUMB_W + 36, THUMB_H + 20, 16);
            }
            Screen *sc2 = vis[h->col]->open ? vis[h->col]->open() : NULL;
            if (sc2) stats_app_enter(vis[h->col]->id);
            if (sc2) app_push(sc2);
        }
        return true;
    case A_INFO: /* green: pick up the app to move it (LG CEC has no real "held OK", see STATUS) */
        if (ev->repeat) return true;
        if (panel) remove_ask(h);
        else if (n_vis > 1) { h->moving = true; h->row = 0; h->wiggle = 0; }
        return true;
    case A_MENU:
        power_menu_open();
        return true;
    case A_BACK: case A_HOME:
        if (h->editing) { h->editing = false; if (ev->a == A_BACK) return true; }
        if (h->row == 1 && ev->a == A_BACK) { h->row = 0; return true; }
        h->row = 0;
        h->col = 0;
        return true;
    default:
        return false;
    }
}

static Home *home_st;
void home_show_again(void) {
    if (!home_st) return;
    read_layout();
    build_vis();
    refresh_previews();
    home_st->moving = home_st->editing = false;
    home_st->bg_url[0] = 0;
    backdrop_reset(&home_st->bg);
    show_again(home_st);
}
bool home_backdrop_there(void) { return home_st && home_st->bg_there && thumbs_there; }
void home_begin_edit(void) { if (home_st) { home_st->editing = true; home_st->row = 0; } } /* it starts on the apps, not on the button */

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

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

/* The look of the home screen (docs/plan-redesign.md, "07 Sidelys"): a list of apps on the left, the app in focus
   decides the photograph behind everything and what is told at the bottom right. */
#define LIST_X 83.0f       /* the small pictures' left edge */
#define NAME_X 353.0f
#define ROW_PITCH 115.5f
#define ROW_TOP 232.5f     /* center of the first row */
#define ROW_EXTRA 9.5f     /* air above and below the app in focus */
#define FOCUS_SLOT 3       /* a long list moves past the focus, which stays in the fourth place */
#define THUMB_W 239.0f
#define THUMB_H 95.0f
#define PANEL_X 634.0f
#define PANEL_W 1200.0f
#define PANEL_LABEL 761.0f /* centers of the lines at the bottom right */
#define PANEL_TITLE 834.0f
#define PANEL_BAR 902.0f
#define PANEL_LINE 958.0f

typedef struct {
    int row, col, col2;    /* row 1: the panel at the right has focus, col2 = the item in it */
    float pos;             /* the place in the list that is at the focus, follows col (wraps around) */
    HomeItem *cont;        /* what the app in focus can continue */
    int n_cont;
    const NotaApp *cont_app;
    double refreshed, fetched;
    /* the photograph behind everything (drawn in a layer) */
    char bg_url[512], prev_url[512], pend_url[512], bgl_key[600];
    double pend_t; /* when the focus reached the image in pend_url */
    float bg_fade, bgl_fade;
    Layer *bgl;
    bool moving;       /* move mode: the arrows move the app in focus, OK/Back ends it */
    /* Edit mode ("Edit home screen" in the control center): OK on an app picks it up to move it, OK on an item at the
       right asks to remove it, Back ends it. Green is a shortcut (LG CEC has no real "held OK") */
    bool editing;
    float wiggle;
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
void home_hidden_forget(const char *app) {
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
        if (!a->row || p->image[0]) continue;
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

static void collect_continue(Home *h) {
    const NotaApp *app = n_vis ? vis[h->col] : NULL;
    HomeItem *all = NULL;
    int nall = app && app->row ? app->row(&all) : 0;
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

static void home_enter(Screen *s) {
    Home *h = s->st;
    if (h->moving) save_order();
    h->moving = h->editing = false;
    /* Never cross-fade a previous account's backdrop after returning from an app. */
    h->bg_url[0] = h->prev_url[0] = h->bgl_key[0] = 0;
    build_vis();
    if (h->col >= n_vis) h->col = 0;
    for (int i = 0; i < n_vis; i++) if (vis[i]->row_refresh) vis[i]->row_refresh();
    refresh_previews();
    h->pos = h->col;
    collect_continue(h);
    h->refreshed = h->fetched = app_time();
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
    if (h->row == 0 && h->cont_app != (n_vis ? vis[h->col] : NULL)) { h->col2 = 0; collect_continue(h); }
    h->bg_fade = anim_to(h->bg_fade, 1, dt, 6);
    /* the rows are fetched when the home screen opens and after playback (enter/resume); while it stays open they
       are fetched again every 5 minutes - not while nobody uses the box (screensaver, the box left on) */
    if (app_time() - h->refreshed > 2) {
        if (app_time() - h->fetched > 300 && app_time() - input_last_activity() < 600) {
            for (int i = 0; i < n_vis; i++) if (vis[i]->row_refresh) vis[i]->row_refresh();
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

/* The app's own photograph: assets/home/bg-<id>.jpg behind everything, thumb-<id>.jpg in the list. An app without
   them (new in the App Store) gets the coast. */
static bool has_photo(const NotaApp *a) {
    static struct { const NotaApp *app; bool has; } seen[MAX_VIS]; /* asked for in every frame: look once */
    int i = 0;
    while (i < MAX_VIS && seen[i].app && seen[i].app != a) i++;
    if (i < MAX_VIS && seen[i].app == a) return seen[i].has;
    char path[512];
    snprintf(path, sizeof path, "%s/home/bg-%s.jpg", asset_dir(), a->id);
    bool has = access(path, R_OK) == 0;
    if (i < MAX_VIS) { seen[i].app = a; seen[i].has = has; }
    return has;
}
static const char *photo(const NotaApp *a, const char *kind, char *buf, size_t n) {
    if (!has_photo(a)) return "coast";
    snprintf(buf, n, "%s-%s", kind, a->id);
    return buf;
}

/* the small picture: what the app has right now, otherwise its photograph */
static void draw_thumb(const NotaApp *a, float x, float y, float w, float h, float r, float alpha) {
    const HomePreview *p = tile_preview(a);
    bool logo = (a->flags & APP_ROW_LOGOS) || !strcmp(a->id, "radio"); /* a channel logo is not a photograph */
    fill_rrect(x, y, w, h, r, color_alpha(RGB(48, 30, 42), alpha));
    if (*p->image && !logo && img_draw_cover(img_get(p->image), x, y, w, h, r, alpha)) return;
    char name[64];
    if (img_draw_cover(home_art(photo(a, "thumb", name, sizeof name)), x, y, w, h, r, alpha)) return;
    draw_icon(a->icon, x + w / 2, y + h / 2, h * .46f, ht(.8f * alpha));
}

static void draw_list(Home *h) {
    float dim = 1 - .45f * focus_amt("home_panel", h->row == 1);
    for (int pass = 0; pass < 2; pass++) /* the one in focus last, on top of its neighbours */
    for (int i = 0; i < n_vis; i++) {
        const NotaApp *a = vis[i];
        RowGeo g = row_geo(h, i);
        if ((g.f > .5f) != (pass == 1) || g.a < .01f) continue;
        float f = g.f, alpha = g.a * (f > .5f ? 1 : dim);
        float w = THUMB_W + 36 * f, hh = THUMB_H + 20 * f, x = LIST_X - 8 * f, y = g.cy - hh / 2, r = 9 + 7 * f;
        if (h->moving && i == h->col) y -= 6 + 3 * sinf(h->wiggle * 6); /* picked up: lifted and bobbing */
        else if (h->editing && h->row == 0 && i == h->col) x += 2.5f * sinf(h->wiggle * 11); /* can be picked up */
        draw_thumb(a, x, y, w, hh, r, alpha);
        if (f > .01f) stroke_rrect(x - 2, y - 2, w + 4, hh + 4, r + 2, 4.5f, color_alpha(HOME_FOCUS, f * alpha));
        line(f > .5f ? F_SANS_SEMI : F_SANS, 36 + 8 * f, NAME_X + 24 * f, g.cy, PANEL_X - NAME_X - 24 * f - 20, ht(alpha), T(a->name));
        int nu = !strcmp(a->id, "appstore") ? appcat_updates() : 0;
        if (nu > 0) { /* updates waiting: a small badge with the count */
            char nb[8];
            snprintf(nb, sizeof nb, "%d", nu);
            float bw = fmaxf(34, text_width(F_SANS_SEMI, 26, nb) + 18);
            fill_rrect(x + w - bw - 8, y + 8, bw, 34, 17, color_alpha(HOME_FOCUS, alpha));
            text_draw(F_SANS_SEMI, 26, x + w - bw / 2 - 8, y + 12, hd(alpha), AL_CENTER, nb);
        }
    }
}

/* "Right now · Electricity price", with an optional sign in front */
static void panel_label(const char *icon, const char *label, const char *app) {
    float x = PANEL_X;
    float w = icon && *icon ? status_icon(icon, x, PANEL_LABEL, 1) : 0;
    if (w > 0) x += w + 18;
    char t[240];
    if (label && *label) snprintf(t, sizeof t, "%s  ·  %s", label, app);
    else snprintf(t, sizeof t, "%s", app);
    line(F_SANS, 33, x, PANEL_LABEL, PANEL_X + PANEL_W - x, HOME_TEXT, t);
}
static void panel_title(const char *title, const char *aside) {
    bool more = aside && *aside;
    float size = 121, room = PANEL_W - (more ? text_width(F_SANS, 36, aside) + 24 : 0);
    if (room < 500) room = 500;
    if (text_width(F_SERIF, size, title) > room) size = 96;
    if (text_width(F_SERIF, size, title) > room) size = 76;
    float w = text_draw_clip(F_SERIF, size, PANEL_X, PANEL_TITLE - size * .5f, room, HOME_TEXT, AL_LEFT, title);
    if (more) line(F_SANS, 36, PANEL_X + w + 22, PANEL_TITLE + 17, PANEL_W - w - 22, HOME_TEXT, aside);
}
static void panel_bar(float progress, float mark) {
    if (progress < 0) return;
    if (progress > 1) progress = 1;
    fill_rrect(PANEL_X, PANEL_BAR, 520, 12, 6, ht(.33f));
    if (progress > 0) fill_rrect(PANEL_X, PANEL_BAR, fmaxf(12, 520 * progress), 12, 6, HOME_FOCUS);
    if (mark > 0 && mark <= 1) fill_rect(PANEL_X + 520 * mark - 1.5f, PANEL_BAR - 7, 3.5f, 26, HOME_TEXT);
}

/* what the app can continue: a film, an episode, a channel */
static bool has_items(const Home *h) { return h->n_cont > 0 && h->cont_app && h->cont_app->row_open; }
static void draw_item(Home *h, const NotaApp *a) {
    const HomeItem *it = &h->cont[h->col2 < h->n_cont ? h->col2 : 0];
    bool going = it->progress > 0;
    panel_label(NULL, a->row_title ? T(a->row_title) : NULL, T(a->name));
    panel_title(it->title && *it->title ? it->title : T(a->name), NULL);
    if (going) panel_bar((float)it->progress, -1);
    float cy = going ? PANEL_LINE : PANEL_BAR + 20, x = PANEL_X;
    if (it->subtitle && *it->subtitle) x += line(F_SANS, 36, x, cy, 780, HOME_TEXT, it->subtitle) + 50;
    /* the button: → from the list, OK starts it */
    const char *l = going ? T("Continue") : T("Play");
    float f = focus_amt("home_panel", h->row == 1), fc = f < 0 ? 0 : f > 1 ? 1 : f;
    float tw = text_width(F_SANS_SEMI, 32, l), w = tw + 82, bh = 46;
    Color ink = RGB(26, 13, 18);
    if (fc > .01f) stroke_rrect(x - 6, cy - bh / 2 - 6, w + 12, bh + 12, bh / 2 + 6, 3.5f, color_alpha(HOME_FOCUS, fc));
    fill_rrect(x, cy - bh / 2, w, bh, bh / 2, color_mix(RGB(255, 238, 219), HOME_FOCUS, fc));
    fill_tri(x + 26, cy - 11, x + 45, cy, x + 26, cy + 11, ink);
    line(F_SANS_SEMI, 32, x + 58, cy, tw + 4, ink, l);
    if (h->row == 1 && h->n_cont > 1) { /* ← → through what you can continue */
        char n[32];
        snprintf(n, sizeof n, "%d / %d", h->col2 + 1, h->n_cont);
        line(F_SANS, 32, x + w + 34, cy, 200, ht(.8f), n);
    }
}

static void draw_panel_right(Home *h, const NotaApp *a) {
    PreviewSlot *slot = preview_for(a);
    if (slot && slot->panel_ok) {
        const HomePanel *p = &slot->panel;
        panel_label(p->icon, p->label, T(a->name));
        panel_title(p->title, p->aside);
        if (slot->chart) { slot->chart(PANEL_X, 882, 758, 106); return; }
        panel_bar(p->progress, p->mark);
        float x = PANEL_X, cy = p->progress < 0 ? PANEL_BAR + 12 : PANEL_LINE;
        if (*p->left) x += line(F_SANS, 36, x, cy, 700, HOME_TEXT, p->left) + 50;
        if (*p->right) line(F_SANS, 36, x, cy, PANEL_X + PANEL_W - x, HOME_TEXT, p->right);
        return;
    }
    if (has_items(h) && h->cont_app == a) { draw_item(h, a); return; }
    const HomePreview *p = tile_preview(a);
    if (*p->headline || *p->value) { /* an app from before app_set_panel */
        panel_label(NULL, NULL, T(a->name));
        panel_title(*p->headline ? p->headline : p->value, NULL);
        line(F_SANS, 36, PANEL_X, PANEL_BAR + 12, PANEL_W, HOME_TEXT, p->detail);
        return;
    }
    if (a->draw_shelf && a->draw_shelf(PANEL_X, 742)) return; /* the app's own (what is playing in Music) */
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
    text_draw_wrap(F_SANS, 36, PANEL_X, PANEL_BAR - 6, 1000, 2, 44, HOME_TEXT, text);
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
static void draw_backdrop(Home *h, const NotaApp *a) {
    char want[512] = "", name[64];
    const char *fallback = photo(a, "bg", name, sizeof name);
    bool logo = (a->flags & APP_ROW_LOGOS) || !strcmp(a->id, "radio");
    const HomePreview *p = tile_preview(a);
    const char *image = has_items(h) && h->cont_app == a ? h->cont[h->col2 < h->n_cont ? h->col2 : 0].image : p->image;
    if (!logo && image && *image && strlen(image) < sizeof want) snprintf(want, sizeof want, "%s", image);
    else snprintf(want, sizeof want, "%s/home/%s.jpg", asset_dir(), fallback);
    /* Let quick key repeats pass without opening a new backdrop for each app. */
    if (strcmp(want, h->pend_url)) { snprintf(h->pend_url, sizeof h->pend_url, "%s", want); h->pend_t = app_time(); }
    if (!h->bg_url[0] || (strcmp(want, h->bg_url) && app_time() - h->pend_t >= .15)) {
        snprintf(h->prev_url, sizeof h->prev_url, "%s", h->bg_url);
        snprintf(h->bg_url, sizeof h->bg_url, "%s", want);
        h->bg_fade = 0;
    }
    Image *im = img_get(h->bg_url);
    if (img_state(im) == IMG_FAILED) im = home_art(fallback);
    bool ready = img_state(im) == IMG_READY;
    if (!ready) h->bg_fade = 0;
    float fade = h->bg_fade;
    if (!h->bgl) { h->bgl = layer_new(UI_W, UI_H); layer_set_opaque(h->bgl, true); }
    char key[600];
    snprintf(key, sizeof key, "%s|%d", h->bg_url, ready);
    bool settled = fade > .995f && h->bgl_fade > .995f;
    if ((!layer_valid(h->bgl) || strcmp(key, h->bgl_key) || !settled) && layer_begin(h->bgl)) {
        fill_rect(0, 0, UI_W, UI_H, HOME_DARK);
        if (fade < .995f && h->prev_url[0]) img_draw_cover(img_get(h->prev_url), 0, 0, UI_W, UI_H, 0, 1);
        bool drawn = img_draw_cover(im, 0, 0, UI_W, UI_H, 0, fade);
        fill_hgrad(0, 0, 326, UI_H, hd(.94f), hd(.82f));
        fill_hgrad(326, 0, 500, UI_H, hd(.82f), hd(0));
        fill_vgrad(0, 640, UI_W, UI_H - 640, hd(0), hd(.84f));
        fill_vgrad(0, 0, UI_W, 170, hd(.6f), hd(0));
        layer_end(h->bgl);
        snprintf(h->bgl_key, sizeof h->bgl_key, "%s", key);
        h->bgl_fade = drawn ? fade : 0;
    }
    if (layer_valid(h->bgl)) layer_draw(h->bgl, 0, 0, 1);
    else fill_rect(0, 0, UI_W, UI_H, HOME_DARK);
}

static void home_draw(Screen *s) {
    Home *h = s->st;
    if (!n_vis) { draw_background(); draw_topbar("NotaTV"); home_overlay_limit(370, UI_W - 220); return; }
    const NotaApp *a = vis[h->col];
    draw_backdrop(h, a);
    glyph("brand", 82, 79, 71, 50.5f, 1);
    text_draw(F_SERIF, 45, 116, 53, HOME_TEXT, AL_CENTER, "n");
    line(F_SANS, 50, 175, 79, 300, HOME_TEXT, "NotaTV");
    draw_status(a);
    draw_list(h);
    if (h->moving || (h->editing && h->row == 0)) {
        panel_title(T(a->name), NULL);
        line(F_SANS, 36, PANEL_X, PANEL_BAR + 12, PANEL_W, HOME_TEXT,
             h->moving ? T("Move with the arrows · OK when you are done") : T("OK picks up the app to move it  ·  Back: done"));
        return;
    }
    draw_panel_right(h, a);
    if (h->editing) line(F_SANS, 32, PANEL_X, 1022, PANEL_W, ht(.85f), T("OK removes it from the row  ·  Back: done"));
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

/* one step in the list; a long one goes round */
static int list_step(const Home *h, int by) {
    int to = h->col + by;
    if (list_wraps()) return (to + n_vis) % n_vis;
    return to < 0 ? 0 : to >= n_vis ? n_vis - 1 : to;
}

static bool home_input(Screen *s, const InputEvent *ev) {
    Home *h = s->st;
    if (!n_vis) { /* no app on the home screen */
        if (ev->a == A_MENU) power_menu_open();
        return ev->a == A_MENU || ev->a == A_OK || ev->a == A_BACK || ev->a == A_HOME;
    }
    if (h->moving) { /* move mode: ↑ ↓ move the app, OK/Back/Home put it down */
        switch (ev->a) {
        case A_UP: case A_DOWN: {
            int to = list_step(h, ev->a == A_UP ? -1 : 1);
            move_tile(h->col, to);
            h->col = to;
            return true;
        }
        case A_OK: case A_INFO: case A_BACK: case A_HOME:
            h->moving = false;
            save_order();
            return true;
        case A_LEFT: case A_RIGHT: case A_MENU: return true;
        default: return false;
        }
    }
    bool panel = h->row == 1 && has_items(h) && h->col2 < h->n_cont;
    switch (ev->a) {
    case A_UP: case A_DOWN:
        h->row = 0;
        h->col = list_step(h, ev->a == A_UP ? -1 : 1);
        return true;
    case A_RIGHT: {
        PreviewSlot *slot = preview_for(vis[h->col]);
        if (panel) { if (h->col2 < h->n_cont - 1) h->col2++; }
        else if (has_items(h) && h->cont_app == vis[h->col] && !(slot && slot->panel_ok)) { h->row = 1; h->col2 = 0; }
        return true;
    }
    case A_LEFT:
        if (panel && h->col2 > 0) h->col2--;
        else if (h->row == 1) h->row = 0;
        else if (!h->editing && !ev->repeat) quick_open(); /* the control center */
        return true;
    case A_OK:
        if (h->editing) { /* edit mode: pick up the app / remove the item instead of opening it */
            if (ev->repeat) return true;
            if (panel) remove_ask(h);
            else if (n_vis > 1) { h->moving = true; h->wiggle = 0; }
            return true;
        }
        if (panel) {
            app_set_origin(PANEL_X, PANEL_BAR + 32, 240, 46, 23);
            stats_app_enter(h->cont_app->id);
            h->cont_app->row_open(&h->cont[h->col2], h->col2);
        } else {
            /* the app grows out of its picture (and shrinks back into it on Back) */
            RowGeo g = row_geo(h, h->col);
            app_set_origin(LIST_X - 8, g.cy - (THUMB_H + 20) / 2, THUMB_W + 36, THUMB_H + 20, 16);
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
void home_begin_edit(void) { if (home_st) home_st->editing = true; }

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

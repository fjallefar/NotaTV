/* Peezy: the side menu - Plezy's TV side navigation rail 1:1 (widgets/side_navigation_rail.dart), drawn our way.
 *   closed: a 96 px strip with the icons of Home, Libraries, Search and Settings, the current one in a pill;
 *   open (Left from the content, or Menu): 440 px over the content with the labels, and the Libraries group:
 *     a "Libraries" row that folds the group,
 *     with libraries on more than one server: a small header per server (folds that server's libraries),
 *     the libraries (the one shown is marked),
 *     "Hidden libraries (n)" folded at the end (the hidden ones can still be opened from there).
 * Sizes are Plezy's dp x 1.7 (TV scale): rows 82 px (libraries 68), icons 37 px (libraries 31), text 24/22 px. */
#include "pz.h"

#define CLOSED_W 96.0f
#define OPEN_W 440.0f
#define PAD 20.0f           /* 12 dp */
#define ROW_H 82.0f         /* 48 dp */
#define LIB_H 68.0f         /* 40 dp */
#define SRV_H 46.0f         /* the server header */
#define GAP 7.0f            /* 4 dp */
#define TOP 120.0f

enum { R_HOME, R_LIBS, R_SERVER, R_LIB, R_HIDDEN, R_HLIB, R_SEARCH, R_SETTINGS };

typedef struct { int kind, lib, srv; } Row;

static int nrows;
static Row rows[PZ_SIDE_MAX];

float pz_side_w(void) { return CLOSED_W; }

static bool srv_folded(const PzSide *m, int srv) { return srv >= 0 && srv < PZ_MAX_SRV && m->srv_folded[srv]; }

/* the rows shown now (closed: only the main ones) */
static void build(PzSide *m) {
    nrows = 0;
    rows[nrows++] = (Row){R_HOME, -1, -1};
    rows[nrows++] = (Row){R_LIBS, -1, -1};
    if (m->open && m->libs_open) {
        /* each server once, where its first library is - also when the saved order mixes the servers' libraries */
        int srvs[PZ_MAX_SRV], servers = 0;
        for (int i = 0; i < m->nlibs; i++) {
            bool seen = m->hidden[i];
            for (int k = 0; k < servers && !seen; k++) seen = srvs[k] == m->libs[i].srv;
            if (!seen && servers < PZ_MAX_SRV) srvs[servers++] = m->libs[i].srv;
        }
        for (int k = 0; k < servers; k++) {
            if (servers > 1 && nrows < PZ_SIDE_MAX - 8) rows[nrows++] = (Row){R_SERVER, -1, srvs[k]};
            for (int i = 0; i < m->nlibs && nrows < PZ_SIDE_MAX - 8; i++)
                if (!m->hidden[i] && m->libs[i].srv == srvs[k] && (servers <= 1 || !srv_folded(m, srvs[k]))) rows[nrows++] = (Row){R_LIB, i, srvs[k]};
        }
        int nh = 0;
        for (int i = 0; i < m->nlibs; i++) nh += m->hidden[i];
        if (nh) {
            rows[nrows++] = (Row){R_HIDDEN, -1, -1};
            for (int i = 0; i < m->nlibs && m->hidden_open && nrows < PZ_SIDE_MAX - 3; i++)
                if (m->hidden[i]) rows[nrows++] = (Row){R_HLIB, i, m->libs[i].srv};
        }
    }
    rows[nrows++] = (Row){R_SEARCH, -1, -1};
    rows[nrows++] = (Row){R_SETTINGS, -1, -1};
}

static float row_h(const Row *r) {
    return r->kind == R_LIB || r->kind == R_HLIB ? LIB_H : r->kind == R_SERVER ? SRV_H : r->kind == R_HIDDEN ? 56.0f : ROW_H;
}

void pz_side_init(PzSide *m) {
    memset(m, 0, sizeof *m);
    m->libs_open = true;
    m->active = PZ_SIDE_HOME;
    m->active_lib = -1;
}

void pz_side_set_libs(PzSide *m, const PzLib *libs, int n) {
    /* keep the open library marked when the list comes again */
    char keep[160] = "";
    if (m->active_lib >= 0 && m->active_lib < m->nlibs) pz_lib_key(&m->libs[m->active_lib], keep, sizeof keep);
    free(m->libs);
    free(m->hidden);
    m->libs = n ? xmalloc(sizeof *m->libs * (size_t)n) : NULL;
    m->hidden = n ? xcalloc((size_t)n, 1) : NULL;
    if (n) memcpy(m->libs, libs, sizeof *m->libs * (size_t)n);
    m->nlibs = n;
    pz_lib_sort(m->libs, n);
    m->active_lib = -1;
    for (int i = 0; i < n; i++) {
        m->hidden[i] = pz_lib_hidden(&m->libs[i]);
        char k[160];
        pz_lib_key(&m->libs[i], k, sizeof k);
        if (keep[0] && !strcmp(k, keep)) m->active_lib = i;
    }
}

void pz_side_free(PzSide *m) {
    free(m->libs);
    free(m->hidden);
    m->libs = NULL;
    m->hidden = NULL;
    m->nlibs = 0;
}

void pz_side_open(PzSide *m) {
    m->open = true;
    build(m);
    /* the focus starts on what is shown */
    m->sel = 0;
    for (int i = 0; i < nrows; i++) {
        const Row *r = &rows[i];
        if ((m->active == PZ_SIDE_HOME && r->kind == R_HOME) || (m->active == PZ_SIDE_SEARCH && r->kind == R_SEARCH) ||
            (m->active == PZ_SIDE_LIB && (r->kind == R_LIB || r->kind == R_HLIB) && r->lib == m->active_lib)) m->sel = i;
    }
}

void pz_side_update(PzSide *m, float dt) {
    m->t = anim_to(m->t, m->open ? 1 : 0, dt, 16);
    build(m);
    if (m->sel >= nrows) m->sel = nrows - 1;
    /* scroll so the focused row is visible */
    float y = 0, ys = 0, total = 0;
    for (int i = 0; i < nrows; i++) {
        if (i == m->sel) ys = y;
        y += row_h(&rows[i]) + GAP;
    }
    total = y;
    float view = UI_H - TOP - 60, target = m->scroll;
    if (ys - target < 0) target = ys;
    if (ys + ROW_H - target > view) target = ys + ROW_H - view;
    if (total <= view) target = 0;
    m->scroll = anim_to(m->scroll, target, dt, 14);
}

static IconId lib_icon(const PzLib *l) { return l->kind == PL_SHOWS ? ICON_TV : l->kind == PL_MUSIC ? ICON_MUSIC : ICON_FILM; }

/* a chevron (folded / open) */
static void chevron(float cx, float cy, bool open, Color c) {
    if (open) fill_tri(cx - 8, cy - 4, cx + 8, cy - 4, cx, cy + 5, c);
    else fill_tri(cx - 4, cy - 8, cx - 4, cy + 8, cx + 5, cy, c);
}

void pz_side_draw(PzSide *m) {
    float t = m->t, w = CLOSED_W + (OPEN_W - CLOSED_W) * t;
    /* the strip, then the open panel over the content (dark glass, a shadow at its edge) */
    if (t > 0.01f) fill_hgrad(w, 0, 120 * t, UI_H, RGBA(0, 0, 0, (int)(140 * t)), RGBA(0, 0, 0, 0));
    fill_rect(0, 0, w, UI_H, color_alpha(C_BG, 0.82f + 0.16f * t));
    /* the app's name at the top */
    draw_icon(ICON_FILM, CLOSED_W / 2, 64, 40, PZ_ACCENT);
    if (t > 0.3f) text_draw(F_BOLD, 34, CLOSED_W + 4, 44, color_alpha(C_TEXT, (t - 0.3f) / 0.7f), AL_LEFT, "Peezy");
    clip_push(0, TOP - 10, w, UI_H - TOP + 10);
    float y = TOP - m->scroll;
    float la = t < 0.4f ? 0 : (t - 0.4f) / 0.6f; /* labels fade in as the rail opens */
    for (int i = 0; i < nrows; i++) {
        const Row *r = &rows[i];
        float h = row_h(r);
        bool f = m->open && i == m->sel;
        bool active = (r->kind == R_HOME && m->active == PZ_SIDE_HOME) || (r->kind == R_SEARCH && m->active == PZ_SIDE_SEARCH) ||
                      (r->kind == R_LIBS && m->active == PZ_SIDE_LIB && (!m->open || !m->libs_open)) ||
                      ((r->kind == R_LIB || r->kind == R_HLIB) && m->active == PZ_SIDE_LIB && r->lib == m->active_lib);
        float x = 12, rw = w - 24;
        /* the pill: focused white, current a soft accent */
        if (f) fill_rrect(x, y, rw, h, h / 2, C_FOCUS);
        else if (active) fill_rrect(x, y, rw, h, h / 2, color_alpha(PZ_ACCENT, 0.22f));
        Color c = f ? RGB(12, 12, 14) : active ? C_TEXT : C_TEXT2;
        Color lc = color_alpha(c, la * (c.a / 255.0f));
        float ic = CLOSED_W / 2, cy = y + h / 2;
        switch (r->kind) {
        case R_HOME: case R_SEARCH: case R_SETTINGS: case R_LIBS: {
            IconId id = r->kind == R_HOME ? ICON_TV : r->kind == R_SEARCH ? ICON_SEARCH : r->kind == R_SETTINGS ? ICON_GEAR : ICON_FOLDER;
            draw_icon(id, ic, cy, 37, active && !f ? PZ_ACCENT : c);
            const char *lbl = r->kind == R_HOME ? T("Home") : r->kind == R_SEARCH ? T("Search") : r->kind == R_SETTINGS ? T("Settings") : T("Libraries");
            if (la > 0) text_draw_clip(active || f ? F_BOLD : F_SEMI, 24, CLOSED_W + 4, cy - 15, OPEN_W - CLOSED_W - 60, lc, AL_LEFT, lbl);
            if (r->kind == R_LIBS && la > 0) chevron(w - 44, cy, m->libs_open, lc);
            break;
        }
        case R_SERVER: {
            const char *name = r->srv >= 0 && r->srv < pz_nsrv ? pz_srv[r->srv].name : "";
            Color sc = f ? c : color_alpha(C_TEXT3, la);
            text_draw_clip(F_BOLD, 19, CLOSED_W + 4, cy - 12, OPEN_W - CLOSED_W - 70, sc, AL_LEFT, name);
            chevron(w - 44, cy, !srv_folded(m, r->srv), sc);
            break;
        }
        case R_HIDDEN: {
            int nh = 0;
            for (int k = 0; k < m->nlibs; k++) nh += m->hidden[k];
            char lbl[80];
            snprintf(lbl, sizeof lbl, T("Hidden libraries (%d)"), nh);
            Color hc = f ? c : color_alpha(C_TEXT3, la);
            text_draw_clip(F_SEMI, 20, CLOSED_W + 4, cy - 13, OPEN_W - CLOSED_W - 70, hc, AL_LEFT, lbl);
            chevron(w - 44, cy, m->hidden_open, hc);
            break;
        }
        default: { /* a library */
            const PzLib *l = &m->libs[r->lib];
            draw_icon(lib_icon(l), ic + 10, cy, 31, color_alpha(c, la * (c.a / 255.0f)));
            text_draw_clip(active || f ? F_BOLD : F_REG, 22, CLOSED_W + 14, cy - 14, OPEN_W - CLOSED_W - 50, lc, AL_LEFT, l->title);
            break;
        }
        }
        y += h + GAP;
    }
    clip_pop();
}

static int act_of(PzSide *m, const Row *r, int *lib) {
    *lib = r->lib;
    switch (r->kind) {
    case R_HOME: return PZ_SIDE_HOME;
    case R_SEARCH: return PZ_SIDE_SEARCH;
    case R_SETTINGS: return PZ_SIDE_SETTINGS;
    case R_LIB: case R_HLIB: return PZ_SIDE_LIB;
    case R_LIBS: m->libs_open = !m->libs_open; return -1;
    case R_HIDDEN: m->hidden_open = !m->hidden_open; return -1;
    case R_SERVER: if (r->srv >= 0 && r->srv < PZ_MAX_SRV) m->srv_folded[r->srv] = !m->srv_folded[r->srv]; return -1;
    default: return -1;
    }
}

bool pz_side_input(PzSide *m, const InputEvent *ev, int *act, int *lib) {
    *act = -1;
    *lib = -1;
    if (!m->open) return false;
    build(m);
    switch (ev->a) {
    case A_UP: if (m->sel > 0) m->sel--; return true;
    case A_DOWN: if (m->sel + 1 < nrows) m->sel++; return true;
    case A_RIGHT: case A_BACK: case A_MENU: m->open = false; return true;
    case A_LEFT: return true;
    case A_OK:
        if (ev->repeat || m->sel >= nrows) return true;
        *act = act_of(m, &rows[m->sel], lib);
        if (*act >= 0) m->open = false;
        return true;
    case A_INFO: /* on a library: hide it / show it again */
        if (!ev->repeat && m->sel < nrows && (rows[m->sel].kind == R_LIB || rows[m->sel].kind == R_HLIB)) {
            *act = PZ_SIDE_LIBMENU;
            *lib = rows[m->sel].lib;
        }
        return true;
    default: return true;
    }
}

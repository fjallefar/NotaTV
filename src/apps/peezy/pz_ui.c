/* Peezy: the main screen (Plezy's TV main screen): the side menu on the left and one of
 *   home: the spotlight and one active row (pz_rail.c), rows from every server;
 *   search: the results the same way (one row per kind);
 *   a library: its tabs (pz_library.c), the side menu stays.
 * The side menu: Home, Search, the libraries of every server, Accounts. */
#include "pz.h"

#define EDGE 29.0f          /* the rail's inset (focus room + padding) */

enum { V_HOME, V_SEARCH, V_LIBRARY };

typedef struct {
    int view;
    PzSide side;
    int side_gen;          /* pz_gen when the servers were asked */
    int lib_gen, removed;  /* pz_lib_gen, pz_removed */
    char lib_srv[96];      /* the open library's server (its id) */
    PzRail rail;
    PzLibView *lib;
    bool loading, loaded;
    int gen, play_gen;
    int welcome;           /* the welcome screen's / the error screen's focused button */
    int err, err_srv;      /* the last load: the worst error (PZE_*) and its server (-1 = several) */
    char query[200];
} Main;

static Main *live; /* the open main screen (jobs check it is still there) */

static float content_x(void) { return pz_side_w() + EDGE; }

/* ---------- loading ---------- */
typedef struct { PzSnap sn; PzRow *rows; int n; int gen, accs; bool search; char q[200]; PzLib *libs; int nlibs; } Load;

static void load_work(void *arg) {
    Load *l = arg;
    if (l->search) l->n = pz_search_all(&l->sn, l->q, &l->rows);
    else {
        l->n = pz_home(&l->sn, &l->rows);
        l->nlibs = pz_libraries_all(&l->sn, &l->libs);
    }
}
static void load_done(void *arg) {
    Load *l = arg;
    Main *v = live;
    if (!v || l->gen != v->gen || l->accs != pz_gen) { /* (the servers changed meanwhile: update asks again) */
        if (v && l->gen == v->gen) v->loading = false;
        for (int i = 0; i < l->n; i++) pz_row_free(&l->rows[i]);
        free(l->rows);
        free(l->libs);
        explicit_bzero(&l->sn, sizeof l->sn);
        free(l);
        return;
    }
    pz_rail_set(&v->rail, l->rows, l->n);
    /* what went wrong: the worst error and on which server */
    v->err = PZE_OK;
    v->err_srv = -1;
    int nbad = 0;
    for (int i = 0; i < l->sn.n; i++)
        if (l->sn.err[i] > PZE_OK) {
            nbad++;
            if (l->sn.err[i] > v->err) { v->err = l->sn.err[i]; v->err_srv = i; }
        }
    if (nbad > 1 && v->err != PZE_AUTH) v->err_srv = -1;
    for (int i = 0; i < l->sn.n && i < pz_nsrv; i++) /* a Plex server at none of its addresses: ask plex.tv again */
        if (l->sn.err[i] == PZE_NET && pz_srv[i].kind == PZ_PLEX) pz_plex_refind(pz_srv[i].account);
    if (v->err && l->n) { /* something came: say which server is missing, briefly */
        char t[120], m[300];
        pz_err_text(v->err, v->err_srv, t, sizeof t, m, sizeof m);
        if (v->err == PZE_AUTH || v->err_srv < 0 || (v->err == PZE_NET && !pz_net_up())) app_toast("%s", m);
        else app_toast(v->err == PZE_NET ? T("%s does not answer") : T("%s answered with an error"), pz_srv[v->err_srv].name);
    }
    v->welcome = 0;
    if (!l->search) {
        pz_side_set_libs(&v->side, l->libs, l->nlibs);
        const PzLib *o = v->view == V_LIBRARY && v->lib ? pz_libview_lib(v->lib) : NULL;
        for (int i = 0; o && i < v->side.nlibs; i++) if (v->side.libs[i].srv == o->srv && !strcmp(v->side.libs[i].id, o->id)) v->side.active_lib = i;
    }
    free(l->libs);
    l->libs = NULL;
    v->loading = false;
    v->loaded = true;
    explicit_bzero(&l->sn, sizeof l->sn);
    free(l);
}
static void load(Main *v, bool search) {
    Load *l = xcalloc(1, sizeof *l);
    pz_snap(&l->sn);
    l->gen = v->gen = pz_serial();
    l->accs = v->side_gen = pz_gen;
    l->search = search;
    snprintf(l->q, sizeof l->q, "%s", v->query);
    v->loading = true;
    job_submit_q(JQ_SLOW, load_work, load_done, l);
}

/* ---------- what the side menu opens ---------- */
static void close_lib(Main *v) {
    if (v->lib) pz_libview_free(v->lib);
    v->lib = NULL;
}

static void search_done(void *ud, const char *q) {
    Main *v = ud;
    if (!q || !*q || live != v) return;
    close_lib(v);
    snprintf(v->query, sizeof v->query, "%s", q);
    v->view = V_SEARCH;
    v->side.active = PZ_SIDE_SEARCH;
    pz_rail_clear(&v->rail);
    load(v, true);
}

static void go_home(Main *v) {
    close_lib(v);
    if (v->view != V_HOME) pz_rail_clear(&v->rail);
    v->view = V_HOME;
    v->side.active = PZ_SIDE_HOME;
    v->query[0] = 0;
    load(v, false);
}

static void open_lib(Main *v, int li) {
    if (li < 0 || li >= v->side.nlibs) return;
    close_lib(v);
    v->view = V_LIBRARY;
    v->side.active = PZ_SIDE_LIB;
    v->side.active_lib = li;
    int s = v->side.libs[li].srv;
    snprintf(v->lib_srv, sizeof v->lib_srv, "%s", s >= 0 && s < pz_nsrv ? pz_srv[s].id : "");
    v->lib = pz_libview_new(&v->side.libs[li], content_x());
}

/* the open library's server is still there, in the same place, and shown */
static bool lib_here(Main *v) {
    int s = v->lib ? pz_libview_lib(v->lib)->srv : -1;
    return s >= 0 && s < pz_nsrv && pz_srv[s].enabled && !strcmp(pz_srv[s].id, v->lib_srv);
}

/* something changed: libraries hidden or moved (only the menu), something was played or marked, or the servers did */
static void refresh(Main *v) {
    if (v->lib_gen != pz_lib_gen) {
        v->lib_gen = pz_lib_gen;
        int n = v->side.nlibs;
        PzLib *l = n ? xmalloc(sizeof *l * (size_t)n) : NULL;
        if (n) memcpy(l, v->side.libs, sizeof *l * (size_t)n);
        pz_side_set_libs(&v->side, l, n);
        free(l);
    }
    if (v->loading || (v->side_gen == pz_gen && v->play_gen == pz_play_gen)) return;
    bool accounts = v->side_gen != pz_gen;
    v->side_gen = pz_gen;
    v->play_gen = pz_play_gen;
    if (v->removed != pz_removed) { /* the servers have moved in the list: what is shown points at the old places */
        v->removed = pz_removed;
        pz_rail_clear(&v->rail);
        pz_side_set_libs(&v->side, NULL, 0);
    }
    if (v->view == V_LIBRARY && accounts && !lib_here(v)) { go_home(v); return; }
    if (!pz_any_server()) { pz_rail_clear(&v->rail); return; }
    if (v->view == V_LIBRARY && !accounts) pz_libview_reload(v->lib);
    load(v, v->view == V_SEARCH);
}

static int menu_lib = -1;
static void libmenu_cb(void *ud, int idx) {
    Main *v = ud;
    if (live != v || idx < 0 || menu_lib < 0 || menu_lib >= v->side.nlibs) return;
    if (idx == 0) {
        pz_lib_set_hidden(&v->side.libs[menu_lib], !pz_lib_hidden(&v->side.libs[menu_lib]));
        refresh(v);
    } else app_push(pz_manage_libs_screen());
}

/* Settings: Peezy's page in NotaTV's settings (older NotaTV: Accounts and servers) */
static void open_settings(void) {
    if (app_settings_open && app_settings_open("peezy")) return;
    app_push(pz_accounts_screen());
}

static void side_activate(Main *v, int act, int lib) {
    if (act == PZ_SIDE_HOME) go_home(v);
    else if (act == PZ_SIDE_SEARCH) keyboard_open(T("Search all servers"), v->query, false, search_done, v);
    else if (act == PZ_SIDE_LIB) open_lib(v, lib);
    else if (act == PZ_SIDE_SETTINGS) open_settings();
    else if (act == PZ_SIDE_LIBMENU && lib >= 0 && lib < v->side.nlibs) {
        menu_lib = lib;
        static const char *items[2];
        items[0] = v->side.hidden[lib] ? T("Show in the menu") : T("Hide in the menu");
        items[1] = T("Manage libraries");
        choice_open(v->side.libs[lib].title, items, 2, 0, libmenu_cb, v);
    }
}

/* ---------- screen ---------- */
static void m_enter(Screen *s) {
    Main *v = s->st;
    live = v;
    pz_side_init(&v->side);
    pz_rail_init(&v->rail, content_x(), 1);
    v->play_gen = pz_play_gen;
    v->side_gen = pz_gen;
    v->lib_gen = pz_lib_gen;
    v->removed = pz_removed;
    if (pz_any_server()) load(v, false);
}
static void m_resume(Screen *s) {
    Main *v = s->st;
    live = v;
    refresh(v);
}
static void m_destroy(Screen *s) {
    Main *v = s->st;
    if (live == v) live = NULL;
    close_lib(v);
    pz_rail_clear(&v->rail);
    pz_side_free(&v->side);
    free(v);
    free(s);
}

static void m_update(Screen *s, float dt) {
    Main *v = s->st;
    pz_side_update(&v->side, dt);
    pz_url_apply();
    refresh(v);
    if (v->view == V_LIBRARY && v->lib) pz_libview_update(v->lib, dt);
    else pz_rail_update(&v->rail, dt);
}

static void m_draw(Screen *s) {
    Main *v = s->st;
    bool focus = !v->side.open;
    if (!pz_any_server()) {
        draw_background();
        draw_topbar(NULL);
        static const char *btn[2];
        btn[0] = T("Sign in to Plex");
        btn[1] = T("Add Jellyfin or Emby");
        const char *const *b = btn;
        if (draw_empty_ex) draw_empty_ex(ICON_FILM, PZ_ACCENT, T("Welcome to Peezy"),
                                         T("Plex, Jellyfin and Emby in one place. Sign in to your servers to get started - you can add more later."),
                                         b, 2, focus ? v->welcome : -1);
        else draw_empty(T("Welcome to Peezy"), T("Sign in to your servers to get started."));
        pz_side_draw(&v->side);
        return;
    }
    if (v->view == V_LIBRARY && v->lib) {
        pz_libview_draw(v->lib, focus);
        pz_side_draw(&v->side);
        return;
    }
    pz_rail_draw_bg(&v->rail);
    draw_topbar(NULL);
    if (v->view == V_SEARCH) text_draw(F_SEMI, 28, content_x() + 12, 60, C_TEXT2, AL_LEFT, v->query);
    if (!v->rail.nrows) {
        if (v->loading) draw_spinner(UI_W / 2, UI_H / 2, 30, C_TEXT);
        else if (v->loaded && v->err) pz_draw_error(v->err, v->err_srv, focus ? v->welcome : -1);
        else if (v->loaded) draw_empty(v->view == V_SEARCH ? T("Nothing found") : T("Nothing here yet"),
                                       v->view == V_SEARCH ? T("Try another word.") : T("Your libraries are empty."));
    }
    pz_rail_draw(&v->rail, focus);
    pz_side_draw(&v->side);
}

static bool m_input(Screen *s, const InputEvent *ev) {
    Main *v = s->st;
    int act, lib;
    if (pz_side_input(&v->side, ev, &act, &lib)) {
        if (act >= 0) side_activate(v, act, lib);
        return true;
    }
    if (!pz_any_server()) { /* the welcome screen's two buttons */
        if (buttons_nav(&v->welcome, 2, ev)) return true;
        if (ev->a == A_OK && !ev->repeat) { if (v->welcome == 0) pz_login_plex(); else pz_login_jf(); return true; }
        if (ev->a == A_LEFT || ev->a == A_MENU) { pz_side_open(&v->side); return true; }
        return false;
    }
    if (ev->a == A_MENU) { pz_side_open(&v->side); return true; }
    if (ev->a == A_SEARCH) { keyboard_open(T("Search all servers"), "", false, search_done, v); return true; }
    if (v->view == V_LIBRARY && v->lib) {
        if (pz_libview_input(v->lib, ev)) return true;
        if (ev->a == A_LEFT) { pz_side_open(&v->side); return true; }
        if (ev->a == A_BACK) { go_home(v); return true; }
        return false;
    }
    if (!v->rail.nrows && v->loaded && !v->loading && v->err) { /* the error screen's buttons */
        if (buttons_nav(&v->welcome, 2, ev)) return true;
        if (ev->a == A_OK && !ev->repeat) {
            if (pz_error_button(v->err, v->err_srv, v->welcome)) load(v, v->view == V_SEARCH);
            return true;
        }
    }
    if (pz_rail_input(&v->rail, ev)) return true;
    if (ev->a == A_LEFT) { pz_side_open(&v->side); return true; }
    if (ev->a == A_BACK && v->view == V_SEARCH) { go_home(v); return true; }
    return ev->a == A_UP;
}

Screen *pz_main_screen(void) {
    Screen *s = xcalloc(1, sizeof *s);
    s->name = "peezy";
    s->st = xcalloc(1, sizeof(Main));
    s->enter = m_enter;
    s->resume = m_resume;
    s->update = m_update;
    s->draw = m_draw;
    s->input = m_input;
    s->destroy = m_destroy;
    return s;
}

/* ---------- the error screen (shared): what went wrong and what to do ---------- */
static const char *err_btn(int err, int i) {
    if (err == PZE_AUTH) return i == 0 ? T("Sign in again") : T("Try again");
    return i == 0 ? T("Try again") : T("Accounts and servers");
}
void pz_draw_error(int err, int si, int sel) {
    char t[120], m[300];
    pz_err_text(err, si, t, sizeof t, m, sizeof m);
    static const char *b[2];
    b[0] = err_btn(err, 0);
    b[1] = err_btn(err, 1);
    if (draw_empty_ex) draw_empty_ex(err == PZE_AUTH ? ICON_LOCK : err == PZE_NET ? ICON_WIFI : ICON_RESTART, PZ_ACCENT, t, m, b, 2, sel);
    else draw_empty(t, m);
}
/* true = try again (the caller loads again) */
bool pz_error_button(int err, int si, int i) {
    if (err == PZE_AUTH && i == 0) { pz_relogin(si); return false; }
    if (err != PZE_AUTH && i == 1) { app_push(pz_accounts_screen()); return false; }
    return true;
}

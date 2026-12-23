/* Peezy: "Manage libraries" (Plezy's library management from Settings): every library of every server in the side
 * menu's order; OK on one: show or hide it in the menu, move it up or down. Saved in peezy.json (pz_lib_*). */
#include "pz.h"

typedef struct {
    PzLib *libs;
    int n, sel, gen;
    bool loading;
    float sy;
} Manage;

static Manage *live;

typedef struct { PzSnap sn; PzLib *libs; int n, gen; } MJob;
static void mj_work(void *arg) { MJob *j = arg; j->n = pz_libraries_all(&j->sn, &j->libs); }
static void mj_done(void *arg) {
    MJob *j = arg;
    Manage *m = live;
    if (m && j->gen == m->gen) {
        free(m->libs);
        m->libs = j->libs;
        m->n = j->n;
        j->libs = NULL;
        pz_lib_sort(m->libs, m->n);
        m->loading = false;
        if (m->sel >= m->n) m->sel = m->n ? m->n - 1 : 0;
    }
    free(j->libs);
    explicit_bzero(&j->sn, sizeof j->sn);
    free(j);
}
static void load(Manage *m) {
    MJob *j = xcalloc(1, sizeof *j);
    pz_snap(&j->sn);
    j->gen = m->gen = pz_serial();
    m->loading = true;
    job_submit_q(JQ_SLOW, mj_work, mj_done, j);
}

static void move(Manage *m, int d) {
    int to = m->sel + d;
    if (to < 0 || to >= m->n) return;
    PzLib t = m->libs[m->sel];
    m->libs[m->sel] = m->libs[to];
    m->libs[to] = t;
    m->sel = to;
    pz_lib_save_order(m->libs, m->n);
}

static void menu_cb(void *ud, int idx) {
    (void)ud;
    Manage *m = live;
    if (!m || idx < 0 || m->sel >= m->n) return;
    if (idx == 0) pz_lib_set_hidden(&m->libs[m->sel], !pz_lib_hidden(&m->libs[m->sel]));
    else move(m, idx == 1 ? -1 : 1);
}

static void m_enter(Screen *s) { live = s->st; load(s->st); }
static void m_resume(Screen *s) { live = s->st; }
static void m_update(Screen *s, float dt) {
    Manage *m = s->st;
    float t = (m->sel - 6) * 92.0f;
    m->sy = anim_to(m->sy, t > 0 ? t : 0, dt, 12);
}
static void m_draw(Screen *s) {
    Manage *m = s->st;
    draw_background();
    draw_topbar(T("Manage libraries"));
    float x = 160, w = UI_W - 320;
    text_draw(F_REG, 24, x, 120, C_TEXT3, AL_LEFT, T("Choose which libraries the side menu shows, and in which order"));
    if (!m->n) {
        if (m->loading) draw_spinner(UI_W / 2, UI_H / 2, 30, C_TEXT);
        else draw_empty(T("No libraries"), T("The servers did not answer, or they have no libraries."));
        return;
    }
    clip_push(0, 170, UI_W, UI_H - 170);
    for (int i = 0; i < m->n; i++) {
        const PzLib *l = &m->libs[i];
        float y = 190 + i * 92 - m->sy;
        bool f = i == m->sel, hid = pz_lib_hidden(l);
        float fa = ui_focus(&m->libs[i], f);
        ui_focus_under(x, y, w, 80, 16, fa);
        fill_rrect(x, y, w, 80, 16, f ? C_SURFACE2 : C_SURFACE);
        IconId ic = l->kind == PL_SHOWS ? ICON_TV : l->kind == PL_MUSIC ? ICON_MUSIC : ICON_FILM;
        draw_icon(ic, x + 46, y + 40, 34, hid ? C_TEXT3 : PZ_ACCENT);
        text_draw_clip(F_SEMI, 28, x + 90, y + 10, w - 400, hid ? C_TEXT2 : C_TEXT, AL_LEFT, l->title);
        const char *srv = l->srv >= 0 && l->srv < pz_nsrv ? pz_srv[l->srv].name : "";
        text_draw_clip(F_REG, 22, x + 90, y + 46, w - 400, C_TEXT3, AL_LEFT, srv);
        text_draw(F_SEMI, 24, x + w - 30, y + 26, hid ? C_TEXT3 : C_TEXT2, AL_RIGHT, hid ? T("Hidden") : T("Shown"));
        ui_focus_over(x, y, w, 80, 16, fa);
    }
    clip_pop();
}
static bool m_input(Screen *s, const InputEvent *ev) {
    Manage *m = s->st;
    switch (ev->a) {
    case A_UP: if (m->sel > 0) m->sel--; return true;
    case A_DOWN: if (m->sel < m->n - 1) m->sel++; return true;
    case A_OK: {
        if (ev->repeat || m->sel >= m->n) return true;
        static const char *items[3];
        items[0] = pz_lib_hidden(&m->libs[m->sel]) ? T("Show in the menu") : T("Hide in the menu");
        items[1] = T("Move up");
        items[2] = T("Move down");
        choice_open(m->libs[m->sel].title, items, 3, 0, menu_cb, NULL);
        return true;
    }
    default: return false;
    }
}
static void m_destroy(Screen *s) {
    Manage *m = s->st;
    if (live == m) live = NULL;
    free(m->libs);
    free(m);
    free(s);
}
Screen *pz_manage_libs_screen(void) {
    Screen *s = xcalloc(1, sizeof *s);
    s->name = "peezy-libraries";
    s->st = xcalloc(1, sizeof(Manage));
    s->enter = m_enter;
    s->resume = m_resume;
    s->update = m_update;
    s->draw = m_draw;
    s->input = m_input;
    s->destroy = m_destroy;
    return s;
}

/* Peezy: signing in and the accounts.
 *   Plex: a PIN (plex.tv/link, or the QR code), checked every 2 s; then the account's servers from plex.tv.
 *   Jellyfin/Emby: servers found on the network (or an address typed in), which of the two is found out, then
 *   username and password.
 *   Accounts and servers: show/hide each server, sign out of one account or server, add more, find servers again. */
#include "pz.h"

/* ---------- Plex ---------- */
typedef struct {
    PzPin pin;
    bool have_pin, failed, finding;
    double last;
    bool busy;
    char msg[200];
    int acc_fix;       /* refreshing an existing account (index), -1 = new */
    int serial;        /* this sign-in's number: an answer to an earlier one is not for this screen */
} Link;
static Link *link_live;

typedef struct { PzPin pin; char token[200]; bool ok; PzPlexFound f; int kind, serial; } LinkJob; /* kind 0 new pin, 1 check, 2 servers */
static void lj_work(void *arg) {
    LinkJob *j = arg;
    if (j->kind == 0) j->ok = pz_plex_pin_new(&j->pin);
    else if (j->kind == 1) j->ok = pz_plex_pin_check(&j->pin, j->token, sizeof j->token);
    else pz_plex_find(j->token, &j->f);
}

/* the account's servers into the list (main thread) */
static int put_account(const char *token, const PzPlexFound *f, int acc) {
    /* "Sign in again", but with another Plex user: the old account and its servers go, and this one is added */
    if (acc >= 0 && acc < pz_nacc && f->id[0] && pz_acc[acc].id[0] && strcmp(pz_acc[acc].id, f->id)) {
        pz_account_remove(acc);
        acc = -1;
    }
    if (acc < 0) {
        for (int i = 0; i < pz_nacc; i++) if (f->id[0] && !strcmp(pz_acc[i].id, f->id)) acc = i;
        if (acc < 0) {
            if (pz_nacc >= PZ_MAX_ACC) return -1;
            acc = pz_nacc++;
        }
        memset(&pz_acc[acc], 0, sizeof pz_acc[acc]);
        snprintf(pz_acc[acc].token, sizeof pz_acc[acc].token, "%s", token);
        snprintf(pz_acc[acc].name, sizeof pz_acc[acc].name, "%s", f->user[0] ? f->user : "Plex");
        snprintf(pz_acc[acc].id, sizeof pz_acc[acc].id, "%s", f->id);
    } else if (acc < pz_nacc) snprintf(pz_acc[acc].token, sizeof pz_acc[acc].token, "%s", token); /* signed in again */
    int n = 0;
    for (int i = 0; i < f->n; i++) {
        PzServer s = f->s[i];
        s.account = acc;
        s.enabled = s.url[0] != 0; /* every server that answers is shown (hide them under Accounts) */
        if (pz_server_put(&s) >= 0) n++;
    }
    pz_save();
    return n;
}

static void link_job_done(void *arg) {
    LinkJob *j = arg;
    Link *l = link_live;
    if (l && l->serial == j->serial) {
        l->busy = false;
        if (j->kind == 0) {
            if (j->ok) { l->pin = j->pin; l->have_pin = true; }
            else { l->failed = true; snprintf(l->msg, sizeof l->msg, "%s", T("Cannot reach plex.tv - check the network")); }
        } else if (j->kind == 1 && j->pin.gone) { /* expired: link_update fetches a new code */
            l->have_pin = false;
        } else if (j->kind == 1 && j->ok) { /* linked: now the servers */
            l->finding = true;
            LinkJob *k = xcalloc(1, sizeof *k);
            k->kind = 2;
            k->serial = l->serial;
            snprintf(k->token, sizeof k->token, "%s", j->token);
            l->busy = true;
            job_submit_q(JQ_SLOW, lj_work, link_job_done, k);
        } else if (j->kind == 2) {
            if (!j->f.ok) { l->failed = true; l->finding = false; snprintf(l->msg, sizeof l->msg, "%s", T("Could not get your servers from plex.tv")); }
            else {
                int n = put_account(j->token, &j->f, l->acc_fix);
                if (n > 0) app_toast(T("Signed in to Plex as %s - %d servers"), j->f.user[0] ? j->f.user : "Plex", n);
                else app_toast(T("Signed in, but your Plex account has no servers"));
                link_live = NULL;
                app_pop();
            }
        }
    }
    explicit_bzero(j, sizeof *j);
    free(j);
}

static void link_update(Screen *s, float dt) {
    (void)dt;
    Link *l = s->st;
    if (l->busy || l->failed || l->finding) return;
    if (!l->have_pin) {
        l->busy = true;
        LinkJob *j = xcalloc(1, sizeof *j);
        j->kind = 0;
        j->serial = l->serial;
        job_submit(lj_work, link_job_done, j);
        return;
    }
    if (app_time() - l->last > 2) {
        l->last = app_time();
        l->busy = true;
        LinkJob *j = xcalloc(1, sizeof *j);
        j->kind = 1;
        j->serial = l->serial;
        j->pin = l->pin;
        job_submit(lj_work, link_job_done, j);
    }
}
static void link_draw(Screen *s) {
    Link *l = s->st;
    draw_background();
    draw_topbar(NULL);
    float cx = UI_W / 2;
    text_draw(F_TITLE, 52, cx, 170, C_TEXT, AL_CENTER, T("Sign in to Plex"));
    if (l->failed) {
        text_draw(F_REG, 30, cx, 480, C_TEXT2, AL_CENTER, l->msg);
        text_draw(F_REG, 24, cx, UI_H - 90, C_TEXT3, AL_CENTER, T("OK: try again   ·   Back: cancel"));
        return;
    }
    if (l->finding) {
        draw_spinner(cx, 500, 30, C_TEXT);
        text_draw(F_REG, 28, cx, 560, C_TEXT2, AL_CENTER, T("Signed in - finding your servers…"));
        return;
    }
    if (!l->have_pin) { draw_spinner(cx, 500, 30, C_TEXT); return; }
    text_draw(F_REG, 30, cx, 270, C_TEXT2, AL_CENTER, T("On your phone or computer, go to  plex.tv/link  and enter this code:"));
    float cw = text_width(F_BOLD, 120, l->pin.code) + 120;
    fill_rrect(cx - cw / 2 - 180, 360, cw, 200, 28, C_SURFACE);
    text_draw(F_BOLD, 120, cx - 180, 385, PZ_ACCENT, AL_CENTER, l->pin.code);
    char url[80];
    snprintf(url, sizeof url, "https://plex.tv/link?pin=%s", l->pin.code);
    fill_rrect(cx + cw / 2 - 120, 330, 260, 260, 20, RGB(255, 255, 255));
    draw_qr(url, cx + cw / 2 - 105, 345, 230);
    text_draw(F_REG, 24, cx + cw / 2 + 10, 605, C_TEXT3, AL_CENTER, T("or scan the code"));
    draw_spinner(cx, 720, 18, C_TEXT3);
    text_draw(F_REG, 24, cx, 760, C_TEXT3, AL_CENTER, T("Waiting for you to link…"));
}
static bool link_input(Screen *s, const InputEvent *ev) {
    Link *l = s->st;
    if (ev->a == A_OK && l->failed && !ev->repeat) { l->failed = false; l->have_pin = false; return true; }
    return ev->a != A_BACK && ev->a != A_HOME;
}
static void link_destroy(Screen *s) {
    if (link_live == s->st) link_live = NULL;
    explicit_bzero(s->st, sizeof(Link));
    free(s->st);
    free(s);
}
static void link_open(int acc_fix) {
    Screen *s = xcalloc(1, sizeof *s);
    Link *l = xcalloc(1, sizeof *l);
    l->acc_fix = acc_fix;
    l->serial = pz_serial();
    link_live = l;
    s->name = "peezy-link";
    s->st = l;
    s->update = link_update;
    s->draw = link_draw;
    s->input = link_input;
    s->destroy = link_destroy;
    app_push(s);
}
void pz_login_plex(void) { link_open(-1); }

/* ---------- Jellyfin / Emby ---------- */
typedef struct { PzServer s; char user[128], pw[256], err[200]; bool ok; int step, forgets; Screen *from; } JfJob; /* step 0 probe, 1 login */
static JfJob *jf_pending; /* between the keyboards */

static void jf_work(void *arg) {
    JfJob *j = arg;
    if (j->step == 0) j->ok = pz_jf_probe(j->s.url, &j->s, j->err, sizeof j->err);
    else j->ok = pz_jf_login(&j->s, j->user, j->pw, j->err, sizeof j->err);
    explicit_bzero(j->pw, sizeof j->pw);
}
static void jf_user_done(void *ud, const char *u);
static void jf_job_done(void *arg) {
    JfJob *j = arg;
    /* signed out of everything meanwhile, or (before the user name) gone on to another screen: not any more */
    bool gone = j->forgets != pz_forgets || (j->step == 0 && app_top() != j->from);
    if (!j->ok || gone) {
        if (!gone) app_toast("%s", j->err);
        else if (j->ok && j->step == 1) pz_tell_logout(&j->s, 1);
        explicit_bzero(j, sizeof *j);
        free(j);
        return;
    }
    if (j->step == 0) { /* found: who are you? */
        if (pz_jf_plain(j->s.url)) app_toast(T("Warning: this connection is not encrypted"));
        jf_pending = j;
        char t[200];
        snprintf(t, sizeof t, T("%s (%s): username"), j->s.name, pz_kind_name(j->s.kind));
        keyboard_open(t, "", false, jf_user_done, NULL);
        return;
    }
    int i = pz_server_put(&j->s);
    if (i >= 0) {
        pz_srv[i].enabled = true;
        pz_save();
        app_toast(T("Signed in to %s as %s"), j->s.name, j->s.uname);
    }
    explicit_bzero(j, sizeof *j);
    free(j);
}
static void jf_pw_done(void *ud, const char *pw) {
    (void)ud;
    JfJob *j = jf_pending;
    jf_pending = NULL;
    if (!j) return;
    if (!pw) { explicit_bzero(j, sizeof *j); free(j); return; }
    snprintf(j->pw, sizeof j->pw, "%s", pw);
    j->step = 1;
    job_submit_q(JQ_SLOW, jf_work, jf_job_done, j);
}
static void jf_user_done(void *ud, const char *u) {
    (void)ud;
    JfJob *j = jf_pending;
    if (!j) return;
    if (!u || !*u) { jf_pending = NULL; explicit_bzero(j, sizeof *j); free(j); return; }
    snprintf(j->user, sizeof j->user, "%s", u);
    keyboard_open(T("Password"), "", true, jf_pw_done, NULL);
}
static void jf_probe(const char *url) {
    JfJob *j = xcalloc(1, sizeof *j);
    snprintf(j->s.url, sizeof j->s.url, "%s", url);
    j->step = 0;
    j->forgets = pz_forgets;
    j->from = app_top();
    app_toast(T("Looking for the server…"));
    job_submit_q(JQ_SLOW, jf_work, jf_job_done, j);
}
static void jf_url_done(void *ud, const char *text) {
    (void)ud;
    if (text && *text) jf_probe(text);
}

static DiscServer *found;
static int nfound;
static void found_pick(void *ud, int idx) {
    (void)ud;
    if (idx >= 0 && idx < nfound) jf_probe(found[idx].url);
    else if (idx == nfound) keyboard_open(T("Server address (e.g. 192.168.1.10:8096)"), "", false, jf_url_done, NULL);
    free(found);
    found = NULL;
    nfound = 0;
}
static Screen *disc_from; /* the screen that asked: no question on top of another one */
static void disc_done(void *ud, const DiscServer *s, int n) {
    (void)ud;
    if (app_top() != disc_from) return;
    if (n <= 0) { keyboard_open(T("Server address (e.g. 192.168.1.10:8096)"), "", false, jf_url_done, NULL); return; }
    free(found);
    found = xcalloc((size_t)n, sizeof *found);
    memcpy(found, s, sizeof *found * (size_t)n);
    nfound = n;
    const char **items = xcalloc((size_t)n + 1, sizeof *items);
    char (*lbl)[300] = xcalloc((size_t)n, sizeof *lbl);
    for (int i = 0; i < n; i++) { snprintf(lbl[i], sizeof lbl[i], "%s  ·  %s", s[i].name, s[i].url); items[i] = lbl[i]; }
    items[n] = T("Enter the address myself");
    choice_open(T("Servers on your network"), items, n + 1, 0, found_pick, NULL);
    free(items);
    free(lbl);
}
/* none of a Plex server's addresses answers: ask plex.tv for the account's servers again (their addresses may have
   changed, e.g. a new public IP). At most every 10 minutes per account; quietly - the servers come back by themselves */
static double refound[PZ_MAX_ACC];
static void refind_done(void *arg) {
    LinkJob *j = arg;
    for (int a = 0; a < pz_nacc && j->f.ok; a++)
        if (!strcmp(pz_acc[a].token, j->token)) {
            put_account(j->token, &j->f, a);
            SDL_Log("peezy: asked plex.tv for the servers' addresses again");
        }
    explicit_bzero(j, sizeof *j);
    free(j);
}
void pz_plex_refind(int acc) {
    if (acc < 0 || acc >= pz_nacc || (refound[acc] > 0 && app_time() - refound[acc] < 600)) return;
    refound[acc] = app_time();
    LinkJob *k = xcalloc(1, sizeof *k);
    k->kind = 2;
    snprintf(k->token, sizeof k->token, "%s", pz_acc[acc].token);
    job_submit_q(JQ_SLOW, lj_work, refind_done, k);
}

/* "Sign in again": Plex through the account's PIN (its servers are found again), Jellyfin/Emby with user name and
   password at the server's address (the server keeps its place, its new token replaces the old) */
void pz_relogin(int si) {
    if (si < 0 || si >= pz_nsrv) { app_push(pz_accounts_screen()); return; }
    if (pz_srv[si].kind == PZ_PLEX) link_open(pz_srv[si].account >= 0 && pz_srv[si].account < pz_nacc ? pz_srv[si].account : -1);
    else jf_probe(pz_srv[si].url);
}

void pz_login_jf(void) {
    app_toast(T("Looking for servers on your network…"));
    disc_from = app_top();
    netdisc_start(DISC_JELLYFIN, disc_done, NULL);
}

/* ---------- accounts and servers ---------- */
typedef enum { R_ACC, R_SRV, R_ADD_PLEX, R_ADD_JF } RowKind;
typedef struct { RowKind k; int i; } Row;
typedef struct { Row rows[PZ_MAX_ACC + PZ_MAX_SRV * 2 + 4]; int n, sel; float sy; } Acc;
static Acc *acc_live;

static void acc_build(Acc *a) {
    a->n = 0;
    for (int i = 0; i < pz_nacc; i++) {
        a->rows[a->n++] = (Row){R_ACC, i};
        for (int k = 0; k < pz_nsrv; k++) if (pz_srv[k].account == i) a->rows[a->n++] = (Row){R_SRV, k};
    }
    for (int k = 0; k < pz_nsrv; k++) if (pz_srv[k].kind != PZ_PLEX || pz_srv[k].account < 0) a->rows[a->n++] = (Row){R_SRV, k};
    a->rows[a->n++] = (Row){R_ADD_PLEX, 0};
    a->rows[a->n++] = (Row){R_ADD_JF, 0};
    if (a->sel >= a->n) a->sel = a->n - 1;
}

static Row acc_row;
static void signout_cb(void *ud, bool yes) {
    (void)ud;
    if (!yes) return;
    if (acc_row.k == R_ACC && acc_row.i < pz_nacc) pz_account_remove(acc_row.i);
    else if (acc_row.k == R_SRV && acc_row.i < pz_nsrv) {
        pz_tell_logout(&pz_srv[acc_row.i], 1);
        pz_server_remove(acc_row.i);
    }
    pz_save();
    pz_row_refresh(); /* the home row was emptied: the other servers' titles */
    app_toast(T("Signed out"));
    if (acc_live) acc_build(acc_live);
}
static void row_menu_cb(void *ud, int idx) {
    (void)ud;
    if (idx < 0) return;
    if (acc_row.k == R_SRV ? acc_row.i >= pz_nsrv : acc_row.i >= pz_nacc) return;
    if (acc_row.k == R_SRV && idx == 0) { /* shown or hidden in Peezy - and on the home screen */
        pz_srv[acc_row.i].enabled = !pz_srv[acc_row.i].enabled;
        pz_save();
        pz_row_clear();
        pz_row_refresh();
        return;
    }
    if (acc_row.k == R_SRV && pz_srv[acc_row.i].kind == PZ_PLEX) return;
    if (acc_row.k == R_ACC && idx == 0) { link_open(acc_row.i); return; } /* find the servers again (same sign-in) */
    char t[200];
    if (acc_row.k == R_ACC) snprintf(t, sizeof t, T("Sign out of Plex (%s)?"), pz_acc[acc_row.i].name);
    else snprintf(t, sizeof t, T("Sign out of %s?"), pz_srv[acc_row.i].name);
    confirm_open(t, T("Peezy forgets the sign-in and the servers that came with it."), T("Sign out"), T("Cancel"), signout_cb, NULL);
}
static void acc_press(Acc *a) {
    Row r = a->rows[a->sel];
    acc_row = r;
    if (r.k == R_ADD_PLEX) { pz_login_plex(); return; }
    if (r.k == R_ADD_JF) { pz_login_jf(); return; }
    const char *items[2];
    int n = 0;
    if (r.k == R_SRV) {
        items[n++] = pz_srv[r.i].enabled ? T("Hide in Peezy") : T("Show in Peezy");
        if (pz_srv[r.i].kind != PZ_PLEX) items[n++] = T("Sign out");
        choice_open(pz_srv[r.i].name, items, n, 0, row_menu_cb, NULL);
    } else {
        items[n++] = T("Sign in again and find servers");
        items[n++] = T("Sign out");
        choice_open(pz_acc[r.i].name, items, n, 0, row_menu_cb, NULL);
    }
}

static void acc_enter(Screen *s) { acc_live = s->st; acc_build(s->st); }
static void acc_resume(Screen *s) { acc_live = s->st; acc_build(s->st); }
static void acc_update(Screen *s, float dt) {
    Acc *a = s->st;
    if (a->n == 0 || a->rows[a->n - 1].k != R_ADD_JF) acc_build(a);
    float t = (a->sel - 6) * 92.0f;
    a->sy = anim_to(a->sy, t > 0 ? t : 0, dt, 12);
}
static void acc_draw(Screen *s) {
    Acc *a = s->st;
    acc_build(a);
    draw_background();
    draw_topbar(T("Accounts and servers"));
    float x = 160, w = UI_W - 320;
    clip_push(0, 150, UI_W, UI_H - 150);
    for (int i = 0; i < a->n; i++) {
        Row r = a->rows[i];
        float y = 190 + i * 92 - a->sy;
        bool f = i == a->sel;
        float fa = ui_focus(&a->rows[i], f);
        float ix = r.k == R_SRV && pz_srv[r.i].kind == PZ_PLEX ? x + 60 : x;
        ui_focus_under(ix, y, w - (ix - x), 80, 16, fa);
        fill_rrect(ix, y, w - (ix - x), 80, 16, f ? C_SURFACE2 : C_SURFACE);
        char t[300], sub[300] = "";
        IconId ic = ICON_PLEX;
        if (r.k == R_ACC) { snprintf(t, sizeof t, "Plex  ·  %s", pz_acc[r.i].name); snprintf(sub, sizeof sub, "%s", T("Account")); }
        else if (r.k == R_SRV) {
            const PzServer *sv = &pz_srv[r.i];
            ic = sv->kind == PZ_PLEX ? ICON_FOLDER : ICON_FILM;
            if (sv->kind == PZ_PLEX) snprintf(t, sizeof t, "%s", sv->name);
            else snprintf(t, sizeof t, "%s  ·  %s  ·  %s", pz_kind_name(sv->kind), sv->name, sv->uname);
            snprintf(sub, sizeof sub, "%s", !sv->url[0] ? T("Cannot be reached") : sv->enabled ? T("Shown in Peezy") : T("Hidden"));
        } else if (r.k == R_ADD_PLEX) { snprintf(t, sizeof t, "%s", T("Sign in to Plex")); ic = ICON_PLEX; }
        else { snprintf(t, sizeof t, "%s", T("Add Jellyfin or Emby")); ic = ICON_FILM; }
        draw_icon(ic, ix + 46, y + 40, 34, r.k == R_SRV && !pz_srv[r.i].enabled ? C_TEXT3 : PZ_ACCENT);
        text_draw_clip(F_SEMI, 28, ix + 90, y + 10, w - 400, C_TEXT, AL_LEFT, t);
        if (sub[0]) text_draw_clip(F_REG, 22, ix + 90, y + 46, w - 400, C_TEXT3, AL_LEFT, sub);
        ui_focus_over(ix, y, w - (ix - x), 80, 16, fa);
    }
    clip_pop();
}
static bool acc_input(Screen *s, const InputEvent *ev) {
    Acc *a = s->st;
    switch (ev->a) {
    case A_UP: if (a->sel > 0) a->sel--; return true;
    case A_DOWN: if (a->sel < a->n - 1) a->sel++; return true;
    case A_OK: if (!ev->repeat) acc_press(a); return true;
    default: return false;
    }
}
static void acc_destroy(Screen *s) {
    if (acc_live == s->st) acc_live = NULL;
    free(s->st);
    free(s);
}
Screen *pz_accounts_screen(void) {
    Screen *s = xcalloc(1, sizeof *s);
    s->name = "peezy-accounts";
    s->st = xcalloc(1, sizeof(Acc));
    s->enter = acc_enter;
    s->resume = acc_resume;
    s->update = acc_update;
    s->draw = acc_draw;
    s->input = acc_input;
    s->destroy = acc_destroy;
    return s;
}

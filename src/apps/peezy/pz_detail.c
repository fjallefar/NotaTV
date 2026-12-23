/* Peezy: the detail page, Plezy's TV detail layout 1:1 in NotaTV's look (docs/plan-peezy.md "Design"):
 *   the title's backdrop over the whole screen (the home screen's scrims);
 *   at the left, bottom-aligned above the rows: logo (or title), the focused episode's title, metadata, summary
 *   (up to 3 lines) and the action row: Play/Resume, Trailer (when there is one), Watched, More;
 *   at the right of the action row the track status: what Play will use (picture, audio, subtitles) - here it can
 *   also be chosen (Plex saves the choice on the file, as the Plex app does; Jellyfin/Emby: Peezy remembers it);
 *   at the bottom one active row at a time: one row per season (its episodes), Cast, Extras, then the related rows
 *   (Plex's related hubs, Jellyfin/Emby "More Like This"). Cards are Plezy's detail size (0.72 of the home rail).
 * A show's page opened from an episode or a season focuses that episode/season. Movies start on Play, shows on the
 * episode to watch next. */
#include "pz.h"
#include <math.h>

#define D_LEFT 41.0f
#define D_RIGHT 1152.0f
#define D_TOP 95.0f
#define WIDE_W 272.0f       /* Plezy: 0.72 x the rail's 378 x 213 */
#define WIDE_H 153.0f
#define TALL_W 153.0f       /* 0.72 x 213 x 320 */
#define TALL_H 230.0f
#define CAST_W 191.0f
#define GAP 10.0f
#define STRIP_H 51.0f
#define PEEK_H 34.0f
#define RAIL_H (20.0f + STRIP_H + TALL_H + 61.0f + 46.0f + PEEK_H + 14.0f)
#define FG_BOTTOM (UI_H - RAIL_H + 13.0f)
#define ACT_H 78.0f
#define MAX_HUBS 80
#define TRACK_FS 25.0f      /* Plezy: 15 dp */

enum { H_SEASON, H_ITEMS, H_CAST, H_EXTRAS, H_RELATED };

typedef struct {
    char title[160];
    int kind;
    bool wide;
    PzItem season;      /* the season (shows) */
    PzItem *it;
    int n;
    bool loaded, loading;
    int fails;          /* the season could not be fetched: asked again at retry_at while it is on screen */
    double retry_at;
} Hub;

typedef struct { char key[120]; PzTracks t; } TrackCache;

typedef struct {
    PzItem it;          /* the page's title (the show for episodes and seasons) */
    bool have_full;
    char want_ep[80];   /* focus this episode when its season is loaded */
    int want_season;    /* -1 = the first with something unwatched */
    Hub hubs[MAX_HUBS];
    int nhubs;
    int focus;          /* 0 = actions, 1 = rail */
    int btn, hub, col[MAX_HUBS];
    int season;         /* the season row the focus was in last (Play plays from it) */
    float sx[MAX_HUBS], slide;
    bool loading;
    int gen, play_gen;
    int uid, removed;   /* this page's own number (track jobs), pz_removed when it opened */
    int err, err_btn;   /* the page could not be fetched: PZE_* (the error screen) */
    PzItem trailer;     /* the first trailer among the extras (id NULL = none) */
    /* the track status of the title Play plays */
    char tr_want[120];
    double tr_t;
    bool tr_asked;
    TrackCache tc[8];
    int ntc;
    PzItem tr_item;     /* the title the track menus are for */
    Backdrop bg;
} Detail;

static Detail *live;

/* ---------- loading ---------- */
typedef struct {
    PzServer s;
    PzItem it;
    bool full_ok;
    PzItem *kids, *cast, *extras;
    int nkids, ncast, nextras, gen;
    PzRow *rel;
    int nrel, err;
    int hub;            /* episodes of one season: the hub index, else -1 */
} DJob;

static void dj_work(void *arg) {
    DJob *j = arg;
    const PzBackend *b = pz_backend(j->s.kind);
    pz_err = PZE_OK;
    if (j->hub >= 0) { j->nkids = b->children(&j->s, j->it.srv, &j->it, &j->kids); j->err = pz_err; return; }
    j->full_ok = b->full(&j->s, j->it.srv, &j->it);
    j->err = pz_err;
    if (!j->full_ok && j->err) return; /* the server does not answer: the rest would wait for it too */
    if (j->it.type == PT_SHOW || j->it.type == PT_FOLDER) j->nkids = b->children(&j->s, j->it.srv, &j->it, &j->kids);
    if (j->it.type == PT_FOLDER) return;
    j->ncast = b->cast(&j->s, j->it.srv, &j->it, &j->cast);
    j->nextras = b->extras(&j->s, j->it.srv, &j->it, &j->extras);
    j->nrel = b->related(&j->s, j->it.srv, &j->it, &j->rel);
}
static void dj_free(DJob *j) {
    pz_item_free(&j->it);
    pz_items_free(j->kids, j->nkids);
    pz_items_free(j->cast, j->ncast);
    pz_items_free(j->extras, j->nextras);
    for (int i = 0; i < j->nrel; i++) pz_row_free(&j->rel[i]);
    free(j->rel);
    explicit_bzero(&j->s, sizeof j->s);
    free(j);
}

static void load_season(Detail *d, int h);

/* where the focus starts on a show: the wanted episode, else the first started/unwatched one */
static void place_focus(Detail *d, int h) {
    Hub *hb = &d->hubs[h];
    int at = -1;
    for (int i = 0; i < hb->n && at < 0; i++) if (d->want_ep[0] && hb->it[i].id && !strcmp(hb->it[i].id, d->want_ep)) at = i;
    for (int i = 0; i < hb->n && at < 0; i++) if (hb->it[i].pos > 0 && !hb->it[i].played) at = i;
    for (int i = 0; i < hb->n && at < 0; i++) if (!hb->it[i].played) at = i;
    d->col[h] = at < 0 ? 0 : at;
}

static Hub *add_hub(Detail *d, int kind, const char *title, bool wide) {
    if (d->nhubs >= MAX_HUBS) return NULL;
    Hub *h = &d->hubs[d->nhubs++];
    memset(h, 0, sizeof *h);
    h->kind = kind;
    h->wide = wide;
    h->loaded = true;
    snprintf(h->title, sizeof h->title, "%s", title);
    return h;
}

static void hubs_free(Detail *d) {
    for (int i = 0; i < d->nhubs; i++) { pz_items_free(d->hubs[i].it, d->hubs[i].n); pz_item_free(&d->hubs[i].season); }
    d->nhubs = 0;
}

static void dj_done(void *arg) {
    DJob *j = arg;
    Detail *d = live;
    if (!d || j->gen != d->gen) { dj_free(j); return; }
    if (j->hub >= 0) { /* a season's episodes */
        if (j->hub < d->nhubs) {
            Hub *h = &d->hubs[j->hub];
            h->loading = false;
            if (j->err && !j->nkids) { /* what is shown stays */
                if (!h->fails++) app_toast(T("The server did not answer"));
                h->retry_at = app_time() + (h->fails < 6 ? 5 * h->fails : 30);
                dj_free(j);
                return;
            }
            char keep[80] = ""; /* asked again (after playback): the focus stays on its episode */
            int c = d->col[j->hub];
            if (c < h->n && h->it[c].id) snprintf(keep, sizeof keep, "%s", h->it[c].id);
            pz_items_free(h->it, h->n);
            h->it = j->kids;
            h->n = j->nkids;
            c = -1;
            for (int i = 0; i < h->n && c < 0 && keep[0]; i++) if (h->it[i].id && !strcmp(h->it[i].id, keep)) c = i;
            d->col[j->hub] = c < 0 ? 0 : c;
            h->loaded = true;
            h->fails = 0;
            j->kids = NULL;
            j->nkids = 0;
            if (c < 0 && j->hub == d->hub) place_focus(d, j->hub);
        }
        dj_free(j);
        return;
    }
    d->loading = false;
    d->err = j->full_ok ? PZE_OK : j->err;
    if (j->full_ok) { pz_item_free(&d->it); d->it = j->it; memset(&j->it, 0, sizeof j->it); d->have_full = true; }
    /* keep the row the focus is on (after playback the page is loaded again) */
    char keep[160] = "";
    if (d->nhubs && d->hub < d->nhubs && d->it.type != PT_SHOW) snprintf(keep, sizeof keep, "%s", d->hubs[d->hub].title);
    hubs_free(d);
    if (d->it.type == PT_SHOW) { /* one row per season */
        int first = -1;
        for (int i = 0; i < j->nkids && d->nhubs < MAX_HUBS - 1; i++) {
            Hub *h = add_hub(d, H_SEASON, j->kids[i].title ? j->kids[i].title : T("Season"), true);
            h->season = j->kids[i];
            h->loaded = false;
            memset(&j->kids[i], 0, sizeof j->kids[i]);
            if (d->want_season >= 0 ? h->season.season == d->want_season : (first < 0 && h->season.unwatched > 0)) first = d->nhubs - 1;
        }
        d->hub = d->season = first < 0 ? 0 : first;
    } else if (d->it.type == PT_FOLDER && j->nkids) { /* a collection or playlist: its titles */
        Hub *h = add_hub(d, H_ITEMS, d->it.playlist ? T("In this playlist") : T("In this collection"), false);
        h->it = j->kids;
        h->n = j->nkids;
        j->kids = NULL;
        j->nkids = 0;
    }
    if (j->ncast) {
        Hub *h = add_hub(d, H_CAST, T("Cast"), false);
        if (h) { h->it = j->cast; h->n = j->ncast; j->cast = NULL; j->ncast = 0; }
    }
    pz_item_free(&d->trailer);
    if (j->nextras) {
        for (int i = 0; i < j->nextras && !d->trailer.id; i++) if (j->extras[i].trailer) d->trailer = pz_item_copy(&j->extras[i]);
        Hub *h = add_hub(d, H_EXTRAS, T("Extras"), true);
        if (h) { h->it = j->extras; h->n = j->nextras; j->extras = NULL; j->nextras = 0; }
    }
    for (int r = 0; r < j->nrel; r++) {
        Hub *h = add_hub(d, H_RELATED, j->rel[r].title, j->rel[r].landscape);
        if (!h) break;
        h->it = j->rel[r].it;
        h->n = j->rel[r].n;
        j->rel[r].it = NULL;
        j->rel[r].n = 0;
    }
    for (int i = 0; i < d->nhubs && keep[0]; i++) if (!strcmp(d->hubs[i].title, keep)) d->hub = i;
    if (d->hub >= d->nhubs) d->hub = 0;
    if (d->it.type == PT_SHOW && d->nhubs) { d->focus = 1; load_season(d, d->hub); }
    dj_free(j);
}

static void load_season(Detail *d, int h) {
    if (h < 0 || h >= d->nhubs || d->hubs[h].kind != H_SEASON || d->hubs[h].loaded || d->hubs[h].loading || !d->hubs[h].season.id) return;
    if (d->it.srv < 0 || d->it.srv >= pz_nsrv) return;
    d->hubs[h].loading = true;
    DJob *j = xcalloc(1, sizeof *j);
    j->s = pz_srv[d->it.srv];
    j->it = pz_item_copy(&d->hubs[h].season);
    if (!j->it.show_id && d->it.id) j->it.show_id = str_dup(d->it.id);
    j->gen = d->gen;
    j->hub = h;
    job_submit_q(JQ_SLOW, dj_work, dj_done, j);
}

static void load(Detail *d) {
    if (d->it.srv < 0 || d->it.srv >= pz_nsrv) return;
    DJob *j = xcalloc(1, sizeof *j);
    j->s = pz_srv[d->it.srv];
    j->it = pz_item_copy(&d->it);
    j->gen = d->gen = pz_serial();
    j->hub = -1;
    d->loading = true;
    job_submit_q(JQ_SLOW, dj_work, dj_done, j);
}

/* ---------- what the left side shows ---------- */
static Hub *cur_hub(Detail *d) { return d->nhubs && d->hub < d->nhubs ? &d->hubs[d->hub] : NULL; }
static PzItem *cur_card(Detail *d) {
    Hub *h = cur_hub(d);
    return h && d->col[d->hub] < h->n ? &h->it[d->col[d->hub]] : NULL;
}
/* the focused card when it is one of the page's own episodes (the left side and Watched follow it) */
static PzItem *own_card(Detail *d) {
    Hub *h = cur_hub(d);
    return d->focus == 1 && h && h->kind == H_SEASON ? cur_card(d) : NULL;
}
/* the episode Play plays on a show: the focused one, else the first started/unwatched in the season */
static PzItem *play_target(Detail *d) {
    if (d->it.type == PT_FOLDER) return NULL;
    if (d->it.type != PT_SHOW) return &d->it;
    Hub *h = cur_hub(d);
    if (!h || h->kind != H_SEASON || !h->n) {
        Hub *l = d->season < d->nhubs ? &d->hubs[d->season] : NULL;
        if (l && l->kind == H_SEASON && l->n) return &l->it[d->col[d->season] < l->n ? d->col[d->season] : 0];
        for (int i = 0; i < d->nhubs; i++) /* on another row: the season the focus was in, else the first one here */
            if (d->hubs[i].kind == H_SEASON && d->hubs[i].n) return &d->hubs[i].it[d->col[i] < d->hubs[i].n ? d->col[i] : 0];
        return NULL;
    }
    return &h->it[d->col[d->hub] < h->n ? d->col[d->hub] : 0];
}

/* ---------- track status ---------- */
typedef struct { PzServer s; PzItem it; PzTracks t; bool ok; int gen; char key[120]; } TJob;
static void tj_work(void *arg) { TJob *j = arg; j->ok = pz_backend(j->s.kind)->tracks(&j->s, &j->it, &j->t); }
static void tj_done(void *arg) {
    TJob *j = arg;
    Detail *d = live;
    if (d && j->gen == d->uid && !j->ok && !strcmp(d->tr_want, j->key)) { d->tr_asked = false; d->tr_t = app_time() + 8; } /* again in a while */
    if (d && j->gen == d->uid && j->ok) {
        TrackCache *c = NULL;
        for (int i = 0; i < d->ntc; i++) if (!strcmp(d->tc[i].key, j->key)) c = &d->tc[i];
        if (!c) {
            if (d->ntc == 8) { memmove(d->tc, d->tc + 1, sizeof d->tc[0] * 7); d->ntc--; }
            c = &d->tc[d->ntc++];
        }
        snprintf(c->key, sizeof c->key, "%s", j->key);
        c->t = j->t;
    }
    pz_item_free(&j->it);
    explicit_bzero(&j->s, sizeof j->s);
    free(j);
}
static void track_key(const PzItem *it, char *k, size_t n) { snprintf(k, n, "%d|%s", it->srv, it->id ? it->id : ""); }

/* the tracks of what Play plays (NULL while they are fetched), with the choice made here */
static PzTracks *tracks_now(Detail *d) {
    PzItem *t = play_target(d);
    if (!t || !t->id || !pz_is_video(t)) return NULL;
    char k[120];
    track_key(t, k, sizeof k);
    for (int i = 0; i < d->ntc; i++)
        if (!strcmp(d->tc[i].key, k)) {
            PzTracks *tr = &d->tc[i].t;
            PzPick p;
            if (pz_pick_get(t, &p)) {
                for (int a = 0; a < tr->na; a++) if (p.audio > 0 && tr->a[a].id == p.audio) tr->asel = a;
                if (p.sub < 0) tr->ssel = -1;
                for (int s = 0; s < tr->ns; s++) if (p.sub > 0 && tr->s[s].id == p.sub) tr->ssel = s;
            }
            return tr;
        }
    return NULL;
}

/* fetched once the focus has stayed on a title for 350 ms (Plezy) */
static void tracks_update(Detail *d) {
    PzItem *t = play_target(d);
    char k[120] = "";
    if (t && t->id && pz_is_video(t)) track_key(t, k, sizeof k);
    if (strcmp(k, d->tr_want)) { snprintf(d->tr_want, sizeof d->tr_want, "%s", k); d->tr_t = app_time(); d->tr_asked = false; }
    if (!k[0] || d->tr_asked || app_time() - d->tr_t < 0.35 || tracks_now(d)) return;
    if (t->srv < 0 || t->srv >= pz_nsrv) return;
    d->tr_asked = true;
    TJob *j = xcalloc(1, sizeof *j);
    j->s = pz_srv[t->srv];
    j->it = pz_item_copy(t);
    j->gen = d->uid;
    snprintf(j->key, sizeof j->key, "%s", k);
    job_submit(tj_work, tj_done, j); /* one small request: not behind the page's rows */
}

/* saving the choice: Plex keeps it on the file (every Plex app plays it so); Peezy remembers it either way */
typedef struct { PzServer s; PzItem it; PzTracks t; } SJob;
static void sj_work(void *arg) { SJob *j = arg; pz_backend(j->s.kind)->set_tracks(&j->s, &j->it, &j->t); }
static void sj_done(void *arg) {
    SJob *j = arg;
    pz_item_free(&j->it);
    explicit_bzero(&j->s, sizeof j->s);
    free(j);
}
static void tracks_chosen(Detail *d, PzTracks *tr) {
    PzItem *t = &d->tr_item;
    if (!t->id || t->srv < 0 || t->srv >= pz_nsrv) return;
    PzPick p = {tr->na ? tr->a[tr->asel].id : 0, tr->ssel >= 0 ? tr->s[tr->ssel].id : -1};
    pz_pick_set(t, p);
    SJob *j = xcalloc(1, sizeof *j);
    j->s = pz_srv[t->srv];
    j->it = pz_item_copy(t);
    j->t = *tr;
    job_submit_q(JQ_SLOW, sj_work, sj_done, j);
}
static PzTracks *menu_tracks(Detail *d) {
    char k[120];
    if (!d->tr_item.id) return NULL;
    track_key(&d->tr_item, k, sizeof k);
    for (int i = 0; i < d->ntc; i++) if (!strcmp(d->tc[i].key, k)) return &d->tc[i].t;
    return NULL;
}
static void audio_cb(void *ud, int idx) {
    (void)ud;
    Detail *d = live;
    PzTracks *tr = d ? menu_tracks(d) : NULL;
    if (!tr || idx < 0 || idx >= tr->na) return;
    tr->asel = idx;
    tracks_chosen(d, tr);
}
static void subs_cb(void *ud, int idx) {
    (void)ud;
    Detail *d = live;
    PzTracks *tr = d ? menu_tracks(d) : NULL;
    if (!tr || idx < 0 || idx > tr->ns) return;
    tr->ssel = idx - 1; /* 0 = off */
    tracks_chosen(d, tr);
}
static void open_audio(Detail *d, PzTracks *tr) {
    if (!tr->na) { app_toast(T("This title has no audio tracks to choose from")); return; }
    const char *items[24];
    for (int i = 0; i < tr->na; i++) items[i] = tr->a[i].label;
    (void)d;
    choice_open(T("Audio track"), items, tr->na, tr->asel, audio_cb, NULL);
}
static void open_subs(Detail *d, PzTracks *tr) {
    const char *items[41];
    items[0] = T("Off");
    for (int i = 0; i < tr->ns; i++) items[i + 1] = tr->s[i].label;
    (void)d;
    choice_open(T("Subtitles"), items, tr->ns + 1, tr->ssel + 1, subs_cb, NULL);
}
static void tracks_kind_cb(void *ud, int idx) {
    (void)ud;
    Detail *d = live;
    PzTracks *tr = d ? menu_tracks(d) : NULL;
    if (!tr || idx < 0) return;
    if (idx == 0) open_audio(d, tr);
    else open_subs(d, tr);
}
/* the track status pressed: audio or subtitles */
static void tracks_menu(Detail *d, int which) {
    PzTracks *tr = tracks_now(d);
    PzItem *t = play_target(d);
    if (!tr || !t) { app_toast(T("The tracks are still being fetched")); return; }
    pz_item_free(&d->tr_item);
    d->tr_item = pz_item_copy(t);
    if (which == 0) { open_audio(d, tr); return; }
    if (which == 1) { open_subs(d, tr); return; }
    static char a[200], s[200];
    snprintf(a, sizeof a, T("Audio: %s"), tr->na ? tr->a[tr->asel].label : T("None"));
    snprintf(s, sizeof s, T("Subtitles: %s"), tr->ssel >= 0 ? tr->s[tr->ssel].label : T("Off"));
    const char *items[2] = {a, s};
    choice_open(T("Audio and subtitles"), items, 2, 0, tracks_kind_cb, NULL);
}

/* ---------- actions ---------- */
enum { B_PLAY, B_TRAILER, B_WATCHED, B_MORE, B_TRACKS, B_COUNT };

/* the buttons shown now, in order */
static int buttons(Detail *d, int out[B_COUNT]) {
    int n = 0;
    if (d->it.type != PT_FOLDER) out[n++] = B_PLAY;
    if (d->trailer.id) out[n++] = B_TRAILER;
    out[n++] = B_WATCHED;
    out[n++] = B_MORE;
    if (tracks_now(d)) out[n++] = B_TRACKS;
    return n;
}
static int cur_button(Detail *d) {
    int b[B_COUNT], n = buttons(d, b);
    if (d->btn >= n) d->btn = n - 1;
    return b[d->btn < 0 ? 0 : d->btn];
}

/* the title that was marked, wherever it is on the page (the focus may have moved on meanwhile) */
static void watched_changed(const PzItem *it, bool w) {
    Detail *d = live;
    if (!d) return;
    pz_item_marked(&d->it, it, w);
    for (int h = 0; h < d->nhubs; h++) for (int i = 0; i < d->hubs[h].n; i++) pz_item_marked(&d->hubs[h].it[i], it, w);
}

static void more_cb(void *ud, int idx) {
    Detail *d = live;
    (void)ud;
    if (!d || idx < 0) return;
    PzItem *t = own_card(d) ? own_card(d) : play_target(d);
    if (idx == 0) { if (t) pz_play_item(t, false); }
    else if (idx == 1) pz_watch_menu(own_card(d) ? own_card(d) : &d->it, watched_changed);
    else if (idx == 2) tracks_menu(d, 0);
    else if (idx == 3) tracks_menu(d, 1);
}

static void press(Detail *d, int b) {
    PzItem *t = play_target(d);
    if (b == B_PLAY) { if (t) pz_play_item(t, true); else app_toast(T("Nothing to play yet")); }
    else if (b == B_TRAILER) { if (d->trailer.id) pz_play_item(&d->trailer, false); }
    else if (b == B_WATCHED) pz_watch_menu(own_card(d) ? own_card(d) : &d->it, watched_changed);
    else if (b == B_TRACKS) tracks_menu(d, -1);
    else {
        static const char *items[4];
        items[0] = T("Play from the beginning");
        items[1] = T("Watched / unwatched");
        items[2] = T("Audio track");
        items[3] = T("Subtitles");
        choice_open(T("More"), items, tracks_now(d) ? 4 : 2, 0, more_cb, NULL);
    }
}

/* ---------- screen ---------- */
static void d_enter(Screen *s) {
    Detail *d = s->st;
    live = d;
    d->uid = pz_serial();
    d->removed = pz_removed;
    load(d);
}
/* something was played or marked and the server knows it: positions and watched marks again (what is shown stays) */
static void refresh(Detail *d) {
    if (d->play_gen == pz_play_gen || d->loading || !d->have_full) return;
    d->play_gen = pz_play_gen;
    if (d->it.type != PT_SHOW) { load(d); return; }
    for (int i = 0; i < d->nhubs; i++) if (d->hubs[i].kind == H_SEASON) d->hubs[i].loaded = false;
    load_season(d, d->season);
    load_season(d, d->hub);
}
static void d_resume(Screen *s) {
    Detail *d = s->st;
    live = d;
    if (d->removed != pz_removed) return; /* update closes it */
    if (d->err && !d->have_full) { load(d); return; } /* back from "Sign in again" */
    refresh(d);
}
static void d_destroy(Screen *s) {
    Detail *d = s->st;
    if (live == d) live = NULL;
    hubs_free(d);
    backdrop_free(&d->bg);
    pz_item_free(&d->it);
    pz_item_free(&d->trailer);
    pz_item_free(&d->tr_item);
    free(d);
    free(s);
}

static float card_w(const Hub *h) { return h->kind == H_CAST ? CAST_W : h->wide ? WIDE_W : TALL_W; }
static float card_h(const Hub *h) { return h->kind == H_CAST ? CAST_W : h->wide ? WIDE_H : TALL_H; }

static void d_update(Screen *s, float dt) {
    Detail *d = s->st;
    if (d->removed != pz_removed) { /* signed out of a server: the title may belong to it */
        if (app_top() == s) app_pop();
        return;
    }
    refresh(d);
    d->slide = anim_to(d->slide, 0, dt, 14);
    for (int h = 0; h < d->nhubs; h++) {
        float ext = card_w(&d->hubs[h]) + GAP, view = UI_W - 2 * 29 - 40, content = d->hubs[h].n * ext - GAP;
        float t = (d->col[h] + 0.5f) * ext - view / 2, maxs = content - view;
        if (maxs < 0) maxs = 0;
        d->sx[h] = anim_to(d->sx[h], t < 0 ? 0 : t > maxs ? maxs : t, dt, 12);
    }
    if (d->it.backdrop) img_get(d->it.backdrop);
    if (d->hub < d->nhubs && d->hubs[d->hub].fails && app_time() > d->hubs[d->hub].retry_at) load_season(d, d->hub);
    tracks_update(d);
}

static void draw_bg(Detail *d) {
    const char *u = d->it.backdrop;
    backdrop_draw(&d->bg, u ? u : "", u ? img_get(u) : NULL, pz_paint_backdrop, NULL, RGBA(0, 0, 0, 0));
}

/* small icons for the track status (drawn, no font glyphs): a speaker and a subtitle box */
static void icon_speaker(float x, float cy, float s, Color c) {
    fill_rect(x, cy - s * 0.18f, s * 0.22f, s * 0.36f, c);
    fill_tri(x + s * 0.2f, cy - s * 0.18f, x + s * 0.55f, cy - s * 0.45f, x + s * 0.55f, cy + s * 0.45f, c);
    fill_tri(x + s * 0.2f, cy - s * 0.18f, x + s * 0.55f, cy + s * 0.45f, x + s * 0.2f, cy + s * 0.18f, c);
    fill_rrect(x + s * 0.68f, cy - s * 0.22f, s * 0.08f, s * 0.44f, s * 0.04f, c);
    fill_rrect(x + s * 0.86f, cy - s * 0.36f, s * 0.08f, s * 0.72f, s * 0.04f, c);
}
static void icon_subs(float x, float cy, float s, Color c, Color cut) {
    fill_rrect(x, cy - s * 0.38f, s, s * 0.76f, s * 0.14f, c);
    fill_rect(x + s * 0.16f, cy - s * 0.04f, s * 0.22f, s * 0.12f, cut);
    fill_rect(x + s * 0.46f, cy - s * 0.04f, s * 0.38f, s * 0.12f, cut);
    fill_rect(x + s * 0.16f, cy + s * 0.16f, s * 0.68f, s * 0.1f, cut);
}

/* the track status at the right edge, bottom-aligned with the action row (Plezy's playback_tracks_status) */
static void draw_tracks(Detail *d, float y, bool f) {
    PzTracks *tr = tracks_now(d);
    if (!tr) return;
    char a[140], s[140];
    snprintf(a, sizeof a, "%s", tr->na ? tr->a[tr->asel].label : "");
    snprintf(s, sizeof s, "%s", tr->ssel >= 0 ? tr->s[tr->ssel].label : T("Off"));
    float icon = TRACK_FS * 1.15f, sp = 26, maxw = UI_W * 0.40f - 2 * D_LEFT;
    /* the long labels shrink first (as Plezy drops their details) */
    float wv = tr->video[0] ? text_width(F_SEMI, TRACK_FS, tr->video) + sp : 0;
    float wa = a[0] ? icon + 10 + text_width(F_SEMI, TRACK_FS, a) + sp : 0, ws = icon + 10 + text_width(F_SEMI, TRACK_FS, s);
    float total = wv + wa + ws, pad = 22;
    if (total > maxw) { /* cut audio and subtitles to share what is left */
        float room = maxw - wv - 2 * (icon + 10) - sp;
        float each = room / 2;
        if (wa) wa = icon + 10 + fminf(text_width(F_SEMI, TRACK_FS, a), each) + sp;
        ws = icon + 10 + fminf(text_width(F_SEMI, TRACK_FS, s), room - (wa ? wa - icon - 10 - sp : 0));
        total = wv + wa + ws;
    }
    float x = UI_W - D_LEFT - total, cy = y + ACT_H / 2;
    static char key;
    float fa = ui_focus(&key, f);
    if (fa > 0.01f) {
        ui_focus_under(x - pad, y + 6, total + 2 * pad, ACT_H - 12, (ACT_H - 12) / 2, fa);
        fill_rrect(x - pad, y + 6, total + 2 * pad, ACT_H - 12, (ACT_H - 12) / 2, color_alpha(C_FOCUS, fa));
    }
    Color c = color_mix(C_TEXT, RGB(12, 12, 14), fa), bg = fa > 0.5f ? C_FOCUS : C_BG; /* the subtitle box's lines */
    float ty = cy - TRACK_FS * 0.62f;
    if (wv) { text_draw(F_SEMI, TRACK_FS, x, ty, c, AL_LEFT, tr->video); x += wv; }
    if (wa) {
        icon_speaker(x, cy, icon, c);
        text_draw_clip(F_SEMI, TRACK_FS, x + icon + 10, ty, wa - icon - 10 - sp + 4, c, AL_LEFT, a);
        x += wa;
    }
    icon_subs(x, cy, icon, c, bg);
    text_draw_clip(F_SEMI, TRACK_FS, x + icon + 10, ty, ws - icon - 10 + 4, c, AL_LEFT, s);
}

/* a round action button (Trailer, Watched, More) */
static char btn_keys[B_COUNT]; /* focus animation keys */
static float round_btn(float x, float y, bool f, int kind, bool on) {
    float fa = ui_focus(&btn_keys[kind], f), sc = 1 + 0.06f * fa, r = ACT_H / 2 * sc, cx = x + ACT_H / 2, cy = y + ACT_H / 2;
    fill_circle(cx, cy, r, f ? C_FOCUS : RGBA(255, 255, 255, 97));
    Color ic = f ? RGB(12, 12, 14) : C_TEXT;
    if (kind == B_WATCHED) draw_icon(ICON_CHECK, cx, cy, 36, on ? (f ? RGB(12, 12, 14) : PZ_ACCENT) : ic);
    else if (kind == B_TRAILER) draw_icon(ICON_FILM, cx, cy, 36, ic);
    else for (int i = -1; i <= 1; i++) fill_circle(cx + i * 11, cy, 4, ic);
    return x + ACT_H + 14;
}

static void draw_actions(Detail *d, float x, float y) {
    bool fr = d->focus == 0;
    int cb = cur_button(d), b[B_COUNT], n = buttons(d, b);
    PzItem *t = play_target(d);
    float bx = x;
    for (int i = 0; i < n; i++) {
        bool f = fr && cb == b[i];
        if (b[i] == B_PLAY) {
            bool resume = t && t->pos > 30 && !t->played;
            char lbl[120];
            if (d->it.type == PT_SHOW && t && t->season > 0) snprintf(lbl, sizeof lbl, resume ? T("Resume S%d E%d") : T("Play S%d E%d"), t->season, t->episode);
            else snprintf(lbl, sizeof lbl, "%s", resume ? T("Resume") : T("Play"));
            float bw = text_width(F_BOLD, 29, lbl) + 29 * 2 + 37 + 12;
            fill_rrect(bx, y, bw, ACT_H, ACT_H / 2, f ? C_FOCUS : color_alpha(PZ_ACCENT, 0.9f));
            Color fc = f ? RGB(12, 12, 14) : RGB(20, 16, 6);
            draw_icon(ICON_PLAY, bx + 29 + 18, y + ACT_H / 2, 34, fc);
            text_draw(F_BOLD, 29, bx + 29 + 37 + 12, y + (ACT_H - 36) / 2, fc, AL_LEFT, lbl);
            if (resume && t->dur > 0) { /* how far you got */
                fill_rrect(bx + 24, y + ACT_H - 12, bw - 48, 5, 2.5f, RGBA(0, 0, 0, 90));
                fill_rrect(bx + 24, y + ACT_H - 12, (bw - 48) * (float)fmin(1, t->pos / t->dur), 5, 2.5f, fc);
            }
            bx += bw + 14;
        } else if (b[i] == B_TRACKS) draw_tracks(d, y, f);
        else {
            PzItem *wt = own_card(d) ? own_card(d) : &d->it;
            bx = round_btn(bx, y, f, b[i], b[i] == B_WATCHED && wt->played);
        }
    }
}

static IconId hub_icon(const Hub *h) {
    switch (h->kind) {
    case H_CAST: return ICON_STAR;
    case H_EXTRAS: return ICON_FILM;
    case H_RELATED: return ICON_STAR;
    case H_ITEMS: return ICON_FOLDER;
    default: return ICON_TV;
    }
}

static void d_draw(Screen *s) {
    Detail *d = s->st;
    draw_bg(d);
    if (d->err && !d->have_full && !d->loading) { pz_draw_error(d->err, d->it.srv, d->err_btn); return; }
    /* the left side, bottom-aligned above the rows */
    PzItem *ep = d->it.type == PT_SHOW ? own_card(d) : NULL;
    const PzItem *info = ep ? ep : &d->it;
    float w = D_RIGHT - D_LEFT, y = FG_BOTTOM - ACT_H;
    draw_actions(d, D_LEFT, y);
    y -= 27;
    const char *sum = info->summary && *info->summary ? info->summary : NULL;
    float fs = 31, lh = fs * 1.35f;
    int lines = sum ? 3 : 0;
    if (sum) { y -= lines * lh; text_draw_wrap(F_REG, fs, D_LEFT, y, w, lines, lh, color_alpha(C_TEXT, 0.78f), sum); y -= 17; }
    /* metadata */
    char meta[300] = "", part[80];
    int dm = (int)(info->dur / 60);
    if (info->type == PT_SHOW && d->it.children > 0) {
        snprintf(part, sizeof part, d->it.children == 1 ? T("%d season") : T("%d seasons"), d->it.children);
        strcat(meta, part);
    } else if (info->type == PT_FOLDER && d->it.children > 0) {
        snprintf(part, sizeof part, d->it.children == 1 ? T("%d item") : T("%d items"), d->it.children);
        strcat(meta, part);
    } else if (dm > 0) {
        if (dm >= 60) snprintf(part, sizeof part, T("%dh %02dm"), dm / 60, dm % 60);
        else snprintf(part, sizeof part, T("%dm"), dm);
        strcat(meta, part);
    }
    if (info->score10 > 0) { snprintf(part, sizeof part, "%s★ %d.%d", meta[0] ? "  •  " : "", info->score10 / 10, info->score10 % 10); num_text(part); strcat(meta, part); }
    if (d->it.rating) { snprintf(part, sizeof part, "%s%s", meta[0] ? "  •  " : "", d->it.rating); strncat(meta, part, sizeof meta - strlen(meta) - 1); }
    if (info->year > 0) { snprintf(part, sizeof part, "%s%d", meta[0] ? "  •  " : "", info->year); strcat(meta, part); }
    y -= 37;
    text_draw_clip(F_SEMI, 31, D_LEFT, y, w, C_TEXT, AL_LEFT, meta);
    if (ep) { /* the focused episode's title */
        char et[300];
        if (ep->season > 0) snprintf(et, sizeof et, T("S%d E%d · %s"), ep->season, ep->episode, ep->title ? ep->title : "");
        else snprintf(et, sizeof et, "%s", ep->title ? ep->title : "");
        y -= 51;
        text_draw_clip(F_BOLD, 36, D_LEFT, y, w, C_TEXT, AL_LEFT, et);
    }
    y -= 24;
    /* logo (fills what is left, at most 374 high), else the title */
    float logo_h = fminf(374, y - D_TOP);
    bool logo = logo_h >= 102 && d->it.logo && draw_title_logo(d->it.logo, D_LEFT, y - logo_h, fminf(w, 1343), logo_h, 1);
    if (!logo) {
        const char *t = d->it.type == PT_EPISODE && d->it.show ? d->it.show : d->it.title ? d->it.title : "";
        float tfs = 92;
        while (tfs > 48 && text_width(F_BOLD, tfs, t) > w) tfs -= 4;
        text_draw_clip(F_BOLD, tfs, D_LEFT, y - tfs * 1.15f, w, C_TEXT, AL_LEFT, t);
    }
    /* the rows */
    if (d->loading && !d->nhubs) draw_spinner(UI_W / 2, UI_H - RAIL_H / 2, 26, C_TEXT2);
    Hub *h = cur_hub(d);
    if (h) {
        float x0 = 29, ry = UI_H - RAIL_H + 20 + d->slide, a = 1 - fminf(1, fabsf(d->slide) / 80);
        Color tc = color_alpha(C_TEXT, a);
        draw_icon(hub_icon(h), x0 + 17, ry + STRIP_H / 2, 34, tc);
        text_draw(F_BOLD, 31, x0 + 48, ry + (STRIP_H - 38) / 2, tc, AL_LEFT, h->title);
        float cy = ry + STRIP_H + 8;
        if (!h->loaded && !h->n) draw_spinner(x0 + 120, cy + card_h(h) / 2, 22, C_TEXT2);
        clip_push(0, cy - 30, UI_W, UI_H - (cy - 30));
        for (int i = 0; i < h->n; i++) {
            float cw = card_w(h), x = x0 + i * (cw + GAP) - d->sx[d->hub];
            if (x > UI_W || x + cw < 0) continue;
            pz_draw_tile_ex(&h->it[i], x, cy, cw, card_h(h), h->wide, d->focus == 1 && i == d->col[d->hub], h->kind == H_SEASON);
        }
        clip_pop();
        if (d->hub + 1 < d->nhubs)
            text_draw(F_SEMI, 31, x0 + 48, UI_H - 14 - PEEK_H - 4, color_alpha(C_TEXT, 0.54f * a), AL_LEFT, d->hubs[d->hub + 1].title);
    }
}

static void switch_hub(Detail *d, int to) {
    if (to < 0 || to >= d->nhubs || to == d->hub) return;
    d->slide = to > d->hub ? 60 : -60;
    d->hub = to;
    if (d->hubs[to].kind == H_SEASON) d->season = to;
    load_season(d, to);
    if (d->hubs[to].loaded && d->hubs[to].kind == H_SEASON && !d->col[to]) place_focus(d, to);
}

static bool d_input(Screen *s, const InputEvent *ev) {
    Detail *d = s->st;
    Hub *h = cur_hub(d);
    if (d->err && !d->have_full && !d->loading) { /* the error screen */
        if (buttons_nav(&d->err_btn, 2, ev)) return true;
        if (ev->a == A_OK && !ev->repeat) { if (pz_error_button(d->err, d->it.srv, d->err_btn)) load(d); return true; }
        return ev->a != A_BACK;
    }
    if (d->focus == 0) {
        int b[B_COUNT], n = buttons(d, b);
        switch (ev->a) {
        case A_LEFT: if (d->btn > 0) d->btn--; return true;
        case A_RIGHT: if (d->btn < n - 1) d->btn++; return true;
        case A_DOWN: if (d->nhubs) d->focus = 1; return true;
        case A_UP: return true;
        case A_OK: if (!ev->repeat) press(d, cur_button(d)); return true;
        case A_PLAY: case A_PLAYPAUSE: if (!ev->repeat) press(d, B_PLAY); return true;
        case A_INFO: if (!ev->repeat) press(d, B_WATCHED); return true;
        default: return false;
        }
    }
    int *c = &d->col[d->hub];
    switch (ev->a) {
    case A_LEFT: if (*c > 0) (*c)--; return true;
    case A_RIGHT: if (h && *c < h->n - 1) (*c)++; return true;
    case A_UP: if (d->hub > 0) switch_hub(d, d->hub - 1); else d->focus = 0; return true;
    case A_DOWN: switch_hub(d, d->hub + 1); return true;
    case A_OK: case A_PLAY: case A_PLAYPAUSE: {
        PzItem *it = cur_card(d);
        if (!it || ev->repeat || h->kind == H_CAST) return true;
        if (pz_is_video(it) && (ev->a != A_OK || h->kind == H_SEASON || h->kind == H_EXTRAS)) pz_play_item(it, h->kind != H_EXTRAS);
        else app_push(pz_detail_screen(it));
        return true;
    }
    case A_INFO: { PzItem *it = cur_card(d); if (it && h->kind != H_CAST && h->kind != H_EXTRAS && !ev->repeat) pz_watch_menu(it, watched_changed); return true; }
    default: return false;
    }
}

Screen *pz_detail_screen(const PzItem *it) {
    Screen *s = xcalloc(1, sizeof *s);
    Detail *d = xcalloc(1, sizeof *d);
    d->want_season = -1;
    d->play_gen = pz_play_gen;
    /* an episode or a season opens its show's page, focused on it */
    if ((it->type == PT_EPISODE || it->type == PT_SEASON) && it->show_id) {
        memset(&d->it, 0, sizeof d->it);
        d->it.srv = it->srv;
        d->it.type = PT_SHOW;
        d->it.id = str_dup(it->show_id);
        d->it.title = str_dup(it->show);
        d->want_season = it->season;
        if (it->type == PT_EPISODE && it->id) snprintf(d->want_ep, sizeof d->want_ep, "%s", it->id);
    } else d->it = pz_item_copy(it);
    s->name = "peezy-detail";
    s->st = d;
    s->enter = d_enter;
    s->resume = d_resume;
    s->update = d_update;
    s->draw = d_draw;
    s->input = d_input;
    s->destroy = d_destroy;
    return s;
}

/* ---------- watched / unwatched (shared) ---------- */
typedef struct { PzServer s; PzItem it; bool w, ok; void (*cb)(const PzItem *, bool); } Mark;
void pz_item_marked(PzItem *it, const PzItem *what, bool watched) {
    if (!it->id || !what->id || it->srv != what->srv || strcmp(it->id, what->id)) return;
    it->played = watched;
    it->pos = 0;
    if (watched) it->unwatched = 0;
}
static void mark_work(void *arg) { Mark *m = arg; m->ok = pz_backend(m->s.kind)->mark(&m->s, &m->it, m->w); }
static void mark_done(void *arg) {
    Mark *m = arg;
    if (m->ok) {
        app_toast(m->w ? T("Marked as watched") : T("Marked as unwatched"));
        if (m->cb) m->cb(&m->it, m->w);
        pz_libview_marked(&m->it, m->w);
        pz_play_gen++;
    } else app_toast(T("The server did not answer"));
    pz_item_free(&m->it);
    explicit_bzero(&m->s, sizeof m->s);
    free(m);
}
static struct { PzItem it; void (*cb)(const PzItem *, bool); bool set; } wm;
static void wm_cb(void *ud, int idx) {
    (void)ud;
    if (idx >= 0 && wm.set && wm.it.srv >= 0 && wm.it.srv < pz_nsrv) {
        Mark *m = xcalloc(1, sizeof *m);
        m->s = pz_srv[wm.it.srv];
        m->it = pz_item_copy(&wm.it);
        m->w = idx == 0;
        m->cb = wm.cb;
        job_submit(mark_work, mark_done, m);
    }
    if (wm.set) pz_item_free(&wm.it);
    wm.set = false;
}
void pz_watch_menu(const PzItem *it, void (*changed)(const PzItem *it, bool watched)) {
    if (wm.set) pz_item_free(&wm.it);
    wm.it = pz_item_copy(it);
    wm.cb = changed;
    wm.set = true;
    static const char *items[2];
    items[0] = T("Mark as watched");
    items[1] = T("Mark as unwatched");
    char t[256], sub[256];
    pz_label(it, t, sizeof t, sub, sizeof sub);
    choice_open(t, items, 2, it->played ? 1 : 0, wm_cb, NULL);
}

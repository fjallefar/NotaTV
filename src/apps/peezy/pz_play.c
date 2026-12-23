/* Peezy: playback with NotaTV's own player. The server's playback info is fetched in a thread (spinner, Back
 * cancels); while it plays the position goes to the server every 10 s (in a job, never blocking the player), and
 * when an episode ends the next one follows (the player offers "Next episode" at the credits). */
#include "pz.h"
#include <ctype.h>
#include <dirent.h>
#include <unistd.h>

int pz_play_gen;

/* ---------- tracks chosen on the detail page (Jellyfin/Emby keep none per title; Plex gets it too, in case saving
   it there failed). In memory only, cleared on sign-out. ---------- */
static struct { int srv; char id[80]; PzPick p; } picks[64];
static int npicks;
void pz_pick_set(const PzItem *it, PzPick p) {
    if (!it->id) return;
    int at = -1;
    for (int i = 0; i < npicks; i++) if (picks[i].srv == it->srv && !strcmp(picks[i].id, it->id)) at = i;
    if (at < 0) {
        if (npicks == 64) { memmove(picks, picks + 1, sizeof picks[0] * 63); npicks--; }
        at = npicks++;
    }
    picks[at].srv = it->srv;
    snprintf(picks[at].id, sizeof picks[at].id, "%s", it->id);
    picks[at].p = p;
}
bool pz_pick_get(const PzItem *it, PzPick *p) {
    for (int i = 0; i < npicks && it->id; i++)
        if (picks[i].srv == it->srv && !strcmp(picks[i].id, it->id)) { *p = picks[i].p; return true; }
    return false;
}
void pz_pick_clear(void) {
    explicit_bzero(picks, sizeof picks);
    npicks = 0;
}

void pz_play_free(PzPlay *p) {
    if (p->url) { explicit_bzero(p->url, strlen(p->url)); free(p->url); }
    for (int i = 0; p->extra && p->extra[i]; i++) { explicit_bzero(p->extra[i], strlen(p->extra[i])); free(p->extra[i]); }
    free(p->extra);
    memset(p, 0, sizeof *p);
}

int pz_lang_rank(const char *key, const char *code) {
    char l[128];
    snprintf(l, sizeof l, "%s", cfg_get(key, lang_media_default(key)));
    char *sv = NULL;
    int i = 0;
    for (char *t = strtok_r(l, ",", &sv); t && code && *code; t = strtok_r(NULL, ",", &sv), i++) if (!strcasecmp(t, code)) return i;
    return -1;
}

/* ---------- subtitles found by the server (STATUS 130) ---------- */
int pz_sub_langs(char out[2][4], bool three) {
    static const char *map[][2] = {{"da", "dan"}, {"en", "eng"}, {"sv", "swe"}, {"no", "nor"}, {"de", "ger"}, {"fr", "fre"},
                                   {"es", "spa"}, {"ar", "ara"}, {"tr", "tur"}, {"pl", "pol"}, {"nl", "dut"}, {"fi", "fin"}};
    char tmp[128];
    snprintf(tmp, sizeof tmp, "%s", cfg_get("sub_lang", lang_media_default("sub_lang")));
    int n = 0;
    char *sv = NULL;
    for (char *t = strtok_r(tmp, ",", &sv); t && n < 2; t = strtok_r(NULL, ",", &sv)) {
        const char *c = NULL;
        if (strlen(t) == 2 && strcmp(t, "dk")) {
            c = three ? NULL : t;
            for (size_t i = 0; three && i < sizeof map / sizeof map[0]; i++) if (!strcmp(map[i][0], t)) c = map[i][1];
        } else if (strlen(t) == 3 && three) c = t;
        if (!c || (n && !strcmp(out[0], c))) continue;
        snprintf(out[n++], 4, "%s", c);
    }
    if (!n) snprintf(out[n++], 4, "%s", !strcmp(i18n_lang(), "da") ? (three ? "dan" : "da") : (three ? "eng" : "en"));
    return n;
}

char *pz_sub_path(int idx) {
    static int seq;
    return str_printf("/tmp/peezy-sub-%d-%d.srt", ++seq, idx);
}

void pz_sub_cleanup(void) {
    DIR *d = opendir("/tmp");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (strncmp(e->d_name, "peezy-sub-", 10)) continue;
        char *f = str_printf("/tmp/%s", e->d_name);
        unlink(f);
        free(f);
    }
    if (d) closedir(d);
}

/* ---------- a blocking call in a thread, with the spinner (false = Back) ---------- */
typedef struct {
    PzServer s;
    PzItem it;
    PzPlay play;
    bool ok;
    PzItem next;
    bool has_next, has_pick;
    PzPick pick;
    PzPlayOpt opt;
    int err;
    SDL_AtomicInt done, refs;
    SDL_AtomicInt next_done; /* next/has_next may be read: found while the episode already plays */
} Fetch;

static void fetch_unref(Fetch *f) {
    if (SDL_AddAtomicInt(&f->refs, -1) != 1) return;
    pz_play_free(&f->play);
    pz_item_free(&f->it);
    if (f->has_next) pz_item_free(&f->next);
    explicit_bzero(&f->s, sizeof f->s);
    free(f);
}

/* the episode after it: the next in its season, else the first of the next season */
static bool find_next(const PzServer *s, const PzItem *ep, PzItem *out) {
    if (ep->type != PT_EPISODE || !ep->season_id) return false;
    const PzBackend *b = pz_backend(s->kind);
    PzItem season = {0};
    season.type = PT_SEASON;
    season.id = ep->season_id;
    season.show_id = ep->show_id;
    PzItem *eps = NULL;
    int n = b->children(s, ep->srv, &season, &eps), at = -1;
    for (int i = 0; i < n; i++) if (eps[i].id && ep->id && !strcmp(eps[i].id, ep->id)) at = i;
    bool found = false;
    if (at >= 0 && at + 1 < n) { *out = eps[at + 1]; eps[at + 1].id = NULL; found = true; }
    for (int i = 0; i < n; i++) if (eps[i].id) pz_item_free(&eps[i]);
    free(eps);
    if (found || !ep->show_id) return found;
    /* the next season */
    PzItem show = {0};
    show.type = PT_SHOW;
    show.id = ep->show_id;
    PzItem *seasons = NULL;
    int ns = b->children(s, ep->srv, &show, &seasons);
    for (int i = 0; i < ns && !found; i++) {
        if (seasons[i].season <= ep->season || seasons[i].season <= 0) continue;
        PzItem *e2 = NULL;
        int n2 = b->children(s, ep->srv, &seasons[i], &e2);
        if (n2 > 0) { *out = e2[0]; e2[0].id = NULL; found = true; }
        for (int k = 0; k < n2; k++) if (e2[k].id) pz_item_free(&e2[k]);
        free(e2);
    }
    pz_items_free(seasons, ns);
    return found;
}

static int fetch_thread(void *arg) {
    Fetch *f = arg;
    const PzBackend *b = pz_backend(f->s.kind);
    pz_err = PZE_OK;
    f->opt.pick = f->has_pick ? &f->pick : NULL;
    f->ok = b->play(&f->s, &f->it, &f->opt, &f->play);
    f->err = pz_err;
    PzServer s = f->s; /* its own copy: the player's thread uses f->s from now on */
    bool find = f->ok && f->it.type == PT_EPISODE;
    SDL_SetAtomicInt(&f->done, 1);
    if (find) f->has_next = find_next(&s, &f->it, &f->next);
    explicit_bzero(&s, sizeof s);
    SDL_SetAtomicInt(&f->next_done, 1);
    fetch_unref(f);
    return 0;
}

static Fetch *fetch_wait(const PzItem *it, int height, double start) {
    if (it->srv < 0 || it->srv >= pz_nsrv) return NULL;
    Fetch *f = xcalloc(1, sizeof *f);
    f->s = pz_srv[it->srv];
    f->it = pz_item_copy(it);
    f->has_pick = pz_pick_get(it, &f->pick);
    f->opt.height = height;
    f->opt.start = height ? start : 0;
    f->opt.lang_auto = !strcmp(cfg_get("pz_tracks", "server"), "notatv");
    SDL_SetAtomicInt(&f->refs, 2);
    SDL_Thread *t = SDL_CreateThread(fetch_thread, "pz-play", f);
    if (!t) { fetch_unref(f); fetch_unref(f); return NULL; }
    SDL_DetachThread(t);
    double t0 = app_time();
    bool back = false;
    while (!SDL_GetAtomicInt(&f->done) && !back) back = app_wait_frame(app_time() - t0 > 0.3 ? T("Loading…") : NULL);
    if (back) { fetch_unref(f); return NULL; }
    return f; /* one reference left: the caller's */
}

/* ---------- progress to the server (in the background) ----------
 * One at a time and in order: a slow "playing" never arrives after "stopped". */
typedef struct Report { PzServer s; PzItem it; PzSess sess; double pos, dur; int state; bool watched; struct Report *next; } Report;
static Report *rep_first; /* the one on its way (rep_busy), then the waiting ones */
static bool rep_busy;
static void report_next(void);
static void report_free(Report *r) {
    pz_item_free(&r->it);
    explicit_bzero(&r->s, sizeof r->s);
    free(r);
}
static void report_work(void *arg) {
    Report *r = arg;
    pz_backend(r->s.kind)->progress(&r->s, &r->it, &r->sess, r->pos, r->dur, r->state);
    if (r->watched) pz_backend(r->s.kind)->mark(&r->s, &r->it, true); /* seen to the end (or to the credits) */
}
static void report_done(void *arg) {
    Report *r = arg;
    rep_first = r->next;
    rep_busy = false;
    if (r->state == PZ_ST_STOPPED) pz_play_gen++; /* now the server's lists are right: fetch them again */
    report_free(r);
    report_next();
}
static void report_next(void) {
    if (rep_busy || !rep_first) return;
    rep_busy = true;
    job_submit(report_work, report_done, rep_first);
}
static void report(const PzServer *s, const PzItem *it, const PzSess *ps, double pos, double dur, int state, bool watched) {
    Report *r = xcalloc(1, sizeof *r);
    r->sess = *ps;
    r->s = *s;
    r->it = pz_item_copy(it);
    r->pos = pos;
    r->dur = dur;
    r->state = state;
    r->watched = watched;
    Report **at = &rep_first;
    while (*at) {
        /* a waiting position of the same playback is old news now (a slow server gets the newest only) */
        if ((*at != rep_first || !rep_busy) && ((*at)->state == PZ_ST_PLAYING || (*at)->state == PZ_ST_PAUSED) &&
            state != PZ_ST_STARTED && (*at)->it.srv == it->srv && !strcmp((*at)->sess.id, ps->id) &&
            !strcmp((*at)->it.id ? (*at)->it.id : "", it->id ? it->id : "")) {
            Report *old = *at;
            *at = old->next;
            report_free(old);
        } else at = &(*at)->next;
    }
    *at = r;
    report_next();
}

typedef struct {
    Fetch *f;
    double offset;      /* a transcoded stream starts here: the player's positions are after it */
    double last, pos, dur;
    bool paused_sent;
    PzSubHit *hits;     /* the server's subtitles (then OpenSubtitles' with the user's own key) */
    int nhits;
} PlayCtx;

/* the player's "Search subtitles": the server first, then OpenSubtitles if the user has a key (runs in the player's
   subtitle thread) */
static int sub_search(void *ud, char ***labels) {
    PlayCtx *c = ud;
    *labels = NULL;
    free(c->hits);
    c->hits = NULL;
    c->nhits = pz_backend(c->f->s.kind)->sub_search(&c->f->s, &c->f->it, &c->hits);
    int n = c->nhits;
    if (n) {
        *labels = xcalloc((size_t)n, sizeof **labels);
        for (int i = 0; i < n; i++) (*labels)[i] = str_dup(c->hits[i].label);
    }
    SDL_Log("peezy: the server found %d subtitles", n);
    if (*cfg_get("os_apikey", "")) {
        const PzItem *it = &c->f->it;
        char **os = NULL;
        int no;
        if (it->type == PT_EPISODE && it->show && it->season > 0) no = subs_search(0, it->show, it->season, it->episode, &os);
        else {
            int tmdb = 0;
            const char *g = it->guid ? strstr(it->guid, "tmdb://") : NULL;
            if (g) tmdb = atoi(g + 7);
            char q[300];
            snprintf(q, sizeof q, "%s %d", it->title ? it->title : "", it->year);
            no = subs_search(tmdb, q, 0, 0, &os);
        }
        if (no > 0) {
            *labels = xrealloc(*labels, sizeof **labels * (size_t)(n + no));
            for (int i = 0; i < no; i++) (*labels)[n + i] = os[i];
            n += no;
        }
        free(os);
    }
    return n;
}
static char *sub_fetch(void *ud, int idx) {
    PlayCtx *c = ud;
    if (idx < 0) return NULL;
    if (idx >= c->nhits) return subs_fetch(idx - c->nhits);
    char *f = pz_backend(c->f->s.kind)->sub_fetch(&c->f->s, &c->f->it, &c->hits[idx], idx);
    if (!f) SDL_Log("peezy: the server could not fetch that subtitle");
    return f;
}

static void on_progress(void *ud, double pos, double dur, bool ended, bool paused) {
    PlayCtx *c = ud;
    pos += c->offset;
    dur = c->f->it.dur > 0 ? c->f->it.dur : dur + c->offset;
    c->pos = pos;
    c->dur = dur;
    if (ended) return;
    if (app_time() - c->last < 10 && paused == c->paused_sent) return;
    c->last = app_time();
    c->paused_sent = paused;
    report(&c->f->s, &c->f->it, &c->f->play.sess, pos, dur, paused ? PZ_ST_PAUSED : PZ_ST_PLAYING, false);
}

static void on_skip(void *ud, PlaySkip *out) {
    PlayCtx *c = ud;
    if (c->f->play.has_skip) { /* in the stream's time (a transcoded stream starts at the offset) */
        *out = c->f->play.skip;
        int k = 0;
        for (int i = 0; i < out->n; i++) {
            PlayMarker m = out->m[i];
            m.start -= c->offset;
            m.end -= c->offset;
            if (m.end <= 0) continue;
            if (m.start < 0) m.start = 0;
            out->m[k++] = m;
        }
        out->n = k;
    }
    /* (in a thread of its own) the next episode is looked up while this one plays: a little patience, then without it */
    for (int i = 0; i < 160 && !SDL_GetAtomicInt(&c->f->next_done); i++) SDL_Delay(50);
    if (SDL_GetAtomicInt(&c->f->next_done) && c->f->has_next) {
        out->has_next = true;
        char t[200], s[200];
        pz_label(&c->f->next, t, sizeof t, s, sizeof s);
        snprintf(out->next_title, sizeof out->next_title, "%s", s[0] ? s : t);
    }
}

const char *const pz_qualities[] = {"Original", "1080p", "720p", "480p", NULL};
int pz_quality_height(const char *q) { return q && isdigit((unsigned char)q[0]) ? atoi(q) : 0; }

/* Home during a film or episode: the home screen offers to go on with it (player_set_again, NotaTV 1.0.46+) */
static PzItem again_it;
static void pz_again(double pos) {
    if (!again_it.id) { app_toast(T("This is no longer available - you have signed out of its server")); return; }
    PzItem it = pz_item_copy(&again_it); /* playing makes a new again_it */
    it.pos = pos;
    pz_play_item(&it, true);
    pz_item_free(&it);
}
void pz_play_forget(void) {
    pz_item_free(&again_it);
    Report **at = rep_busy && rep_first ? &rep_first->next : &rep_first; /* the one on its way ends by itself */
    while (*at) { Report *r = *at; *at = r->next; report_free(r); }
}

/* seen: to the end, into the credits, or more than 90 % (as the Plex app says) */
static bool seen(const Fetch *f, const PlayResult *res, double pos, double dur) {
    if (res->dur <= 0) return false;
    if (res->eof) return true;
    for (int i = 0; f->play.has_skip && i < f->play.skip.n; i++)
        if (f->play.skip.m[i].credits && pos >= f->play.skip.m[i].start) return true;
    return dur > 0 && pos / dur > 0.9;
}

static bool play_one(const PzItem *it, bool resume, PzItem *next) {
    char quality[16];
    snprintf(quality, sizeof quality, "%s", cfg_get("pz_quality", "Original"));
    bool video = it->type == PT_MOVIE || it->type == PT_EPISODE; /* not trailers and extras */
    if (!video) snprintf(quality, sizeof quality, "Original");
    double start = resume && it->pos > 30 && (it->dur <= 0 || it->pos < it->dur * 0.95) ? it->pos : 0;
    bool ended = false;
    for (int round = 0; round < 20; round++) {
        Fetch *f = fetch_wait(it, pz_quality_height(quality), start);
        if (!f) return false;
        if (!f->ok) {
            char t[120], m[300];
            pz_err_text(f->err ? f->err : PZE_SERVER, it->srv, t, sizeof t, m, sizeof m);
            app_toast("%s", f->err == PZE_AUTH ? m : T("Could not play this - the server did not answer"));
            fetch_unref(f);
            return false;
        }
        char t[256], sub[256];
        pz_label(&f->it, t, sizeof t, sub, sizeof sub);
        PlayCtx c = {f, f->play.offset, 0, 0, 0, false, NULL, 0};
        PlayRequest rq = {0};
        rq.url = f->play.url;
        rq.title = t;
        rq.subtitle = sub[0] ? sub : NULL;
        rq.description = f->it.summary;
        rq.poster = f->it.poster;
        rq.start = f->play.offset > 0 ? 0 : start; /* a transcoded stream already starts there */
        rq.extra = (const char *const *)f->play.extra;
        rq.progress = on_progress;
        rq.skip_info = on_skip;
        rq.ud = &c;
        rq.media_hdr = f->play.hdr;
        rq.media_w = f->play.width;
        if (video) {
            rq.qualities = pz_qualities; /* the player's settings: Original, or the server transcodes */
            rq.quality = quality;
            rq.sub_search = sub_search;
            rq.sub_fetch = sub_fetch;
            if (player_set_sub_keyless) player_set_sub_keyless(true); /* the server searches (NotaTV 1.0.34+) */
        }
        report(&f->s, &f->it, &f->play.sess, start, f->it.dur, PZ_ST_STARTED, false);
        if (player_set_again && video) {
            PzItem k = pz_item_copy(&f->it);
            pz_item_free(&again_it);
            again_it = k;
            player_set_again("peezy", pz_again, c.offset);
        }
        PlayResult res = player_run(&rq);
        double pos = res.pos > 0 ? res.pos + c.offset : c.pos, dur = f->it.dur > 0 ? f->it.dur : res.dur + c.offset;
        bool again = res.quality[0] && strcmp(res.quality, quality);
        /* always told: the server ends the session (and its transcoding) also when nothing was played */
        report(&f->s, &f->it, &f->play.sess, res.dur > 0 ? pos : it->pos, dur, PZ_ST_STOPPED, video && !again && seen(f, &res, pos, dur));
        free(c.hits);
        pz_sub_cleanup(); /* the fetched subtitles are only for this playback */
        if (again) { /* a new quality: on from the same spot */
            snprintf(quality, sizeof quality, "%s", res.quality);
            cfg_set("pz_quality", quality);
            start = pos;
            app_toast(T("Quality: %s"), quality);
            fetch_unref(f);
            continue;
        }
        ended = res.dur > 0 && res.eof;
        double t0 = app_time(); /* a very short episode or a slow server: the next one may still be looked up */
        while (ended && !SDL_GetAtomicInt(&f->next_done))
            if (app_wait_frame(app_time() - t0 > 0.3 ? T("Loading…") : NULL)) { ended = false; break; }
        if (next && SDL_GetAtomicInt(&f->next_done) && f->has_next) { *next = f->next; f->has_next = false; }
        fetch_unref(f);
        break;
    }
    return ended;
}

/* plays it; when an episode ends (or "Next episode" is pressed in the player at the credits) the next one follows
   straight away, as in the Plex and Jellyfin apps. Back stops. */
void pz_play_item(const PzItem *it, bool resume) {
    PzItem cur = pz_item_copy(it), next = {0};
    for (int guard = 0; guard < 500; guard++) {
        bool ended = play_one(&cur, resume, &next);
        if (!ended || !next.id) break;
        pz_item_free(&cur);
        cur = next;
        memset(&next, 0, sizeof next);
        resume = false;
    }
    pz_item_free(&cur);
    if (next.id) pz_item_free(&next);
}

/* NotaTV app package "channels" - Own TV channels from your own Plex/Jellyfin library (Debat 28).
 * The movies and episodes (LibraryIface of the Plex and Jellyfin apps) become channels that run like real TV: the
 * schedule is fixed by the channel (a seed from its name) and the clock, so a channel is "already running" when you
 * turn it on, and up/down zaps between the channels. Channels are made by themselves:
 *   All movies · one per genre with enough movies · one per decade (80s movies) · one per series with many episodes
 *   (in episode order, "The Simpsons all day")
 * The library is kept in memory only (its addresses include the login), fetched again after 6 hours.
 * Playback: a playlist with one line per channel; each line is an mpv EDL (edl://) with the program running now from
 * the right second, followed by the next few programs; the lines are kept fresh while playing (see play_channels). */
#define _GNU_SOURCE
#include "tv.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

extern const NotaApp nota_app;

#define MAXCH 40
#define EPOCH 1767225600L /* 2026-01-01 00:00 UTC: every schedule counts from here */
#define ROWH 104
#define AHEAD 2           /* programs in each channel's EDL line: mpv opens every part of a line when it is loaded, so
                             each zap opened 4 files on the server with 4 (measured) - 2 keeps zapping quick, and the
                             lines are kept fresh while playing anyway (on_tick) */
#define MIN_DUR 60        /* titles without a known length (or shorter) are left out: the schedule needs the length */

typedef struct {
    char name[128];
    int *items;           /* indexes into lib, in schedule order */
    double *at;           /* where each program starts in one round (seconds): on_air searches it */
    int n;
    double total;         /* one round, seconds */
} Channel;

static LibItem *lib;
static int nlib;
static double lib_at = -1e9;
static unsigned lib_gen;   /* counted up when the library is forgotten: one on its way then is dropped */
static bool loading;
static int lib_mask = -1;  /* which sources were signed in when the library was fetched */
static Channel ch[MAXCH];
static int nch;

/* ---------- making the channels ---------- */
static unsigned hash(const char *s) { unsigned h = 2166136261u; for (; *s; s++) h = (h ^ (unsigned char)*s) * 16777619u; return h; }
static unsigned rnd(unsigned *st) { *st ^= *st << 13; *st ^= *st >> 17; *st ^= *st << 5; return *st; }

static void ch_free(void) {
    for (int i = 0; i < nch; i++) { free(ch[i].items); free(ch[i].at); }
    nch = 0;
}

static void ch_add(const char *name, bool (*match)(const LibItem *, const void *), const void *ud, bool keep_order) {
    if (nch >= MAXCH) return;
    Channel *c = &ch[nch];
    memset(c, 0, sizeof *c);
    snprintf(c->name, sizeof c->name, "%s", name);
    int cap = 0;
    for (int i = 0; i < nlib; i++) cap += lib[i].dur >= MIN_DUR && match(&lib[i], ud);
    if (cap < 2) return;
    c->items = xmalloc(sizeof *c->items * cap);
    for (int i = 0; i < nlib; i++) {
        if (lib[i].dur < MIN_DUR || !match(&lib[i], ud)) continue;
        c->items[c->n++] = i;
        c->total += lib[i].dur;
    }
    if (c->total < 3600) { free(c->items); c->items = NULL; return; }
    if (!keep_order) { /* the same shuffle every time: the seed is the name */
        unsigned st = hash(name) | 1;
        for (int i = c->n - 1; i > 0; i--) { int k = (int)(rnd(&st) % (unsigned)(i + 1)); int t = c->items[i]; c->items[i] = c->items[k]; c->items[k] = t; }
    }
    nch++;
}

/* the start of each program in one round, after the order is final (series are sorted after ch_add) */
static void ch_times(Channel *c) {
    c->at = xmalloc(sizeof *c->at * c->n);
    double t = 0;
    for (int i = 0; i < c->n; i++) { c->at[i] = t; t += lib[c->items[i]].dur; }
}

static bool m_movie(const LibItem *it, const void *ud) { return it->movie; }
static bool m_genre(const LibItem *it, const void *ud) { return it->movie && !strcasecmp(it->genre, ud); }
static bool m_decade(const LibItem *it, const void *ud) { int d = *(const int *)ud; return it->movie && it->year >= d && it->year < d + 10; }
static bool m_series(const LibItem *it, const void *ud) { return !it->movie && !strcmp(it->series, ud); }

static int ep_cmp(const void *a, const void *b) {
    const LibItem *x = &lib[*(const int *)a], *y = &lib[*(const int *)b];
    int c = strcmp(x->series, y->series);
    if (c) return c;
    if (x->season != y->season) return (x->season ? x->season : 999) - (y->season ? y->season : 999); /* specials last */
    return x->episode - y->episode;
}

typedef struct { char name[128]; int n; double secs; } Count;
static int count_cmp(const void *a, const void *b) { return ((const Count *)b)->n - ((const Count *)a)->n; }
static int count_of(Count **c, int *n, const char *name, double secs) {
    for (int i = 0; i < *n; i++) if (!strcasecmp((*c)[i].name, name)) { (*c)[i].n++; (*c)[i].secs += secs; return i; }
    *c = xrealloc(*c, sizeof **c * (*n + 1));
    snprintf((*c)[*n].name, sizeof (*c)[*n].name, "%s", name);
    (*c)[*n].n = 1;
    (*c)[*n].secs = secs;
    return (*n)++;
}

static void build_channels(void) {
    ch_free();
    int movies = 0;
    for (int i = 0; i < nlib; i++) movies += lib[i].movie && lib[i].dur >= MIN_DUR;
    if (movies >= 5) ch_add(T("All movies"), m_movie, NULL, false);
    /* genres with at least 8 movies, the biggest first (at most 8) */
    Count *g = NULL; int ng = 0;
    for (int i = 0; i < nlib; i++) if (lib[i].movie && lib[i].genre[0] && lib[i].dur >= MIN_DUR) count_of(&g, &ng, lib[i].genre, lib[i].dur);
    if (ng > 1) qsort(g, ng, sizeof *g, count_cmp);
    for (int i = 0, k = 0; i < ng && k < 8; i++) if (g[i].n >= 8) { ch_add(g[i].name, m_genre, g[i].name, false); k++; }
    free(g);
    /* decades with at least 8 movies */
    for (int d = 1950; d <= 2020; d += 10) {
        int n = 0;
        for (int i = 0; i < nlib; i++) n += lib[i].movie && lib[i].dur >= MIN_DUR && lib[i].year >= d && lib[i].year < d + 10;
        if (n < 8) continue;
        char name[64];
        snprintf(name, sizeof name, T("%d's movies"), d >= 2000 ? d : d % 100); /* 80s, 2000s */
        ch_add(name, m_decade, &d, false);
    }
    /* series with at least 15 episodes, in episode order */
    Count *s = NULL; int ns = 0;
    for (int i = 0; i < nlib; i++) if (!lib[i].movie && lib[i].series[0] && lib[i].dur >= MIN_DUR) count_of(&s, &ns, lib[i].series, lib[i].dur);
    if (ns > 1) qsort(s, ns, sizeof *s, count_cmp);
    for (int i = 0; i < ns && nch < MAXCH; i++) {
        if (s[i].n < 15) continue;
        int before = nch;
        ch_add(s[i].name, m_series, s[i].name, true);
        if (nch > before && ch[nch - 1].n > 1) qsort(ch[nch - 1].items, ch[nch - 1].n, sizeof(int), ep_cmp);
    }
    free(s);
    for (int i = 0; i < nch; i++) ch_times(&ch[i]);
}

/* the program on channel c at time t: its index in c->items and how far into it (seconds) */
static int on_air(const Channel *c, time_t t, double *into, time_t *started) {
    double pos = fmod((double)(t - EPOCH), c->total);
    if (pos < 0) pos += c->total;
    int lo = 0, hi = c->n - 1; /* the last program that starts at or before pos (the guide asks for every row each frame) */
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (c->at[mid] <= pos) lo = mid;
        else hi = mid - 1;
    }
    *into = pos - c->at[lo];
    if (started) *started = t - (time_t)*into;
    return lo;
}

/* hidden channels in cfg: "|name|name|" (settings cannot hold control characters; a | in a name becomes /) */
static char *hide_key(const char *name) {
    char *k = str_printf("|%s|", name);
    for (char *p = k + 1; p[1]; p++) if (*p == '|') *p = '/';
    return k;
}
static bool hidden(const char *name) {
    char *k = hide_key(name);
    bool hit = strstr(cfg_get("ch_hidden", ""), k) != NULL;
    free(k);
    return hit;
}
static bool any_hidden(void) { return cfg_get("ch_hidden", "")[0] == '|'; }

/* ---------- loading the library ---------- */
typedef struct { LibItem *it; int n, mask; unsigned gen; } LibJob;
static void lib_work(void *arg) {
    LibJob *j = arg;
    static const char *srcs[] = {"plex", "jellyfin"};
    for (int s = 0; s < 2; s++) {
        const LibraryIface *li = app_iface(srcs[s]);
        if (!li || !li->signed_in || !li->signed_in() || !li->library) continue;
        LibItem *got = NULL;
        int n = li->library(&got);
        if (n > 0) {
            j->it = xrealloc(j->it, sizeof *j->it * (j->n + n));
            memcpy(j->it + j->n, got, sizeof *got * n);
            j->n += n;
        }
        if (got) explicit_bzero(got, sizeof *got * (n > 0 ? n : 0));
        free(got);
    }
}
/* the channels play right now: PlayCtx holds numbers of channels and titles, so the library must not change under it */
static bool in_play;
static LibJob *lib_wait; /* a library that came meanwhile */
static void lib_done(void *arg) {
    LibJob *j = arg;
    if (j->gen != lib_gen) { /* uninstalled or reset meanwhile */
        if (j->it) explicit_bzero(j->it, sizeof *j->it * j->n);
        free(j->it);
        free(j);
        return;
    }
    if (in_play) { lib_wait = j; return; } /* loading stays true until it is used (play_channels) */
    if (lib) explicit_bzero(lib, sizeof *lib * nlib);
    free(lib);
    lib = j->it;
    nlib = j->n;
    lib_at = app_time();
    lib_mask = j->mask;
    loading = false;
    build_channels();
    SDL_Log("channels: %d titler, %d kanaler", nlib, nch);
    free(j);
}
static int source_mask(void) {
    static const char *srcs[] = {"plex", "jellyfin"};
    int m = 0;
    for (int s = 0; s < 2; s++) {
        const LibraryIface *li = app_iface(srcs[s]);
        if (li && li->signed_in && li->signed_in()) m |= 1 << s;
    }
    return m;
}
static bool any_source(void) {
    static const char *srcs[] = {"plex", "jellyfin"};
    for (int s = 0; s < 2; s++) {
        const LibraryIface *li = app_iface(srcs[s]);
        if (li && li->signed_in && li->signed_in()) return true;
    }
    return false;
}
static void load_lib(bool force) {
    /* nothing at all is most often a server that does not answer (it starts later than the box): asked again soon */
    if (loading || (!force && app_time() - lib_at < (nlib ? 6 * 3600 : 60))) return;
    loading = true;
    LibJob *j = xcalloc(1, sizeof(LibJob));
    j->mask = source_mask();
    j->gen = lib_gen;
    job_submit_q(JQ_SLOW, lib_work, lib_done, j);
}

/* ---------- playback ---------- */
/* Each playlist line covers only AHEAD programs from the moment it was written (t0), so the app keeps the lines fresh
 * while playing (mpv 0.38+ loadfile insert-at, checked against mpv 0.41 with short clips):
 *   - zapping to a channel: mpv's "start" is set to now - t0 of that line first, so it starts at the right second
 *     even when the playlist was written long ago (before, it started where the program was at t0)
 *   - the playing line is near its end: a fresh line for now is loaded in its place (before, mpv went on to the next
 *     channel after about 4 programs)
 *   - other lines that will soon run out are rewritten in the background, one at a time */
typedef struct {
    int *vis, n, cur, quiet_cur;
    bool told;
    time_t *t0;           /* when each line was written: its timeline 0 */
    double *cover;        /* seconds each line covers from t0 */
    double quiet_until;   /* app_time: the playlist is being changed, its position events are not zaps */
    double next_check;    /* app_time of the next background check */
} PlayCtx;

static void edl_add(FILE *f, const char *url, double start) {
    fprintf(f, "%%%zu%%%s", strlen(url), url);
    if (start > 1) fprintf(f, ",start=%.0f", start);
}

/* "edl://..." for channel c from now on (malloc'ed); *cover = how many seconds it plays */
static char *edl_line(const Channel *c, time_t now, double *cover) {
    char *buf = NULL;
    size_t len = 0;
    FILE *f = open_memstream(&buf, &len);
    if (!f) return NULL;
    double into;
    int i = on_air(c, now, &into, NULL);
    fputs("edl://", f);
    *cover = 0;
    for (int a = 0; a < AHEAD && a < c->n; a++) {
        const LibItem *it = &lib[c->items[(i + a) % c->n]];
        if (a) fputc(';', f);
        edl_add(f, it->url, a == 0 ? into : 0);
        *cover += it->dur - (a == 0 && into > 1 ? into : 0);
    }
    fclose(f);
    return buf;
}

static void label_of(const LibItem *it, char *out, size_t n) {
    if (it->movie) snprintf(out, n, "%s", it->title);
    else if (it->season > 0) snprintf(out, n, "%s · S%d E%d · %s", it->series, it->season, it->episode, it->title);
    else snprintf(out, n, "%s · %s", it->series, it->title);
}

static void show_channel(PlayCtx *pc, int idx) {
    const Channel *c = &ch[pc->vis[idx]];
    double into;
    const LibItem *it = &lib[c->items[on_air(c, time(NULL), &into, NULL)]];
    char lab[400], msg[600];
    label_of(it, lab, sizeof lab);
    snprintf(msg, sizeof msg, "%d  %s  ·  %s", idx + 1, c->name, lab);
    player_osd(msg, 4000);
}

/* the next file mpv loads starts this far into its timeline: where line idx is now */
static void set_start(PlayCtx *pc, int idx) {
    if (idx < 0 || idx >= pc->n) return;
    double s = difftime(time(NULL), pc->t0[idx]);
    if (s < 1) s = 0;
    char b[32];
    snprintf(b, sizeof b, "%.0f", s);
    player_cmd((const char *[]){"set", "start", b, NULL});
}

/* a fresh line for channel idx in its place in the playlist; play = it is the one playing (loaded again at once) */
static void replace_line(PlayCtx *pc, int idx, bool play) {
    time_t now = time(NULL);
    double cover;
    char *line = edl_line(&ch[pc->vis[idx]], now, &cover);
    if (!line) return;
    char at[16], old[16];
    snprintf(at, sizeof at, "%d", idx);
    snprintf(old, sizeof old, "%d", idx + 1);
    if (app_time() >= pc->quiet_until) pc->quiet_cur = pc->cur;
    pc->quiet_until = app_time() + 2;
    pc->t0[idx] = now;
    pc->cover[idx] = cover;
    if (play) player_cmd((const char *[]){"set", "start", "0", NULL});
    player_cmd((const char *[]){"loadfile", line, "insert-at", at, NULL});
    /* insert-at-play only plays when nothing is playing; play-index switches at once, so the old line (now idx + 1)
       is no longer the current one when it is removed - removing the playing line would go on to the next channel */
    if (play) player_cmd((const char *[]){"playlist-play-index", at, NULL});
    player_cmd((const char *[]){"playlist-remove", old, NULL});
    explicit_bzero(line, strlen(line)); /* the addresses include the login */
    free(line);
}

static void on_channel(void *ud, int idx) {
    PlayCtx *pc = ud;
    if (idx < 0 || idx >= pc->n) return;
    pc->cur = idx; /* the last event is always the real position, also after our own changes */
    if (app_time() < pc->quiet_until && idx >= pc->quiet_cur && idx <= pc->quiet_cur + 1) return; /* our own insert/remove moved the position for a moment */
    set_start(pc, idx); /* number keys: no preview came first */
    show_channel(pc, idx);
}

/* browsing with up/down: called before mpv switches */
static void on_preview(void *ud, int idx) { set_start(ud, idx); }

static void on_tick(void *ud) {
    PlayCtx *pc = ud;
    double t = app_time();
    if (!pc->told) { /* the banner for the first channel: once the player can show it */
        double p0, d0;
        bool pa;
        if (player_state(&p0, &d0, &pa) && d0 > 0) { pc->told = true; show_channel(pc, pc->cur); }
    }
    if (t < pc->quiet_until || pc->cur < 0 || pc->cur >= pc->n) return;
    double pos, dur;
    bool paused;
    /* the playing line is about to end: mpv would go on to the next channel */
    if (player_state(&pos, &dur, &paused) && !paused && dur > 10 && pos > 5 && pos > dur - 1.5) {
        replace_line(pc, pc->cur, true);
        show_channel(pc, pc->cur);
        pc->quiet_until = t + 5; /* the old position/duration are reported until the new line has loaded */
        return;
    }
    if (t < pc->next_check) return;
    pc->next_check = t + 20;
    time_t now = time(NULL);
    for (int k = 0; k < pc->n; k++) { /* one line at a time: it ends within 10 minutes (half its length if shorter) */
        double margin = fmin(600, pc->cover[k] / 2);
        if (k != pc->cur && difftime(now, pc->t0[k]) + margin > pc->cover[k]) { replace_line(pc, k, false); break; }
    }
}

static void play_channels(const int *vis, int n, int start) {
    const char *path = "/tmp/notatv-channels.m3u";
    FILE *f = fopen(path, "w");
    if (!f) return;
    PlayCtx pc = {0};
    pc.n = n;
    pc.cur = start;
    pc.vis = xmalloc(sizeof *pc.vis * n);
    memcpy(pc.vis, vis, sizeof *pc.vis * n);
    pc.t0 = xcalloc(n, sizeof *pc.t0);
    pc.cover = xcalloc(n, sizeof *pc.cover);
    pc.next_check = app_time() + 20;
    fprintf(f, "#EXTM3U\n");
    time_t now = time(NULL);
    for (int k = 0; k < n; k++) {
        char *line = edl_line(&ch[vis[k]], now, &pc.cover[k]);
        pc.t0[k] = now;
        fprintf(f, "#EXTINF:-1,%s\n%s\n", ch[vis[k]].name, line ? line : "");
        if (line) explicit_bzero(line, strlen(line));
        free(line);
    }
    fclose(f);
    static const char *extra[] = {"--loop-playlist=inf", "--prefetch-playlist=no", NULL};
    PlayRequest rq = {0};
    rq.url = path;
    rq.subtitle = ch[vis[start]].name;
    rq.is_live = true;
    rq.playlist_start = start;
    rq.playlist_n = n;
    rq.channel_changed = on_channel;
    rq.channel_preview = on_preview;
    rq.tick = on_tick;
    rq.ud = &pc;
    rq.extra = extra;
    in_play = true;
    player_run(&rq);
    in_play = false;
    free(pc.vis);
    free(pc.t0);
    free(pc.cover);
    unlink(path); /* the addresses in it include the login */
    if (lib_wait) { LibJob *j = lib_wait; lib_wait = NULL; lib_done(j); }
}

/* ---------- the guide ---------- */
typedef struct { int vis[MAXCH], n, sel; float scroll; bool on_chips; int chip; int seen_nch; } Guide;
static Guide *live;

static void rebuild(Guide *g) {
    g->n = 0;
    for (int i = 0; i < nch; i++) if (!hidden(ch[i].name)) g->vis[g->n++] = i;
    if (g->sel >= g->n) g->sel = g->n ? g->n - 1 : 0;
    g->seen_nch = nch;
}

static void fmt_clock(time_t t, char *out, size_t n) {
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(out, n, "%H:%M", &tm);
}

static void guide_draw(Screen *s) {
    Guide *g = s->st;
    draw_background();
    draw_topbar(T("Channels"));
    static const char *chips[2];
    chips[0] = T("Update channels");
    chips[1] = T("Show hidden channels");
    draw_chips(96, 128, chips, any_hidden() ? 2 : 1, g->on_chips ? g->chip : -1);
    if (!any_source()) {
        draw_empty(T("No library yet"), T("Channels are made from your movies and shows in Plex or Jellyfin. Install one of them and sign in."));
        return;
    }
    if (!g->n) {
        if (loading) { draw_spinner(UI_W / 2, UI_H / 2 - 20, 30, C_TEXT); text_draw(F_REG, 24, UI_W / 2, UI_H / 2 + 30, C_TEXT3, AL_CENTER, T("Making your channels…")); }
        else draw_empty(T("Not enough for a channel"), T("A channel needs at least 8 movies of a genre or decade, or a series with 15 episodes."));
        return;
    }
    time_t now = time(NULL);
    float y0 = 220;
    clip_push(0, y0 - 10, UI_W, UI_H - y0 - 60);
    for (int k = 0; k < g->n; k++) {
        float y = y0 + k * ROWH - g->scroll;
        if (y + ROWH < y0 - 10 || y > UI_H) continue;
        const Channel *c = &ch[g->vis[k]];
        bool f = !g->on_chips && k == g->sel;
        double into;
        time_t st;
        int i = on_air(c, now, &into, &st);
        const LibItem *it = &lib[c->items[i]], *nx = &lib[c->items[(i + 1) % c->n]];
        if (f) fill_rrect(80, y - 6, UI_W - 160, ROWH - 12, 18, C_FOCUS);
        Color tc = f ? RGB(10, 10, 10) : C_TEXT, t2 = f ? RGB(60, 60, 60) : C_TEXT3;
        char num[8], lab[400], tm1[8], tm2[8], line[480];
        snprintf(num, sizeof num, "%d", k + 1);
        text_draw(F_BOLD, 28, 140, y + 26, t2, AL_CENTER, num);
        text_draw_clip(F_SEMI, 28, 190, y + 26, 420, tc, AL_LEFT, c->name);
        label_of(it, lab, sizeof lab);
        text_draw_clip(F_SEMI, 26, 650, y + 12, 760, tc, AL_LEFT, lab);
        /* how far the program has come */
        float p = (float)(into / it->dur);
        fill_rrect(650, y + 56, 300, 8, 4, f ? RGBA(0, 0, 0, 40) : C_SURFACE2);
        fill_rrect(650, y + 56, 300 * p, 8, 4, f ? RGB(30, 30, 30) : C_ACCENT);
        fmt_clock(st, tm1, sizeof tm1);
        fmt_clock(st + (time_t)it->dur, tm2, sizeof tm2);
        snprintf(line, sizeof line, "%s - %s", tm1, tm2);
        text_draw(F_REG, 20, 970, y + 48, t2, AL_LEFT, line);
        label_of(nx, lab, sizeof lab);
        snprintf(line, sizeof line, "%s %s  %s", T("Next"), tm2, lab);
        text_draw_clip(F_REG, 22, 1440, y + 30, UI_W - 1440 - 110, t2, AL_LEFT, line);
    }
    clip_pop();
    draw_keybar(96, UI_H - 62, NULL, NULL, NULL, NULL, T("Hide channel"));
}

static void guide_update(Screen *s, float dt) {
    Guide *g = s->st;
    if (g->seen_nch != nch || (!g->n && nch)) rebuild(g);
    if (any_source()) load_lib(false);
    float target = g->sel > 6 ? (g->sel - 6) * ROWH : 0;
    g->scroll = anim_to(g->scroll, target, dt, 12);
}

static void hide_cb(void *ud, bool yes) {
    Guide *g = live;
    if (!yes || !g || g->sel >= g->n) return;
    char *k = hide_key(ch[g->vis[g->sel]].name), *v = any_hidden() ? str_printf("%s%s", cfg_get("ch_hidden", ""), k + 1) : str_dup(k);
    cfg_set("ch_hidden", v);
    free(k);
    free(v);
    rebuild(g);
}

static bool guide_input(Screen *s, const InputEvent *ev) {
    Guide *g = s->st;
    int nchips = any_hidden() ? 2 : 1;
    if (g->on_chips) {
        int c = g->chip;
        if (buttons_nav(&c, nchips, ev)) { g->chip = c; return true; }
        if (ev->a == A_DOWN) { if (g->n) g->on_chips = false; return true; }
        if (ev->a == A_OK) {
            if (g->chip == 0) { load_lib(true); app_toast(T("Updating the channels from your library")); }
            else { cfg_set("ch_hidden", ""); rebuild(g); g->chip = 0; }
            return true;
        }
        if (ev->a == A_BACK || ev->a == A_LEFT) { app_pop(); return true; }
        return true;
    }
    switch (ev->a) {
    case A_UP: case A_CHUP: if (g->sel) g->sel--; else g->on_chips = true; return true;
    case A_DOWN: case A_CHDOWN: if (g->sel + 1 < g->n) { g->sel++; return true; } return false;
    case A_OK: case A_PLAY: case A_PLAYPAUSE: if (g->n) play_channels(g->vis, g->n, g->sel); return true;
    case A_MENU:
        if (g->n) {
            char t[200];
            snprintf(t, sizeof t, T("Hide %s?"), ch[g->vis[g->sel]].name);
            confirm_open(t, T("It can be shown again at the top of Channels."), T("Hide"), T("Cancel"), hide_cb, NULL);
        }
        return true;
    case A_BACK: case A_LEFT: app_pop(); return true;
    default: return false;
    }
}

static void guide_enter(Screen *s) { live = s->st; rebuild(live); }
static void guide_destroy(Screen *s) { if (live == s->st) live = NULL; free(s->st); free(s); }

static Screen *guide_screen(void) {
    if (!draw_chips) { app_toast(T("Update NotaTV to use this app")); return NULL; } /* an older NotaTV */
    Screen *s = xcalloc(1, sizeof *s);
    s->name = "channels";
    s->st = xcalloc(1, sizeof(Guide));
    s->enter = guide_enter;
    s->update = guide_update;
    s->draw = guide_draw;
    s->input = guide_input;
    s->destroy = guide_destroy;
    return s;
}

static void ch_forget(void) {
    cfg_set("ch_hidden", "");
    ch_free();
    if (lib) explicit_bzero(lib, sizeof *lib * nlib);
    free(lib);
    lib = NULL;
    nlib = 0;
    lib_at = -1e9;
    lib_gen++;
    loading = false;
}

/* signed out of Plex or Jellyfin: its titles (and their logins) leave memory at once */
static void ch_tick(void) {
    static double next;
    if (in_play || lib_at < 0 || app_time() < next) return; /* playing, or nothing fetched yet: nothing to check */
    next = app_time() + 2;
    /* also when the library came back empty: signing in to Plex/Jellyfin afterwards fetches it again at once,
       instead of "Not enough for a channel" for 6 hours */
    if (source_mask() != lib_mask) {
        SDL_Log("channels: et bibliotek er logget ind eller ud - kanalerne laves igen");
        ch_free();
        if (lib) explicit_bzero(lib, sizeof *lib * nlib);
        free(lib);
        lib = NULL;
        nlib = 0;
        lib_at = -1e9;
    }
}

const NotaApp nota_app = {
    NOTA_API, "channels", N_("Channels"), N_("Your own TV channels from your movies and shows"), APP_VERSION, 15, 0,
    ICON_TV, {230, 90, 60, 255}, {150, 40, 30, 255}, {255, 255, 255, 255},
    .open = guide_screen, .tick = ch_tick, .forget = ch_forget,
};

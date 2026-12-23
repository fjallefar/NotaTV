/* Peezy: one call for all servers. Each server's backend is asked in turn (blocking, from a job, on a copy of the
 * server list); "Continue watching" from every server becomes one row, newest first, and a title that is on two
 * servers (same tmdb/imdb id, or same show + episode / title + year) is shown once - the most recently watched. */
#include "pz.h"
#include <strings.h>
#include <stdio.h>

const PzBackend *pz_backend(PzKind k) { return k == PZ_PLEX ? &pz_plex_backend : &pz_jf_backend; }

void pz_snap(PzSnap *sn) {
    memset(sn, 0, sizeof *sn);
    for (int i = 0; i < pz_nsrv && i < PZ_MAX_SRV; i++) sn->s[i] = pz_srv[i];
    sn->n = pz_nsrv;
}
/* ---------- errors ---------- */
_Thread_local int pz_err;

void pz_err_note(long status) {
    int e = status == 0 ? PZE_NET : status == 401 || status == 403 ? PZE_AUTH : status >= 500 ? PZE_SERVER : PZE_OK;
    if (e > pz_err) pz_err = e;
}

bool pz_net_up(void) {
    FILE *f = fopen("/proc/net/route", "r");
    if (!f) return true; /* cannot tell: assume yes */
    char line[256];
    bool up = false;
    while (fgets(line, sizeof line, f)) {
        char ifn[32];
        unsigned long dst;
        if (sscanf(line, "%31s %lx", ifn, &dst) == 2 && dst == 0 && strcmp(ifn, "lo")) up = true;
    }
    fclose(f);
    return up;
}

void pz_err_text(int err, int si, char *title, size_t tn, char *msg, size_t mn) {
    const char *name = si >= 0 && si < pz_nsrv ? pz_srv[si].name : T("The servers");
    if (err == PZE_NET && !pz_net_up()) {
        snprintf(title, tn, "%s", T("No network"));
        snprintf(msg, mn, "%s", T("The box is not on the network. Check the cable or the Wi-Fi in NotaTV's settings."));
    } else if (err == PZE_NET) {
        snprintf(title, tn, "%s", T("The server does not answer"));
        snprintf(msg, mn, si >= 0 ? T("%s does not answer. It may be turned off, or its address has changed.")
                                  : T("%s do not answer. They may be turned off, or their addresses have changed."), name);
    } else if (err == PZE_AUTH) {
        snprintf(title, tn, "%s", T("Sign in again"));
        snprintf(msg, mn, T("The sign-in to %s has expired or was removed. Sign in again to see it."), name);
    } else {
        snprintf(title, tn, "%s", T("The server had a problem"));
        snprintf(msg, mn, T("%s answered with an error. Try again in a moment."), name);
    }
}

/* ---------- a Plex server's address changed in a job ---------- */
static SDL_Mutex *url_mu;
static struct { PzKind kind; char id[96], url[300]; } url_q[PZ_MAX_SRV];
static int url_n;
void pz_url_note(const PzServer *s, const char *url) {
    if (!url_mu) return;
    SDL_LockMutex(url_mu);
    int at = -1;
    for (int i = 0; i < url_n; i++) if (url_q[i].kind == s->kind && !strcmp(url_q[i].id, s->id)) at = i;
    if (at < 0 && url_n < PZ_MAX_SRV) at = url_n++;
    if (at >= 0) {
        url_q[at].kind = s->kind;
        snprintf(url_q[at].id, sizeof url_q[at].id, "%s", s->id);
        snprintf(url_q[at].url, sizeof url_q[at].url, "%s", url);
    }
    SDL_UnlockMutex(url_mu);
}
void pz_url_apply(void) {
    if (!url_mu) { url_mu = SDL_CreateMutex(); return; } /* made on the main thread, before any job runs */
    SDL_LockMutex(url_mu);
    bool changed = false;
    for (int q = 0; q < url_n; q++)
        for (int i = 0; i < pz_nsrv; i++)
            if (pz_srv[i].kind == url_q[q].kind && !strcmp(pz_srv[i].id, url_q[q].id) && strcmp(pz_srv[i].url, url_q[q].url)) {
                SDL_Log("peezy: %s answers at another of its addresses now", pz_srv[i].name);
                snprintf(pz_srv[i].url, sizeof pz_srv[i].url, "%s", url_q[q].url);
                changed = true;
            }
    url_n = 0;
    SDL_UnlockMutex(url_mu);
    if (changed) { int g = pz_gen; pz_save(); pz_gen = g; } /* saved; not a change of accounts (nothing reloads) */
}

static bool usable(const PzSnap *sn, int i) { return sn->s[i].enabled && sn->s[i].url[0] && sn->s[i].token[0]; }

/* the same title? (ids first, then names) */
static bool same_title(const PzItem *a, const PzItem *b) {
    if (a->type != b->type) return false;
    if (a->guid && b->guid) {
        char g[300];
        snprintf(g, sizeof g, "%s", a->guid);
        char *sv = NULL;
        for (char *t = strtok_r(g, "|", &sv); t; t = strtok_r(NULL, "|", &sv))
            for (const char *at = *t ? strstr(b->guid, t) : NULL; at; at = strstr(at + 1, t)) { /* the whole id: 123 is not 1234 */
                char end = at[strlen(t)];
                if ((at == b->guid || at[-1] == '|') && (!end || end == '|')) return true;
            }
    }
    if (a->type == PT_EPISODE)
        return a->show && b->show && !strcasecmp(a->show, b->show) && a->season == b->season && a->episode == b->episode;
    return a->title && b->title && !strcasecmp(a->title, b->title) && a->year == b->year;
}

static int cmp_recent(const void *x, const void *y) {
    const PzItem *a = x, *b = y;
    double ka = a->viewed_at > 0 ? a->viewed_at : a->added_at, kb = b->viewed_at > 0 ? b->viewed_at : b->added_at;
    return ka < kb ? 1 : ka > kb ? -1 : 0;
}

/* drop later copies of the same title (the list is in the order to keep) */
static void fold(PzItem *it, int *n) {
    for (int i = 0; i < *n; i++)
        for (int k = i + 1; k < *n; k++)
            if (same_title(&it[i], &it[k])) {
                pz_item_free(&it[k]);
                memmove(&it[k], &it[k + 1], sizeof it[0] * (size_t)(*n - k - 1));
                (*n)--;
                k--;
            }
}

/* the same question to every server in use, all at once: one that is switched off only costs its own 20 s, not everyone's.
   Each answer is in its server's place, so the order is always the same */
typedef enum { ASK_ROWS, ASK_SEARCH, ASK_LIBS, ASK_CONT } AskWhat;
typedef struct {
    PzSnap *sn;
    int i;
    AskWhat what;
    const char *q;
    SDL_Thread *t;
    PzRow *rows;
    PzItem *items;
    PzLib *libs;
    int n, err;
} Ask;
static int ask_one(void *arg) {
    Ask *a = arg;
    PzServer *s = &a->sn->s[a->i]; /* this thread's own (failover may change its address) */
    const PzBackend *b = pz_backend(s->kind);
    pz_err = PZE_OK;
    a->n = a->what == ASK_ROWS ? b->rows(s, a->i, &a->rows) : a->what == ASK_CONT ? b->cont(s, a->i, &a->items) : a->what == ASK_SEARCH ? b->search(s, a->i, a->q, &a->items)
                                                                                  : b->libraries(s, a->i, &a->libs);
    a->err = pz_err;
    return 0;
}
static Ask *ask_all(PzSnap *sn, AskWhat what, const char *q) { /* sn->n answers; free it afterwards */
    Ask *a = xcalloc((size_t)sn->n + 1, sizeof *a);
    pz_client_id(); /* made (and saved) the first time: before there are several threads */
    int last = -1;
    for (int i = 0; i < sn->n; i++) if (usable(sn, i)) last = i;
    for (int i = 0; i <= last; i++) {
        a[i] = (Ask){.sn = sn, .i = i, .what = what, .q = q};
        if (!usable(sn, i)) continue;
        if (i < last) a[i].t = SDL_CreateThread(ask_one, "peezy-ask", &a[i]);
        if (!a[i].t) ask_one(&a[i]); /* the last one here in the job */
    }
    for (int i = 0; i <= last; i++) if (a[i].t) SDL_WaitThread(a[i].t, NULL);
    return a;
}

static void row_add(PzRow **out, int *n, PzRow *r) {
    *out = xrealloc(*out, sizeof **out * (*n + 1));
    (*out)[(*n)++] = *r;
}

int pz_home(PzSnap *sn, PzRow **out) {
    *out = NULL;
    int n = 0;
    PzRow cont = {0};
    cont.srv = -1;
    cont.cont = true;
    snprintf(cont.title, sizeof cont.title, "%s", T("Continue Watching"));
    PzRow *rest = NULL;
    int nrest = 0;
    Ask *ans = ask_all(sn, ASK_ROWS, NULL);
    for (int i = 0; i < sn->n; i++) {
        PzRow *rows = ans[i].rows;
        int nr = ans[i].n;
        if (!ans[i].sn || !usable(sn, i)) continue;
        sn->err[i] = ans[i].err;
        for (int r = 0; r < nr; r++) {
            rows[r].srv = i;
            if (rows[r].cont) { /* into the shared row */
                cont.it = xrealloc(cont.it, sizeof *cont.it * (size_t)(cont.n + rows[r].n));
                memcpy(cont.it + cont.n, rows[r].it, sizeof *cont.it * (size_t)rows[r].n);
                cont.n += rows[r].n;
                free(rows[r].it);
            } else row_add(&rest, &nrest, &rows[r]);
        }
        free(rows);
    }
    free(ans);
    if (cont.n > 1) qsort(cont.it, (size_t)cont.n, sizeof cont.it[0], cmp_recent);
    fold(cont.it, &cont.n);
    if (cont.n > 40) { for (int i = 40; i < cont.n; i++) pz_item_free(&cont.it[i]); cont.n = 40; }
    if (cont.n) row_add(out, &n, &cont);
    else free(cont.it);
    for (int r = 0; r < nrest; r++) row_add(out, &n, &rest[r]);
    free(rest);
    return n;
}

int pz_continue(PzSnap *sn, PzItem **out) {
    *out = NULL;
    int n = 0;
    Ask *ans = ask_all(sn, ASK_CONT, NULL);
    for (int i = 0; i < sn->n; i++) {
        if (ans[i].sn) sn->err[i] = ans[i].err;
        if (ans[i].n > 0) {
            *out = xrealloc(*out, sizeof **out * (size_t)(n + ans[i].n));
            memcpy(*out + n, ans[i].items, sizeof **out * (size_t)ans[i].n);
            n += ans[i].n;
        }
        free(ans[i].items);
    }
    free(ans);
    if (n > 1) qsort(*out, (size_t)n, sizeof **out, cmp_recent);
    fold(*out, &n);
    return n;
}

int pz_search_all(PzSnap *sn, const char *q, PzRow **out) {
    *out = NULL;
    PzItem *all = NULL;
    int na = 0;
    Ask *ans = ask_all(sn, ASK_SEARCH, q);
    for (int i = 0; i < sn->n; i++) {
        PzItem *it = ans[i].items;
        int k = ans[i].n;
        if (ans[i].err > sn->err[i]) sn->err[i] = ans[i].err;
        if (k > 0) {
            all = xrealloc(all, sizeof *all * (size_t)(na + k));
            memcpy(all + na, it, sizeof *all * (size_t)k);
            na += k;
        }
        free(it);
    }
    free(ans);
    fold(all, &na);
    static const PzType kinds[] = {PT_MOVIE, PT_SHOW, PT_EPISODE, PT_FOLDER};
    const char *titles[] = {T("Movies"), T("Shows"), T("Episodes"), T("Collections")};
    int n = 0;
    for (int k = 0; k < 4; k++) {
        PzRow r = {0};
        r.srv = -1;
        r.landscape = kinds[k] == PT_EPISODE;
        snprintf(r.title, sizeof r.title, "%s", titles[k]);
        for (int i = 0; i < na; i++) {
            if (all[i].type != kinds[k] || !all[i].id) continue;
            r.it = xrealloc(r.it, sizeof *r.it * (size_t)(r.n + 1));
            r.it[r.n++] = all[i];
            all[i].id = NULL; /* moved */
        }
        if (r.n) row_add(out, &n, &r);
    }
    for (int i = 0; i < na; i++) if (all[i].id) pz_item_free(&all[i]);
    free(all);
    return n;
}

int pz_libraries_all(PzSnap *sn, PzLib **out) {
    *out = NULL;
    int n = 0;
    Ask *ans = ask_all(sn, ASK_LIBS, NULL);
    for (int i = 0; i < sn->n; i++) {
        PzLib *l = ans[i].libs;
        int k = ans[i].n;
        if (ans[i].err > sn->err[i]) sn->err[i] = ans[i].err;
        if (k > 0) *out = xrealloc(*out, sizeof **out * (size_t)(n + k));
        for (int x = 0; x < k; x++) if (l[x].kind != PL_MUSIC) (*out)[n++] = l[x]; /* Peezy shows films and series, not music */
        free(l);
    }
    free(ans);
    return n;
}

const char *pz_server_label(int si) {
    int on = 0;
    for (int i = 0; i < pz_nsrv; i++) on += pz_srv[i].enabled;
    return on > 1 && si >= 0 && si < pz_nsrv ? pz_srv[si].name : "";
}

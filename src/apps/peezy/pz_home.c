/* Peezy - the row on NotaTV's home screen: what you can continue on all your servers, newest first */
#include "pz.h"

#define MAX_ROW 12
typedef struct { PzSnap sn; PzItem *it; int n, gen; } Job;
static HomeRow row;
static PzItem items[MAX_ROW];
static bool busy;

void pz_row_clear(void) {
    for (int i = 0; i < row.n; i++) pz_item_free(&items[i]);
    home_row_clear(&row);
}

static void work(void *arg) {
    Job *j = arg;
    j->n = pz_continue(&j->sn, &j->it);
}
static void done(void *arg) {
    Job *j = arg;
    busy = false;
    bool answered = false;
    for (int i = 0; i < j->sn.n; i++) answered |= j->sn.s[i].enabled && j->sn.err[i] == PZE_OK;
    pz_url_apply();
    if (j->gen == pz_gen && answered) { /* no server answered: what was there stays */
        pz_row_clear();
        for (int i = 0; i < j->n && row.n < MAX_ROW; i++) {
            PzItem *it = &j->it[i];
            char t[256], s[256], key[16];
            pz_label(it, t, sizeof t, s, sizeof s);
            snprintf(key, sizeof key, "%d", row.n);
            items[row.n] = *it;
            HomeItem *h = home_row_add(&row, t, s, it->backdrop ? it->backdrop : it->thumb, key, it->dur > 0 ? it->pos / it->dur : 0);
            h->logo = str_dup(it->logo);
            memset(it, 0, sizeof *it); /* moved */
        }
    }
    pz_items_free(j->it, j->n);
    explicit_bzero(&j->sn, sizeof j->sn);
    free(j);
}

void pz_row_refresh(void) {
    if (busy || !pz_any_server()) return;
    busy = true;
    Job *j = xcalloc(1, sizeof *j);
    pz_snap(&j->sn);
    j->gen = pz_gen;
    job_submit_q(JQ_SLOW, work, done, j);
}
int pz_row(HomeItem **out) {
    *out = row.it;
    return pz_any_server() ? row.n : 0;
}
void pz_row_open(const HomeItem *it, int idx) {
    (void)idx;
    int i = it->key ? atoi(it->key) : -1;
    if (i >= 0 && i < row.n) pz_play_item(&items[i], true);
}

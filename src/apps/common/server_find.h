/* Find one kind of server on the home network (Seerr, Flimmertv): the addresses where its port is open are asked whether
 * they are one, and the user picks from a list. Built into each app that includes it - the apps do not need each other. */
#ifndef NOTA_SERVER_FIND_H
#define NOTA_SERVER_FIND_H
#include "tv.h"
#include "lan_scan.h"

#define FOUND_MAX 8
typedef struct { char name[96], url[64]; } FoundServer;
typedef void (*FoundFn)(void *ud, const FoundServer *f, int n); /* on the main thread */
/* is the server at base ("http://192.168.1.10:5055") one of them? name holds the usual one and may be changed */
typedef bool (*FoundCheck)(const char *base, char *name, size_t n);

typedef struct { const char *what; int port; FoundCheck check; FoundFn cb; void *ud; FoundServer f[FOUND_MAX]; int n; } FindJob;

static void find_work(void *arg) {
    FindJob *j = arg;
    LanNet nets[8];
    uint32_t open[64];
    int no = lan_scan(nets, lan_nets(nets, 8), j->port, true, open, 64); /* our own address too: it may run on this machine */
    for (int i = 0; i < no && j->n < FOUND_MAX; i++) {
        char ip[INET_ADDRSTRLEN];
        FoundServer *f = &j->f[j->n];
        inet_ntop(AF_INET, &open[i], ip, sizeof ip);
        snprintf(f->url, sizeof f->url, "http://%s:%d", ip, j->port);
        snprintf(f->name, sizeof f->name, "%s", j->what);
        if (j->check(f->url, f->name, sizeof f->name)) j->n++; /* otherwise something else uses the port */
    }
    SDL_Log("%s: discovery - %d open, %d server(s)", j->what, no, j->n);
}
static void find_done(void *arg) {
    FindJob *j = arg;
    j->cb(j->ud, j->f, j->n);
    free(j);
}
static void server_find(const char *what, int port, FoundCheck check, FoundFn cb, void *ud) {
    FindJob *j = xcalloc(1, sizeof *j);
    *j = (FindJob){.what = what, .port = port, .check = check, .cb = cb, .ud = ud};
    job_submit_q(JQ_SLOW, find_work, find_done, j);
}

/* the list to pick from; pick gets n for the last line, "Enter address manually" */
static void server_menu(const char *title, const FoundServer *f, int n, ChoiceDone pick, void *ud) {
    const char *items[FOUND_MAX + 1];
    char lbl[FOUND_MAX][200];
    for (int i = 0; i < n; i++) {
        snprintf(lbl[i], sizeof lbl[i], "%s   ·   %s", f[i].name, f[i].url + 7);
        items[i] = lbl[i];
    }
    items[n] = T("Enter address manually");
    choice_open(title, items, n + 1, 0, pick, ud);
}
#endif

/* Peezy: accounts and servers. Saved as JSON in the app's data folder (0600) - tokens never go into notatv.conf.
 * Signing out of one account removes it and its servers; forget() (sign out of everything / uninstall) wipes it all. */
#include "pz.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>

extern const NotaApp nota_app;

PzAccount pz_acc[PZ_MAX_ACC];
int pz_nacc;
PzServer pz_srv[PZ_MAX_SRV];
int pz_nsrv;
int pz_gen, pz_lib_gen, pz_removed, pz_forgets;
int pz_serial(void) { static int n; return ++n; }
char pz_hidden[PZ_MAX_LIBKEYS][160];
int pz_nhidden;
char pz_order[PZ_MAX_LIBKEYS][160];
int pz_norder;

static char *store_path(void) { return str_printf("%s/peezy.json", app_data(&nota_app)); }

const char *pz_kind_name(PzKind k) { return k == PZ_PLEX ? "Plex" : k == PZ_EMBY ? "Emby" : "Jellyfin"; }

static void put_str(cJSON *o, const char *k, const char *v) { cJSON_AddStringToObject(o, k, v ? v : ""); }
static void get_str(const cJSON *o, const char *k, char *out, size_t n) {
    const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(o, k));
    snprintf(out, n, "%s", v ? v : "");
}

void pz_load(void) {
    pz_nacc = pz_nsrv = 0;
    char *p = store_path();
    char *txt = file_read_all(p, 1 << 20);
    free(p);
    cJSON *j = txt ? cJSON_Parse(txt) : NULL;
    if (txt) { explicit_bzero(txt, strlen(txt)); free(txt); }
    const cJSON *o;
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(j, "accounts")) {
        if (pz_nacc >= PZ_MAX_ACC) break;
        PzAccount *a = &pz_acc[pz_nacc++];
        memset(a, 0, sizeof *a);
        get_str(o, "token", a->token, sizeof a->token);
        get_str(o, "name", a->name, sizeof a->name);
        get_str(o, "id", a->id, sizeof a->id);
    }
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(j, "servers")) {
        if (pz_nsrv >= PZ_MAX_SRV) break;
        PzServer *s = &pz_srv[pz_nsrv++];
        memset(s, 0, sizeof *s);
        s->kind = (PzKind)(int)json_num(o, "kind");
        get_str(o, "id", s->id, sizeof s->id);
        get_str(o, "name", s->name, sizeof s->name);
        get_str(o, "url", s->url, sizeof s->url);
        get_str(o, "token", s->token, sizeof s->token);
        get_str(o, "user", s->user, sizeof s->user);
        get_str(o, "uname", s->uname, sizeof s->uname);
        const cJSON *a;
        cJSON_ArrayForEach(a, cJSON_GetObjectItem(o, "alt"))
            if (cJSON_GetStringValue(a) && s->nalt < 4) snprintf(s->alt[s->nalt++], sizeof s->alt[0], "%s", cJSON_GetStringValue(a));
        s->account = cJSON_GetObjectItem(o, "account") ? (int)json_num(o, "account") : -1;
        s->enabled = !cJSON_IsFalse(cJSON_GetObjectItem(o, "enabled"));
        s->owned = cJSON_IsTrue(cJSON_GetObjectItem(o, "owned"));
        if (s->account >= pz_nacc) s->account = -1;
    }
    pz_nhidden = pz_norder = 0;
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(j, "hidden"))
        if (cJSON_GetStringValue(o) && pz_nhidden < PZ_MAX_LIBKEYS) snprintf(pz_hidden[pz_nhidden++], 160, "%s", cJSON_GetStringValue(o));
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(j, "order"))
        if (cJSON_GetStringValue(o) && pz_norder < PZ_MAX_LIBKEYS) snprintf(pz_order[pz_norder++], 160, "%s", cJSON_GetStringValue(o));
    if (j) {
        char *dump = cJSON_PrintUnformatted(j);
        if (dump) { explicit_bzero(dump, strlen(dump)); free(dump); }
        cJSON_Delete(j);
    }
    pz_gen++;
}

static void store(void) {
    cJSON *j = cJSON_CreateObject();
    cJSON *acc = cJSON_AddArrayToObject(j, "accounts"), *srv = cJSON_AddArrayToObject(j, "servers");
    for (int i = 0; i < pz_nacc; i++) {
        cJSON *o = cJSON_CreateObject();
        put_str(o, "token", pz_acc[i].token);
        put_str(o, "name", pz_acc[i].name);
        put_str(o, "id", pz_acc[i].id);
        cJSON_AddItemToArray(acc, o);
    }
    for (int i = 0; i < pz_nsrv; i++) {
        const PzServer *s = &pz_srv[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "kind", s->kind);
        put_str(o, "id", s->id);
        put_str(o, "name", s->name);
        put_str(o, "url", s->url);
        put_str(o, "token", s->token);
        put_str(o, "user", s->user);
        put_str(o, "uname", s->uname);
        cJSON *alt = cJSON_AddArrayToObject(o, "alt");
        for (int k = 0; k < s->nalt; k++) cJSON_AddItemToArray(alt, cJSON_CreateString(s->alt[k]));
        cJSON_AddNumberToObject(o, "account", s->account);
        cJSON_AddBoolToObject(o, "enabled", s->enabled);
        cJSON_AddBoolToObject(o, "owned", s->owned);
        cJSON_AddItemToArray(srv, o);
    }
    cJSON *hid = cJSON_AddArrayToObject(j, "hidden"), *ord = cJSON_AddArrayToObject(j, "order");
    for (int i = 0; i < pz_nhidden; i++) cJSON_AddItemToArray(hid, cJSON_CreateString(pz_hidden[i]));
    for (int i = 0; i < pz_norder; i++) cJSON_AddItemToArray(ord, cJSON_CreateString(pz_order[i]));
    char *txt = cJSON_PrintUnformatted(j);
    cJSON_Delete(j);
    if (!txt) return;
    char *p = store_path(), *tmp = str_printf("%s.tmp", p);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    bool ok = false;
    if (fd >= 0) {
        size_t n = strlen(txt), w = 0;
        while (w < n) {
            ssize_t r = write(fd, txt + w, n - w);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) break;
            w += (size_t)r;
        }
        ok = w == n && fsync(fd) == 0;
        ok = close(fd) == 0 && ok;
    }
    if (ok) rename(tmp, p);
    else unlink(tmp);
    explicit_bzero(txt, strlen(txt));
    free(txt);
    free(p);
    free(tmp);
}
void pz_save(void) {
    store();
    pz_gen++;
}

int pz_server_put(const PzServer *s) {
    int i;
    for (i = 0; i < pz_nsrv; i++)
        if (pz_srv[i].kind == s->kind && !strcmp(pz_srv[i].id, s->id) &&
            (s->kind == PZ_PLEX || !strcmp(pz_srv[i].user, s->user))) break;
    bool existed = i < pz_nsrv, was_on = existed && pz_srv[i].enabled;
    if (!existed) {
        if (pz_nsrv >= PZ_MAX_SRV) return -1;
        pz_nsrv++;
    }
    pz_srv[i] = *s;
    if (existed) pz_srv[i].enabled = was_on; /* the user's choice stays when the server is found again */
    return i;
}

/* drop the keys of a server's libraries (hidden, order) */
static void drop_keys(char (*keys)[160], int *n, const char *srv_id) {
    size_t l = strlen(srv_id);
    for (int k = *n - 1; k >= 0; k--)
        if (!strncmp(keys[k], srv_id, l) && keys[k][l] == '|') {
            memmove(keys[k], keys[k + 1], 160 * (size_t)(*n - k - 1));
            (*n)--;
            explicit_bzero(keys[*n], 160);
        }
}

void pz_server_remove(int i) {
    pz_pick_clear(); /* the choices are kept by server index */
    if (i < 0 || i >= pz_nsrv) return;
    pz_row_clear(); /* the home row and "Continue" too */
    pz_play_forget();
    pz_removed++;
    bool other = false; /* the same server signed in twice (Jellyfin/Emby users): keep its keys */
    for (int k = 0; k < pz_nsrv; k++) other |= k != i && !strcmp(pz_srv[k].id, pz_srv[i].id);
    if (!other) { drop_keys(pz_hidden, &pz_nhidden, pz_srv[i].id); drop_keys(pz_order, &pz_norder, pz_srv[i].id); }
    explicit_bzero(&pz_srv[i], sizeof pz_srv[i]);
    memmove(&pz_srv[i], &pz_srv[i + 1], sizeof pz_srv[0] * (size_t)(pz_nsrv - i - 1));
    pz_nsrv--;
    explicit_bzero(&pz_srv[pz_nsrv], sizeof pz_srv[0]);
}

void pz_account_remove(int a) {
    pz_pick_clear(); /* the choices are kept by server index */
    if (a < 0 || a >= pz_nacc) return;
    for (int i = pz_nsrv - 1; i >= 0; i--) if (pz_srv[i].account == a) pz_server_remove(i);
    for (int i = 0; i < pz_nsrv; i++) if (pz_srv[i].account > a) pz_srv[i].account--;
    explicit_bzero(&pz_acc[a], sizeof pz_acc[a]);
    memmove(&pz_acc[a], &pz_acc[a + 1], sizeof pz_acc[0] * (size_t)(pz_nacc - a - 1));
    pz_nacc--;
    explicit_bzero(&pz_acc[pz_nacc], sizeof pz_acc[0]);
}

bool pz_any_server(void) {
    for (int i = 0; i < pz_nsrv; i++) if (pz_srv[i].enabled && pz_srv[i].url[0]) return true;
    return false;
}

/* the servers are told in the background (Jellyfin/Emby sessions end) from a copy that is wiped afterwards */
typedef struct { PzServer s[PZ_MAX_SRV]; int n; } Bye;
static void bye_work(void *arg) {
    Bye *b = arg;
    for (int i = 0; i < b->n; i++) if (b->s[i].kind != PZ_PLEX) pz_jf_logout(&b->s[i]);
}
static void bye_done(void *arg) {
    explicit_bzero(arg, sizeof(Bye));
    free(arg);
}
void pz_tell_logout(const PzServer *s, int n) {
    Bye *b = xcalloc(1, sizeof *b);
    for (int i = 0; i < n && b->n < PZ_MAX_SRV; i++) b->s[b->n++] = s[i];
    job_submit(bye_work, bye_done, b);
}

/* sign out of everything, then all is wiped */
void pz_forget(void) {
    pz_forgets++;
    pz_removed++;
    pz_pick_clear();
    pz_play_forget();
    pz_sub_cleanup();
    pz_tell_logout(pz_srv, pz_nsrv);
    explicit_bzero(pz_acc, sizeof pz_acc);
    explicit_bzero(pz_srv, sizeof pz_srv);
    explicit_bzero(pz_hidden, sizeof pz_hidden);
    explicit_bzero(pz_order, sizeof pz_order);
    pz_nacc = pz_nsrv = pz_nhidden = pz_norder = 0;
    char *p = store_path();
    wipe_file(p);
    free(p);
    cfg_unset("pz_client");
    pz_gen++;
}

/* this box's id towards the servers (random, made once) */
const char *pz_client_id(void) {
    const char *d = cfg_get("pz_client", "");
    if (*d) return d;
    unsigned r[2] = {0, 0};
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(r, sizeof r, 1, f) != 1) { r[0] = (unsigned)time(NULL); r[1] = (unsigned)SDL_GetTicks(); }
    if (f) fclose(f);
    char id[40];
    snprintf(id, sizeof id, "peezy-%08x%08x", r[0], r[1]);
    cfg_set("pz_client", id);
    return cfg_get("pz_client", "");
}

/* the box's name (as AirPlay and DLNA use it), safe in a header */
const char *pz_device_name(char *buf, size_t n) {
    snprintf(buf, n, "%s", cfg_get("device_name", "NotaTV"));
    for (char *c = buf; *c; c++) if ((unsigned char)*c < 32 || *c == '"') *c = ' ';
    if (!buf[0]) snprintf(buf, n, "NotaTV");
    return buf;
}

/* ---------- items ---------- */
void pz_item_free(PzItem *it) {
    if (!it) return;
    free(it->id); free(it->title); free(it->show); free(it->show_id); free(it->season_id);
    free(it->summary); free(it->rating); free(it->guid); free(it->part);
    /* image addresses may include a login */
    char *imgs[] = {it->poster, it->thumb, it->backdrop, it->logo};
    for (int i = 0; i < 4; i++) if (imgs[i]) { explicit_bzero(imgs[i], strlen(imgs[i])); free(imgs[i]); }
    memset(it, 0, sizeof *it);
}

PzItem pz_item_copy(const PzItem *s) {
    PzItem d = *s;
    d.id = str_dup(s->id); d.title = str_dup(s->title); d.show = str_dup(s->show); d.show_id = str_dup(s->show_id);
    d.season_id = str_dup(s->season_id); d.summary = str_dup(s->summary); d.rating = str_dup(s->rating);
    d.poster = str_dup(s->poster); d.thumb = str_dup(s->thumb); d.backdrop = str_dup(s->backdrop); d.logo = str_dup(s->logo);
    d.guid = str_dup(s->guid); d.part = str_dup(s->part);
    return d;
}

void pz_items_free(PzItem *it, int n) {
    for (int i = 0; i < n; i++) pz_item_free(&it[i]);
    free(it);
}

void pz_row_free(PzRow *r) {
    pz_items_free(r->it, r->n);
    r->it = NULL;
    r->n = 0;
}

bool pz_is_video(const PzItem *it) { return it->type == PT_MOVIE || it->type == PT_EPISODE || it->type == PT_OTHER; }

void pz_label(const PzItem *it, char *t, size_t tn, char *s, size_t sn) {
    if (it->type == PT_EPISODE) {
        snprintf(t, tn, "%s", it->show ? it->show : (it->title ? it->title : ""));
        if (it->season > 0) snprintf(s, sn, T("S%d E%d · %s"), it->season, it->episode, it->title ? it->title : "");
        else snprintf(s, sn, "%s", it->title ? it->title : "");
    } else if (it->type == PT_SEASON) {
        snprintf(t, tn, "%s", it->show ? it->show : "");
        snprintf(s, sn, "%s", it->title ? it->title : "");
    } else {
        snprintf(t, tn, "%s", it->title ? it->title : "");
        if (it->year > 0) snprintf(s, sn, "%d", it->year);
        else s[0] = 0;
    }
}

/* ---------- libraries: hidden from the side menu, and their order (Plezy's "Manage libraries") ---------- */
void pz_lib_key(const PzLib *l, char *k, size_t n) {
    snprintf(k, n, "%s|%s", l->srv >= 0 && l->srv < pz_nsrv ? pz_srv[l->srv].id : "", l->id);
}
static int key_at(char (*keys)[160], int n, const char *k) {
    for (int i = 0; i < n; i++) if (!strcmp(keys[i], k)) return i;
    return -1;
}
bool pz_lib_hidden(const PzLib *l) {
    char k[160];
    pz_lib_key(l, k, sizeof k);
    return key_at(pz_hidden, pz_nhidden, k) >= 0;
}
void pz_lib_set_hidden(const PzLib *l, bool hide) {
    char k[160];
    pz_lib_key(l, k, sizeof k);
    int at = key_at(pz_hidden, pz_nhidden, k);
    if (hide && at < 0 && pz_nhidden < PZ_MAX_LIBKEYS) snprintf(pz_hidden[pz_nhidden++], 160, "%s", k);
    else if (!hide && at >= 0) {
        memmove(pz_hidden[at], pz_hidden[at + 1], 160 * (size_t)(pz_nhidden - at - 1));
        pz_nhidden--;
    }
    store();
    pz_lib_gen++;
}
/* the saved order first; libraries never ordered keep the servers' order after them */
static int order_of(const PzLib *l) {
    char k[160];
    pz_lib_key(l, k, sizeof k);
    int at = key_at(pz_order, pz_norder, k);
    return at < 0 ? PZ_MAX_LIBKEYS : at;
}
void pz_lib_sort(PzLib *libs, int n) {
    for (int i = 1; i < n; i++) { /* stable insertion sort: few libraries */
        PzLib t = libs[i];
        int o = order_of(&t), k = i - 1;
        while (k >= 0 && order_of(&libs[k]) > o) { libs[k + 1] = libs[k]; k--; }
        libs[k + 1] = t;
    }
}
void pz_lib_save_order(const PzLib *libs, int n) {
    explicit_bzero(pz_order, sizeof pz_order);
    pz_norder = 0;
    for (int i = 0; i < n && pz_norder < PZ_MAX_LIBKEYS; i++) pz_lib_key(&libs[i], pz_order[pz_norder++], 160);
    store();
    pz_lib_gen++;
}

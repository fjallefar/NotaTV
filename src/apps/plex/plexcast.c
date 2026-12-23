/* NotaTV app package "plex" - Plex cast: the box as a player in the Plex app and app.plex.tv.
 * No port is opened: the box long-polls the Plex Media Server, which relays commands aimed at this player.
 * The phone finds the box because it registers itself at plex.tv as a client+player proxied by its server.
 * The playback itself happens in plex.c (plex_cast_play); this file is the protocol and the background threads. */
#define _GNU_SOURCE
#include "plex.h"
#include <ctype.h>
#include <curl/curl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#ifndef PLEX_TV_URL
#define PLEX_TV_URL "https://plex.tv"
#endif

#define MAX_CAST_SRV 16
#define POLL_TIMEOUT_S 600L
#define RETRY_MS 5000
#define RETRY_MAX_MS 60000
#define MIN_POLL_MS 250
#ifndef COMMAND_TIMEOUT_S
#define COMMAND_TIMEOUT_S 12
#endif
#define RESPOND_TIMEOUT_S 10
#define TIMELINE_MS 1000
#define MAX_COMMANDS 16
#define MAX_ANSWER 65536
#define CMD_SLOTS 32
#define ONCE_N 256

#define CAPS "timeline,playback,navigation,playqueues"
#define CONTROLLABLE "playPause,stop,stepBack,stepForward,seekTo,skipNext,skipPrevious,volume"

/* ---------- shared state ---------- */
typedef struct {
    bool used, taken, done, ok;
    int serial, gen;
    char path[96], command_id[32];
    char key[320], container[320], server_id[128], address[128], protocol[16], type[32];
    int port;
    double offset;
    bool has_offset, has_volume;
    int volume;
    char reason[160];
} Cmd;

static SDL_Mutex *mu;
static SDL_Condition *cv;
static SDL_AtomicInt gen_atomic;
static bool started;

/* Config: every enabled server is polled. This covers shared servers too, not only owned ones. The first owned
   server (or the server that is playing, when it is one of the enabled servers) is named as proxiedBy at plex.tv. */
static struct {
    bool on;
    int n;
    PlexCastSrv s[MAX_CAST_SRV];
    char account[300], name[128], client[64];
} cfg;
static int gen;
static long last_cmd_id;

static struct {
    bool active, paused;
    double pos, base, dur;
    int volume;
    PlexCastNow now;
    int skip;
    unsigned change_seq;
} st = {.volume = 100};

static Cmd cmds[CMD_SLOTS];
static int next_serial = 1;
static bool have_pending;
static PlexCastMedia pend_m;
static int pend_serial;
static int fetch_serial;

static struct {
    bool on;
    char token[300], proxied[128], client[64], name[128];
    unsigned seq;
} reg_des;
static int auth_fail_seq;
static Uint64 last_sync;
static bool did_sync;
static int poll_thread(void *arg);

/* ---------- small text helpers ---------- */
static void xml_decode(const char *in, char *out, size_t n) {
    size_t o = 0;
    for (const char *p = in; *p && o + 1 < n;) {
        if (*p == '&') {
            const char *e = strchr(p, ';');
            if (e && e - p < 12) {
                size_t l = (size_t)(e - p);
                if (!strncmp(p, "&amp;", 5)) { out[o++] = '&'; p += 5; continue; }
                if (!strncmp(p, "&lt;", 4)) { out[o++] = '<'; p += 4; continue; }
                if (!strncmp(p, "&gt;", 4)) { out[o++] = '>'; p += 4; continue; }
                if (!strncmp(p, "&quot;", 6)) { out[o++] = '"'; p += 6; continue; }
                if (!strncmp(p, "&apos;", 6)) { out[o++] = '\''; p += 6; continue; }
                if (p[1] == '#') {
                    char *end = NULL;
                    long v = p[2] == 'x' || p[2] == 'X' ? strtol(p + 3, &end, 16) : strtol(p + 2, &end, 10);
                    if (end == e && v > 0 && v < 128) { out[o++] = (char)v; p = e + 1; continue; }
                }
                (void)l;
            }
        }
        out[o++] = *p++;
    }
    out[o] = 0;
}
static void pct_decode(char *s) {
    char *r = s, *w = s;
    while (*r) {
        if (*r == '%' && isxdigit((unsigned char)r[1]) && isxdigit((unsigned char)r[2])) {
            char h[3] = {r[1], r[2], 0};
            *w++ = (char)strtol(h, NULL, 16);
            r += 3;
        } else *w++ = *r++;
    }
    *w = 0;
}
/* an attribute value for XML the phone reads: control characters are left out (not legal in XML 1.0) */
static void xml_escape_attr(char *out, size_t n, const char *s) {
    size_t o = 0;
    for (; s && *s && o + 8 < n; s++) {
        unsigned char c = (unsigned char)*s;
        const char *e = NULL;
        if (c < 32 && c != '\t' && c != '\n' && c != '\r') { out[o++] = ' '; continue; }
        if (c == 127) { out[o++] = ' '; continue; }
        if (c == '&') e = "&amp;";
        else if (c == '<') e = "&lt;";
        else if (c == '>') e = "&gt;";
        else if (c == '"') e = "&quot;";
        else if (c == '\'') e = "&#39;";
        if (e) { size_t l = strlen(e); if (o + l < n) { memcpy(out + o, e, l); o += l; } continue; }
        out[o++] = (char)c;
    }
    out[o] = 0;
}
static void safe_name(char *out, size_t n, const char *s) {
    snprintf(out, n, "%s", s ? s : "NotaTV");
    for (char *c = out; *c; c++) if ((unsigned char)*c < 32 || *c == 127) *c = ' ';
    if (!out[0]) snprintf(out, n, "NotaTV");
}
static char *trim_slash(const char *uri) {
    size_t n = strlen(uri);
    while (n && uri[n - 1] == '/') n--;
    char *r = xmalloc(n + 1);
    memcpy(r, uri, n);
    r[n] = 0;
    return r;
}

/* ---------- HTTP ---------- */
typedef struct {
    char *data;
    size_t len, max;
    bool over;
} RespBuf;
static size_t write_cb(char *p, size_t s, size_t n, void *ud) {
    RespBuf *b = ud;
    size_t tot = s * n;
    if (b->len + tot > b->max) { b->over = true; return 0; }
    b->data = xrealloc(b->data, b->len + tot + 1);
    memcpy(b->data + b->len, p, tot);
    b->len += tot;
    b->data[b->len] = 0;
    return tot;
}
static int progress_cb(void *ud, curl_off_t dlt, curl_off_t dln, curl_off_t ult, curl_off_t uln) {
    (void)dlt; (void)dln; (void)ult; (void)uln;
    int gen0 = (int)(intptr_t)ud;
    return gen0 > 0 && SDL_GetAtomicInt(&gen_atomic) != gen0 ? 1 : 0;
}

typedef struct { char h[12][460]; const char *p[13]; } CHdrs;
static const char *const *cast_headers(CHdrs *H, const char *name, const char *client, const char *token, const char *provides) {
    int n = 0;
    snprintf(H->h[n++], sizeof H->h[0], "Accept: application/xml");
    snprintf(H->h[n++], sizeof H->h[0], "X-Plex-Product: NotaTV");
    snprintf(H->h[n++], sizeof H->h[0], "X-Plex-Version: %s", TV_VERSION);
    snprintf(H->h[n++], sizeof H->h[0], "X-Plex-Client-Identifier: %s", client);
    snprintf(H->h[n++], sizeof H->h[0], "X-Plex-Platform: Linux");
    snprintf(H->h[n++], sizeof H->h[0], "X-Plex-Platform-Version: %s", TV_VERSION);
    snprintf(H->h[n++], sizeof H->h[0], "X-Plex-Device-Name: %s", name);
    snprintf(H->h[n++], sizeof H->h[0], "X-Plex-Provides: %s", provides);
    if (token && *token) snprintf(H->h[n++], sizeof H->h[0], "X-Plex-Token: %s", token);
    for (int i = 0; i < n; i++) H->p[i] = H->h[i];
    H->p[n] = NULL;
    return H->p;
}

static CURLcode curl_do(const char *url, const char *method, const char *const *headers, const char *body,
                        const char *ctype, long timeout_s, long conn_s, int gen0, RespBuf *out, long *status) {
    CURL *c = curl_easy_init();
    if (!c) return CURLE_FAILED_INIT;
    struct curl_slist *hl = NULL;
    for (int i = 0; headers && headers[i]; i++) hl = curl_slist_append(hl, headers[i]);
    if (ctype) {
        char *ct = str_printf("Content-Type: %s", ctype);
        hl = curl_slist_append(hl, ct);
        free(ct);
    }
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, hl);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, timeout_s);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, conn_s);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "NotaTV/" TV_VERSION);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    if (gen0 > 0) {
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progress_cb);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, (void *)(intptr_t)gen0);
    }
    if (method && !strcmp(method, "POST")) {
        curl_easy_setopt(c, CURLOPT_POST, 1L);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body ? body : "");
    } else if (method && !strcmp(method, "PUT")) {
        curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, "PUT");
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body ? body : "");
    } else if (method && strcmp(method, "GET")) {
        curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method);
    }
    CURLcode rc = curl_easy_perform(c);
    if (status) curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, status);
    curl_slist_free_all(hl);
    curl_easy_cleanup(c);
    return rc;
}

/* ---------- waiting / sleeping ---------- */
static bool sleep_gen(int gen0, double sec) {
    Uint64 until = SDL_GetTicks() + (Uint64)(sec * 1000.0);
    while (SDL_GetAtomicInt(&gen_atomic) == gen0) {
        Uint64 now = SDL_GetTicks();
        if (now >= until) return true;
        Uint64 d = until - now;
        SDL_Delay(d > 100 ? 100 : (Uint32)d);
    }
    return false;
}

/* ---------- command slots (poll threads -> main thread) ---------- */
static Cmd *slot_find(int serial) {
    for (int i = 0; i < CMD_SLOTS; i++)
        if (cmds[i].used && cmds[i].serial == serial) return &cmds[i];
    return NULL;
}
static void complete_cmd(int serial, bool ok, const char *reason) {
    if (!mu || !serial) return;
    SDL_LockMutex(mu);
    Cmd *s = slot_find(serial);
    if (s && !s->done) {
        s->done = true;
        s->ok = ok;
        snprintf(s->reason, sizeof s->reason, "%s", ok ? "" : reason ? reason : "");
        SDL_BroadcastCondition(cv);
    }
    SDL_UnlockMutex(mu);
}
static int cmd_submit(const Cmd *c) {
    SDL_LockMutex(mu);
    if (c->gen != gen) { SDL_UnlockMutex(mu); return 0; }
    int k = -1;
    for (int i = 0; i < CMD_SLOTS; i++) if (!cmds[i].used) { k = i; break; }
    if (k < 0) { SDL_UnlockMutex(mu); return 0; }
    cmds[k] = *c;
    cmds[k].used = true;
    cmds[k].taken = cmds[k].done = cmds[k].ok = false;
    cmds[k].serial = next_serial++;
    if (!cmds[k].serial) cmds[k].serial = next_serial++;
    cmds[k].reason[0] = 0;
    int serial = cmds[k].serial;
    SDL_UnlockMutex(mu);
    return serial;
}
enum { WAIT_DONE, WAIT_STALE };
static int cmd_wait(int serial, int gen0, bool *ok, char *reason, size_t rn) {
    Uint64 deadline = SDL_GetTicks() + COMMAND_TIMEOUT_S * 1000;
    SDL_LockMutex(mu);
    for (;;) {
        Cmd *s = slot_find(serial);
        if (!s || !s->used) { SDL_UnlockMutex(mu); return WAIT_STALE; }
        if (s->done) {
            *ok = s->ok;
            snprintf(reason, rn, "%s", s->reason);
            s->used = false;
            SDL_UnlockMutex(mu);
            return WAIT_DONE;
        }
        if (SDL_GetAtomicInt(&gen_atomic) != gen0) {
            s->used = false;
            SDL_UnlockMutex(mu);
            return WAIT_STALE;
        }
        if (SDL_GetTicks() >= deadline) {
            s->used = false;
            SDL_UnlockMutex(mu);
            *ok = false;
            snprintf(reason, rn, "%s", T("Command timed out"));
            return WAIT_DONE;
        }
        SDL_WaitConditionTimeout(cv, mu, 100);
    }
}
bool plexcast_req_valid(int serial) {
    if (!mu || !serial) return false;
    SDL_LockMutex(mu);
    Cmd *s = slot_find(serial);
    bool ok = s && s->used && !s->done && s->gen == gen;
    SDL_UnlockMutex(mu);
    return ok;
}
/* hold a loaded cast request until another player has been left */
bool plexcast_defer_play(const PlexCastMedia *m, int serial) {
    if (!mu || !serial || !m) return false;
    SDL_LockMutex(mu);
    Cmd *s = slot_find(serial);
    bool ok = s && s->used && !s->done && s->gen == gen;
    if (ok) {
        pend_m = *m;
        pend_serial = serial;
        have_pending = true;
        SDL_BroadcastCondition(cv);
    }
    SDL_UnlockMutex(mu);
    return ok;
}
void plexcast_play_reply(int serial, bool ok, const char *reason) {
    if (!mu) return;
    SDL_LockMutex(mu);
    if (fetch_serial == serial) fetch_serial = 0;
    SDL_UnlockMutex(mu);
    complete_cmd(serial, ok, reason);
}

/* ---------- config and preferred server registration ---------- */
struct poll_arg { PlexCastSrv sv; char name[128], client[64]; int gen; };
static void update_reg_locked(void) {
    bool on = false;
    char token[300] = "", proxied[128] = "", client[64] = "", name[128] = "";
    if (gen > 0 && cfg.on && cfg.n > 0 && cfg.account[0]) {
        int pick = -1;
        if (st.active && st.now.server_id[0])
            for (int i = 0; i < cfg.n; i++) if (!strcmp(cfg.s[i].id, st.now.server_id)) { pick = i; break; }
        if (pick < 0)
            for (int i = 0; i < cfg.n; i++) if (cfg.s[i].owned) { pick = i; break; }
        if (pick < 0) pick = 0;
        if (cfg.s[pick].id[0]) {
            on = true;
            snprintf(token, sizeof token, "%s", cfg.account);
            snprintf(proxied, sizeof proxied, "%s", cfg.s[pick].id);
            snprintf(client, sizeof client, "%s", cfg.client);
            snprintf(name, sizeof name, "%s", cfg.name);
        }
    }
    if (reg_des.on != on || strcmp(reg_des.token, token) || strcmp(reg_des.proxied, proxied) ||
        strcmp(reg_des.client, client) || strcmp(reg_des.name, name)) {
        reg_des.on = on;
        snprintf(reg_des.token, sizeof reg_des.token, "%s", token);
        snprintf(reg_des.proxied, sizeof reg_des.proxied, "%s", proxied);
        snprintf(reg_des.client, sizeof reg_des.client, "%s", client);
        snprintf(reg_des.name, sizeof reg_des.name, "%s", name);
        reg_des.seq++;
        explicit_bzero(token, sizeof token);
    }
}
static void cancel_pending(const char *reason) {
    int s = 0;
    SDL_LockMutex(mu);
    if (have_pending) { s = pend_serial; have_pending = false; }
    SDL_UnlockMutex(mu);
    if (s) complete_cmd(s, false, reason);
}
static void start_play_media(const PlexCastMedia *m, int serial);
static void sync_cfg(void) {
    PlexCastSrv nw[MAX_CAST_SRV];
    char acct[300] = "";
    int n = plex_cast_snapshot(nw, MAX_CAST_SRV, acct, sizeof acct);
    char dev[128], cid[64];
    safe_name(dev, sizeof dev, cfg_get("device_name", "NotaTV"));
    snprintf(cid, sizeof cid, "%s", plex_client_id());
    bool on = cfg_int("plexcast_enabled", 1) && app_on("plex") && acct[0] && n > 0;
    if (!on) n = 0; /* keep acct: a later sign-in with another profile must still see the change */

    int newgen = 0, old_fetch = 0;
    bool stop_play = false;
    SDL_LockMutex(mu);
    bool acct_changed = cfg.account[0] && strcmp(cfg.account, acct);
    bool same = cfg.on == on && cfg.n == n && !strcmp(cfg.account, acct) && !strcmp(cfg.name, dev) && !strcmp(cfg.client, cid);
    for (int i = 0; same && i < n; i++)
        same = cfg.s[i].owned == nw[i].owned && !strcmp(cfg.s[i].id, nw[i].id) &&
               !strcmp(cfg.s[i].uri, nw[i].uri) && !strcmp(cfg.s[i].token, nw[i].token) && !strcmp(cfg.s[i].name, nw[i].name);
    if (!same) {
        gen++;
        if (gen <= 0) gen = 1;
        newgen = gen;
        SDL_SetAtomicInt(&gen_atomic, gen);
        cfg.on = on;
        cfg.n = n;
        snprintf(cfg.account, sizeof cfg.account, "%s", acct);
        snprintf(cfg.name, sizeof cfg.name, "%s", dev);
        snprintf(cfg.client, sizeof cfg.client, "%s", cid);
        memset(cfg.s, 0, sizeof cfg.s);
        for (int i = 0; i < n; i++) cfg.s[i] = nw[i];
        have_pending = false;
        old_fetch = fetch_serial;
        fetch_serial = 0;
        if (acct_changed) {
            stop_play = st.active;
            memset(&st, 0, sizeof st);
            st.volume = 100;
        } else st.skip = 0;
        last_cmd_id = 0;
        update_reg_locked();
        SDL_BroadcastCondition(cv);
        SDL_UnlockMutex(mu);
    } else SDL_UnlockMutex(mu);
    explicit_bzero(acct, sizeof acct);
    if (old_fetch) complete_cmd(old_fetch, false, T("Replaced"));
    if (stop_play) player_cmd((const char *[]){"quit", NULL});
    if (newgen && on && n > 0) {
        for (int i = 0; i < n; i++) {
            struct poll_arg *a = xcalloc(1, sizeof *a);
            a->sv = nw[i];
            snprintf(a->name, sizeof a->name, "%s", dev);
            snprintf(a->client, sizeof a->client, "%s", cid);
            a->gen = newgen;
            SDL_Thread *t = SDL_CreateThread(poll_thread, "plexcast-poll", a);
            if (t) SDL_DetachThread(t);
            else free(a);
        }
    }
    explicit_bzero(nw, sizeof nw);
}

/* ---------- XML: timeline and response ---------- */
typedef struct {
    bool active, paused, music;
    double time_s, dur_s;
    int volume;
    PlexCastNow now;
    long command_id;
} TimelineSnap;
static char *timeline_xml(const TimelineSnap *s) {
    char key[700], ck[900], sid[300], addr[300];
    xml_escape_attr(key, sizeof key, s->now.key);
    xml_escape_attr(ck, sizeof ck, s->now.container);
    xml_escape_attr(sid, sizeof sid, s->now.server_id);
    xml_escape_attr(addr, sizeof addr, s->now.address);
    char video[4500] = "", music[4500] = "";
    if (s->active) {
        long long tms = (long long)(s->time_s * 1000.0), dms = (long long)(s->dur_s * 1000.0);
        if (tms < 0) tms = 0;
        if (dms < 0) dms = 0;
        const char *typ = s->now.music ? "music" : "video";
        char *dst = s->now.music ? music : video;
        snprintf(dst, sizeof music,
                 "<Timeline type=\"%s\" itemType=\"%s\" state=\"%s\" time=\"%lld\" duration=\"%lld\" seekRange=\"0-%lld\" "
                 "key=\"%s\" ratingKey=\"%s\" containerKey=\"%s\" playQueueID=\"%s\" playQueueItemID=\"%s\" playQueueVersion=\"1\" "
                 "machineIdentifier=\"%s\" address=\"%s\" port=\"%d\" protocol=\"%s\" providerIdentifier=\"com.plexapp.plugins.library\" "
                 "volume=\"%d\" mediaIndex=\"0\" partIndex=\"0\" partCount=\"1\" controllable=\"" CONTROLLABLE "\"/>",
                 typ, typ, s->paused ? "paused" : "playing", tms, dms, dms,
                 key, s->now.rating_key, ck, s->now.pq_id, s->now.pq_item,
                 sid, addr, s->now.port, s->now.protocol, s->volume);
    }
    char out[11000];
    snprintf(out, sizeof out,
             "<?xml version=\"1.0\" encoding=\"UTF-8\"?><MediaContainer commandID=\"%ld\" location=\"%s\">"
             "%s%s<Timeline type=\"photo\" state=\"stopped\"/></MediaContainer>",
             s->command_id, s->active ? (s->now.music ? "fullScreenMusic" : "fullScreenVideo") : "navigation",
             video[0] ? video : "<Timeline type=\"video\" state=\"stopped\"/>",
             music[0] ? music : "<Timeline type=\"music\" state=\"stopped\"/>");
    return str_dup(out);
}
static char *response_xml(bool ok, const char *reason) {
    char esc[512];
    if (!ok) {
        char cut[128];
        snprintf(cut, sizeof cut, "%.120s", reason && *reason ? reason : "Failed");
        xml_escape_attr(esc, sizeof esc, cut);
    } else snprintf(esc, sizeof esc, "OK");
    return str_printf("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<Response code=\"%d\" status=\"%s\" />", ok ? 200 : 500, esc);
}
static bool post_xml(const PlexCastSrv *sv, const char *name, const char *client, int gen0,
                     const char *path, const char *ctype, const char *body, long timeout_s, long *status) {
    char *base = trim_slash(sv->uri);
    char *url = str_printf("%s%s", base, path);
    free(base);
    CHdrs H;
    const char *const *hdr = cast_headers(&H, name, client, sv->token, "player");
    RespBuf rb = {.max = MAX_ANSWER};
    CURLcode rc = curl_do(url, "POST", hdr, body, ctype, timeout_s, 4L, gen0, &rb, status);
    free(rb.data);
    free(url);
    return rc == CURLE_OK;
}
static void send_response(const PlexCastSrv *sv, const char *name, const char *client, int gen0,
                          const char *command_id, bool ok, const char *reason) {
    char *id = url_encode(command_id);
    char *path = str_printf("/player/proxy/response?commandID=%s", id);
    char *body = response_xml(ok, reason);
    long status = 0;
    bool sent = post_xml(sv, name, client, gen0, path, "text/xml", body, RESPOND_TIMEOUT_S, &status);
    if (!sent || status < 200 || status >= 300)
        SDL_Log("plexcast: response for command %s was not accepted (%ld)", command_id, status);
    free(body);
    free(path);
    free(id);
}
static void mark_change(void) {
    SDL_LockMutex(mu);
    if (gen > 0) { st.change_seq++; SDL_BroadcastCondition(cv); }
    SDL_UnlockMutex(mu);
}

/* ---------- command parsing ---------- */
static const char *parse_cmd_attrs(const char *p, Cmd *c) {
    memset(c, 0, sizeof *c);
    c->port = 32400;
    snprintf(c->protocol, sizeof c->protocol, "http");
    p += 8; /* after "<Command" */
    while (*p && *p != '>') {
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (!*p || *p == '>' || *p == '/') break;
        char name[64];
        int nl = 0;
        while (*p && *p != '=' && *p != ' ' && *p != '>' && *p != '/' && *p != '\t' && *p != '\r' && *p != '\n') {
            if (nl < (int)sizeof name - 1) name[nl++] = *p;
            p++;
        }
        name[nl] = 0;
        while (*p == ' ' || *p == '\t') p++;
        if (*p != '=') { while (*p && *p != ' ' && *p != '>') p++; continue; }
        p++;
        while (*p == ' ' || *p == '\t') p++;
        char q = *p;
        if (q != '"' && q != '\'') { while (*p && *p != ' ' && *p != '>') p++; continue; }
        p++;
        char val[1024], dec[1024];
        int vl = 0;
        while (*p && *p != q) { if (vl < (int)sizeof val - 1) val[vl++] = *p; p++; }
        if (*p == q) p++;
        val[vl] = 0;
        xml_decode(val, dec, sizeof dec);
        if (strchr(dec, '%')) pct_decode(dec);
        const char *nm = name;
        if (!strncasecmp(nm, "query", 5) && nm[5]) nm += 5;
        if (!strcasecmp(nm, "path")) snprintf(c->path, sizeof c->path, "%s", dec);
        else if (!strcasecmp(nm, "commandID")) snprintf(c->command_id, sizeof c->command_id, "%s", dec);
        else if (!strcasecmp(nm, "key")) snprintf(c->key, sizeof c->key, "%s", dec);
        else if (!strcasecmp(nm, "containerKey")) snprintf(c->container, sizeof c->container, "%s", dec);
        else if (!strcasecmp(nm, "machineIdentifier")) snprintf(c->server_id, sizeof c->server_id, "%s", dec);
        else if (!strcasecmp(nm, "address")) snprintf(c->address, sizeof c->address, "%s", dec);
        else if (!strcasecmp(nm, "protocol")) snprintf(c->protocol, sizeof c->protocol, "%s", dec);
        else if (!strcasecmp(nm, "type")) snprintf(c->type, sizeof c->type, "%s", dec);
        else if (!strcasecmp(nm, "port")) { int v = atoi(dec); if (v > 0 && v < 65536) c->port = v; }
        else if (!strcasecmp(nm, "offset")) { c->offset = strtod(dec, NULL) / 1000.0; c->has_offset = true; }
        else if (!strcasecmp(nm, "volume")) { c->volume = atoi(dec); c->has_volume = true; }
        /* token / X-Plex-Token: the controller's token is deliberately not kept: plex.c uses the box's own
           server token, which belongs to the Plex Home profile signed in on the box */
    }
    while (*p && *p != '>') p++;
    if (*p == '>') p++;
    return p;
}

typedef struct { char path[ONCE_N][257]; int n, next; } Once;
static bool once_add(Once *o, const char *path) {
    char k[257];
    snprintf(k, sizeof k, "%.256s", path ? path : "");
    for (int i = 0; i < o->n; i++) if (!strcmp(o->path[i], k)) return false;
    if (o->n < ONCE_N) snprintf(o->path[o->n++], sizeof o->path[0], "%s", k);
    else {
        snprintf(o->path[o->next], sizeof o->path[0], "%s", k);
        o->next = (o->next + 1) % ONCE_N;
    }
    return true;
}

/* ---------- poll thread ---------- */
static int poll_thread(void *arg) {
    struct poll_arg *pa = arg;
    PlexCastSrv sv = pa->sv;
    char name[128], client[64];
    int gen0 = pa->gen;
    snprintf(name, sizeof name, "%s", pa->name);
    snprintf(client, sizeof client, "%s", pa->client);
    free(pa);
    Once *once = xcalloc(1, sizeof *once);
    long local_cmd = 0;
    double backoff = RETRY_MS / 1000.0;
    bool err_logged = false, over_logged = false;
    while (SDL_GetAtomicInt(&gen_atomic) == gen0) {
        Uint64 t0 = SDL_GetTicks();
        char *base = trim_slash(sv.uri);
        char *url = str_printf("%s/player/proxy/poll?deviceClass=stb&protocolVersion=2&protocolCapabilities=" CAPS "&commandID=%ld", base, local_cmd);
        free(base);
        CHdrs H;
        const char *const *hdr = cast_headers(&H, name, client, sv.token, "player");
        RespBuf rb = {.max = MAX_ANSWER};
        long status = 0;
        CURLcode rc = curl_do(url, "GET", hdr, NULL, NULL, POLL_TIMEOUT_S, 8L, gen0, &rb, &status);
        free(url);
        if (SDL_GetAtomicInt(&gen_atomic) != gen0) { free(rb.data); break; }
        if (rc == CURLE_ABORTED_BY_CALLBACK) { free(rb.data); continue; }
        if (rc == CURLE_OPERATION_TIMEDOUT) { free(rb.data); continue; } /* server held the poll too long: ask again */
        if (rc != CURLE_OK) {
            if (!err_logged) {
                SDL_Log("plexcast: %s: poll failed: %s", name, curl_easy_strerror(rc));
                err_logged = true;
            }
            free(rb.data);
            if (!sleep_gen(gen0, backoff)) break;
            backoff = backoff * 2 > RETRY_MAX_MS / 1000.0 ? RETRY_MAX_MS / 1000.0 : backoff * 2;
            continue;
        }
        if (status == 401 || status == 403) {
            SDL_Log("plexcast: %s: the server rejected the sign-in; stopping", name);
            SDL_LockMutex(mu);
            if (gen == gen0) auth_fail_seq++;
            SDL_UnlockMutex(mu);
            free(rb.data);
            break;
        }
        if (status != 200) {
            if (!err_logged) {
                SDL_Log("plexcast: %s: poll answered %ld", name, status);
                err_logged = true;
            }
            free(rb.data);
            if (!sleep_gen(gen0, backoff)) break;
            backoff = backoff * 2 > RETRY_MAX_MS / 1000.0 ? RETRY_MAX_MS / 1000.0 : backoff * 2;
            continue;
        }
        backoff = RETRY_MS / 1000.0;
        err_logged = false;
        if (rb.over) {
            if (!over_logged) { SDL_Log("plexcast: %s: poll answer too large; ignored", name); over_logged = true; }
            free(rb.data);
            if (!sleep_gen(gen0, MIN_POLL_MS / 1000.0)) break;
            continue;
        }
        over_logged = false;
        const char *body = rb.data ? rb.data : "";
        const char *q = body;
        int ncmd = 0;
        while (q && ncmd < MAX_COMMANDS && SDL_GetAtomicInt(&gen_atomic) == gen0) {
            const char *c0 = strstr(q, "<Command");
            if (!c0) break;
            if (c0[8] && !strchr(" \t\r\n/>", c0[8])) { q = c0 + 8; continue; }
            Cmd cmd;
            q = parse_cmd_attrs(c0, &cmd);
            if (!cmd.path[0]) continue;
            bool hasid = cmd.command_id[0] != 0;
            if (hasid) {
                long id = atol(cmd.command_id);
                if (id > local_cmd) local_cmd = id;
                SDL_LockMutex(mu);
                if (gen == gen0 && id > last_cmd_id) last_cmd_id = id;
                SDL_UnlockMutex(mu);
            } else if (!once_add(once, cmd.path)) continue;
            cmd.gen = gen0;
            ncmd++;
            if (SDL_GetAtomicInt(&gen_atomic) != gen0) break;
            int serial = cmd_submit(&cmd);
            if (!serial) {
                if (SDL_GetAtomicInt(&gen_atomic) != gen0) break;
                if (hasid) send_response(&sv, name, client, gen0, cmd.command_id, false, T("Not supported"));
                mark_change();
                continue;
            }
            bool ok = false;
            char reason[160] = "";
            int wr = cmd_wait(serial, gen0, &ok, reason, sizeof reason);
            if (wr == WAIT_STALE || SDL_GetAtomicInt(&gen_atomic) != gen0) break;
            if (hasid) send_response(&sv, name, client, gen0, cmd.command_id, ok, reason);
            mark_change();
        }
        free(rb.data);
        if (SDL_GetAtomicInt(&gen_atomic) != gen0) break;
        Uint64 took = SDL_GetTicks() - t0;
        if (took < MIN_POLL_MS) {
            if (!sleep_gen(gen0, (double)(MIN_POLL_MS - took) / 1000.0)) break;
        }
    }
    explicit_bzero(sv.token, sizeof sv.token);
    free(once);
    return 0;
}

/* ---------- timeline thread ---------- */
static unsigned long body_hash(const char *s) {
    unsigned long h = 5381;
    for (; s && *s; s++) h = h * 33 + (unsigned char)*s;
    return h;
}
static int timeline_thread(void *arg) {
    (void)arg;
    int last_gen = -1;
    unsigned last_seq = 0;
    unsigned long last_hash = 0;
    Uint64 last_t = 0;
    bool have_last = false, refused_logged = false;
    for (;;) {
        SDL_Delay(100);
        if (!mu) continue;
        TimelineSnap snap;
        PlexCastSrv srvs[MAX_CAST_SRV];
        int n = 0, g = 0;
        char name[128] = "", client[64] = "";
        SDL_LockMutex(mu);
        g = gen;
        n = cfg.n;
        if (n > 0) {
            memcpy(srvs, cfg.s, sizeof(PlexCastSrv) * (size_t)n);
            snprintf(name, sizeof name, "%s", cfg.name);
            snprintf(client, sizeof client, "%s", cfg.client);
        }
        bool active = st.active, paused = st.paused;
        double pos = st.pos, base = st.base, dur = st.dur;
        int vol = st.volume;
        PlexCastNow now = st.now;
        long cid = last_cmd_id;
        unsigned seq = st.change_seq;
        SDL_UnlockMutex(mu);
        if (g <= 0) { n = 0; }
        if (n == 0) {
            for (int i = 0; i < MAX_CAST_SRV; i++) explicit_bzero(srvs[i].token, sizeof srvs[i].token);
            last_gen = g;
            have_last = false;
            continue;
        }
        if (g != last_gen) {
            last_gen = g;
            last_seq = (unsigned)-1;
            last_hash = 0;
            have_last = false;
            last_t = 0;
            refused_logged = false;
        }
        double now_t = SDL_GetTicks() / 1000.0;
        bool changed = seq != last_seq;
        bool timer = active && !paused && (last_t == 0 || now_t - (last_t / 1000.0) >= TIMELINE_MS / 1000.0);
        if (!changed && !timer) {
            for (int i = 0; i < n; i++) explicit_bzero(srvs[i].token, sizeof srvs[i].token);
            continue;
        }
        memset(&snap, 0, sizeof snap);
        snap.active = active;
        snap.paused = paused;
        snap.music = now.music;
        snap.time_s = pos + base;
        snap.dur_s = dur;
        snap.volume = vol;
        snap.now = now;
        snap.command_id = cid;
        char *body = timeline_xml(&snap);
        unsigned long h = body_hash(body);
        if (!changed && have_last && h == last_hash) {
            last_t = SDL_GetTicks();
            free(body);
            for (int i = 0; i < n; i++) explicit_bzero(srvs[i].token, sizeof srvs[i].token);
            continue;
        }
        long status = 0;
        bool any_ok = false, any_tried = false;
        for (int i = 0; i < n; i++) {
            if (SDL_GetAtomicInt(&gen_atomic) != g) break;
            if (!srvs[i].uri[0] || !srvs[i].token[0]) continue;
            any_tried = true;
            char *path = str_printf("/player/proxy/timeline?commandID=%ld", cid);
            bool ok = post_xml(&srvs[i], name, client, g, path, "application/xml", body, RESPOND_TIMEOUT_S, &status);
            free(path);
            if (ok && status >= 200 && status < 300) any_ok = true;
            else if (!refused_logged) {
                SDL_Log("plexcast: %s: status report was not accepted (%ld)", srvs[i].name, status);
                refused_logged = true;
            }
            if (ok && status >= 200 && status < 300) refused_logged = false;
        }
        (void)any_ok; (void)any_tried;
        free(body);
        if (SDL_GetAtomicInt(&gen_atomic) == g) {
            last_seq = seq;
            last_hash = h;
            have_last = true;
            last_t = SDL_GetTicks();
        }
        for (int i = 0; i < MAX_CAST_SRV; i++) explicit_bzero(srvs[i].token, sizeof srvs[i].token);
    }
    return 0;
}

/* ---------- device registration at plex.tv ---------- */
static int reg_put(const char *name, const char *client, const char *proxied, const char *token, bool as_player, long *status) {
    char *base = trim_slash(PLEX_TV_URL);
    char *ec = url_encode(client), *ep = url_encode(proxied);
    char *url = str_printf("%s/devices/%s?proxiedBy=%s", base, ec, ep);
    free(base); free(ec); free(ep);
    CHdrs H;
    const char *const *hdr = cast_headers(&H, name && *name ? name : "NotaTV", client, token, as_player ? "client,player" : "client");
    RespBuf rb = {.max = 8192};
    CURLcode rc = curl_do(url, "PUT", hdr, NULL, NULL, 10L, 6L, 0, &rb, status);
    free(rb.data);
    free(url);
    return rc == CURLE_OK;
}
static int register_thread(void *arg) {
    (void)arg;
    bool last_on = false;
    char last_token[300] = "", last_proxied[128] = "", last_client[64] = "", last_name[128] = "";
    unsigned seen_seq = 0;
    double retry_at = 0, backoff = RETRY_MS / 1000.0;
    bool pending = false;
    for (;;) {
        SDL_Delay(100);
        if (!mu) continue;
        SDL_LockMutex(mu);
        bool on = reg_des.on;
        char token[300], proxied[128], client[64], name[128];
        unsigned seq = reg_des.seq;
        snprintf(token, sizeof token, "%s", reg_des.token);
        snprintf(proxied, sizeof proxied, "%s", reg_des.proxied);
        snprintf(client, sizeof client, "%s", reg_des.client);
        snprintf(name, sizeof name, "%s", reg_des.name[0] ? reg_des.name : cfg.name);
        SDL_UnlockMutex(mu);
        if (seq != seen_seq) {
            seen_seq = seq;
            pending = true;
            retry_at = 0;
            backoff = RETRY_MS / 1000.0;
        }
        if (!pending) {
            explicit_bzero(token, sizeof token);
            continue;
        }
        double now_t = SDL_GetTicks() / 1000.0;
        if (now_t < retry_at) { explicit_bzero(token, sizeof token); continue; }
        bool need_retry = false, auth_stop = false;
        long status = 0;
        if (last_on && (!on || strcmp(last_token, token))) {
            bool ok = reg_put(last_name, last_client, last_proxied, last_token, false, &status);
            if (ok && status >= 200 && status < 300) {
                last_on = false;
                last_token[0] = last_proxied[0] = last_client[0] = last_name[0] = 0;
            } else if (ok && (status == 401 || status == 403 || status == 404)) {
                last_on = false; /* old sign-in is gone: no point retrying */
                last_token[0] = last_proxied[0] = last_client[0] = last_name[0] = 0;
            } else {
                if (ok) SDL_Log("plexcast: could not unregister the player (%ld)", status);
                need_retry = true; /* keep the old registration so it can be tried again */
            }
        }
        if (!need_retry && on) {
            if (!last_on || strcmp(last_proxied, proxied) || strcmp(last_client, client) || strcmp(last_token, token) ||
                strcmp(last_name, name)) {
                bool ok = reg_put(name, client, proxied, token, true, &status);
                if (ok && status >= 200 && status < 300) {
                    last_on = true;
                    snprintf(last_token, sizeof last_token, "%s", token);
                    snprintf(last_proxied, sizeof last_proxied, "%s", proxied);
                    snprintf(last_client, sizeof last_client, "%s", client);
                    snprintf(last_name, sizeof last_name, "%s", name);
                    backoff = RETRY_MS / 1000.0;
                } else if (status == 401 || status == 403) {
                    SDL_Log("plexcast: plex.tv rejected the player registration (%ld)", status);
                    auth_stop = true; /* keep any earlier registration: sign-out must still clear it */
                } else {
                    if (ok) SDL_Log("plexcast: plex.tv refused the player registration (%ld)", status);
                    need_retry = true;
                }
            }
        }
        if (!need_retry && !on && !last_on) pending = false;
        else if (need_retry) {
            retry_at = SDL_GetTicks() / 1000.0 + backoff;
            backoff = backoff * 2 > RETRY_MAX_MS / 1000.0 ? RETRY_MAX_MS / 1000.0 : backoff * 2;
        } else if (auth_stop) pending = false;
        else pending = false;
        explicit_bzero(token, sizeof token);
    }
    return 0;
}

/* ---------- main thread: commands ---------- */
static bool nav_action(const char *path, Action *a) {
    static const struct { const char *p; Action a; } n[] = {
        {"/player/navigation/moveUp", A_UP}, {"/player/navigation/moveDown", A_DOWN},
        {"/player/navigation/moveLeft", A_LEFT}, {"/player/navigation/moveRight", A_RIGHT},
        {"/player/navigation/select", A_OK}, {"/player/navigation/back", A_BACK},
        {"/player/navigation/home", A_HOME}, {"/player/navigation/contextMenu", A_MENU},
        {"/player/navigation/toggleOSD", A_INFO}, {"/player/navigation/pageUp", A_CHUP},
        {"/player/navigation/pageDown", A_CHDOWN},
    };
    for (size_t i = 0; i < sizeof n / sizeof n[0]; i++)
        if (!strcmp(path, n[i].p)) { *a = n[i].a; return true; }
    return false;
}
static void start_play_media(const PlexCastMedia *m, int serial) {
    if (!plexcast_req_valid(serial)) return;
    cancel_pending(T("Replaced"));
    int old = 0;
    SDL_LockMutex(mu);
    old = fetch_serial;
    fetch_serial = serial;
    SDL_UnlockMutex(mu);
    if (old && old != serial) complete_cmd(old, false, T("Replaced"));
    plex_cast_play(m, serial);
}
static void handle_play_media(const Cmd *c, int serial, bool playing) {
    if (!c->key[0] && !c->container[0]) { complete_cmd(serial, false, T("Not supported")); return; }
    PlexCastMedia m;
    memset(&m, 0, sizeof m);
    snprintf(m.key, sizeof m.key, "%s", c->key);
    snprintf(m.server_id, sizeof m.server_id, "%s", c->server_id);
    snprintf(m.container, sizeof m.container, "%s", c->container);
    snprintf(m.address, sizeof m.address, "%s", c->address);
    snprintf(m.protocol, sizeof m.protocol, "%s", c->protocol[0] ? c->protocol : "http");
    m.port = c->port > 0 ? c->port : 32400;
    m.offset = c->has_offset && c->offset > 0 ? c->offset : 0;
    if (playing) {
        cancel_pending(T("Replaced"));
        SDL_LockMutex(mu);
        pend_m = m;
        pend_serial = serial;
        have_pending = true;
        SDL_UnlockMutex(mu);
        player_cmd((const char *[]){"quit", NULL});
    } else start_play_media(&m, serial);
}
static void process_cmds(bool playing) {
    for (;;) {
        Cmd c;
        int serial = 0;
        SDL_LockMutex(mu);
        for (int i = 0; i < CMD_SLOTS; i++) {
            if (!cmds[i].used || cmds[i].taken || cmds[i].done || cmds[i].gen != gen) continue;
            c = cmds[i];
            cmds[i].taken = true;
            serial = cmds[i].serial;
            break;
        }
        SDL_UnlockMutex(mu);
        if (!serial) break;
        if (!strcmp(c.path, "/player/playback/playMedia")) { handle_play_media(&c, serial, playing); continue; }
        Action a;
        if (nav_action(c.path, &a)) {
            input_push(a, 0, false);
            complete_cmd(serial, true, NULL);
            continue;
        }
        const char *base = "/player/playback/";
        /* stop always works: it also cancels a title that is still loading */
        if (!strncmp(c.path, base, strlen(base)) && !strcmp(c.path + strlen(base), "stop")) {
            cancel_pending(T("Stopped"));
            SDL_LockMutex(mu);
            int old = fetch_serial;
            fetch_serial = 0;
            SDL_UnlockMutex(mu);
            if (old) complete_cmd(old, false, T("Stopped"));
            player_cmd((const char *[]){"quit", NULL});
            complete_cmd(serial, true, NULL);
            continue;
        }
        bool active = false;
        SDL_LockMutex(mu);
        active = st.active;
        SDL_UnlockMutex(mu);
        if (!playing && !active) { complete_cmd(serial, false, T("Nothing is playing")); continue; }
        if (!strncmp(c.path, base, strlen(base))) {
            const char *p = c.path + strlen(base);
            if (!strcmp(p, "play")) {
                player_cmd((const char *[]){"set", "pause", "no", NULL});
                SDL_LockMutex(mu);
                st.paused = false; st.change_seq++; SDL_BroadcastCondition(cv);
                SDL_UnlockMutex(mu);
                complete_cmd(serial, true, NULL);
            } else if (!strcmp(p, "pause")) {
                player_cmd((const char *[]){"set", "pause", "yes", NULL});
                SDL_LockMutex(mu);
                st.paused = true; st.change_seq++; SDL_BroadcastCondition(cv);
                SDL_UnlockMutex(mu);
                complete_cmd(serial, true, NULL);
            } else if (!strcmp(p, "playPause")) {
                player_cmd((const char *[]){"cycle", "pause", NULL});
                SDL_LockMutex(mu);
                st.paused = !st.paused; st.change_seq++; SDL_BroadcastCondition(cv);
                SDL_UnlockMutex(mu);
                complete_cmd(serial, true, NULL);
            } else if (!strcmp(p, "seekTo")) {
                if (!c.has_offset) { complete_cmd(serial, false, T("Not supported")); continue; }
                SDL_LockMutex(mu);
                double target = c.offset - st.base;
                if (target < 0) target = 0;
                st.pos = target;
                st.change_seq++;
                SDL_BroadcastCondition(cv);
                SDL_UnlockMutex(mu);
                char val[32];
                snprintf(val, sizeof val, "%.1f", target);
                player_cmd((const char *[]){"seek", val, "absolute", NULL});
                complete_cmd(serial, true, NULL);
            } else if (!strcmp(p, "stepForward")) {
                player_cmd((const char *[]){"seek", "30", "relative", NULL});
                complete_cmd(serial, true, NULL);
            } else if (!strcmp(p, "stepBack")) {
                player_cmd((const char *[]){"seek", "-15", "relative", NULL});
                complete_cmd(serial, true, NULL);
            } else if (!strcmp(p, "skipNext") || !strcmp(p, "skipPrevious")) {
                SDL_LockMutex(mu);
                st.skip = !strcmp(p, "skipNext") ? 1 : -1;
                SDL_UnlockMutex(mu);
                complete_cmd(serial, true, NULL);
                player_cmd((const char *[]){"quit", NULL});
            } else if (!strcmp(p, "setParameters")) {
                if (!c.has_volume) { complete_cmd(serial, false, T("Not supported")); continue; }
                int v = c.volume;
                if (v < 0) v = 0;
                if (v > 100) v = 100;
                char val[32];
                snprintf(val, sizeof val, "%d", v);
                player_cmd((const char *[]){"set", "volume", val, NULL});
                SDL_LockMutex(mu);
                st.volume = v;
                st.change_seq++;
                SDL_UnlockMutex(mu);
                complete_cmd(serial, true, NULL);
            } else complete_cmd(serial, false, T("Not supported"));
        } else complete_cmd(serial, false, T("Not supported"));
    }
}

/* ---------- main thread API ---------- */
static void init_once(void) {
    if (started) return;
    mu = SDL_CreateMutex();
    cv = SDL_CreateCondition();
    SDL_SetAtomicInt(&gen_atomic, 0);
    curl_global_init(CURL_GLOBAL_DEFAULT);
    started = true;
    SDL_Thread *t;
    if ((t = SDL_CreateThread(timeline_thread, "plexcast-timeline", NULL))) SDL_DetachThread(t);
    if ((t = SDL_CreateThread(register_thread, "plexcast-register", NULL))) SDL_DetachThread(t);
    if (cast_set_waiting) cast_set_waiting("plex", plexcast_waiting);
}

void plexcast_tick(void) {
    init_once();
    Uint64 now = SDL_GetTicks();
    if (!did_sync || now - last_sync >= 500) { did_sync = true; last_sync = now; sync_cfg(); }
    PlexCastMedia m;
    int serial = 0;
    SDL_LockMutex(mu);
    if (have_pending) { m = pend_m; serial = pend_serial; have_pending = false; }
    int af = auth_fail_seq;
    SDL_UnlockMutex(mu);
    static int seen_auth;
    if (af != seen_auth) {
        seen_auth = af;
        app_toast("%s", T("Plex: sign in again"));
    }
    if (serial) start_play_media(&m, serial);
    process_cmds(false);
}

void plexcast_apply(void) {
    if (!started || !mu) return;
    did_sync = true;
    last_sync = SDL_GetTicks();
    sync_cfg();
}
void plexcast_forget(void) {
    if (!mu) return;
    SDL_LockMutex(mu);
    gen++;
    if (gen <= 0) gen = 1;
    SDL_SetAtomicInt(&gen_atomic, gen);
    cfg.on = false;
    cfg.n = 0;
    memset(cfg.account, 0, sizeof cfg.account);
    memset(cfg.s, 0, sizeof cfg.s);
    memset(&st, 0, sizeof st);
    st.volume = 100;
    memset(cmds, 0, sizeof cmds);
    have_pending = false;
    fetch_serial = 0;
    pend_serial = 0;
    last_cmd_id = 0;
    update_reg_locked();
    SDL_BroadcastCondition(cv);
    SDL_UnlockMutex(mu);
}
bool plexcast_waiting(void) {
    if (!mu || !started) return false;
    bool wait = false;
    SDL_LockMutex(mu);
    if (!st.active) {
        if (have_pending) wait = true;
        for (int i = 0; !wait && i < CMD_SLOTS; i++)
            if (cmds[i].used && !cmds[i].taken && !cmds[i].done && cmds[i].gen == gen &&
                !strcmp(cmds[i].path, "/player/playback/playMedia")) wait = true;
    }
    SDL_UnlockMutex(mu);
    return wait;
}
void plexcast_playing(const PlexCastNow *now, double base) {
    if (!mu) return;
    int old = 0;
    SDL_LockMutex(mu);
    st.now = *now;
    st.active = true;
    st.paused = false;
    st.pos = 0;
    st.base = base;
    st.dur = now->duration;
    st.skip = 0;
    st.change_seq++;
    if (fetch_serial) { old = fetch_serial; fetch_serial = 0; }
    update_reg_locked();
    SDL_BroadcastCondition(cv);
    SDL_UnlockMutex(mu);
    if (old) complete_cmd(old, false, T("Replaced")); /* local playback wins over a cast that was still loading */
}
void plexcast_stopped(void) {
    if (!mu) return;
    SDL_LockMutex(mu);
    st.active = false;
    st.paused = false;
    st.change_seq++;
    update_reg_locked();
    SDL_BroadcastCondition(cv);
    SDL_UnlockMutex(mu);
}
void plexcast_play_tick(void) {
    if (!started || !mu) return;
    process_cmds(true);
    double pos, dur;
    bool paused;
    if (player_state(&pos, &dur, &paused)) {
        SDL_LockMutex(mu);
        bool ch = paused != st.paused;
        st.pos = pos;
        if (st.dur <= 0) { st.dur = dur + st.base; ch = true; }
        st.paused = paused;
        if (ch) { st.change_seq++; SDL_BroadcastCondition(cv); }
        SDL_UnlockMutex(mu);
    }
}
int plexcast_take_skip(void) {
    if (!mu) return 0;
    SDL_LockMutex(mu);
    int s = st.skip;
    st.skip = 0;
    SDL_UnlockMutex(mu);
    return s;
}
bool plexcast_play_pending(void) {
    if (!mu) return false;
    SDL_LockMutex(mu);
    bool p = have_pending;
    SDL_UnlockMutex(mu);
    return p;
}

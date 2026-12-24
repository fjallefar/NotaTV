/* NotaTV app package "drtv" - DRTV: DR's live channels, the front page, categories, A-Z, kids and search.
 * Played with mpv: DR sends plain HLS (the "encrypted" streams are HLS AES-128, which ffmpeg opens itself), so no
 * DRM module is needed. API: api.drtv-platform.dr.dk, the API DR's web player uses since December 2026. Live TV, the
 * lists and search need no account; DR only plays programmes for a (free) DR account: e-mail and password at
 * login.dr.dk, the same login as dr.dk. It also gives DR's own "Continue watching" and "My list".
 * Without an account a programme is still looked up in DR's previous API (production.dr-massive.com), which plays what
 * is left there with an anonymous token; it no longer gets new programmes. Built as app.so (see src/apps/README.md). */
#include "tv.h"
#include "vendor/cJSON.h"
#include "json_util.h"
#include <curl/curl.h>
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef DR_CLIENT_ID
#define DR_CLIENT_ID "" /* see app.mk */
#endif
#define DR_API "https://api.drtv-platform.dr.dk/api"
#define DR_OLD_API "https://production.dr-massive.com/api"
#define DR_Q "&lang=da&device=web_browser"
#define DR_PAGE_Q "&item_detail_expand=all&list_page_size=24&max_list_prefetch=3" DR_Q
#define DR_LOGIN "https://login.dr.dk"
#define DR_CALLBACK "https://www.dr.dk/drtv/callback"
#define DR_UA "Mozilla/5.0 (X11; Linux aarch64) NotaTV/" TV_VERSION
#define DR_RED RGB(214, 22, 52)
#define LIVE_M3U "/tmp/notatv-drtv.m3u"
#define tlog(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))

#define MAX_ROWS 48
#define TILE_W 384
#define TILE_H 216
#define BIG_W 560
#define BIG_H 315
#define GAP 28
#define DETAIL_TOP 610

static bool can_login(void) { return DR_CLIENT_ID[0] != 0; }
static const char *dr_user(void) { return cfg_get("drtv_user", ""); }
static bool signed_in(void) { return *dr_user() != 0; }

/* ---------- small helpers ---------- */
static const char *jv(cJSON *o, const char *k) {
    cJSON *v = cJSON_GetObjectItem(o, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}
static char *jid(cJSON *o, const char *k) { /* ids come as strings or numbers */
    cJSON *v = cJSON_GetObjectItem(o, k);
    if (cJSON_IsString(v) && v->valuestring[0]) return str_dup(v->valuestring);
    if (cJSON_IsNumber(v)) return str_printf("%.0f", v->valuedouble);
    return NULL;
}
static time_t iso_time(const char *s) {
    struct tm tm = {0};
    if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) < 5)
        return 0;
    tm.tm_year -= 1900;
    tm.tm_mon--;
    return timegm(&tm);
}
static bool id_old(const char *s) { /* an id from DR's previous API: digits only */
    if (!s || !*s || strlen(s) > 20) return false;
    for (; *s; s++) if (*s < '0' || *s > '9') return false;
    return true;
}
static bool id_ok(const char *s) { /* item ids go into URLs: a GUID, or digits (previous API) */
    if (id_old(s)) return true;
    if (!s || strlen(s) != 36) return false;
    for (; *s; s++) if (!isxdigit((unsigned char)*s) && *s != '-') return false;
    return true;
}
/* the previous API's id of the same programme: most paths still end with it (".../matador_1234"); NULL if not */
static const char *path_old_id(const char *path) {
    const char *u = path ? strrchr(path, '_') : NULL;
    return u && id_old(u + 1) ? u + 1 : NULL;
}
/* DR's images have Width=..&Height=.. in the address: ask for the size it is drawn in (big images cost the Pi) */
static char *param_set(char *s, const char *key, int v) {
    char *p = strstr(s, key);
    if (!p) return s;
    char *q = p + strlen(key);
    while (*q >= '0' && *q <= '9') q++;
    char *n = str_printf("%.*s%s%d%s", (int)(p - s), s, key, v, q);
    free(s);
    return n;
}
static char *img_sized(const char *u, int w, int h) {
    if (!u || !*u) return NULL;
    char *o = str_dup(u);
    o = param_set(o, "Width=", w);
    o = param_set(o, "Height=", h);
    if (strstr(o, "/ResizeImage/") && !strstr(o, "Format=")) { /* PNG unless asked: 15 times bigger */
        char *n = str_printf("%s&Format=%%27jpg%%27", o);
        free(o);
        o = n;
    }
    return o;
}
static char *app_file(const char *name) { return str_printf("%s/apps/drtv/%s", data_dir(), name); }
static void ensure_dir(void) {
    char *b = str_printf("%s/apps", data_dir());
    mkdir(b, 0700);
    free(b);
    b = str_printf("%s/apps/drtv", data_dir());
    mkdir(b, 0700);
    free(b);
}

/* ---------- SHA-256 + base64url (PKCE for DR's login) ---------- */
static const uint32_t K256[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01,
    0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc,
    0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147,
    0x06ca6351, 0x14292967, 0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08,
    0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208,
    0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
#define ROR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
static void sha256_block(uint32_t h[8], const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ROR(w[i - 15], 7) ^ ROR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = ROR(w[i - 2], 17) ^ ROR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], k = h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = k + (ROR(e, 6) ^ ROR(e, 11) ^ ROR(e, 25)) + ((e & f) ^ (~e & g)) + K256[i] + w[i];
        uint32_t t2 = (ROR(a, 2) ^ ROR(a, 13) ^ ROR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        k = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += k;
}
static void sha256(const void *data, size_t n, uint8_t out[32]) {
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    const uint8_t *p = data;
    size_t left = n;
    for (; left >= 64; p += 64, left -= 64) sha256_block(h, p);
    uint8_t blk[128] = {0};
    memcpy(blk, p, left);
    blk[left] = 0x80;
    size_t tot = left + 9 > 64 ? 128 : 64;
    uint64_t bits = (uint64_t)n * 8;
    for (int i = 0; i < 8; i++) blk[tot - 1 - i] = (uint8_t)(bits >> (8 * i));
    sha256_block(h, blk);
    if (tot == 128) sha256_block(h, blk + 64);
    for (int i = 0; i < 8; i++) { out[i * 4] = h[i] >> 24; out[i * 4 + 1] = h[i] >> 16; out[i * 4 + 2] = h[i] >> 8; out[i * 4 + 3] = h[i]; }
}
static void b64url(const uint8_t *in, size_t n, char *out) {
    static const char tb[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16 | (i + 1 < n ? (uint32_t)in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = tb[(v >> 18) & 63];
        out[o++] = tb[(v >> 12) & 63];
        if (i + 1 < n) out[o++] = tb[(v >> 6) & 63];
        if (i + 2 < n) out[o++] = tb[v & 63];
    }
    out[o] = 0;
}
static void rand_bytes(uint8_t *b, size_t n) {
    size_t got = 0;
    while (got < n) {
        ssize_t r = getrandom(b + got, n - got, 0);
        if (r < 0) { if (errno == EINTR) continue; break; }
        got += (size_t)r;
    }
    for (; got < n; got++) b[got] = (uint8_t)rand(); /* never happens on Linux */
}

/* ---------- tokens ----------
 * DR's API wants two tokens: "UserAccount" (playback) and "UserProfile" (lists), made from the DR login (refresh token
 * in <data>/apps/drtv/login). They last about 12 hours and live in memory only. Without a login there are none; the
 * previous API then gives an anonymous one (tok_anon). fetch_mu serialises the network work in worker threads; tok_mu
 * only protects the tok_* strings and times, and is never held across network or file I/O. */
static SDL_Mutex *tok_mu;
static SDL_Mutex *fetch_mu; /* worker threads only: the UI thread must never wait for a token fetch */
static SDL_Mutex *login_mu; /* the login file and login_lost against sign-out on the UI thread */
static char tok_account[4096], tok_profile[4096], tok_anon[4096];
static time_t tok_exp, tok_anon_exp;
static SDL_AtomicInt login_lost; /* a worker found the saved login rejected by DR */
static SDL_AtomicInt signout_a;  /* increased on sign-out: a login that finishes afterwards is not saved */
static char dev_id[40];

static void login_lock(void) { if (login_mu) SDL_LockMutex(login_mu); }
static void login_unlock(void) { if (login_mu) SDL_UnlockMutex(login_mu); }
static void signout_bump(void) { /* the sign-out and the login wipe are one step for token workers */
    login_lock();
    SDL_AddAtomicInt(&signout_a, 1);
    char *p = app_file("login");
    wipe_file(p);
    free(p);
    login_unlock();
}
static void login_lost_set(int sg) {
    login_lock();
    if (SDL_GetAtomicInt(&signout_a) == sg) SDL_SetAtomicInt(&login_lost, 1);
    login_unlock();
}

static bool tokens_parse(cJSON *arr, int sg) {
    if (!cJSON_IsArray(arr)) return false;
    char acc[4096] = "", prof[4096] = "";
    time_t exp = 0;
    cJSON *t;
    cJSON_ArrayForEach(t, arr) {
        const char *ty = jv(t, "TokenType"), *val = jv(t, "Token");
        if (!ty || !val) continue;
        if (!strcmp(ty, "UserAccount")) snprintf(acc, sizeof acc, "%s", val);
        else if (!strcmp(ty, "UserProfile")) snprintf(prof, sizeof prof, "%s", val);
        time_t e = iso_time(jv(t, "Expires"));
        if (e && (!exp || e < exp)) exp = e;
    }
    if (!acc[0]) return false;
    SDL_LockMutex(tok_mu);
    if (SDL_GetAtomicInt(&signout_a) != sg) { /* signed out while the request was in flight */
        SDL_UnlockMutex(tok_mu);
        return false;
    }
    snprintf(tok_account, sizeof tok_account, "%s", acc);
    snprintf(tok_profile, sizeof tok_profile, "%s", prof[0] ? prof : acc);
    tok_exp = exp ? exp : time(NULL) + 3600;
    SDL_UnlockMutex(tok_mu);
    return true;
}

/* previous API, no account. Worker threads only (makes network calls). */
static bool anon_token(char *out, size_t n) {
    int sg = SDL_GetAtomicInt(&signout_a);
    SDL_LockMutex(fetch_mu);
    SDL_LockMutex(tok_mu);
    out[0] = 0;
    if (tok_anon[0] && time(NULL) <= tok_anon_exp - 600) snprintf(out, n, "%s", tok_anon);
    SDL_UnlockMutex(tok_mu);
    if (out[0]) { SDL_UnlockMutex(fetch_mu); return true; }
    char dev[40];
    login_lock();
    snprintf(dev, sizeof dev, "%s", dev_id);
    login_unlock();
    char *body = str_printf("{\"deviceId\":\"%s\",\"scopes\":[\"Catalog\"],\"optout\":false}", dev);
    static const char *const h[] = {"Content-Type: application/json", "Accept: application/json", NULL};
    HttpBuf b;
    memset(&b, 0, sizeof b);
    if (http_request("POST", DR_OLD_API "/authorization/anonymous-sso?device=web_browser&ff=idp,ldp,rpt&lang=da&supportFallbackToken=true",
                     h, body, &b, 15) && b.status == 200 && b.data) {
        cJSON *j = cJSON_Parse(b.data), *t;
        cJSON_ArrayForEach(t, j) {
            const char *ty = jv(t, "type"), *val = jv(t, "value");
            if (!ty || !val || strcmp(ty, "UserAccount")) continue;
            time_t e = iso_time(jv(t, "expirationDate"));
            SDL_LockMutex(tok_mu);
            if (SDL_GetAtomicInt(&signout_a) == sg) { /* a sign-out makes a new device */
                snprintf(tok_anon, sizeof tok_anon, "%s", val);
                tok_anon_exp = e ? e : time(NULL) + 3600;
                snprintf(out, n, "%s", val);
            }
            SDL_UnlockMutex(tok_mu);
            break;
        }
        cJSON_Delete(j);
    }
    if (!out[0]) tlog("drtv: anonymous token failed (%ld)", b.status);
    http_free(&b);
    free(body);
    SDL_UnlockMutex(fetch_mu);
    return out[0] != 0;
}

/* DR's login tokens (OIDC) -> the API's tokens */
static bool tokens_exchange(cJSON *oidc, int sg) {
    const char *at = jv(oidc, "access_token"), *it = jv(oidc, "id_token");
    if (!at || !it) return false;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "accessToken", at);
    cJSON_AddStringToObject(o, "identityToken", it);
    cJSON *sc = cJSON_AddArrayToObject(o, "scopes");
    cJSON_AddItemToArray(sc, cJSON_CreateString("Catalog"));
    cJSON_AddStringToObject(o, "device", "web_browser");
    cJSON_AddBoolToObject(o, "optout", false);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    static const char *const h[] = {"Content-Type: application/json", "Accept: application/json", NULL};
    HttpBuf b;
    memset(&b, 0, sizeof b);
    bool ok = false;
    if (http_request("POST", DR_API "/authorization/exchange", h, body, &b, 15) && b.status == 200 && b.data) {
        cJSON *j = cJSON_Parse(b.data);
        ok = tokens_parse(j, sg);
        cJSON_Delete(j);
    }
    if (!ok) tlog("drtv: token exchange failed (%ld)", b.status);
    http_free(&b);
    free(body);
    return ok;
}

static cJSON *oidc_token(const char *form, long *status) {
    static const char *const h[] = {"Content-Type: application/x-www-form-urlencoded", "Accept: application/json", NULL};
    HttpBuf b;
    memset(&b, 0, sizeof b);
    cJSON *j = NULL;
    if (http_request("POST", DR_LOGIN "/oidc/token", h, form, &b, 15)) {
        *status = b.status;
        if (b.status == 200 && b.data) j = cJSON_Parse(b.data);
    }
    http_free(&b);
    return j;
}

static char *login_read(void) {
    char *p = app_file("login");
    login_lock();
    char *s = file_read_all(p, 16384);
    login_unlock();
    free(p);
    if (s) str_trim(s);
    if (s && !*s) { free(s); s = NULL; }
    return s;
}
/* false when a sign-out happened before it could be written */
static bool login_write(const char *rt, int sg) {
    bool ok = false;
    login_lock();
    if (SDL_GetAtomicInt(&signout_a) == sg) {
        ensure_dir();
        char *p = app_file("login"), *tmp = str_printf("%s.tmp", p);
        FILE *f = fopen(tmp, "w");
        if (f) {
            fchmod(fileno(f), 0600);
            fprintf(f, "%s\n", rt);
            if (fclose(f) == 0 && rename(tmp, p) == 0) ok = true;
            else unlink(tmp);
        }
        free(tmp);
        free(p);
    }
    login_unlock();
    return ok;
}
static void login_wipe(void) {
    char *p = app_file("login");
    login_lock();
    wipe_file(p);
    login_unlock();
    free(p);
}

/* 1 = signed in again, 0 = no connection (try later), -1 = DR no longer accepts the login */
static int tokens_login_refresh(int sg) {
    char *rt = login_read();
    if (!rt) return -1;
    if (SDL_GetAtomicInt(&signout_a) != sg) { free(rt); return 0; }
    char *enc = url_encode(rt), *form = str_printf("client_id=%s&refresh_token=%s&grant_type=refresh_token", DR_CLIENT_ID, enc);
    long st = 0;
    cJSON *t = oidc_token(form, &st);
    free(enc);
    free(form);
    free(rt);
    if (!t) return st >= 400 && st < 500 ? -1 : 0;
    const char *nrt = jv(t, "refresh_token");
    if (nrt && *nrt) login_write(nrt, sg); /* it may be replaced on every use */
    if (SDL_GetAtomicInt(&signout_a) != sg) { cJSON_Delete(t); return 0; }
    int r = tokens_exchange(t, sg) ? 1 : 0;
    cJSON_Delete(t);
    return r;
}

/* kind 1 = UserAccount, 2 = UserProfile; false without a login. Worker threads only (may make network calls). */
static bool tokens_get(int kind, char *out, size_t n) {
    SDL_LockMutex(tok_mu);
    if (tok_account[0] && time(NULL) <= tok_exp - 600) {
        snprintf(out, n, "%s", kind == 2 ? tok_profile : tok_account);
        SDL_UnlockMutex(tok_mu);
        return out[0] != 0;
    }
    SDL_UnlockMutex(tok_mu);

    SDL_LockMutex(fetch_mu);
    /* another worker may have refreshed while we waited for fetch_mu */
    SDL_LockMutex(tok_mu);
    if (tok_account[0] && time(NULL) <= tok_exp - 600) {
        snprintf(out, n, "%s", kind == 2 ? tok_profile : tok_account);
        SDL_UnlockMutex(tok_mu);
        SDL_UnlockMutex(fetch_mu);
        return out[0] != 0;
    }
    tok_account[0] = tok_profile[0] = 0;
    tok_exp = 0;
    SDL_UnlockMutex(tok_mu);

    int sg = SDL_GetAtomicInt(&signout_a);
    char *saved = can_login() ? login_read() : NULL;
    if (SDL_GetAtomicInt(&signout_a) != sg) { free(saved); SDL_UnlockMutex(fetch_mu); return false; }
    if (saved) {
        free(saved);
        int r = tokens_login_refresh(sg);
        if (SDL_GetAtomicInt(&signout_a) != sg) { SDL_UnlockMutex(fetch_mu); return false; }
        if (r < 0) login_lost_set(sg);
    }
    if (SDL_GetAtomicInt(&signout_a) != sg) { SDL_UnlockMutex(fetch_mu); return false; }
    SDL_LockMutex(tok_mu);
    if (SDL_GetAtomicInt(&signout_a) != sg || !tok_account[0]) {
        out[0] = 0;
        SDL_UnlockMutex(tok_mu);
        SDL_UnlockMutex(fetch_mu);
        return false;
    }
    snprintf(out, n, "%s", kind == 2 ? tok_profile : tok_account);
    SDL_UnlockMutex(tok_mu);
    SDL_UnlockMutex(fetch_mu);
    return out[0] != 0;
}
static void tokens_clear(void) {
    SDL_LockMutex(tok_mu);
    tok_account[0] = tok_profile[0] = tok_anon[0] = 0;
    tok_exp = tok_anon_exp = 0;
    SDL_UnlockMutex(tok_mu);
}
/* only clear the token that was turned down: another worker may have fetched a newer one */
static void tokens_clear_used(int kind, const char *used) {
    SDL_LockMutex(tok_mu);
    const char *cur = kind == 2 ? tok_profile : tok_account;
    if (used && used[0] && !strcmp(cur, used)) {
        tok_account[0] = tok_profile[0] = 0;
        tok_exp = 0;
    }
    SDL_UnlockMutex(tok_mu);
}

/* ---------- API requests (background) ---------- */
typedef struct DReq DReq;
struct DReq {
    char *url;
    int auth; /* 0 = none, 1 = UserAccount, 2 = UserProfile */
    cJSON *json;
    long status;
    int gen, signout;
    bool own_ud; /* ud is freed here when the reply is dropped (old view, sign-out) */
    void (*done)(void *ud, cJSON *json, long status);
    void *ud;
};
static int dr_gen;     /* increased when the view changes: replies for old views are dropped */
static int dr_signout; /* increased on sign-out: replies from before are dropped */

static void dreq_work(void *arg) {
    DReq *r = arg;
    for (int attempt = 0; attempt < 2; attempt++) {
        char tok[4200] = "", hdr[4300];
        const char *h[3] = {"Accept: application/json", NULL, NULL};
        if (r->auth && tokens_get(r->auth, tok, sizeof tok)) {
            snprintf(hdr, sizeof hdr, "Authorization: Bearer %s", tok);
            h[1] = hdr;
        }
        HttpBuf b;
        memset(&b, 0, sizeof b);
        cJSON_Delete(r->json);
        r->json = NULL;
        r->status = 0;
        if (http_request("GET", r->url, h, NULL, &b, 20)) {
            r->status = b.status;
            if (b.data) r->json = cJSON_Parse(b.data);
        }
        http_free(&b);
        if (r->status != 401 || !r->auth) break;
        tokens_clear_used(r->auth, tok); /* the token was turned down: get a new one and try once more */
    }
}
static void dreq_done(void *arg) {
    DReq *r = arg;
    if (r->signout == dr_signout && r->gen == dr_gen && r->done) r->done(r->ud, r->json, r->status);
    else if (r->own_ud) free(r->ud);
    cJSON_Delete(r->json);
    free(r->url);
    free(r);
}
static void dr_get_ex(char *url, int auth, void (*done)(void *, cJSON *, long), void *ud, bool own_ud) { /* takes url */
    DReq *r = xcalloc(1, sizeof *r);
    r->own_ud = own_ud;
    r->url = url;
    r->auth = auth;
    r->done = done;
    r->ud = ud;
    r->gen = dr_gen;
    r->signout = dr_signout;
    job_submit(dreq_work, dreq_done, r);
}
static void dr_get(char *url, int auth, void (*done)(void *, cJSON *, long), void *ud) { dr_get_ex(url, auth, done, ud, false); }

/* waiting with a spinner for work in the background (playback addresses, login). The job and the waiting screen
   both hold the struct; whoever is last frees it. */
typedef struct Blk Blk;
struct Blk {
    SDL_AtomicInt fin;
    bool waiter_left, done_ran;
    void (*run)(Blk *b);
    void (*release)(Blk *b);
};
static void blk_work(void *a) { Blk *b = a; b->run(b); SDL_SetAtomicInt(&b->fin, 1); }
static void blk_done(void *a) { Blk *b = a; b->done_ran = true; if (b->waiter_left) b->release(b); }
static void blk_release(Blk *b) { b->waiter_left = true; if (b->done_ran) b->release(b); }
/* true = finished (read the result, then blk_release); false = Back was pressed (do not touch it again) */
static bool blk_wait(Blk *b, const char *msg) {
    job_submit(blk_work, blk_done, b);
    while (!SDL_GetAtomicInt(&b->fin))
        if (app_wait_frame(msg)) { blk_release(b); return false; }
    return true;
}

/* ---------- items ---------- */
enum { K_EPISODE, K_MOVIE, K_SEASON, K_SHOW, K_CHANNEL, K_LINK };
typedef struct {
    int kind;
    char *id, *path, *title, *sub, *img, *desc, *next; /* next: live - what comes after */
    int dur, num;
    double prog; /* 0..1 watched (live: how far the programme is) */
} DItem;

static void ditem_free(DItem *t) {
    free(t->id); free(t->path); free(t->title); free(t->sub); free(t->img); free(t->desc); free(t->next);
    memset(t, 0, sizeof *t);
}
static void ditem_copy(DItem *d, const DItem *s) {
    *d = *s;
    d->id = str_dup(s->id); d->path = str_dup(s->path); d->title = str_dup(s->title); d->sub = str_dup(s->sub);
    d->img = str_dup(s->img); d->desc = str_dup(s->desc); d->next = str_dup(s->next);
}

/* local resume positions: <data>/apps/drtv/progress.json {id: {pos, dur, t, title, sub, img, path}} (main thread) */
static cJSON *prog;
static void prog_load(void) {
    if (prog) return;
    char *p = app_file("progress.json"), *s = file_read_all(p, 1 << 20);
    free(p);
    prog = s ? cJSON_Parse(s) : NULL;
    free(s);
    if (!cJSON_IsObject(prog)) { cJSON_Delete(prog); prog = cJSON_CreateObject(); }
}
static void prog_save(void) {
    if (!prog) return;
    ensure_dir();
    char *p = app_file("progress.json"), *tmp = str_printf("%s.tmp", p), *s = cJSON_PrintUnformatted(prog);
    FILE *f = fopen(tmp, "w");
    if (f && s) { fputs(s, f); fclose(f); rename(tmp, p); }
    else if (f) fclose(f);
    free(s); free(tmp); free(p);
}
static cJSON *prog_entry(const char *id) {
    prog_load();
    return id ? cJSON_GetObjectItem(prog, id) : NULL;
}
static bool prog_done(const cJSON *e) { /* finished entries stay only for their watch time */
    double pos = json_num(e, "pos"), dur = json_num(e, "dur");
    return dur > 0 && pos > dur - 60;
}
static double prog_pos(const char *id) {
    cJSON *e = prog_entry(id);
    return e && !prog_done(e) ? json_num(e, "pos") : 0;
}
static double prog_frac(const char *id) {
    cJSON *e = prog_entry(id);
    if (!e || prog_done(e)) return 0;
    double d = json_num(e, "dur");
    return d > 0 ? json_num(e, "pos") / d : 0;
}
static double prog_time(const char *id) {
    cJSON *e = prog_entry(id);
    return e ? json_num(e, "t") : 0;
}
static bool prog_finished(const char *id) {
    cJSON *e = prog_entry(id);
    return e && prog_done(e);
}
static void prog_set(const DItem *t, double pos, double dur) {
    if (!t->id) return;
    prog_load();
    cJSON_DeleteItemFromObject(prog, t->id);
    bool done = dur > 0 && pos > dur - 60;
    if (pos < 30 && !done) return; /* barely started: no resume */
    cJSON *e = cJSON_AddObjectToObject(prog, t->id);
    cJSON_AddNumberToObject(e, "pos", (int)pos);
    cJSON_AddNumberToObject(e, "dur", (int)dur);
    cJSON_AddNumberToObject(e, "t", (double)time(NULL));
    if (t->title) cJSON_AddStringToObject(e, "title", t->title);
    if (t->sub) cJSON_AddStringToObject(e, "sub", t->sub);
    if (t->img) cJSON_AddStringToObject(e, "img", t->img);
    if (t->path) cJSON_AddStringToObject(e, "path", t->path);
    /* keep it small: the 40 newest */
    while (cJSON_GetArraySize(prog) > 40) {
        cJSON *old = NULL, *x;
        cJSON_ArrayForEach(x, prog) if (!old || json_num(x, "t") < json_num(old, "t")) old = x;
        cJSON_DeleteItemFromObject(prog, old->string);
    }
}

/* a position saved under the previous API's id moves to the new id */
static void prog_adopt(const char *old, const char *id, const char *path) {
    if (!id_old(old) || !id || id_old(id) || !prog_entry(old)) return;
    cJSON *e = cJSON_DetachItemFromObject(prog, old);
    if (prog_entry(id)) { cJSON_Delete(e); return; }
    if (path && !jv(e, "path")) cJSON_AddStringToObject(e, "path", path);
    cJSON_AddItemToObject(prog, id, e);
}

/* the saved positions, newest first (main thread; the array is malloc'ed, the items belong to prog) */
static int prog_sorted(cJSON ***out) {
    prog_load();
    int n = cJSON_GetArraySize(prog), k = 0;
    cJSON **e = xcalloc((size_t)n + 1, sizeof *e), *x;
    cJSON_ArrayForEach(x, prog) if (id_ok(x->string) && !prog_done(x)) e[k++] = x;
    for (int i = 1; i < k; i++)
        for (int j = i; j > 0 && json_num(e[j], "t") > json_num(e[j - 1], "t"); j--) { cJSON *t = e[j]; e[j] = e[j - 1]; e[j - 1] = t; }
    *out = e;
    return k;
}

static bool item_parse(cJSON *o, DItem *t, bool big) {
    memset(t, 0, sizeof *t);
    const char *ty = jv(o, "type");
    if (!ty) return false;
    if (!strcmp(ty, "episode")) t->kind = K_EPISODE;
    else if (!strcmp(ty, "movie") || !strcmp(ty, "program")) t->kind = K_MOVIE; /* "program": films and single programmes */
    else if (!strcmp(ty, "season")) t->kind = K_SEASON;
    else if (!strcmp(ty, "show")) t->kind = K_SHOW;
    else if (!strcmp(ty, "channel")) t->kind = K_CHANNEL;
    else if (!strcmp(ty, "link")) t->kind = K_LINK;
    else return false;
    t->id = jid(o, "id");
    t->path = json_dup(o, "path");
    t->title = json_dup(o, "title");
    t->desc = json_dup(o, "shortDescription");
    if (!t->desc) t->desc = json_dup(o, "description");
    t->dur = (int)json_num(o, "duration");
    t->num = (int)json_num(o, "episodeNumber");
    if (t->kind == K_LINK && t->path && !strncmp(t->path, "/kanal/", 7)) { /* a link to a live channel */
        t->kind = K_CHANNEL;
        free(t->id);
        t->id = str_dup(t->path + 7);
    }
    cJSON *im = cJSON_GetObjectItem(o, "images");
    const char *u = jv(im, "tile");
    if (!u || !*u) u = jv(im, "wallpaper");
    t->img = img_sized(u, big ? 960 : 640, big ? 540 : 360);
    cJSON *cf = cJSON_GetObjectItem(o, "customFields");
    const char *chan = jv(cf, "BrandingChannelShort"), *extra = jv(cf, "ExtraDetails");
    char sub[200] = "";
    if (t->kind == K_EPISODE || t->kind == K_MOVIE) {
        if (chan && *chan && t->dur > 0) snprintf(sub, sizeof sub, T("%s · %d min"), chan, (t->dur + 59) / 60);
        else if (t->dur > 0) snprintf(sub, sizeof sub, T("%d min"), (t->dur + 59) / 60);
        else if (chan) snprintf(sub, sizeof sub, "%s", chan);
    } else if (t->kind == K_SEASON || t->kind == K_SHOW) {
        if (extra && *extra) snprintf(sub, sizeof sub, "%s", extra);
        else if (chan) snprintf(sub, sizeof sub, "%s", chan);
    } else if (t->kind == K_CHANNEL) {
        snprintf(sub, sizeof sub, "%s", T("Live"));
    }
    t->sub = sub[0] ? str_dup(sub) : NULL;
    if (t->kind == K_EPISODE || t->kind == K_MOVIE) {
        prog_adopt(path_old_id(t->path), t->id, t->path);
        t->prog = prog_frac(t->id);
    }
    if ((t->kind == K_EPISODE || t->kind == K_MOVIE) && !id_ok(t->id)) { ditem_free(t); return false; }
    if (!t->path && t->kind != K_CHANNEL && t->kind != K_EPISODE && t->kind != K_MOVIE) { ditem_free(t); return false; }
    return true;
}

/* ---------- rows ---------- */
typedef struct {
    char *id, *title; /* id/title/type identify the row when the list changes under the cursor */
    char *next;       /* where the (rest of the) items are, "/lists/<id>?...": fetched when the row or its end comes near */
    unsigned uid;     /* rows move and go while a list is on its way: the answer finds its row by this */
    double retry_at;
    DItem *it;
    int n, cap, off;
    bool big, loading, episodes;
} Row;

/* where the cursor was: row and item by identity, plus the index as fallback */
typedef struct {
    int row, col;
    char row_id[32], row_title[200];
    int row_type;
    char item_id[32], item_title[200];
    int item_kind;
} Focus;

enum { V_HOME, V_LIVE, V_BROWSE, V_DETAIL, V_SEARCH, V_MYLIST };
typedef struct {
    int view;
    char path[512], heading[200];
    Focus focus;
} BackStep;

typedef struct {
    int view;
    char heading[200], path[512], msg[240];
    bool loading;
    Row rows[MAX_ROWS];
    int nrows, row, col;
    Focus restore; /* pending until the user presses a key, so late rows can still find the old row */
    bool restoring;
    float scroll;
    /* detail page */
    bool d_focus; /* focus on the buttons */
    int d_btn, d_nbtn;
    char *d_title, *d_desc, *d_meta, *d_img;
    DItem d_play;  /* what Play starts */
    bool d_has_play;
    SideMenu side;
    int side_map[16];
    BackStep back[10];
    int nback;
    /* live */
    double live_loaded;
} Dr;

static Dr *live;
static void home_clear(void);
static void build_side(Dr *v);
static void load_view(Dr *v);

static void row_free(Row *r) {
    for (int i = 0; i < r->n; i++) ditem_free(&r->it[i]);
    free(r->it);
    free(r->id);
    free(r->title);
    free(r->next);
    memset(r, 0, sizeof *r);
}
static void detail_clear(Dr *v) {
    free(v->d_title); free(v->d_desc); free(v->d_meta); free(v->d_img);
    v->d_title = v->d_desc = v->d_meta = v->d_img = NULL;
    ditem_free(&v->d_play);
    v->d_has_play = false;
    v->d_focus = false;
    v->d_btn = v->d_nbtn = 0;
}
static void rows_clear(Dr *v) {
    for (int i = 0; i < v->nrows; i++) row_free(&v->rows[i]);
    v->nrows = 0;
    v->row = v->col = 0;
    v->scroll = 0;
    detail_clear(v);
}
static Row *row_add(Dr *v, const char *title) {
    if (v->nrows >= MAX_ROWS) return NULL;
    Row *r = &v->rows[v->nrows++];
    memset(r, 0, sizeof *r);
    r->title = str_dup(title ? title : "");
    return r;
}
static void row_remove(Dr *v, int i) {
    row_free(&v->rows[i]);
    memmove(&v->rows[i], &v->rows[i + 1], sizeof(Row) * (v->nrows - i - 1));
    v->nrows--;
    if (v->row > i || v->row >= v->nrows) { v->row = v->row > 0 ? v->row - 1 : 0; v->col = 0; }
    else if (v->row == i) v->col = 0; /* the focused row went: the next one takes its place */
}
static void row_set_id(Row *r, const char *id) {
    free(r->id);
    r->id = id && *id ? str_dup(id) : NULL;
}
static void focus_capture(Focus *f, const Dr *v) {
    memset(f, 0, sizeof *f);
    f->row = v->row;
    f->col = v->col;
    if (v->row < 0 || v->row >= v->nrows) return;
    const Row *r = &v->rows[v->row];
    snprintf(f->row_id, sizeof f->row_id, "%s", r->id ? r->id : "");
    snprintf(f->row_title, sizeof f->row_title, "%s", r->title ? r->title : "");
    f->row_type = (r->episodes ? 1 : 0) | (r->big ? 2 : 0);
    if (v->col < 0 || v->col >= r->n) return;
    const DItem *t = &r->it[v->col];
    snprintf(f->item_id, sizeof f->item_id, "%s", t->id ? t->id : "");
    snprintf(f->item_title, sizeof f->item_title, "%s", t->title ? t->title : "");
    f->item_kind = t->kind;
}
static bool row_same(const Row *r, const Focus *f) {
    if (f->row_id[0] && r->id && !strcmp(r->id, f->row_id)) return true;
    if (!f->row_title[0] || !r->title || strcmp(r->title, f->row_title)) return false;
    return ((r->episodes ? 1 : 0) | (r->big ? 2 : 0)) == f->row_type;
}
static bool item_same(const DItem *t, const Focus *f) {
    if (f->item_id[0] && t->id && !strcmp(t->id, f->item_id) && t->kind == f->item_kind) return true;
    if (!f->item_title[0] || !t->title || strcmp(t->title, f->item_title)) return false;
    return t->kind == f->item_kind;
}
static bool focus_apply(Dr *v) {
    if (!v->restoring || !v->nrows) return false;
    int ri = -1;
    for (int i = 0; i < v->nrows; i++) if (row_same(&v->rows[i], &v->restore)) { ri = i; break; }
    if (ri < 0) ri = v->restore.row < 0 ? 0 : v->restore.row;
    if (ri >= v->nrows) ri = v->nrows - 1;
    v->row = ri;
    Row *r = &v->rows[ri];
    int ci = -1;
    if (v->restore.item_id[0] || v->restore.item_title[0]) {
        for (int k = 0; k < r->n; k++) if (item_same(&r->it[k], &v->restore)) { ci = k; break; }
    }
    if (ci < 0) ci = v->restore.col < 0 ? 0 : v->restore.col;
    if (r->n && ci >= r->n) ci = r->n - 1;
    v->col = ci;
    return true;
}
static DItem *row_push(Row *r) {
    if (r->n == r->cap) { r->cap = r->cap ? r->cap * 2 : 24; r->it = xrealloc(r->it, sizeof(DItem) * r->cap); }
    DItem *t = &r->it[r->n++];
    memset(t, 0, sizeof *t);
    return t;
}
static void row_items(Row *r, cJSON *items) {
    cJSON *o;
    cJSON_ArrayForEach(o, items) {
        DItem t;
        if (item_parse(o, &t, r->big)) *row_push(r) = t;
    }
}
static bool row_empty(const Row *r) { return r->n == 0 && !r->next; }
/* the address of the next items. DR sends it with every list, and it must be used as it is: on the A-Å pages all
   rows are the same list, only a parameter in the address says which letter */
static void row_set_next(Row *r, cJSON *list) {
    free(r->next);
    r->next = NULL;
    const char *u = jv(cJSON_GetObjectItem(list, "paging"), "next");
    if (u && !strncmp(u, "/lists/", 7) && strlen(u) < 600 && r->n) {
        const char *p = u;
        while (isalnum((unsigned char)*p) || (*p && strchr("/?&=%._-:,~+", *p))) p++;
        if (!*p) r->next = str_dup(u);
    }
    if (!r->next && !r->n) { /* nothing yet (paging.next is then page 2): the list's first items by its id */
        char *id = jid(list, "id");
        cJSON *sz = cJSON_GetObjectItem(list, "size");
        if (id_ok(id) && !(cJSON_IsNumber(sz) && sz->valuedouble == 0)) r->next = str_printf("/lists/%s?page_size=24", id);
        free(id);
    }
}

/* a ListEntry from a page: its items now, or the list id to fetch them later */
static void page_entries(Dr *v, cJSON *page) {
    cJSON *e, *own = cJSON_GetObjectItem(page, "list"); /* a page that is one list (/liste/...) */
    if (cJSON_IsObject(own)) {
        Row *r = row_add(v, jv(own, "title"));
        if (r) {
            char *lid = jid(own, "id");
            row_set_id(r, lid);
            free(lid);
            row_items(r, cJSON_GetObjectItem(own, "items"));
            row_set_next(r, own);
            if (row_empty(r)) row_remove(v, v->nrows - 1);
        }
    }
    cJSON_ArrayForEach(e, cJSON_GetObjectItem(page, "entries")) {
        const char *ty = jv(e, "type");
        if (!ty || strcmp(ty, "ListEntry")) continue; /* Image/Text/Custom entries are web layout */
        cJSON *l = cJSON_GetObjectItem(e, "list");
        if (!l) continue;
        const char *title = jv(e, "title");
        if (!title || !*title) title = jv(l, "title");
        if (title && !strncmp(title, "Top text links", 14)) continue; /* web shortcuts */
        const char *tpl = jv(e, "template");
        bool hero = (tpl && !strncmp(tpl, "DRH", 3)) || (title && strstr(title, "Hero"));
        Row *r = row_add(v, hero ? T("Recommended") : title);
        if (!r) break;
        r->big = hero;
        char *lid = jid(l, "id");
        row_set_id(r, lid);
        free(lid);
        row_items(r, cJSON_GetObjectItem(l, "items"));
        row_set_next(r, l);
        if (row_empty(r)) row_remove(v, v->nrows - 1);
    }
}

/* lazy rows: fetch the next few as they come near the focus, and more of a long row before its end is reached */
typedef struct { Dr *v; unsigned uid; } LazyCtx;
static void lazy_done(void *ud, cJSON *json, long status) {
    LazyCtx *c = ud;
    Dr *v = c->v;
    unsigned uid = c->uid;
    free(c);
    if (v != live) return;
    for (int i = 0; i < v->nrows; i++) {
        Row *r = &v->rows[i];
        if (r->uid != uid || !uid) continue;
        r->loading = false;
        r->uid = 0;
        if (status != 200 && r->n) { r->retry_at = app_time() + 10; break; } /* the rest of a row: again in a while */
        int had = r->n;
        if (status == 200) {
            row_items(r, cJSON_GetObjectItem(json, "items"));
            if (r->n > had) row_set_next(r, json);
        }
        if (r->n == had) { free(r->next); r->next = NULL; }
        if (!r->n) row_remove(v, i);
        else if (i == v->row && v->col >= r->n) v->col = r->n - 1;
        if (v->restoring) focus_apply(v);
        break;
    }
}
static void lazy_tick(Dr *v) {
    int busy = 0;
    for (int i = 0; i < v->nrows; i++) if (v->rows[i].loading) busy++;
    for (int i = 0; i < v->nrows && busy < 3; i++) {
        Row *r = &v->rows[i];
        if (!r->next || r->loading || i > v->row + 4) continue;
        if (r->n && (i != v->row || v->col + 12 < r->n || app_time() < r->retry_at)) continue;
        static unsigned uid;
        if (!++uid) uid = 1;
        r->uid = uid;
        r->loading = true;
        busy++;
        LazyCtx *c = xcalloc(1, sizeof *c);
        c->v = v;
        c->uid = uid;
        dr_get_ex(str_printf(DR_API "%s", r->next), 0, lazy_done, c, true);
    }
}

/* ---------- views ---------- */
static void continue_row(Dr *v) { /* local resume positions, newest first */
    cJSON **e;
    int k = prog_sorted(&e);
    if (k) {
        /* the row goes first */
        if (v->nrows < MAX_ROWS) {
            memmove(&v->rows[1], &v->rows[0], sizeof(Row) * v->nrows);
            v->nrows++;
            Row *r = &v->rows[0];
            memset(r, 0, sizeof *r);
            r->title = str_dup(T("Continue watching"));
            row_set_id(r, "continue");
            for (int i = 0; i < k && i < 20; i++) {
                DItem *t = row_push(r);
                t->kind = K_EPISODE;
                t->id = str_dup(e[i]->string);
                t->path = json_dup(e[i], "path");
                t->title = json_dup(e[i], "title");
                t->sub = json_dup(e[i], "sub");
                t->img = json_dup(e[i], "img");
                double d = json_num(e[i], "dur");
                t->prog = d > 0 ? json_num(e[i], "pos") / d : 0;
                t->dur = (int)d;
            }
        }
    }
    free(e);
}

static void page_done(void *ud, cJSON *json, long status) {
    Dr *v = ud;
    if (v != live) return;
    v->loading = false;
    if (status != 200 || !json) {
        snprintf(v->msg, sizeof v->msg, status ? T("DR responded with error %ld") : T("Cannot reach DR - check the network"), status);
        return;
    }
    v->msg[0] = 0;
    page_entries(v, json);
    if (v->view == V_HOME && !signed_in()) continue_row(v);
    if (!v->nrows) snprintf(v->msg, sizeof v->msg, "%s", T("Nothing here right now"));
    if (v->restoring) focus_apply(v);
}

/* DR's own lists when signed in (Continue watching, My list) */
typedef struct { Dr *v; bool mylist; } AccCtx;
static void account_done(void *ud, cJSON *json, long status) {
    AccCtx *c = ud;
    Dr *v = c->v;
    bool mylist = c->mylist;
    free(c);
    if (v != live) return;
    if (v->view == V_MYLIST) v->loading = false;
    if (status != 200 || !json) {
        if (v->view == V_MYLIST) snprintf(v->msg, sizeof v->msg, T("Could not load your list from DR (%ld)"), status);
        return;
    }
    cJSON *items = cJSON_GetObjectItem(json, "items");
    if (!cJSON_IsArray(items) && cJSON_IsArray(json)) items = json;
    if (!cJSON_GetArraySize(items)) {
        if (v->view == V_MYLIST) snprintf(v->msg, sizeof v->msg, "%s", T("Your list is empty - add programmes on dr.dk or in the DRTV app"));
        return;
    }
    if (v->nrows >= MAX_ROWS) return;
    int at = mylist && v->view == V_HOME && v->nrows && !strcmp(v->rows[0].title, T("Continue watching")) ? 1 : 0;
    memmove(&v->rows[at + 1], &v->rows[at], sizeof(Row) * (v->nrows - at));
    v->nrows++;
    Row *r = &v->rows[at];
    memset(r, 0, sizeof *r);
    r->title = str_dup(mylist ? T("My list") : T("Continue watching"));
    row_set_id(r, mylist ? "mylist" : "continue");
    row_items(r, items);
    if (!r->n) { row_remove(v, at); if (v->restoring) focus_apply(v); return; }
    if (v->restoring) focus_apply(v);
    /* keep the focus on what it was on - unless it has not moved yet (then the new row gets it) */
    else if (v->nrows > 1 && (v->row > 0 || v->col > 0) && v->row >= at) v->row++;
}
static void account_rows(Dr *v, bool cont, bool mylist) {
    if (mylist) {
        AccCtx *c = xcalloc(1, sizeof *c);
        c->v = v;
        c->mylist = true;
        dr_get_ex(str_dup(DR_API "/account/profile/bookmarks/list?page_size=48" DR_Q), 2, account_done, c, true);
    }
    if (cont) {
        AccCtx *c = xcalloc(1, sizeof *c);
        c->v = v;
        dr_get_ex(str_dup(DR_API "/account/profile/continue-watching/list?page_size=24" DR_Q), 2, account_done, c, true);
    }
}

static void load_page(Dr *v, const char *path) {
    char *p = url_encode(path);
    const char *seg = v->view == V_HOME ? "&segments=drtv,optedin" : "";
    dr_get(str_printf(DR_API "/page?path=%s" DR_PAGE_Q "%s", p, seg), 0,
           page_done, v);
    free(p);
}

/* live: the five channels with what is on now and next */
static const struct { const char *id, *slug, *name; } CHANNELS[] = { /* slug: the channel's page, /kanal/<slug> */
    {"4b2f55f1-0a85-469a-b751-81617f455938", "dr1_20875", "DR1"},
    {"1d3b66b5-c688-4127-99d7-ab648bff6c85", "dr2_20876", "DR2"},
    {"6bb0aa9b-4063-4bfd-88e8-643d3eba3617", "dr-ramasjang_20892", "DR Ramasjang"},
    {"fd1b3298-3c45-4ba8-adc9-7b18479fc112", "drtv-ekstra_192100", "DRTV Ekstra"},
    {"ca6083dc-5c28-442a-b539-f5c0b3564a98", "drtv_192099", "TVA Live"},
};
#define N_CHANNELS ((int)(sizeof CHANNELS / sizeof CHANNELS[0]))

static void live_done(void *ud, cJSON *json, long status) {
    Dr *v = ud;
    if (v != live) return;
    v->loading = false;
    v->live_loaded = app_time();
    int keep_col = v->nrows ? v->col : 0;
    for (int i = 0; i < v->nrows; i++) row_free(&v->rows[i]);
    v->nrows = 0;
    Row *r = row_add(v, T("Live now"));
    r->big = true;
    row_set_id(r, "live");
    time_t now = time(NULL);
    for (int c = 0; c < N_CHANNELS; c++) {
        DItem *t = row_push(r);
        t->kind = K_CHANNEL;
        t->id = str_dup(CHANNELS[c].id);
        t->title = str_dup(CHANNELS[c].name);
        cJSON *ch;
        cJSON_ArrayForEach(ch, json) {
            char *cid = jid(ch, "channelId");
            bool match = cid && !strcmp(cid, CHANNELS[c].id);
            free(cid);
            if (!match) continue;
            cJSON *s;
            bool got_now = false;
            cJSON_ArrayForEach(s, cJSON_GetObjectItem(ch, "schedules")) {
                time_t a = iso_time(jv(s, "startDate")), b = iso_time(jv(s, "endDate"));
                cJSON *it = cJSON_GetObjectItem(s, "item");
                const char *title = jv(it, "title");
                char hm[16];
                struct tm lt;
                localtime_r(&a, &lt);
                strftime(hm, sizeof hm, "%H:%M", &lt);
                if (!got_now && a <= now && now < b) {
                    got_now = true;
                    free(t->sub);
                    t->sub = str_printf(T("Now: %s"), title ? title : "");
                    t->prog = b > a ? (double)(now - a) / (double)(b - a) : 0;
                    const char *u = jv(cJSON_GetObjectItem(it, "images"), "tile");
                    if (!u) u = jv(cJSON_GetObjectItem(it, "images"), "wallpaper");
                    free(t->img);
                    t->img = img_sized(u, 960, 540);
                    t->desc = json_dup(it, "shortDescription");
                } else if (got_now && a >= now && !t->next) {
                    t->next = str_printf(T("Next %s: %s"), hm, title ? title : "");
                }
            }
        }
        if (!t->sub) t->sub = str_dup(T("Live"));
    }
    if (status != 200) snprintf(v->msg, sizeof v->msg, "%s", T("The programme guide could not be loaded"));
    if (!v->restoring || !focus_apply(v)) v->col = keep_col < r->n ? keep_col : 0;
}
static void load_live(Dr *v) {
    /* from an hour back, so the programme that started before this hour is there too (also just after midnight) */
    time_t from = time(NULL) - 3600;
    struct tm g;
    gmtime_r(&from, &g);
    char date[16];
    strftime(date, sizeof date, "%Y-%m-%d", &g);
    char ch[400] = "";
    for (int c = 0; c < N_CHANNELS; c++) { size_t l = strlen(ch); snprintf(ch + l, sizeof ch - l, "&channels=%s", CHANNELS[c].id); }
    dr_get(str_printf(DR_API "/schedules?date=%s&hour=%d&duration=7%s", date, g.tm_hour, ch), 0, live_done, v);
}

/* the episode Play starts: the newest watched one, or the next if it was finished */
static int pick_episode(const Row *r) {
    if (!r || r->n <= 0) return -1;
    int best = -1;
    double newest = 0;
    for (int i = 0; i < r->n; i++) {
        double t = prog_time(r->it[i].id);
        if (t > newest) { newest = t; best = i; }
    }
    if (best >= 0) {
        if (prog_finished(r->it[best].id) && best + 1 < r->n) best++;
        return best;
    }
    for (int i = 0; i < r->n; i++) if (prog_pos(r->it[i].id) > 30) return i; /* no watch times yet */
    return 0;
}

/* detail page of a series (season), film or episode */
static void detail_buttons(Dr *v) {
    v->d_nbtn = 0;
    if (!v->d_has_play) return;
    v->d_nbtn = prog_pos(v->d_play.id) > 30 ? 2 : 1; /* Resume + Start over, or Play */
}
static void detail_done(void *ud, cJSON *json, long status) {
    Dr *v = ud;
    if (v != live) return;
    v->loading = false;
    if (status != 200 || !json) {
        snprintf(v->msg, sizeof v->msg, status ? T("DR responded with error %ld") : T("Cannot reach DR - check the network"), status);
        return;
    }
    cJSON *e = cJSON_GetArrayItem(cJSON_GetObjectItem(json, "entries"), 0);
    cJSON *it = cJSON_GetObjectItem(json, "item");
    if (!cJSON_IsObject(it)) it = cJSON_GetObjectItem(e, "item");
    const char *ty = jv(it, "type");
    if (!it || !ty) { snprintf(v->msg, sizeof v->msg, "%s", T("Nothing here right now")); return; }
    cJSON *show = cJSON_GetObjectItem(it, "show");
    v->d_title = json_dup(show, "title");
    if (!v->d_title) v->d_title = json_dup(it, "title");
    v->d_desc = json_dup(it, "description");
    if (!v->d_desc) v->d_desc = json_dup(show, "description");
    cJSON *im = cJSON_GetObjectItem(it, "images");
    const char *u = jv(im, "wallpaper");
    if (!u) u = jv(im, "tile");
    v->d_img = img_sized(u, 1280, 720);
    char meta[240] = "";
    int year = (int)json_num(it, "releaseYear"), neps = (int)json_num(it, "availableEpisodeCount");
    const char *extra = jv(cJSON_GetObjectItem(it, "customFields"), "ExtraDetails");
    if (year > 0) snprintf(meta, sizeof meta, "%d", year);
    if (!strcmp(ty, "season") && neps > 0) {
        char ep[64];
        if (neps == 1) snprintf(ep, sizeof ep, "%s", T("1 episode"));
        else snprintf(ep, sizeof ep, T("%d episodes"), neps);
        size_t l = strlen(meta);
        snprintf(meta + l, sizeof meta - l, "%s%s", l ? "  ·  " : "", ep);
    }
    if (extra && *extra) { size_t l = strlen(meta); snprintf(meta + l, sizeof meta - l, "%s%s", l ? "  ·  " : "", extra); }
    int dur = (int)json_num(it, "duration");
    if (dur > 0 && strcmp(ty, "season")) { size_t l = strlen(meta); snprintf(meta + l, sizeof meta - l, T("%s%d min"), l ? "  ·  " : "", (dur + 59) / 60); }
    v->d_meta = str_dup(meta);

    if (!strcmp(ty, "season") || !strcmp(ty, "show")) {
        Row *r = row_add(v, T("Episodes"));
        if (r) {
            r->episodes = true;
            row_set_id(r, "episodes");
            row_items(r, cJSON_GetObjectItem(cJSON_GetObjectItem(it, "episodes"), "items"));
            for (int i = 0; i < r->n; i++) { /* "Matador: Den rejsende" -> "1. Den rejsende" */
                DItem *t = &r->it[i];
                const char *c = t->title ? strstr(t->title, ": ") : NULL;
                char *nt = c ? str_printf("%d. %s", t->num > 0 ? t->num : i + 1, c + 2)
                             : str_printf(T("Episode %d"), t->num > 0 ? t->num : i + 1); /* only the series' name */
                if (nt) { free(t->title); t->title = nt; }
            }
            int pick = pick_episode(r);
            if (pick < 0) pick = 0;
            if (r->n) { ditem_copy(&v->d_play, &r->it[pick]); v->d_has_play = true; }
            if (!r->n) row_remove(v, v->nrows - 1);
        }
        cJSON *seasons = cJSON_GetObjectItem(cJSON_GetObjectItem(show, "seasons"), "items");
        if (cJSON_GetArraySize(seasons) > 1) {
            Row *s = row_add(v, T("Seasons"));
            if (s) {
                row_set_id(s, "seasons");
                cJSON *o;
                cJSON_ArrayForEach(o, seasons) {
                    DItem t;
                    if (!item_parse(o, &t, false)) continue;
                    int sn = (int)json_num(o, "seasonNumber");
                    free(t.sub);
                    t.sub = sn > 0 ? str_printf(T("Season %d"), sn) : NULL;
                    char *cur = jid(it, "id");
                    if (cur && t.id && !strcmp(cur, t.id)) { free(t.sub); t.sub = str_dup(T("You are here")); }
                    free(cur);
                    *row_push(s) = t;
                }
                if (!s->n) row_remove(v, v->nrows - 1);
            }
        }
    } else if (!strcmp(ty, "movie") || !strcmp(ty, "program") || !strcmp(ty, "episode")) {
        DItem t;
        if (item_parse(it, &t, false)) { v->d_play = t; v->d_has_play = true; }
    }
    detail_buttons(v);
    v->d_focus = v->d_nbtn > 0;
    if (!v->d_nbtn && !v->nrows) snprintf(v->msg, sizeof v->msg, "%s", T("This cannot be played right now"));
    if (v->restoring && focus_apply(v)) v->d_focus = false;
}

/* search: series, films and episodes */
static void search_done_http(void *ud, cJSON *json, long status) {
    Dr *v = ud;
    if (v != live) return;
    v->loading = false;
    if (status != 200 || !json) {
        snprintf(v->msg, sizeof v->msg, status ? T("DR responded with error %ld") : T("Cannot reach DR - check the network"), status);
        return;
    }
    static const struct { const char *key, *title; } groups[] = {{"series", N_("Series")}, {"movies", N_("Films")}, {"playable", N_("Episodes")}};
    for (int g = 0; g < 3; g++) {
        Row *r = row_add(v, T(groups[g].title));
        if (!r) break;
        row_set_id(r, groups[g].key);
        row_items(r, cJSON_GetObjectItem(cJSON_GetObjectItem(json, groups[g].key), "items"));
        if (!r->n) row_remove(v, v->nrows - 1);
    }
    if (!v->nrows) snprintf(v->msg, sizeof v->msg, "%s", T("Nothing found"));
    if (v->restoring) focus_apply(v);
}

static void load_view(Dr *v) {
    dr_gen++;
    rows_clear(v);
    v->msg[0] = 0;
    v->loading = true;
    switch (v->view) {
    case V_HOME:
        load_page(v, "/");
        if (signed_in()) account_rows(v, true, false);
        break;
    case V_LIVE: load_live(v); break;
    case V_BROWSE: load_page(v, v->path); break;
    case V_DETAIL: {
        char *p = url_encode(v->path);
        dr_get(str_printf(DR_API "/page?path=%s" DR_PAGE_Q, p), 0, detail_done, v);
        free(p);
        break;
    }
    case V_SEARCH: {
        char *q = url_encode(v->path);
        dr_get(str_printf(DR_API "/v2/search?term=%s&group=true&max_results=24&segments=drtv,optedin" DR_Q, q), 0, search_done_http, v);
        free(q);
        break;
    }
    case V_MYLIST: account_rows(v, false, true); break;
    }
}

static void go(Dr *v, int view, const char *path, const char *heading, bool push) {
    if (push && v->nback < (int)(sizeof v->back / sizeof v->back[0])) {
        BackStep *b = &v->back[v->nback++];
        b->view = v->view;
        snprintf(b->path, sizeof b->path, "%s", v->path);
        snprintf(b->heading, sizeof b->heading, "%s", v->heading);
        focus_capture(&b->focus, v);
    } else if (!push) {
        v->nback = 0;
    }
    v->view = view;
    snprintf(v->path, sizeof v->path, "%s", path ? path : "");
    snprintf(v->heading, sizeof v->heading, "%s", heading ? heading : "");
    v->restoring = false;
    load_view(v);
}
static bool go_back(Dr *v) {
    if (!v->nback) return false;
    BackStep *b = &v->back[--v->nback];
    v->view = b->view;
    snprintf(v->path, sizeof v->path, "%s", b->path);
    snprintf(v->heading, sizeof v->heading, "%s", b->heading);
    load_view(v);
    v->restore = b->focus;
    v->restoring = true;
    return true;
}

/* ---------- playback ---------- */
#define MAX_SUBS 3
typedef struct {
    Blk b;
    char id[40], *path;
    bool registered, need_login;
    char *new_id, *new_path; /* the id saved on this box was from the previous API: this is the programme now */
    char *url;
    PlaySkip skip;
    long status;
    /* direct .mp4 (STATUS 99): set when DR's HLS is one plain .mp4 per quality */
    char *video, *audio;
    int hdr, width;
    int nsub;
    char *sub_pl[MAX_SUBS], *sub_name[MAX_SUBS], *sub_lang[MAX_SUBS];
} VodJob;

/* ---------- direct .mp4 instead of HLS (STATUS 99) ----------
 * DR's VOD is HLS fMP4 where every quality is ONE .mp4 file (segments are byte ranges in it, with a sidx index) and
 * the sound is a second .mp4. Through ffmpeg's HLS demuxer a seek during playback took 50-90+ s (it reads segment
 * after segment); the same .mp4 opened directly seeks in under a second (measured 26/11: 0.4-0.6 s, start 1.2 s
 * instead of 4 s). So: read the playlists, and when the best quality and its sound are each a single unencrypted
 * .mp4, mpv plays those (--audio-file). Subtitles (many small WebVTT pieces) are joined into one file in the
 * background and added with sub-add when ready. Anything unexpected = plain HLS as before. */
static char *url_join(const char *base, const char *rel) {
    if (strstr(rel, "://")) return str_dup(rel);
    const char *q = strchr(base, '?');
    size_t blen = q ? (size_t)(q - base) : strlen(base);
    if (rel[0] == '/') {
        const char *h = strstr(base, "://");
        const char *slash = h ? memchr(h + 3, '/', blen - (size_t)(h + 3 - base)) : NULL;
        size_t n = slash ? (size_t)(slash - base) : blen;
        return str_printf("%.*s%s", (int)n, base, rel);
    }
    size_t n = blen;
    while (n && base[n - 1] != '/') n--;
    return str_printf("%.*s%s", (int)n, base, rel);
}
static char *http_text(const char *url) {
    HttpBuf b;
    memset(&b, 0, sizeof b);
    char *out = NULL;
    if (http_request("GET", url, NULL, NULL, &b, 15) && b.status == 200 && b.data) { out = b.data; b.data = NULL; }
    http_free(&b);
    return out;
}
/* KEY=value or KEY="value" from an HLS attribute list (malloc'ed, NULL if missing) */
static char *hls_attr(const char *line, const char *key) {
    size_t kl = strlen(key);
    for (const char *p = strchr(line, ':'); p && *p; ) {
        p++;
        if (!strncmp(p, key, kl) && p[kl] == '=') {
            p += kl + 1;
            if (*p == '"') { const char *e = strchr(p + 1, '"'); return e ? str_printf("%.*s", (int)(e - p - 1), p + 1) : NULL; }
            size_t n = strcspn(p, ",\r\n");
            return str_printf("%.*s", (int)n, p);
        }
        bool inq = false; /* to the next comma outside quotes */
        while (*p && (inq || *p != ',') && *p != '\n') { if (*p == '"') inq = !inq; p++; }
        if (*p != ',') break;
    }
    return NULL;
}
static bool line_is(const char *l, const char *tag) { return !strncmp(l, tag, strlen(tag)); }
/* the .mp4 a media playlist is made of, if it is exactly one unencrypted file (malloc'ed URL) */
static char *single_file(const char *pl_url) {
    char *txt = http_text(pl_url), *map = NULL, *file = NULL;
    bool ok = txt && strstr(txt, "#EXT-X-ENDLIST") != NULL, any = false;
    for (char *l = txt, *nx; ok && l && *l; l = nx) {
        nx = strchr(l, '\n');
        if (nx) *nx++ = 0;
        size_t n = strlen(l);
        if (n && l[n - 1] == '\r') l[--n] = 0;
        if (!n) continue;
        if (line_is(l, "#EXT-X-KEY")) { char *m = hls_attr(l, "METHOD"); ok = m && !strcmp(m, "NONE"); free(m); }
        else if (line_is(l, "#EXT-X-MAP")) { free(map); map = hls_attr(l, "URI"); ok = map != NULL; }
        else if (l[0] != '#') {
            if (!file) file = str_dup(l);
            ok = !strcmp(file, l) && map && !strcmp(map, l);
            any = true;
        }
    }
    char *out = ok && any ? url_join(pl_url, file) : NULL;
    free(txt); free(map); free(file);
    return out;
}
/* the time shift of a WebVTT piece (X-TIMESTAMP-MAP); 0 when it has none */
static double vtt_shift(const char *t) {
    const char *m = strstr(t, "X-TIMESTAMP-MAP=");
    if (!m) return 0;
    const char *ts = strstr(m, "MPEGTS:"), *lo = strstr(m, "LOCAL:");
    double mp = ts ? strtod(ts + 7, NULL) / 90000.0 : 0;
    int hh = 0, mm = 0;
    double ss = 0;
    if (lo) sscanf(lo + 6, "%d:%d:%lf", &hh, &mm, &ss);
    return mp - (hh * 3600 + mm * 60 + ss);
}
static void direct_resolve(VodJob *j) {
    char *txt = http_text(j->url);
    if (!txt) return;
    char *best = NULL, *best_audio = NULL, *best_subs = NULL;
    double best_bw = -1;
    int hdr = 0, width = 0;
    char *media[64];
    int nmedia = 0;
    for (char *l = txt, *nx; l && *l; l = nx) {
        nx = strchr(l, '\n');
        if (nx) *nx++ = 0;
        size_t n = strlen(l);
        if (n && l[n - 1] == '\r') l[--n] = 0;
        if (line_is(l, "#EXT-X-MEDIA:") && nmedia < 64) media[nmedia++] = l;
        else if (line_is(l, "#EXT-X-STREAM-INF:")) {
            char *uri = nx; /* the next line that is not a comment */
            while (uri && (*uri == '#' || *uri == '\r' || *uri == '\n')) { char *e = strchr(uri, '\n'); uri = e ? e + 1 : NULL; }
            if (!uri) break;
            char *bw = hls_attr(l, "BANDWIDTH");
            double b = bw ? atof(bw) : 0;
            free(bw);
            if (b > best_bw) {
                best_bw = b;
                free(best); free(best_audio); free(best_subs);
                best = str_printf("%.*s", (int)strcspn(uri, "\r\n"), uri);
                best_audio = hls_attr(l, "AUDIO");
                best_subs = hls_attr(l, "SUBTITLES");
                char *vr = hls_attr(l, "VIDEO-RANGE"), *res = hls_attr(l, "RESOLUTION");
                hdr = !vr ? 0 : !strcmp(vr, "SDR") ? 1 : 2;
                width = res ? atoi(res) : 0;
                free(vr); free(res);
            }
        }
    }
    char *audio_pl = NULL, *aud_default = NULL;
    int nsub = 0;
    char *sub_pl[MAX_SUBS] = {0}, *sub_name[MAX_SUBS] = {0}, *sub_lang[MAX_SUBS] = {0};
    for (int i = 0; i < nmedia; i++) {
        char *ty = hls_attr(media[i], "TYPE"), *grp = hls_attr(media[i], "GROUP-ID"), *uri = hls_attr(media[i], "URI");
        if (ty && grp && uri) {
            if (!strcmp(ty, "AUDIO") && best_audio && !strcmp(grp, best_audio)) {
                char *def = hls_attr(media[i], "DEFAULT");
                bool d = def && !strcmp(def, "YES");
                free(def);
                if (!audio_pl || (d && !aud_default)) { free(audio_pl); audio_pl = url_join(j->url, uri); if (d) aud_default = audio_pl; }
            } else if (!strcmp(ty, "SUBTITLES") && best_subs && !strcmp(grp, best_subs) && nsub < MAX_SUBS) {
                sub_pl[nsub] = url_join(j->url, uri);
                sub_name[nsub] = hls_attr(media[i], "NAME");
                sub_lang[nsub] = hls_attr(media[i], "LANGUAGE");
                nsub++;
            }
        }
        free(ty); free(grp); free(uri);
    }
    char *video = best ? url_join(j->url, best) : NULL;
    char *vfile = video ? single_file(video) : NULL;
    char *afile = audio_pl ? single_file(audio_pl) : NULL;
    bool ok = vfile && (!best_audio || afile);
    /* subtitles must be plain WebVTT pieces without a time shift, or the joined file would be out of sync */
    for (int i = 0; ok && i < nsub; i++) {
        char *pl = http_text(sub_pl[i]), *first = NULL;
        for (char *l = pl, *nx; l && *l && !first; l = nx) {
            nx = strchr(l, '\n');
            if (nx) *nx++ = 0;
            l[strcspn(l, "\r")] = 0;
            if (*l && *l != '#') first = url_join(sub_pl[i], l);
        }
        char *seg = first ? http_text(first) : NULL;
        ok = seg && !strncmp(seg, "WEBVTT", 6) && vtt_shift(seg) == 0;
        free(pl); free(first); free(seg);
    }
    if (ok) {
        j->video = vfile; j->audio = afile; vfile = afile = NULL;
        j->hdr = hdr; j->width = width;
        j->nsub = nsub;
        for (int i = 0; i < nsub; i++) { j->sub_pl[i] = sub_pl[i]; j->sub_name[i] = sub_name[i]; j->sub_lang[i] = sub_lang[i]; sub_pl[i] = sub_name[i] = sub_lang[i] = NULL; }
    }
    tlog("drtv: %s", ok ? "afspiller .mp4 direkte (hurtig spoling)" : "afspiller HLS");
    for (int i = 0; i < nsub; i++) { free(sub_pl[i]); free(sub_name[i]); free(sub_lang[i]); }
    free(vfile); free(afile); free(video); free(audio_pl); free(best); free(best_audio); free(best_subs); free(txt);
}

/* subtitles joined in the background: one file per track in /tmp, added during playback from play_tick */
static SDL_AtomicInt sub_gen;   /* increased when a playback ends: an older job writes nothing */
static SDL_AtomicInt sub_ready; /* bit i = track i of the current generation is written */
typedef struct { int gen, n; char *pl[MAX_SUBS]; } SubJob;
/* the name matters: mpv runs as the user media and may only read /tmp/notatv-sub-*.srt (media_share_tmp), which sign-out
   wipes too. The content is WebVTT; mpv goes by the content */
static void sub_path(char *out, size_t n, int gen, int i) { snprintf(out, n, "/tmp/notatv-sub-drtv-%d-%d.srt", gen, i); }
static void sub_work(void *arg) {
    SubJob *s = arg;
    for (int i = 0; i < s->n; i++) {
        char *pl = http_text(s->pl[i]);
        size_t cap = 1 << 16, len = 0;
        char *out = malloc(cap);
        bool ok = pl && out;
        for (char *l = pl, *nx; ok && l && *l; l = nx) {
            if (SDL_GetAtomicInt(&sub_gen) != s->gen) { ok = false; break; }
            nx = strchr(l, '\n');
            if (nx) *nx++ = 0;
            l[strcspn(l, "\r")] = 0;
            if (!*l || *l == '#') continue;
            char *u = url_join(s->pl[i], l), *t = http_text(u);
            free(u);
            if (!t) { ok = false; break; }
            const char *body = t;
            if (len) { const char *e = strstr(t, "\n\n"); body = e ? e + 2 : ""; } /* only the first piece keeps its header */
            size_t bl = strlen(body);
            if (len + bl + 2 > cap) { while (len + bl + 2 > cap) cap *= 2; char *g = realloc(out, cap); if (!g) { ok = false; free(t); break; } out = g; }
            memcpy(out + len, body, bl);
            len += bl;
            if (len && out[len - 1] != '\n') out[len++] = '\n';
            out[len++] = '\n';
            free(t);
        }
        if (ok && len && SDL_GetAtomicInt(&sub_gen) == s->gen) {
            char path[64];
            sub_path(path, sizeof path, s->gen, i);
            FILE *f = fopen(path, "w");
            if (f) {
                bool w = fwrite(out, 1, len, f) == len;
                if (fclose(f) == 0 && w) SDL_AddAtomicInt(&sub_ready, 1 << i);
                else unlink(path);
            }
        }
        free(out);
        free(pl);
    }
}
static void sub_done(void *arg) {
    SubJob *s = arg;
    for (int i = 0; i < s->n; i++) free(s->pl[i]);
    free(s);
}

static void vod_pick(VodJob *j, cJSON *arr) {
    cJSON *s, *pick = NULL;
    cJSON_ArrayForEach(s, arr) {
        const char *as = jv(s, "accessService"), *fmt = jv(s, "format");
        if (!jv(s, "url") || (fmt && !strstr(fmt, "hls"))) continue;
        if (as && !strcmp(as, "StandardVideo")) { pick = s; break; }
        if (!pick) pick = s;
    }
    if (!pick) return;
    j->url = json_dup(pick, "url");
    cJSON *tc;
    cJSON_ArrayForEach(tc, cJSON_GetObjectItem(pick, "timeCodes")) {
        const char *ty = jv(tc, "timeCodeType");
        double a = json_num(tc, "startTime"), e = json_num(tc, "endTime");
        if (!ty || e <= a || j->skip.n >= 6) continue;
        bool cred = !strcmp(ty, "EndCredit") || !strcmp(ty, "EndCredits");
        if (!cred && strcmp(ty, "Intro") && strcmp(ty, "Recap") && strcmp(ty, "Summary")) continue;
        j->skip.m[j->skip.n++] = (PlayMarker){a, e, cred};
    }
}
static cJSON *http_json(const char *url) {
    char *t = http_text(url);
    cJSON *j = t ? cJSON_Parse(t) : NULL;
    free(t);
    return j;
}
/* the country DR sees us in: its playback call wants it */
static void geo_get(char *out, size_t n) {
    static const char *const h[] = {"Accept: application/json", NULL};
    HttpBuf b;
    memset(&b, 0, sizeof b);
    snprintf(out, n, "dk"); /* as DR's web player when it does not know */
    if (http_request("POST", DR_API "/geolocation", h, "", &b, 10) && b.status == 200 && b.data) {
        cJSON *j = cJSON_Parse(b.data);
        const char *g = jv(j, "geoLocation");
        bool ok = g && *g && strlen(g) < n;
        for (const char *p = g; ok && *p; p++) if (!isalnum((unsigned char)*p) && *p != '-') ok = false;
        if (ok) snprintf(out, n, "%s", g);
        cJSON_Delete(j);
    }
    http_free(&b);
}
/* an id saved from the previous API -> the programme's id now, through its path (the same in both) */
static void vod_new_id(VodJob *j) {
    char *url = str_printf(DR_OLD_API "/items/%s?lang=da", j->id);
    cJSON *o = http_json(url);
    free(url);
    char *path = json_dup(o, "path");
    cJSON_Delete(o);
    if (!path) return;
    char *p = url_encode(path);
    url = str_printf(DR_API "/page?path=%s" DR_Q, p);
    free(p);
    cJSON *page = http_json(url);
    free(url);
    char *id = jid(cJSON_GetObjectItem(page, "item"), "id");
    cJSON_Delete(page);
    if (id && id_ok(id)) { j->new_id = id; j->new_path = path; return; }
    free(id);
    free(path);
}
/* with a DR account */
static void vod_account(VodJob *j) {
    if (id_old(j->id)) vod_new_id(j);
    const char *id = j->new_id ? j->new_id : j->id;
    if (id_old(id)) return;
    char geo[24];
    geo_get(geo, sizeof geo);
    char *url = str_printf(DR_API "/account/items/%s/videos?delivery=stream&resolution=HD-1080&sub=Registered&ff=idp,ldp,rpt&geoLocation=%s" DR_Q, id, geo);
    for (int attempt = 0; attempt < 2; attempt++) {
        char tok[4200], hdr[4300];
        if (!tokens_get(1, tok, sizeof tok)) {
            char *saved = login_read(); /* still there: only no connection */
            j->need_login = !saved || SDL_GetAtomicInt(&login_lost);
            free(saved);
            break;
        }
        snprintf(hdr, sizeof hdr, "Authorization: Bearer %s", tok);
        const char *h[] = {"Accept: application/json", hdr, NULL};
        HttpBuf b;
        memset(&b, 0, sizeof b);
        j->status = 0;
        if (http_request("GET", url, h, NULL, &b, 20)) {
            j->status = b.status;
            cJSON *arr = b.status == 200 && b.data ? cJSON_Parse(b.data) : NULL;
            vod_pick(j, arr);
            cJSON_Delete(arr);
        }
        http_free(&b);
        if (j->status != 401) break;
        tokens_clear_used(1, tok); /* turned down: a new one, once */
    }
    free(url);
}
/* without: what DR's previous API still has. It also lists videos whose files are gone, so the address is tried. */
static void vod_anonymous(VodJob *j) {
    const char *old = id_old(j->id) ? j->id : path_old_id(j->path);
    j->need_login = true;
    if (!old) return;
    char tok[4200], hdr[4300];
    if (!anon_token(tok, sizeof tok)) return;
    snprintf(hdr, sizeof hdr, "X-Authorization: Bearer %s", tok);
    const char *h[] = {"Accept: application/json", hdr, NULL};
    char *url = str_printf(DR_OLD_API "/account/items/%s/videos?delivery=stream&device=web_browser&ff=idp,ldp,rpt&lang=da&resolution=HD-1080&sub=Anonymous", old);
    HttpBuf b;
    memset(&b, 0, sizeof b);
    if (http_request("GET", url, h, NULL, &b, 20) && b.status == 200 && b.data) {
        cJSON *arr = cJSON_Parse(b.data);
        vod_pick(j, arr);
        cJSON_Delete(arr);
    }
    http_free(&b);
    free(url);
    char *pl = j->url ? http_text(j->url) : NULL;
    if (pl) j->need_login = false;
    else { free(j->url); j->url = NULL; memset(&j->skip, 0, sizeof j->skip); }
    free(pl);
}
static void vod_run(Blk *bb) {
    VodJob *j = (VodJob *)bb;
    if (j->registered) vod_account(j);
    else vod_anonymous(j);
    if (j->url) direct_resolve(j);
}
static void vod_release(Blk *bb) {
    VodJob *j = (VodJob *)bb;
    free(j->url); free(j->video); free(j->audio); free(j->path); free(j->new_id); free(j->new_path);
    for (int i = 0; i < j->nsub; i++) { free(j->sub_pl[i]); free(j->sub_name[i]); free(j->sub_lang[i]); }
    free(j);
}

typedef struct {
    const DItem *cur;
    PlaySkip skip;
    DItem next; /* a copy: the row can grow or move while it plays (id NULL = none) */
    const VodJob *job; /* subtitles to add when sub_work has written them */
    int gen, added;
} PlayCtx;
static void play_tick(void *ud) {
    PlayCtx *c = ud;
    int ready = SDL_GetAtomicInt(&sub_ready) & ~c->added;
    if (ready) media_share_tmp();
    for (int i = 0; ready && c->job && i < c->job->nsub; i++) {
        if (!(ready & (1 << i))) continue;
        c->added |= 1 << i;
        char path[64];
        sub_path(path, sizeof path, c->gen, i);
        const char *a[] = {"sub-add", path, "auto", c->job->sub_name[i] ? c->job->sub_name[i] : "",
                           c->job->sub_lang[i] ? c->job->sub_lang[i] : "", NULL};
        player_cmd(a);
    }
}
static void play_skip_info(void *ud, PlaySkip *out) {
    PlayCtx *c = ud;
    *out = c->skip;
    if (c->next.id) {
        out->has_next = true;
        snprintf(out->next_title, sizeof out->next_title, "%s", c->next.title ? c->next.title : "");
    }
}
static void play_progress(void *ud, double pos, double dur, bool ended, bool paused) {
    PlayCtx *c = ud;
    if (pos > 0) prog_set(c->cur, ended ? dur : pos, dur);
}

/* the episode after t on the detail page (same series) */
static const DItem *next_after(Dr *v, const DItem *t) {
    if (!v || v->view != V_DETAIL || !t->id) return NULL;
    for (int i = 0; i < v->nrows; i++) {
        Row *r = &v->rows[i];
        if (!r->episodes) continue;
        for (int k = 0; k + 1 < r->n; k++)
            if (r->it[k].id && !strcmp(r->it[k].id, t->id)) return &r->it[k + 1];
    }
    return NULL;
}

/* Home during playback: the home screen offers to go on with it (player_set_again, NotaTV 1.0.46+) */
static DItem again_it;
static bool play_vod(Dr *v, const DItem *t, bool from_start);
static void drtv_row_refresh(void);
static void dr_again(double pos) { /* prog_set has the position */
    (void)pos;
    if (!again_it.id) return; /* signed out since */
    DItem t;
    ditem_copy(&t, &again_it); /* playing makes a new again_it */
    play_vod(NULL, &t, false);
    ditem_free(&t);
    drtv_row_refresh();
}

static void start_login(Dr *v);
static void ask_login_cb(void *ud, bool yes) {
    Dr *v = ud;
    if (yes && v == live) start_login(v);
}
static void ask_login(Dr *v) {
    if (v && v == live && can_login())
        confirm_open(T("DR wants you to sign in"), T("DR only plays this programme with a DR account. It is free, and you create it on dr.dk."),
                     T("Sign in"), T("Cancel"), ask_login_cb, v);
    else app_toast("%s", T("Open DRTV and sign in with a free DR account to watch this"));
}

/* returns true when the video was played to the end. t is changed when its id was from DR's previous API */
static bool play_vod_item(Dr *v, DItem *t, bool from_start) {
    if (!id_ok(t->id)) { app_toast("%s", T("This cannot be played right now")); return false; }
    VodJob *j = calloc(1, sizeof *j);
    j->b.run = vod_run;
    j->b.release = vod_release;
    snprintf(j->id, sizeof j->id, "%s", t->id);
    j->path = str_dup(t->path);
    j->registered = signed_in();
    if (!blk_wait(&j->b, T("Starting DRTV…"))) return false;
    if (j->new_id) {
        prog_adopt(t->id, j->new_id, j->new_path);
        free(t->id); free(t->path);
        t->id = str_dup(j->new_id);
        t->path = str_dup(j->new_path);
    }
    if (!j->url) {
        if (j->need_login) ask_login(v);
        else if (j->status == 404 || j->status == 200) app_toast("%s", T("This cannot be played right now"));
        else if (j->status == 403 || j->status == 451) app_toast("%s", T("DR only shows this in Denmark"));
        else if (j->status) app_toast(T("DR responded with error %ld"), j->status);
        else app_toast("%s", T("Cannot reach DR - check the network"));
        blk_release(&j->b);
        return false;
    }
    PlayCtx pc = {.cur = t, .skip = j->skip, .job = j, .gen = SDL_GetAtomicInt(&sub_gen)};
    const DItem *nx = next_after(v, t);
    if (nx) ditem_copy(&pc.next, nx);
    PlayRequest rq = {0};
    rq.url = j->url;
    char *audio_arg = NULL;
    const char *extra[2] = {NULL, NULL};
    SDL_SetAtomicInt(&sub_ready, 0);
    if (j->video) { /* direct .mp4 (STATUS 99) */
        rq.url = j->video;
        if (j->audio) { audio_arg = str_printf("--audio-file=%s", j->audio); extra[0] = audio_arg; rq.extra = extra; }
        rq.media_hdr = j->hdr;
        rq.media_w = j->width;
        rq.tick = play_tick;
        if (j->nsub) {
            SubJob *s = calloc(1, sizeof *s);
            s->gen = pc.gen;
            for (int i = 0; i < j->nsub; i++) s->pl[s->n++] = str_dup(j->sub_pl[i]);
            job_submit_q(JQ_SLOW, sub_work, sub_done, s);
        }
    }
    rq.title = t->title ? t->title : "DRTV";
    rq.subtitle = t->sub;
    rq.description = t->desc;
    rq.poster = t->img;
    rq.start = from_start ? 0 : prog_pos(t->id);
    rq.progress = play_progress;
    rq.skip_info = play_skip_info;
    rq.ud = &pc;
    if (player_set_again) { ditem_free(&again_it); ditem_copy(&again_it, t); }
    if (player_set_again) player_set_again("drtv", dr_again, 0);
    PlayResult res = player_run(&rq);
    SDL_AddAtomicInt(&sub_gen, 1); /* a subtitle job still running writes nothing now */
    for (int i = 0; i < j->nsub; i++) { char path[64]; sub_path(path, sizeof path, pc.gen, i); unlink(path); }
    free(audio_arg);
    ditem_free(&pc.next);
    blk_release(&j->b);
    if (!res.cancelled && res.pos > 0) prog_set(t, res.eof ? res.dur : res.pos, res.dur);
    prog_save();
    return !res.cancelled && res.eof && res.dur > 0;
}

static bool play_vod(Dr *v, const DItem *item, bool from_start) {
    DItem t;
    ditem_copy(&t, item);
    bool ended = play_vod_item(v, &t, from_start);
    ditem_free(&t);
    return ended;
}

static void play_item(Dr *v, const DItem *start, bool from_start) {
    DItem cur;
    ditem_copy(&cur, start);
    for (int guard = 0; guard < 100; guard++) {
        bool ended = play_vod(v, &cur, from_start);
        const DItem *n = ended && v == live ? next_after(v, &cur) : NULL;
        ditem_free(&cur);
        if (!n) break;
        ditem_copy(&cur, n); /* the next episode */
        from_start = true;
    }
    ditem_free(&cur);
    if (v != live) return;
    /* show the new positions */
    for (int i = 0; i < v->nrows; i++)
        for (int k = 0; k < v->rows[i].n; k++) {
            DItem *t = &v->rows[i].it[k];
            if (t->kind == K_EPISODE || t->kind == K_MOVIE) t->prog = prog_frac(t->id);
        }
    if (v->view == V_DETAIL && v->d_has_play) {
        /* Play moves on to the episode you stopped in */
        for (int i = 0; i < v->nrows; i++) {
            Row *r = &v->rows[i];
            if (!r->episodes) continue;
            int k = pick_episode(r);
            if (k >= 0) { ditem_free(&v->d_play); ditem_copy(&v->d_play, &r->it[k]); }
        }
        detail_buttons(v);
        if (v->d_btn >= v->d_nbtn) v->d_btn = 0;
    }
}

/* live: all channels as one playlist, so up/down changes the channel */
typedef struct {
    Blk b;
    char *url[8];
} LiveJob;
static void live_run(Blk *bb) {
    LiveJob *j = (LiveJob *)bb;
    for (int c = 0; c < N_CHANNELS; c++) {
        char *url = str_printf(DR_API "/page?path=/kanal/%s" DR_Q, CHANNELS[c].slug), *txt = http_text(url);
        cJSON *page = txt ? cJSON_Parse(txt) : NULL;
        cJSON *cf = cJSON_GetObjectItem(cJSON_GetObjectItem(page, "item"), "customFields");
        static const char *const want[] = {"hlsURL", "hlsURLEu", "hlsAlternativeURL"};
        for (int w = 0; w < 3 && !j->url[c]; w++) {
            const char *u = jv(cf, want[w]);
            if (u && !strncmp(u, "https://", 8)) j->url[c] = str_dup(u);
        }
        cJSON_Delete(page);
        free(txt);
        free(url);
    }
}
static void live_release(Blk *bb) {
    LiveJob *j = (LiveJob *)bb;
    for (int c = 0; c < 8; c++) free(j->url[c]);
    free(j);
}
static void play_live(Dr *v, int idx) {
    LiveJob *j = calloc(1, sizeof *j);
    j->b.run = live_run;
    j->b.release = live_release;
    if (!blk_wait(&j->b, T("Starting DRTV…"))) return;
    /* only the channels that answered, in the usual order */
    int map[8], n = 0, start = 0;
    for (int c = 0; c < N_CHANNELS; c++) {
        if (!j->url[c] || strchr(j->url[c], '\n')) continue;
        if (c == idx) start = n;
        map[n++] = c;
    }
    if (!n || !j->url[idx]) {
        app_toast("%s", T("The channel could not be started"));
        blk_release(&j->b);
        return;
    }
    const char *names[8], *urls[8];
    for (int i = 0; i < n; i++) { names[i] = CHANNELS[map[i]].name; urls[i] = j->url[map[i]]; }
    if (!m3u_write(LIVE_M3U, n, names, urls)) { blk_release(&j->b); return; }
    blk_release(&j->b);
    PlayRequest rq = {0};
    rq.url = LIVE_M3U;
    rq.subtitle = "DRTV";
    rq.is_live = true;
    rq.playlist_start = start;
    rq.playlist_n = n;
    static const char *const extra[] = {"--loop-playlist=inf", "--prefetch-playlist=no", NULL};
    rq.extra = extra;
    player_run(&rq);
    unlink(LIVE_M3U);
    if (v == live && v->view == V_LIVE) v->live_loaded = -1000; /* what is on may have changed: dr_update loads it, the focus stays */
}

/* ---------- login (DR's own login: e-mail + password) ---------- */
typedef struct { char *d; size_t n; } CBuf;
static size_t cbuf_w(char *p, size_t s, size_t n, void *u) {
    CBuf *b = u;
    size_t l = s * n;
    if (b->n + l > (2u << 20)) return 0;
    char *d = realloc(b->d, b->n + l + 1);
    if (!d) return 0;
    memcpy(d + b->n, p, l);
    b->n += l;
    d[b->n] = 0;
    b->d = d;
    return l;
}
/* a request in the login session (cookies are kept in the handle). follow = false: *redir gets the Location */
static long lreq(CURL *c, const char *url, const char *ctype, const char *body, bool follow, CBuf *out, char **eff, char **redir) {
    curl_easy_reset(c);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_COOKIEFILE, ""); /* cookies in memory only */
    curl_easy_setopt(c, CURLOPT_USERAGENT, DR_UA);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, follow ? 1L : 0L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 10L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    struct curl_slist *h = curl_slist_append(NULL, "Accept: application/json, text/html;q=0.9, */*;q=0.8");
    if (body) {
        char ct[96];
        snprintf(ct, sizeof ct, "Content-Type: %s", ctype);
        h = curl_slist_append(h, ct);
        curl_easy_setopt(c, CURLOPT_POSTFIELDS, body);
    }
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, cbuf_w);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
    long st = 0;
    if (curl_easy_perform(c) == CURLE_OK) {
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &st);
        char *u = NULL;
        if (eff && curl_easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &u) == CURLE_OK && u) *eff = str_dup(u);
        u = NULL;
        if (redir && curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &u) == CURLE_OK && u) *redir = str_dup(u);
    }
    curl_slist_free_all(h);
    return st;
}
static cJSON *graphql(CURL *c, const char *op, const char *query, cJSON *vars) {
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "operationName", op);
    cJSON_AddItemToObject(o, "variables", vars);
    cJSON_AddStringToObject(o, "query", query);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    CBuf b = {0};
    long st = lreq(c, DR_LOGIN "/graphql", "application/json", body, true, &b, NULL, NULL);
    /* the body has the password: overwrite it before it is freed */
    if (body) { memset(body, 0, strlen(body)); free(body); }
    cJSON *j = st == 200 && b.d ? cJSON_Parse(b.d) : NULL;
    free(b.d);
    return j;
}
static cJSON *gql_vars(const char *trans, const char *key, const char *val) {
    cJSON *v = cJSON_CreateObject();
    if (!key) { cJSON_AddStringToObject(v, "id", trans); return v; }
    cJSON *in = cJSON_AddObjectToObject(v, "input");
    cJSON_AddStringToObject(in, "transaction", trans);
    cJSON_AddStringToObject(in, key, val);
    return v;
}
static char *query_param(const char *url, const char *key) {
    const char *q = url ? strchr(url, '?') : NULL;
    size_t kl = strlen(key);
    for (const char *p = q; p && *p; p = strchr(p + 1, '&')) {
        if (!strncmp(p + 1, key, kl) && p[1 + kl] == '=') {
            const char *v = p + 2 + kl;
            size_t l = strcspn(v, "&#");
            return str_printf("%.*s", (int)l, v);
        }
    }
    return NULL;
}

typedef struct {
    Blk b;
    char email[256], pw[256];
    char err[240];
    bool ok;
    int signout;
} LoginJob;
static void login_fail(LoginJob *j, const char *msg) { if (!j->err[0]) snprintf(j->err, sizeof j->err, "%s", msg); }
static void login_run(Blk *bb) {
    LoginJob *j = (LoginJob *)bb;
    CURL *c = curl_easy_init();
    if (!c) { login_fail(j, T("Cannot reach DR - check the network")); return; }
    uint8_t rnd[48], dig[32];
    char ver[72], chal[48];
    rand_bytes(rnd, sizeof rnd);
    b64url(rnd, sizeof rnd, ver);
    sha256(ver, strlen(ver), dig);
    b64url(dig, sizeof dig, chal);
    char *state = str_printf("{\"code_verifier\":\"%s\",\"logonRedirectPath\":\"/\",\"optout\":false}", ver);
    char *es = url_encode(state), *er = url_encode(DR_CALLBACK), *esc = url_encode("openid roles tracking profile email offline_access");
    char *url = str_printf(DR_LOGIN "/oidc/authorize?client_id=%s&code_challenge=%s&code_challenge_method=S256&redirect_uri=%s&state=%s&response_type=code&scope=%s",
                           DR_CLIENT_ID, chal, er, es, esc);
    free(state); free(es); free(esc);
    CBuf b = {0};
    char *eff = NULL, *trans = NULL, *href = NULL, *code = NULL;
    cJSON *t = NULL;
    long st = lreq(c, url, NULL, NULL, true, &b, &eff, NULL);
    free(url);
    free(b.d);
    /* .../transactions/<id>: the login's transaction */
    if (st == 200 && eff) {
        char *q = strchr(eff, '?');
        if (q) *q = 0;
        char *sl = strrchr(eff, '/');
        if (sl && sl[1] && strstr(eff, "/transactions/")) trans = str_dup(sl + 1);
    }
    if (!trans) { login_fail(j, st ? T("DR's login did not answer as expected") : T("Cannot reach DR - check the network")); goto out; }

    cJSON *r = graphql(c, "T", "query T($id: ID!) { transaction(id: $id) { __typename } }", gql_vars(trans, NULL, NULL));
    cJSON_Delete(r);
    r = graphql(c, "I", "mutation I($input: IdentificationInput!) { identify(input: $input) { __typename ... on Error { code message } } }",
                gql_vars(trans, "email", j->email));
    const char *tn = jv(cJSON_GetObjectItem(cJSON_GetObjectItem(r, "data"), "identify"), "__typename");
    if (tn && strstr(tn, "Unrecognized")) login_fail(j, T("There is no DR account with that e-mail"));
    else if (!tn) login_fail(j, T("DR's login did not answer as expected"));
    cJSON_Delete(r);
    if (j->err[0]) goto out;
    r = graphql(c, "A", "mutation A($input: AuthenticationInput!) { authenticate(input: $input) { __typename ... on Error { code message } ... on AuthenticatedAuthenticationTransaction { href } } }",
                gql_vars(trans, "password", j->pw));
    memset(j->pw, 0, sizeof j->pw); /* not needed any more */
    cJSON *au = cJSON_GetObjectItem(cJSON_GetObjectItem(r, "data"), "authenticate");
    href = json_dup(au, "href");
    if (!href) {
        const char *m = jv(au, "message");
        tlog("drtv: login refused (%s)", jv(au, "__typename") ? jv(au, "__typename") : "no reply");
        login_fail(j, m && *m ? m : T("Wrong e-mail or password"));
    }
    cJSON_Delete(r);
    if (!href) goto out;
    /* follow the redirects by hand until DR sends us to the callback with ?code= */
    char *next = str_dup(href);
    for (int i = 0; i < 12 && next && !code; i++) {
        if (!strncmp(next, DR_CALLBACK, strlen(DR_CALLBACK))) { code = query_param(next, "code"); break; }
        CBuf hb = {0};
        char *redir = NULL;
        lreq(c, next, NULL, NULL, false, &hb, NULL, &redir);
        free(hb.d);
        free(next);
        next = redir;
    }
    free(next);
    if (!code) { login_fail(j, T("DR's login did not answer as expected")); goto out; }
    char *ec = url_encode(code), *ev = url_encode(ver);
    char *form = str_printf("client_id=%s&redirect_uri=%s&code_verifier=%s&code=%s&grant_type=authorization_code", DR_CLIENT_ID, er, ev, ec);
    free(ec); free(ev);
    long ts = 0;
    t = oidc_token(form, &ts);
    free(form);
    if (!t) { login_fail(j, T("DR's login did not answer as expected")); goto out; }
    /* signed out or Back pressed meanwhile (F16, audit 9/11): the new tokens are never used or saved */
    SDL_LockMutex(fetch_mu);
    int sg = SDL_GetAtomicInt(&signout_a);
    bool gone = j->signout != sg;
    bool ok = false;
    if (!gone) {
        ok = tokens_exchange(t, sg);
        const char *rt = jv(t, "refresh_token");
        if (ok && rt && *rt) login_write(rt, sg);
        if (j->signout != SDL_GetAtomicInt(&signout_a)) gone = true;
    }
    if (gone) { /* Back in the moment between: undo what this job stored */
        if (ok) {
            login_wipe();
            tokens_clear();
        }
        SDL_UnlockMutex(fetch_mu);
        goto out;
    }
    SDL_UnlockMutex(fetch_mu);
    if (!ok) { login_fail(j, T("DR's login did not answer as expected")); goto out; }
    j->ok = true;
out:
    memset(j->pw, 0, sizeof j->pw);
    cJSON_Delete(t);
    free(eff); free(trans); free(href); free(code); free(er);
    curl_easy_cleanup(c);
}
static void login_release(Blk *bb) {
    LoginJob *j = (LoginJob *)bb;
    memset(j, 0, sizeof *j);
    free(j);
}

typedef struct { Dr *v; char email[256]; } LoginAsk;
static void login_pw_done(void *ud, const char *pw) {
    LoginAsk *a = ud;
    Dr *v = a->v;
    if (!pw || !*pw || v != live) { free(a); return; }
    LoginJob *j = xcalloc(1, sizeof *j);
    j->b.run = login_run;
    j->b.release = login_release;
    snprintf(j->email, sizeof j->email, "%s", a->email);
    snprintf(j->pw, sizeof j->pw, "%s", pw);
    j->signout = SDL_GetAtomicInt(&signout_a);
    free(a);
    if (!blk_wait(&j->b, T("Signing in to DR…"))) {
        /* Back: the login still running must not finish in the background (signed in while the menu says not) */
        signout_bump();
        app_toast("%s", T("Sign-in cancelled"));
        return;
    }
    if (j->ok) {
        cfg_set("drtv_user", j->email);
        SDL_SetAtomicInt(&login_lost, 0);
        app_toast("%s", T("Signed in to DR"));
        if (v == live) {
            build_side(v);
            if (v->view == V_DETAIL || v->view == V_BROWSE || v->view == V_SEARCH) { /* signing in to watch something: stay there */
                Focus f;
                focus_capture(&f, v);
                load_view(v);
                v->restore = f;
                v->restoring = true;
            } else go(v, V_HOME, "/", "", false);
        }
    } else {
        app_toast(T("Sign-in failed: %s"), j->err[0] ? j->err : T("unknown error"));
    }
    blk_release(&j->b);
}
static void login_email_done(void *ud, const char *email) {
    Dr *v = ud;
    if (!email || v != live) return;
    char *e = str_dup(email);
    str_trim(e);
    if (!*e || !strchr(e, '@')) {
        if (*e) app_toast("%s", T("That does not look like an e-mail address"));
        free(e);
        return;
    }
    LoginAsk *a = xcalloc(1, sizeof *a);
    a->v = v;
    snprintf(a->email, sizeof a->email, "%s", e);
    free(e);
    keyboard_open(T("Your DR password"), "", true, login_pw_done, a);
}
static void start_login(Dr *v) { keyboard_open(T("Your DR account's e-mail"), "", false, login_email_done, v); }

static void dev_init(void);
/* sign out / uninstall: everything about the account and what was watched goes */
static void drtv_forget(void) {
    dr_signout++;
    dr_gen++;
    signout_bump();
    char *p = app_file("progress.json");
    wipe_file(p);
    free(p);
    cJSON_Delete(prog);
    prog = NULL;
    ditem_free(&again_it);
    home_clear();
    unlink(LIVE_M3U);
    if (tok_mu) tokens_clear();
    cfg_set("drtv_user", "");
    cfg_set("drtv_device", ""); /* a new anonymous device next time */
    login_lock();
    dev_id[0] = 0;
    SDL_SetAtomicInt(&login_lost, 0);
    login_unlock();
    if (live) dev_init(); /* the app is still open: the anonymous token needs a device */
    wipe_session_traces();
    if (live) { live->nback = 0; build_side(live); }
}
static void logout_cb(void *ud, bool yes) {
    Dr *v = ud;
    if (!yes) return;
    drtv_forget();
    app_toast("%s", T("Signed out of DR"));
    if (v == live) go(v, V_HOME, "/", "", false);
}

/* ---------- screen ---------- */
enum { M_HOME, M_LIVE, M_CATS, M_AZ, M_KIDS, M_SEARCH, M_MYLIST, M_LOGIN, M_LOGOUT };
static void build_side(Dr *v) {
    side_clear(&v->side);
    snprintf(v->side.subtitle, sizeof v->side.subtitle, "%s", signed_in() ? dr_user() : "");
    int n = 0;
#define ADD(label, icon, gap, id) (n = side_add(&v->side, label, icon, gap), v->side_map[n] = (id))
    ADD(T("Home"), ICON_STAR, false, M_HOME);
    ADD(T("Live TV"), ICON_TV, false, M_LIVE);
    ADD(T("Categories"), ICON_FOLDER, false, M_CATS);
    ADD(T("A-Z"), ICON_FILM, false, M_AZ);
    ADD(T("Kids"), ICON_PLAY, false, M_KIDS);
    ADD(T("Search"), ICON_SEARCH, false, M_SEARCH);
    if (signed_in()) {
        ADD(T("My list"), ICON_CHECK, false, M_MYLIST);
        ADD(T("Sign out"), ICON_LOCK, true, M_LOGOUT);
    } else if (can_login()) {
        ADD(T("Sign in"), ICON_LOCK, true, M_LOGIN);
    }
#undef ADD
    (void)n;
}

static void search_kb_done(void *ud, const char *q) {
    Dr *v = ud;
    if (!q || v != live) return;
    char *t = str_dup(q);
    str_trim(t);
    if (*t) {
        char *h = str_printf(T("Search: %s"), t);
        go(v, V_SEARCH, t, h, v->view != V_HOME && v->view != V_LIVE && v->view != V_SEARCH);
        free(h);
    }
    free(t);
}
static void open_search(Dr *v) { keyboard_open(T("Search DRTV"), "", false, search_kb_done, v); }

static void side_activate(Dr *v, int item) {
    int id = item >= 0 && item < 16 ? v->side_map[item] : M_HOME;
    if (id != M_SEARCH && id != M_LOGIN && id != M_LOGOUT) v->side.active = item;
    switch (id) {
    case M_HOME: go(v, V_HOME, "/", "", false); break;
    case M_LIVE: go(v, V_LIVE, "", T("Live TV"), false); break;
    case M_CATS: go(v, V_BROWSE, "/kategorier", T("Categories"), false); break;
    case M_AZ: go(v, V_BROWSE, "/kategorier/a-aa", T("A-Z"), false); break;
    case M_KIDS: go(v, V_BROWSE, "/ramasjang_a-aa", T("Kids"), false); break;
    case M_SEARCH: open_search(v); break;
    case M_MYLIST: go(v, V_MYLIST, "", T("My list"), false); break;
    case M_LOGIN: start_login(v); break;
    case M_LOGOUT:
        confirm_open(T("Sign out of DR?"), T("What you have watched on this box is forgotten too."), T("Sign out"), T("Cancel"), logout_cb, v);
        break;
    }
}

static void open_item(Dr *v, const DItem *t) {
    switch (t->kind) {
    case K_EPISODE:
    case K_MOVIE:
        if (t->kind == K_MOVIE && t->path && v->view != V_DETAIL) { go(v, V_DETAIL, t->path, t->title, true); return; }
        play_item(v, t, false);
        return;
    case K_SEASON:
    case K_SHOW:
        if (t->path) go(v, V_DETAIL, t->path, t->title, true);
        return;
    case K_CHANNEL:
        for (int c = 0; c < N_CHANNELS; c++)
            if (t->id && (!strcmp(t->id, CHANNELS[c].id) || !strcmp(t->id, CHANNELS[c].slug))) { play_live(v, c); return; }
        app_toast("%s", T("The channel could not be started"));
        return;
    case K_LINK:
        if (t->path) go(v, V_BROWSE, t->path, t->title, true);
        return;
    }
}

static void drtv_init(void);
static void dev_init(void) {
    if (!dev_id[0]) {
        char id[40];
        const char *d = cfg_get("drtv_device", "");
        if (strlen(d) == 36) snprintf(id, sizeof id, "%s", d);
        else {
            uint8_t r[16];
            rand_bytes(r, sizeof r);
            r[6] = (r[6] & 0x0f) | 0x40;
            r[8] = (r[8] & 0x3f) | 0x80;
            snprintf(id, sizeof id, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                     r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10], r[11], r[12], r[13], r[14], r[15]);
            cfg_set("drtv_device", id);
        }
        login_lock();
        snprintf(dev_id, sizeof dev_id, "%s", id);
        login_unlock();
    }
}
static void dr_enter(Screen *s) {
    Dr *v = s->st;
    live = v;
    drtv_init();
    side_init(&v->side, "DRTV", ICON_TV, DR_RED);
    build_side(v);
    v->restoring = false;
    go(v, V_HOME, "/", "", false);
}
static void dr_resume(Screen *s) { live = s->st; }
static void dr_destroy(Screen *s) {
    Dr *v = s->st;
    rows_clear(v);
    if (live == v) live = NULL;
    dr_gen++;
    prog_save();
    free(v);
    free(s);
}

static float row_card_w(const Row *r) { return r->big ? BIG_W : TILE_W; }
static float row_card_h(const Row *r) { return r->big ? BIG_H : TILE_H; }
static float row_h(const Row *r) { return 56 + row_card_h(r) + (r->big ? 120 : 96); }
static float rows_top(const Dr *v) { return v->view == V_DETAIL ? DETAIL_TOP : v->heading[0] ? 220 : 150; }
static float scroll_target(const Dr *v) {
    if (v->view == V_DETAIL && (v->d_focus || v->row == 0)) return 0; /* the first row fits under the header */
    float y = 0; /* the focused row where the first row starts (the heading shows on the first row) */
    for (int i = 0; i < v->row && i < v->nrows; i++) y += row_h(&v->rows[i]);
    if (v->view == V_DETAIL) y += rows_top(v) - 150;
    return y > 0 ? y : 0;
}

static void dr_update(Screen *s, float dt) {
    Dr *v = s->st;
    side_update(&v->side, dt);
    v->scroll = anim_to(v->scroll, scroll_target(v), dt, 12);
    lazy_tick(v);
    if (v->view == V_LIVE && !v->loading && app_time() - v->live_loaded > 60) { v->loading = true; dr_gen++; load_live(v); }
    if (SDL_GetAtomicInt(&login_lost)) {
        login_lock();
        SDL_SetAtomicInt(&login_lost, 0);
        login_unlock();
        login_wipe();
        cfg_set("drtv_user", "");
        build_side(v);
        app_toast("%s", T("Your DR login has expired - sign in again"));
    }
}

static void draw_chip(const char *txt, float x, float y, Color bg) {
    float w = text_width(F_BOLD, 16, txt) + 18;
    fill_rrect(x, y, w, 28, 6, bg);
    text_draw(F_BOLD, 16, x + w / 2, y + 5, C_TEXT, AL_CENTER, txt);
}
static void draw_card(const Row *r, const DItem *t, float x, float y, bool f) {
    float w = row_card_w(r), h = row_card_h(r);
    float fa = ui_focus(t, f), sc = 1 + 0.07f * fa, ww = w * sc, hh = h * sc, xx = x - (ww - w) / 2, yy = y - (hh - h) / 2;
    ui_focus_under(xx, yy, ww, hh, 12, fa);
    fill_rrect(xx, yy, ww, hh, 12, C_SURFACE);
    Image *im = t->img ? img_get(t->img) : NULL;
    if (!im || !img_draw_cover(im, xx, yy, ww, hh, 12, 1)) {
        fill_rrect(xx, yy, ww, hh, 12, color_mix(C_SURFACE, DR_RED, 0.3f));
        text_draw_wrap(F_SEMI, 24, xx + 18, yy + 20, ww - 36, 3, 30, C_TEXT2, t->title ? t->title : "");
    }
    if (fa < 0.999f) fill_rrect(xx, yy, ww, hh, 12, RGBA(0, 0, 0, (unsigned char)(70 * (1 - fa))));
    if (t->kind == K_CHANNEL) {
        draw_chip("LIVE", xx + 12, yy + 12, DR_RED);
    } else if (t->kind == K_SEASON || t->kind == K_SHOW) {
        draw_chip(T("SERIES"), xx + 12, yy + 12, RGBA(0, 0, 0, 180));
    }
    if (t->prog > 0.01) {
        float bw = ww - 24;
        fill_rect(xx + 12, yy + hh - 12, bw, 5, RGBA(255, 255, 255, 80));
        fill_rect(xx + 12, yy + hh - 12, bw * (float)(t->prog > 1 ? 1 : t->prog), 5, DR_RED);
    }
    ui_focus_over(xx, yy, ww, hh, 12, fa);
    float ls = r->big ? 36 : 30;
    text_draw_clip(F_SEMI, r->big ? 26 : 22, x, y + h + 14, w, f ? C_TEXT : C_TEXT2, AL_LEFT, t->title ? t->title : "");
    if (t->sub) text_draw_clip(F_REG, r->big ? 21 : 19, x, y + h + 14 + ls, w, C_TEXT2, AL_LEFT, t->sub);
    if (t->next) text_draw_clip(F_REG, r->big ? 21 : 19, x, y + h + 14 + ls * 2 - 4, w, C_TEXT3, AL_LEFT, t->next);
}

static void draw_rows(Dr *v, bool focus_rows) {
    float x0 = SIDE_W + 60;
    float y = rows_top(v) - v->scroll;
    for (int i = 0; i < v->nrows; i++) {
        Row *r = &v->rows[i];
        float h = row_h(r);
        if (y + h >= 100 && y <= UI_H) {
            text_draw_clip(F_BOLD, 32, x0, y, UI_W - x0 - 60, C_TEXT, AL_LEFT, r->title);
            float cw = row_card_w(r) + GAP;
            int vis = (int)((UI_W - x0) / cw);
            if (vis < 1) vis = 1;
            if (i == v->row) {
                if (v->col < r->off) r->off = v->col;
                if (v->col > r->off + vis - 2) r->off = v->col - (vis - 2);
                if (r->off > r->n - vis + 1) r->off = r->n - vis + 1;
                if (r->off < 0) r->off = 0;
            }
            if (!r->n && r->loading) draw_spinner(x0 + 40, y + 56 + row_card_h(r) / 2, 18, C_TEXT3);
            for (int k = 0; k <= vis && r->off + k < r->n; k++) {
                int idx = r->off + k;
                draw_card(r, &r->it[idx], x0 + k * cw, y + 56, focus_rows && i == v->row && idx == v->col);
            }
        }
        y += h;
    }
}

static void draw_detail(Dr *v) {
    float x0 = SIDE_W + 60;
    float off = v->scroll;
    if (v->d_img) {
        Image *im = img_get(v->d_img);
        float iw = UI_W * 0.62f, ih = iw * 9.0f / 16.0f, ix = UI_W - iw;
        if (im) img_draw_cover(im, ix, -off, iw, ih, 0, 1);
        fill_hgrad(ix, -off, iw * 0.45f, ih, C_BG, RGBA(C_BG.r, C_BG.g, C_BG.b, 0));
        fill_vgrad(ix, ih * 0.55f - off, iw, ih * 0.45f + 2, RGBA(C_BG.r, C_BG.g, C_BG.b, 0), C_BG);
    }
    float y = 160 - off;
    text_draw_clip(F_TITLE, 56, x0, y, UI_W * 0.55f, C_TEXT, AL_LEFT, v->d_title ? v->d_title : v->heading);
    if (v->d_meta && *v->d_meta) text_draw_clip(F_SEMI, 24, x0, y + 78, UI_W * 0.5f, C_TEXT2, AL_LEFT, v->d_meta);
    if (v->d_desc) text_draw_wrap(F_REG, 24, x0, y + 122, UI_W * 0.42f, 4, 34, C_TEXT2, v->d_desc);
    if (v->d_nbtn) {
        char resume[96];
        const char *labels[2];
        double pos = prog_pos(v->d_play.id);
        if (v->d_nbtn == 2) {
            char d[32];
            fmt_duration(pos, d, sizeof d);
            snprintf(resume, sizeof resume, T("Resume from %s"), d);
            labels[0] = resume;
            labels[1] = T("Start over");
        } else {
            labels[0] = T("Play");
        }
        float bw = 0;
        for (int i = 0; i < v->d_nbtn; i++) { /* the same widths as draw_buttons */
            float w = text_width(F_SEMI, 28, labels[i]) + 90;
            bw += (w < 260 ? 260 : w) + (i ? 30 : 0);
        }
        draw_buttons(x0 + bw / 2, y + 290, labels, v->d_nbtn, v->d_focus && !v->side.open ? v->d_btn : -1);
        /* which episode Play starts */
        if (v->d_play.title && v->d_play.kind == K_EPISODE)
            text_draw_clip(F_REG, 22, x0, y + 380, UI_W * 0.5f, C_TEXT3, AL_LEFT, v->d_play.title);
    }
}

static void dr_draw(Screen *s) {
    Dr *v = s->st;
    draw_background();
    draw_topbar(NULL);
    float x0 = SIDE_W + 60, cx = x0 + (UI_W - x0) / 2;
    bool cf = !v->side.open;
    if (v->view == V_DETAIL) {
        clip_push(SIDE_W, 0, UI_W, UI_H - 70);
        draw_detail(v);
        clip_pop();
    }
    clip_push(SIDE_W, 120, UI_W, UI_H - 190); /* under the top bar, above the key bar */
    if (v->view != V_DETAIL && v->heading[0]) text_draw_clip(F_TITLE, 44, x0, 130 - v->scroll, UI_W - x0 - 60, C_TEXT, AL_LEFT, v->heading);
    draw_rows(v, cf && !(v->view == V_DETAIL && v->d_focus));
    clip_pop();
    if (v->loading && !v->nrows && !(v->view == V_DETAIL && v->d_title)) draw_spinner(cx, UI_H / 2, 30, C_TEXT);
    else if (!v->nrows && !v->d_nbtn && v->msg[0]) {
        /* U2: centered under the icon, and Try again (OK) */
        draw_icon(ICON_TV, cx, UI_H / 2 - 90, 90, DR_RED);
        text_wrap_centered(F_REG, 28, cx - 480, UI_H / 2, 960, 4, 40, C_TEXT2, v->msg);
        const char *b[1] = {T("Try again")};
        draw_buttons(cx, UI_H / 2 + 180, b, 1, cf ? 0 : -1);
    }
    bool chan = v->nrows && v->row < v->nrows && v->col < v->rows[v->row].n && v->rows[v->row].it[v->col].kind == K_CHANNEL;
    { /* help line instead of a button bar (STATUS 104): OK, and ← for the side menu */
        const char *ok_l = chan ? T("Watch") : T("Open");
        draw_hint(x0, UI_H - 62, "OK", ok_l);
        draw_hint(x0 + text_width(F_SEMI, 20, "OK") + 30 + text_width(F_REG, 22, ok_l) + 44, UI_H - 62, "←", T("Menu and search"));
    }
    side_draw(&v->side);
}

static bool dr_input(Screen *s, const InputEvent *ev) {
    Dr *v = s->st;
    int act;
    v->restoring = false; /* the user has taken over: late rows must not move the cursor */
    if (side_input(&v->side, ev, &act)) {
        if (act >= 0) side_activate(v, act);
        return true;
    }
    if (ev->a == A_MENU) { side_open(&v->side); return true; }
    if (ev->a == A_SEARCH) { open_search(v); return true; }
    if (ev->a == A_CHAR) {
        char init[8];
        ch_text(ev->ch, init);
        keyboard_open(T("Search DRTV"), init, false, search_kb_done, v);
        return true;
    }
    if (ev->a == A_BACK) {
        if (go_back(v)) return true;
        if (v->view != V_HOME) { v->side.active = 0; go(v, V_HOME, "/", "", false); return true; }
        return false;
    }
    /* an empty screen with a message: OK = Try again (loads the same page again) */
    if (!v->nrows && !v->d_nbtn && v->msg[0] && !v->loading && (ev->a == A_OK || ev->a == A_LEFT)) {
        if (ev->a == A_LEFT) side_open(&v->side);
        else if (!ev->repeat) load_view(v);
        return true;
    }
    /* the buttons on the detail page */
    if (v->view == V_DETAIL && v->d_focus) {
        switch (ev->a) {
        case A_LEFT:
            if (v->d_btn > 0) v->d_btn--;
            else side_open(&v->side);
            return true;
        case A_RIGHT: if (v->d_btn + 1 < v->d_nbtn) v->d_btn++; return true;
        case A_DOWN:
            if (v->nrows) { v->d_focus = false; v->row = 0; v->col = 0; return true; }
            return false;
        case A_UP: return true;
        case A_OK: case A_PLAY: case A_PLAYPAUSE:
            if (!ev->repeat && v->d_has_play) {
                DItem t;
                ditem_copy(&t, &v->d_play);
                play_item(v, &t, v->d_btn == 1);
                ditem_free(&t);
            }
            return true;
        default: return false;
        }
    }
    if (!v->nrows) {
        if (ev->a == A_LEFT) { side_open(&v->side); return true; }
        return false;
    }
    Row *r = &v->rows[v->row];
    switch (ev->a) {
    case A_UP:
        if (v->row > 0) { v->row--; v->col = v->rows[v->row].off < v->rows[v->row].n ? v->rows[v->row].off : 0; }
        else if (v->view == V_DETAIL && v->d_nbtn) v->d_focus = true;
        return true;
    case A_DOWN:
        if (v->row + 1 >= v->nrows) return false; /* the key bar */
        v->row++;
        v->col = v->rows[v->row].off < v->rows[v->row].n ? v->rows[v->row].off : 0;
        return true;
    case A_LEFT:
        if (v->col > 0) v->col--;
        else side_open(&v->side);
        return true;
    case A_RIGHT: if (v->col + 1 < r->n) v->col++; return true;
    case A_OK: case A_PLAY: case A_PLAYPAUSE:
        if (!ev->repeat && v->col < r->n) {
            DItem t;
            ditem_copy(&t, &r->it[v->col]); /* the rows can change while it plays */
            open_item(v, &t);
            ditem_free(&t);
        }
        return true;
    default: return false;
    }
}

static Screen *drtv_screen(void) {
    Screen *s = xcalloc(1, sizeof *s);
    Dr *v = xcalloc(1, sizeof *v);
    s->name = "drtv";
    s->st = v;
    s->enter = dr_enter;
    s->resume = dr_resume;
    s->update = dr_update;
    s->draw = dr_draw;
    s->input = dr_input;
    s->destroy = dr_destroy;
    return s;
}

/* ---------- the app (see NotaApp in tv.h) ---------- */
static void drtv_init(void) {
    if (!tok_mu) tok_mu = SDL_CreateMutex();
    if (!fetch_mu) fetch_mu = SDL_CreateMutex();
    if (!login_mu) login_mu = SDL_CreateMutex();
    dev_init();
}

/* the row on the home screen: what you can continue (the positions saved on this box, newest first) */
#define HOME_MAX 12
static HomeItem home_rows[HOME_MAX];
static int n_home;
static void home_clear(void) {
    for (int i = 0; i < n_home; i++) {
        free(home_rows[i].title); free(home_rows[i].subtitle); free(home_rows[i].image); free(home_rows[i].key); free(home_rows[i].logo);
    }
    memset(home_rows, 0, sizeof home_rows);
    n_home = 0;
}
static void drtv_row_refresh(void) {
    home_clear();
    cJSON **e;
    int k = prog_sorted(&e);
    for (int i = 0; i < k && n_home < HOME_MAX; i++) {
        HomeItem *h = &home_rows[n_home++];
        h->title = json_dup(e[i], "title");
        if (!h->title) h->title = str_dup("DRTV");
        h->subtitle = json_dup(e[i], "sub");
        h->image = img_sized(jv(e[i], "img"), 1920, 1080); /* fills the screen */
        h->key = str_printf("dr:%s", e[i]->string);
        double d = json_num(e[i], "dur");
        h->progress = d > 0 ? json_num(e[i], "pos") / d : 0;
    }
    free(e);
}
static int drtv_row(HomeItem **items) {
    *items = home_rows;
    return n_home;
}
static void drtv_row_open(const HomeItem *it, int idx) {
    (void)idx;
    if (!it->key || strncmp(it->key, "dr:", 3) || !id_ok(it->key + 3)) return;
    prog_load();
    cJSON *e = cJSON_GetObjectItem(prog, it->key + 3);
    DItem t = {0};
    t.kind = K_EPISODE;
    t.id = str_dup(it->key + 3);
    t.title = e ? json_dup(e, "title") : str_dup(it->title);
    t.sub = e ? json_dup(e, "sub") : NULL;
    t.img = e ? json_dup(e, "img") : NULL;
    t.path = e ? json_dup(e, "path") : NULL;
    drtv_init();
    play_vod(NULL, &t, false); /* from where you stopped */
    ditem_free(&t);
    drtv_row_refresh();
}
static void act_logout(void) { app_ask_signout("DRTV", drtv_forget); }
static const char *dr_signed_out(void) { return signed_in() ? NULL : ITEM_HIDDEN; }
static const Item dr_items[] = {
    {N_("Sign out of DRTV"), IT_ACTION, .action = act_logout, .help = N_("Deletes the DR login and what you have watched from this box"),
     .locked = dr_signed_out},
};
const NotaApp nota_app = {
    NOTA_API, "drtv", "DRTV", N_("DR's live channels, and programmes with a free DR account"), APP_VERSION, 36, 0,
    ICON_TV, {214, 22, 52, 255}, {118, 10, 28, 255}, {255, 255, 255, 255},
    .open = drtv_screen, .init = drtv_init, .forget = drtv_forget,
    .settings = dr_items, .n_settings = sizeof dr_items / sizeof dr_items[0],
    .row_title = N_("Continue watching"), .shelf_label = N_("CONTINUE IN DRTV"),
    .row = drtv_row, .row_refresh = drtv_row_refresh, .row_open = drtv_row_open,
};

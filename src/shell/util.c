/* NotaTV shell - helper functions: jobs, HTTP, configuration, strings */
#define _GNU_SOURCE /* pipe2 */
#include "shell.h"
#include <ctype.h>
#include <curl/curl.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <grp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---------- board ---------- */
int board_pi(void) {
    static int pi = -1;
    if (pi < 0) {
        /* compatible is a list of 0-separated strings, e.g. "raspberrypi,5-model-b\0brcm,bcm2712\0" */
        char c[256];
        size_t n = 0;
        FILE *f = fopen("/proc/device-tree/compatible", "rb");
        if (f) { n = fread(c, 1, sizeof c, f); fclose(f); }
        pi = memmem(c, n, "brcm,bcm2712", 12) ? 5 : memmem(c, n, "brcm,bcm2711", 12) ? 4 : 0;
    }
    return pi;
}

/* ---------- strenge ---------- */
char *str_dup(const char *s) { return s ? xstrdup(s) : NULL; }

/* a whole file as a 0-terminated string; NULL if it is missing, unreadable or larger than max bytes */
char *file_read_all(const char *path, long max) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    char *b = NULL;
    long n = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
    if (n >= 0 && n <= max && fseek(f, 0, SEEK_SET) == 0 && (b = malloc(n + 1))) {
        if (fread(b, 1, n, f) != (size_t)n) { free(b); b = NULL; }
        else b[n] = 0;
    }
    fclose(f);
    return b;
}

char *str_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *out = NULL;
    if (vasprintf(&out, fmt, ap) < 0) x_oom(0); /* never NULL (audit 11/11 B3): the callers do not check */
    va_end(ap);
    return out;
}

void str_trim(char *s) {
    if (!s) return;
    char *p = s;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (p != s) memmove(s, p, strlen(p) + 1);
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\n' || s[n - 1] == '\r')) s[--n] = 0;
}

char *fmt_duration(double secs, char *buf, size_t n) {
    if (secs < 0) secs = 0;
    int t = (int)secs;
    if (t >= 3600) snprintf(buf, n, "%d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60);
    else snprintf(buf, n, "%d:%02d", t / 60, t % 60);
    return buf;
}

/* ---------- jobs ----------
 * Three queues with their own threads, so fast API calls (login, Plex, Seerr) never wait
 * behind images or long downloads (EPG, playlists, YouTube searches). */
typedef struct Job { JobFn work, done; void *arg; struct Job *next; } Job;
typedef struct { Job *head, *tail; SDL_Condition *cond; } JobQueue;
static SDL_Mutex *jq_lock;
static JobQueue queues[JQ_COUNT];
static Job *done_head, *done_tail;
static SDL_Thread *workers[16];
static int n_workers;
static bool jobs_quit;

static int worker_main(void *u) {
    JobQueue *q = &queues[(intptr_t)u];
    /* background work (EPG, image decoding, network) must never hurt the UI's frame rate:
       lower priority for this thread (on Linux nice applies per thread) */
    errno = 0;
    if (setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), (intptr_t)u == JQ_SLOW ? 15 : 8) != 0 && errno)
        SDL_Log("jobs: kunne ikke sænke prioritet: %s", strerror(errno));
    for (;;) {
        SDL_LockMutex(jq_lock);
        while (!q->head && !jobs_quit) SDL_WaitCondition(q->cond, jq_lock);
        if (jobs_quit) { SDL_UnlockMutex(jq_lock); return 0; }
        Job *j = q->head;
        q->head = j->next;
        if (!q->head) q->tail = NULL;
        SDL_UnlockMutex(jq_lock);

        if (j->work) j->work(j->arg);

        SDL_LockMutex(jq_lock);
        j->next = NULL;
        if (done_tail) done_tail->next = j; else done_head = j;
        done_tail = j;
        SDL_UnlockMutex(jq_lock);
    }
}

void jobs_init(int n) {
    (void)n;
    static const int threads[JQ_COUNT] = {2, 3, 2}; /* fast, images, slow (the Pi 4 has 4 cores; before 3+4+3) */
    jq_lock = SDL_CreateMutex();
    for (int q = 0; q < JQ_COUNT; q++) {
        queues[q].cond = SDL_CreateCondition();
        for (int i = 0; i < threads[q] && n_workers < 16; i++)
            workers[n_workers++] = SDL_CreateThread(worker_main, "job", (void *)(intptr_t)q);
    }
}

void jobs_shutdown(void) {
    SDL_LockMutex(jq_lock);
    jobs_quit = true;
    for (int q = 0; q < JQ_COUNT; q++) SDL_BroadcastCondition(queues[q].cond);
    SDL_UnlockMutex(jq_lock);
    for (int i = 0; i < n_workers; i++) SDL_DetachThread(workers[i]);
}

void job_submit_q(JobQueueId qi, JobFn work, JobFn done, void *arg) {
    Job *j = xcalloc(1, sizeof *j);
    j->work = work; j->done = done; j->arg = arg;
    JobQueue *q = &queues[qi];
    SDL_LockMutex(jq_lock);
    if (qi == JQ_IMAGE) {
        /* images: newest first - what you are looking at now must not wait behind hundreds of old
           requests (e.g. channel logos from a slow server) */
        j->next = q->head;
        q->head = j;
        if (!q->tail) q->tail = j;
    } else {
        if (q->tail) q->tail->next = j; else q->head = j;
        q->tail = j;
    }
    SDL_SignalCondition(q->cond);
    SDL_UnlockMutex(jq_lock);
}

void job_submit(JobFn work, JobFn done, void *arg) { job_submit_q(JQ_FAST, work, done, arg); }

void jobs_pump(void) {
    SDL_LockMutex(jq_lock);
    Job *list = done_head;
    done_head = done_tail = NULL;
    SDL_UnlockMutex(jq_lock);
    while (list) {
        Job *n = list->next;
        if (list->done) list->done(list->arg);
        free(list);
        list = n;
    }
}

/* ---------- HTTP ---------- */
/* Shared DNS cache, TLS sessions and connections across all requests and threads: otherwise
   a DNS lookup and a new TLS handshake are made for every single image - and a DNS server that now and
   then does not answer then costs 5 s each time (measured on the Pi against Plex). */
static CURLSH *g_share, *g_ck_share; /* g_ck_share: like g_share + shared cookies (the Seerr session) */
static SDL_AtomicInt g_ck_loaded;
static SDL_Mutex *g_share_lock[CURL_LOCK_DATA_LAST];

static void share_lock(CURL *h, curl_lock_data d, curl_lock_access a, void *u) { SDL_LockMutex(g_share_lock[d]); }
static void share_unlock(CURL *h, curl_lock_data d, void *u) { SDL_UnlockMutex(g_share_lock[d]); }

/* sharing the connection pool between threads that run at the same time is only safe since libcurl's connection
   pool was rewritten (8.10): with an older libcurl (Ubuntu 24.04 has 8.5) image threads crashed inside
   curl_easy_perform now and then (found by the sanitizer test, A6). The box has a newer one and keeps sharing. */
static bool share_connections(void) {
    const curl_version_info_data *v = curl_version_info(CURLVERSION_NOW);
    return v && v->version_num >= 0x080a00;
}

void http_init(void) {
    curl_global_init(CURL_GLOBAL_DEFAULT);
    for (int i = 0; i < CURL_LOCK_DATA_LAST; i++) g_share_lock[i] = SDL_CreateMutex();
    g_share = curl_share_init();
    curl_share_setopt(g_share, CURLSHOPT_LOCKFUNC, share_lock);
    curl_share_setopt(g_share, CURLSHOPT_UNLOCKFUNC, share_unlock);
    curl_share_setopt(g_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
    curl_share_setopt(g_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
    bool conn = share_connections();
    if (conn) curl_share_setopt(g_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_CONNECT);
    else SDL_Log("http: libcurl %s - connections are not shared between threads", curl_version_info(CURLVERSION_NOW)->version);
    /* cookies must be shared in memory: with only a jar file, parallel calls read an old copy
       and overwrite the new login cookie when they finish (Seerr: "Signing in…" and 401) */
    g_ck_share = curl_share_init();
    curl_share_setopt(g_ck_share, CURLSHOPT_LOCKFUNC, share_lock);
    curl_share_setopt(g_ck_share, CURLSHOPT_UNLOCKFUNC, share_unlock);
    curl_share_setopt(g_ck_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_COOKIE);
    curl_share_setopt(g_ck_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
    curl_share_setopt(g_ck_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
    if (conn) curl_share_setopt(g_ck_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_CONNECT);
}

/* limits: http/https only (also on redirects - no file://, ftp:// etc. from a malicious server),
   replies in memory max 64 MB (big IPTV playlists), files max 1 GB */
#define HTTP_MAX_MEM (64u << 20)
#define HTTP_MAX_FILE (1024LL << 20)

static CURL *http_handle(void) {
    CURL *c = curl_easy_init();
    if (!c) return NULL;
    if (g_share) {
        curl_easy_setopt(c, CURLOPT_SHARE, g_share);
        curl_easy_setopt(c, CURLOPT_DNS_CACHE_TIMEOUT, 600L);
    }
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
    return c;
}

static size_t pow2_at_least(size_t n) {
    size_t c = 16384;
    while (c < n) c <<= 1;
    return c;
}
static size_t write_cb(char *ptr, size_t sz, size_t nm, void *ud) {
    HttpBuf *b = ud;
    size_t n = sz * nm;
    if (b->len + n > HTTP_MAX_MEM) return 0; /* aborts the transfer */
    /* the buffer grows in powers of two (at least 16 KB), so a 50 MB playlist is not copied thousands of times.
       HttpBuf has no capacity field (apps use it), but the size is always pow2(len + 1): */
    size_t cap = b->data ? pow2_at_least(b->len + 1) : 0, need = b->len + n + 1;
    if (need > cap) {
        char *nd = realloc(b->data, pow2_at_least(need));
        if (!nd) return 0;
        b->data = nd;
    }
    memcpy(b->data + b->len, ptr, n);
    b->len += n;
    b->data[b->len] = 0;
    return n;
}

/* sign-out: the cookies shared in memory (http_request_cookies) are dropped, and the jar file is read again the
   next time - so an old session is never sent along or written back to the file */
void http_cookies_forget(void) {
    if (!g_ck_share) return;
    CURL *c = curl_easy_init();
    if (c) {
        curl_easy_setopt(c, CURLOPT_SHARE, g_ck_share);
        curl_easy_setopt(c, CURLOPT_COOKIELIST, "ALL");
        curl_easy_cleanup(c);
    }
    SDL_SetAtomicInt(&g_ck_loaded, 0);
}

bool http_request(const char *method, const char *url, const char *const *headers,
                  const char *body, HttpBuf *out, long timeout_s) {
    return http_request_cookies(method, url, headers, body, out, timeout_s, NULL);
}

/* a header that says nothing about who is asking (may follow a redirect to another server) */
static bool header_plain(const char *h) {
    static const char *const ok[] = {"Accept:", "Accept-Language:", "Accept-Encoding:", "Content-Type:", "User-Agent:", "Range:", "Origin:", "Referer:", NULL};
    for (int i = 0; ok[i]; i++) if (!strncasecmp(h, ok[i], strlen(ok[i]))) return true;
    return false;
}
/* scheme://host:port of an address (without a login in it) */
static bool same_server(const char *a, const char *b) {
    CURLU *u[2] = {curl_url(), curl_url()};
    char *p[2][3] = {{0}};
    const CURLUPart part[3] = {CURLUPART_SCHEME, CURLUPART_HOST, CURLUPART_PORT};
    bool same = u[0] && u[1] && !curl_url_set(u[0], CURLUPART_URL, a, 0) && !curl_url_set(u[1], CURLUPART_URL, b, 0);
    for (int i = 0; i < 2 && same; i++)
        for (int k = 0; k < 3 && same; k++) same = !curl_url_get(u[i], part[k], &p[i][k], CURLU_DEFAULT_PORT);
    same = same && !strcasecmp(p[0][1], p[1][1]);
    /* the same host is also the same server when it only asks for https instead of http */
    if (same && (strcasecmp(p[0][0], p[1][0]) || strcmp(p[0][2], p[1][2])))
        same = !strcasecmp(p[0][0], "http") && !strcasecmp(p[1][0], "https");
    for (int i = 0; i < 2; i++) { for (int k = 0; k < 3; k++) curl_free(p[i][k]); curl_url_cleanup(u[i]); }
    return same;
}

bool http_request_cookies(const char *method, const char *url, const char *const *headers,
                          const char *body, HttpBuf *out, long timeout_s, const char *cookie_jar) {
    memset(out, 0, sizeof *out);
    CURL *c = http_handle();
    if (!c) return false;
    struct curl_slist *hl = NULL, *plain = NULL;
    bool secret = false; /* the headers have a login in them (X-Plex-Token, Authorization ...) */
    for (int i = 0; headers && headers[i]; i++) {
        hl = curl_slist_append(hl, headers[i]);
        if (header_plain(headers[i])) plain = curl_slist_append(plain, headers[i]);
        else secret = true;
    }
    curl_easy_setopt(c, CURLOPT_URL, url);
    /* an https request may not be redirected to http: the headers (tokens such as X-Plex-Token) would be sent in clear */
    if (!strncasecmp(url, "https://", 8)) curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    /* curl sends our own headers along to wherever it is redirected: with a login in them we follow by hand (below) */
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, secret ? 0L : 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 8L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, timeout_s);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_USERAGENT, "NotaTV/" TV_VERSION);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
    if (hl) curl_easy_setopt(c, CURLOPT_HTTPHEADER, hl);
    if (method && strcmp(method, "GET") != 0) curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method);
    if (cookie_jar) {
        if (g_ck_share) curl_easy_setopt(c, CURLOPT_SHARE, g_ck_share);
        /* the jar file is only loaded the first time; after that the shared cookies in memory are the truth */
        bool first = !g_ck_share || SDL_CompareAndSwapAtomicInt(&g_ck_loaded, 0, 1);
        curl_easy_setopt(c, CURLOPT_COOKIEFILE, first ? cookie_jar : "");
        curl_easy_setopt(c, CURLOPT_COOKIEJAR, cookie_jar);
    }
    if (body) curl_easy_setopt(c, CURLOPT_POSTFIELDS, body);
    else if (method && strcmp(method, "POST") == 0) curl_easy_setopt(c, CURLOPT_POSTFIELDS, "");
    CURLcode rc = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &out->status);
    char *at = secret ? str_dup(url) : NULL;
    for (int hop = 0; secret && rc == CURLE_OK && out->status >= 300 && out->status < 400; hop++) {
        char *next = NULL;
        curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &next);
        if (!next) break; /* 304 and the like: an answer, not a redirect */
        if (hop == 8) { rc = CURLE_TOO_MANY_REDIRECTS; break; }
        next = str_dup(next);
        if (!strncasecmp(at, "https://", 8) && strncasecmp(next, "https://", 8)) { free(next); rc = CURLE_UNSUPPORTED_PROTOCOL; break; }
        if (!same_server(at, next)) curl_easy_setopt(c, CURLOPT_HTTPHEADER, plain); /* another server: the login stays here */
        if (out->status == 303 || ((out->status == 301 || out->status == 302) && method && !strcmp(method, "POST"))) {
            curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, (char *)NULL); /* the answer is fetched, the body is not sent again */
            curl_easy_setopt(c, CURLOPT_HTTPGET, 1L);
        }
        free(at);
        at = next;
        curl_easy_setopt(c, CURLOPT_URL, at);
        free(out->data);
        memset(out, 0, sizeof *out);
        rc = curl_easy_perform(c);
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &out->status);
    }
    free(at);
    if (debug_log_on()) {
        double t = 0;
        curl_easy_getinfo(c, CURLINFO_TOTAL_TIME, &t);
        char *lu = log_url(url);
        SDL_Log("http: %s %s -> %ld, %zu bytes, %.2f s%s%s", method ? method : "GET", lu, out->status, out->len, t,
                rc != CURLE_OK ? ", " : "", rc != CURLE_OK ? curl_easy_strerror(rc) : "");
        free(lu);
    }
    curl_easy_cleanup(c);
    curl_slist_free_all(hl);
    curl_slist_free_all(plain);
    if (rc != CURLE_OK) {
        { char *lu = log_url(url); SDL_Log("http: %s fejlede: %s", lu, curl_easy_strerror(rc)); free(lu); }
        return false;
    }
    return true;
}

bool http_get(const char *url, const char *const *headers, HttpBuf *out) {
    return http_request("GET", url, headers, NULL, out, 30);
}

static size_t file_cb(char *ptr, size_t sz, size_t nm, void *ud) { return fwrite(ptr, sz, nm, ud); }

bool http_download_ua(const char *url, const char *path, long timeout_s, const char *ua) {
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s.part", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    CURL *c = http_handle();
    if (!c) { fclose(f); unlink(tmp); return false; }
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_MAXREDIRS, 8L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, timeout_s);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_USERAGENT, ua ? ua : "NotaTV/" TV_VERSION);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, file_cb);
    curl_easy_setopt(c, CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)HTTP_MAX_FILE);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, f);
    /* a copy is there already: only fetched again if it changed on the server (304 = keep it) */
    struct stat old;
    bool have_old = stat(path, &old) == 0 && old.st_size > 0;
    if (have_old) {
        curl_easy_setopt(c, CURLOPT_TIMECONDITION, (long)CURL_TIMECOND_IFMODSINCE);
        curl_easy_setopt(c, CURLOPT_TIMEVALUE_LARGE, (curl_off_t)old.st_mtime);
    }
    CURLcode rc = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    long unmet = 0;
    curl_easy_getinfo(c, CURLINFO_CONDITION_UNMET, &unmet);
    if (debug_log_on()) {
        double t = 0;
        curl_easy_getinfo(c, CURLINFO_TOTAL_TIME, &t);
        char *lu = log_url(url);
        SDL_Log("http: download %s -> %ld, %.2f s", lu, status, t);
        free(lu);
    }
    curl_easy_cleanup(c);
    bool saved = fclose(f) == 0; /* the last part is written here: false on a full disk */
    if (have_old && rc == CURLE_OK && (status == 304 || unmet)) { /* not changed: the copy is kept as it is */
        unlink(tmp); /* (its time is not touched: caches made from it go by that time) */
        return true;
    }
    /* status 0 = no HTTP at all (file:// in tests); only accepted for a URL that is not http(s) */
    bool ok = saved && rc == CURLE_OK && (status == 200 || (status == 0 && strncmp(url, "http", 4)));
    if (ok) ok = rename(tmp, path) == 0;
    else {
        { char *lu = log_url(url); SDL_Log("download %s fejlede (%s, %ld)", lu, curl_easy_strerror(rc), status); free(lu); }
        unlink(tmp);
    }
    return ok;
}

bool http_download(const char *url, const char *path, long timeout_s) {
    return http_download_ua(url, path, timeout_s, NULL);
}

void http_free(HttpBuf *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
}

/* percent encoding like curl_easy_escape (everything except A-Z a-z 0-9 - . _ ~), but without creating a
 * CURL handle per call - it is used for every visible poster in every frame (Plex) */
char *url_encode(const char *s) {
    static const char hex[] = "0123456789ABCDEF";
    if (!s) s = "";
    char *r = malloc(strlen(s) * 3 + 1), *w = r;
    if (!r) return str_dup("");
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
            *p == '-' || *p == '.' || *p == '_' || *p == '~') {
            *w++ = *p;
        } else {
            *w++ = '%';
            *w++ = hex[*p >> 4];
            *w++ = hex[*p & 15];
        }
    }
    *w = 0;
    return r;
}

/* ---------- configuration (key=value) ---------- */
typedef struct { char *k, *v; } Kv;
static Kv *cfg;
static int n_cfg;
/* background threads read the configuration: protect it with a lock, and never free old values
   (a thread may still hold a pointer to them - the number of changes is small) */
static SDL_Mutex *cfg_lock;
static char cfg_path[512];
static char g_data_dir[256];

const char *data_dir(void) { return g_data_dir; }

/* ---------- troubleshooting log ---------- */
static SDL_AtomicInt g_debug_log; /* read from worker threads (http) */
bool debug_log_on(void) { return SDL_GetAtomicInt(&g_debug_log) != 0; }
static char *log_path(const char *name, bool keep) {
    if (!keep) return str_printf("/tmp/%s", name);
    char *d = str_printf("%s/logs", data_dir());
    mkdir(d, 0700);
    char *p = str_printf("%s/%s", d, name);
    free(d);
    return p;
}
const char *mpv_log_path(void) {
    static char p[512];
    char *l = log_path("mpv.log", debug_log_on());
    snprintf(p, sizeof p, "%s", l);
    free(l);
    return p;
}
void debug_log_apply(void) {
    bool on = cfg_int("debug_log", 0) != 0;
    SDL_SetAtomicInt(&g_debug_log, on);
    /* the user interface's own log: on the box (stderr goes to /tmp/tvshell.log or the kept log) it moves along */
    char cur[512] = "";
    ssize_t n = readlink("/proc/self/fd/2", cur, sizeof cur - 1);
    if (n <= 0) return;
    cur[n] = 0;
    char *keep = log_path("tvshell.log", true), *tmp = log_path("tvshell.log", false);
    const char *want = on ? keep : tmp;
    if ((!strcmp(cur, keep) || !strcmp(cur, tmp)) && strcmp(cur, want)) {
        if (on) { /* the previous kept log becomes .1 (it may tell about a crash before a restart) */
            char *old = str_printf("%s.1", keep);
            rename(keep, old);
            free(old);
        }
        fflush(stderr);
        fflush(stdout);
        if (freopen(want, "a", stderr)) dup2(fileno(stderr), 1);
        SDL_Log("troubleshooting log %s (NotaTV %s)", on ? "on" : "off", TV_VERSION);
    }
    free(keep);
    free(tmp);
}

static void mkdirs(const char *p) {
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", p);
    for (char *s = tmp + 1; *s; s++)
        if (*s == '/') { *s = 0; mkdir(tmp, 0755); *s = '/'; }
    mkdir(tmp, 0755);
}

void cfg_load(void) {
    if (!cfg_lock) cfg_lock = SDL_CreateMutex();
    const char *d = getenv("TVSHELL_DATA");
    snprintf(g_data_dir, sizeof g_data_dir, "%s", d ? d : "/data/notatv");
    mkdirs(g_data_dir);
    snprintf(cfg_path, sizeof cfg_path, "%s/notatv.conf", g_data_dir);
    for (int i = 0; i < n_cfg; i++) { free(cfg[i].k); free(cfg[i].v); }
    free(cfg);
    cfg = NULL;
    n_cfg = 0;
    FILE *f = fopen(cfg_path, "r");
    if (!f) return;
    /* getline, not a fixed buffer: a longer line split in two would make its tail a setting of its own
       (e.g. "...apps_url=http://..." at the end of a long playlist address from the phone page) */
    char *line = NULL;
    size_t lcap = 0;
    while (getline(&line, &lcap, f) >= 0) {
        char *eq = strchr(line, '=');
        if (!eq || line[0] == '#') continue;
        *eq = 0;
        char *v = eq + 1;
        size_t n = strlen(v);
        while (n && (v[n - 1] == '\n' || v[n - 1] == '\r')) v[--n] = 0;
        str_trim(line);
        cfg = xrealloc(cfg, sizeof(Kv) * (n_cfg + 1));
        cfg[n_cfg].k = xstrdup(line);
        cfg[n_cfg].v = xstrdup(v);
        n_cfg++;
    }
    free(line);
    fclose(f);
}

const char *cfg_get(const char *key, const char *def) {
    const char *r = def;
    SDL_LockMutex(cfg_lock);
    for (int i = 0; i < n_cfg; i++)
        if (strcmp(cfg[i].k, key) == 0) { r = cfg[i].v; break; }
    SDL_UnlockMutex(cfg_lock);
    return r;
}

int cfg_int(const char *key, int def) {
    const char *v = cfg_get(key, NULL);
    return v && *v ? atoi(v) : def;
}

/* The file is written at once (helper scripts read it), but the slow part on an SD card - fsync, 10-200 ms - runs
   in a thread about a second later, so the main thread and readers of cfg_lock never wait for it. */
static SDL_AtomicInt cfg_dirty, cfg_generation; /* generation: counted up on every change (callers cache) */
static int cfg_sync_thread(void *arg) {
    (void)arg;
    for (;;) {
        SDL_Delay(1000);
        if (!SDL_CompareAndSwapAtomicInt(&cfg_dirty, 1, 0)) continue;
        int fd = open(cfg_path, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) { fsync(fd); close(fd); }
        fd = open(g_data_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC); /* the rename */
        if (fd >= 0) { fsync(fd); close(fd); }
    }
    return 0;
}
static void cfg_save(void) {
    static bool started;
    if (!started) {
        started = true;
        SDL_Thread *t = SDL_CreateThread(cfg_sync_thread, "cfg-sync", NULL);
        if (t) SDL_DetachThread(t);
    }
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.tmp", cfg_path);
    FILE *f = fopen(tmp, "w");
    if (!f) { SDL_Log("kan ikke gemme %s: %s", cfg_path, strerror(errno)); return; }
    for (int i = 0; i < n_cfg; i++) fprintf(f, "%s=%s\n", cfg[i].k, cfg[i].v);
    bool ok = fflush(f) == 0;
    ok = fclose(f) == 0 && ok;
    if (ok) rename(tmp, cfg_path);
    else unlink(tmp); /* disk full: keep the old file */
    SDL_SetAtomicInt(&cfg_dirty, 1);
    SDL_AddAtomicInt(&cfg_generation, 1);
}
int cfg_gen(void) { return SDL_GetAtomicInt(&cfg_generation); }
/* at shutdown/restart: what was saved reaches the card now */
void cfg_flush(void) {
    if (!SDL_CompareAndSwapAtomicInt(&cfg_dirty, 1, 0)) return;
    int fd = open(cfg_path, O_RDONLY | O_CLOEXEC);
    if (fd >= 0) { fsync(fd); close(fd); }
}

/* the configuration is stored as "key=value" per line: a newline in a value (e.g. from the phone's
 * web page, %0A) could otherwise add a new setting like ssh_enabled=1 */
static void cfg_set_clean(const char *key, const char *val);
#define CFG_MAX_VAL 16384 /* longer values are cut (no setting needs more; the phone page sends at most 2 KB per field) */
static char *cfg_clean(const char *s) {
    char *o = strndup(s, CFG_MAX_VAL);
    for (unsigned char *p = (unsigned char *)o; *p; p++)
        if (*p < 0x20 || *p == 0x7f) *p = ' ';
    return o;
}

/* PV3 (audit 9/11): a replaced or removed value cannot be freed at once - another thread may be reading it (see
   cfg_lock) - so tokens and passwords stayed in memory until a restart. Now each old value is kept here and zeroed
   a minute later (cfg_reap, from the main loop): a reader that still holds it then sees "", never freed memory. */
#define CFG_RETIRE_MAX 64
static struct { char *p; Uint64 t; } cfg_retired[CFG_RETIRE_MAX];
static int n_retired;
static void cfg_wipe(char *p) {
    volatile char *v = p;
    for (size_t i = 0, n = strlen(p); i < n; i++) v[i] = 0;
}
static void cfg_retire(char *p) { /* with cfg_lock held */
    if (!p) return;
    if (n_retired == CFG_RETIRE_MAX) { /* full: the oldest is zeroed now */
        cfg_wipe(cfg_retired[0].p);
        memmove(cfg_retired, cfg_retired + 1, sizeof cfg_retired[0] * (CFG_RETIRE_MAX - 1));
        n_retired--;
    }
    cfg_retired[n_retired].p = p;
    cfg_retired[n_retired].t = SDL_GetTicks();
    n_retired++;
}
void cfg_reap(void) {
    if (!n_retired || !cfg_lock) return; /* almost always: nothing to do, no lock */
    Uint64 now = SDL_GetTicks();
    SDL_LockMutex(cfg_lock);
    int k = 0;
    for (int i = 0; i < n_retired; i++) {
        if (now - cfg_retired[i].t >= 60000) cfg_wipe(cfg_retired[i].p); /* the memory itself is never freed */
        else cfg_retired[k++] = cfg_retired[i];
    }
    n_retired = k;
    SDL_UnlockMutex(cfg_lock);
}

void cfg_set(const char *key_in, const char *val_in) {
    if (!val_in) val_in = "";
    char *key = cfg_clean(key_in), *val = cfg_clean(val_in);
    for (char *p = key; *p; p++) if (*p == '=') *p = '_';
    cfg_set_clean(key, val);
    free(key);
    free(val);
}

static void cfg_set_clean(const char *key, const char *val) {
    SDL_LockMutex(cfg_lock);
    for (int i = 0; i < n_cfg; i++)
        if (strcmp(cfg[i].k, key) == 0) {
            if (strcmp(cfg[i].v, val) != 0) {
                char *old = cfg[i].v;
                cfg[i].v = xstrdup(val); /* the old value is never freed (see cfg_lock), but zeroed in a minute */
                cfg_retire(old);
                cfg_save();
            }
            SDL_UnlockMutex(cfg_lock);
            return;
        }
    /* a new array instead of realloc, so readers that are iterating do not hit freed memory */
    Kv *n = malloc(sizeof(Kv) * (n_cfg + 1));
    if (!n) { SDL_Log("cfg: ingen hukommelse til %s", key); SDL_UnlockMutex(cfg_lock); return; }
    if (n_cfg) memcpy(n, cfg, sizeof(Kv) * n_cfg);
    n[n_cfg].k = xstrdup(key);
    n[n_cfg].v = xstrdup(val);
    cfg = n;
    n_cfg++;
    cfg_save();
    SDL_UnlockMutex(cfg_lock);
}

/* remove a setting (the default applies again) - e.g. an app's settings when it is uninstalled */
void cfg_unset(const char *key) {
    SDL_LockMutex(cfg_lock);
    for (int i = 0; i < n_cfg; i++)
        if (strcmp(cfg[i].k, key) == 0) {
            /* a new array (the old one and the strings are leaked on purpose, like cfg_set: readers may hold them) */
            Kv *n = xmalloc(sizeof(Kv) * (n_cfg > 1 ? n_cfg - 1 : 1));
            int k = 0;
            for (int j = 0; j < n_cfg; j++) if (j != i) n[k++] = cfg[j];
            cfg_retire(cfg[i].v); /* zeroed in a minute (PV3) */
            cfg = n;
            n_cfg = k;
            cfg_save();
            break;
        }
    SDL_UnlockMutex(cfg_lock);
}

void cfg_set_int(const char *key, int v) {
    char b[32];
    snprintf(b, sizeof b, "%d", v);
    cfg_set(key, b);
}

/* ---------- systemkald ---------- */
const char *helper_path(void) {
    const char *e = getenv("TVSHELL_HELPERS");
    return e ? e : "/usr/libexec/notatv";
}

char *run_capture(const char *cmd) {
    FILE *p = popen(cmd, "r");
    if (!p) return str_dup("");
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf) { pclose(p); return str_dup(""); }
    size_t n;
    while ((n = fread(buf + len, 1, cap - len - 1, p)) > 0) {
        len += n;
        if (cap - len < 1024) {
            char *nb = realloc(buf, cap * 2);
            if (!nb) break; /* out of memory: what was read so far */
            buf = nb;
            cap *= 2;
        }
    }
    buf[len] = 0;
    pclose(p);
    return buf;
}

/* URL for log files without secrets: values of token/password parameters and Xtream paths
 * (/live|movie|series/<user>/<pass>/...) are replaced by "***". malloc'ed. */
/* a copy of a setting's value (cfg_get's pointer can be freed by cfg_set on another thread) */
static void cfg_copy(const char *key, char *out, size_t n) {
    SDL_LockMutex(cfg_lock);
    out[0] = 0;
    for (int i = 0; i < n_cfg; i++)
        if (strcmp(cfg[i].k, key) == 0) { snprintf(out, n, "%s", cfg[i].v); break; }
    SDL_UnlockMutex(cfg_lock);
}

/* every occurrence of secret in s (in place) becomes "***" */
static void mask_all(char *s, const char *secret) {
    size_t l = strlen(secret);
    if (l < 3) return; /* too short to tell apart from ordinary text */
    for (char *p = strstr(s, secret); p; p = strstr(p + 3, secret)) {
        memcpy(p, "***", 3);
        memmove(p + 3, p + l, strlen(p + l) + 1);
    }
}

/* An Xtream stream address has the login in its path: /live|movie|series|timeshift/<user>/<password>/..., or the
 * short /<user>/<password>/<number>[.ts] with nothing to go by but its shape. path = from the first / after the host
 * to end (no query). true = the login is from *from to *to ("<user>/<password>"). */
bool url_path_login(const char *path, const char *end, const char **from, const char **to) {
    static const char *const kinds[] = {"/live/", "/movie/", "/series/", "/timeshift/", NULL};
    const char *seg = NULL;
    int after = 1; /* what follows the login: the stream, and for timeshift also how long and from when */
    for (const char *p = path; p < end && !seg; p++)
        for (int i = 0; kinds[i] && !seg; i++)
            if ((size_t)(end - p) > strlen(kinds[i]) && !strncmp(p, kinds[i], strlen(kinds[i]))) { seg = p + strlen(kinds[i]); after = i == 3 ? 3 : 1; }
    bool shrt = !seg;
    if (shrt) { if (path >= end || *path != '/') return false; seg = path + 1; }
    const char *s1 = memchr(seg, '/', (size_t)(end - seg));
    const char *s2 = s1 ? memchr(s1 + 1, '/', (size_t)(end - s1 - 1)) : NULL;
    if (!s2 || s1 == seg || s2 == s1 + 1) return false;
    if (shrt) { /* the last part must be a number, with or without .ts/.m3u8/... */
        const char *d = s2 + 1;
        while (d < end && isdigit((unsigned char)*d)) d++;
        if (d == s2 + 1) return false;
        if (d < end && *d == '.') { d++; while (d < end && isalnum((unsigned char)*d)) d++; }
        if (d != end) return false;
    }
    if (!shrt) /* a password with a / in it: everything up to the stream belongs to the login */
        for (const char *e = end; after > 0 && e > s2;)
            if (*--e == '/' && --after == 0) s2 = e;
    *from = seg;
    *to = s2;
    return true;
}

char *log_url(const char *url) {
    if (!url) return str_dup("(null)");
    static const char *keys[] = {"x-plex-token", "token", "api_key", "apikey", "password", "pass", "username", "user", "auth", NULL};
    size_t n = strlen(url);
    char *o = malloc(2 * n + 64), *w = o; /* each masking can make the text at most 1.5x longer */
    if (!o) return str_dup("(url)");
    const char *p = url, *q = strchr(url, '?');
    /* user:password@ in the address (M3U links often have it) */
    const char *sch = strstr(url, "://");
    if (sch && (!q || sch < q)) {
        const char *host = sch + 3, *hend = host + strcspn(host, "/?#");
        const char *at = memchr(host, '@', (size_t)(hend - host));
        if (at) {
            memcpy(w, url, (size_t)(host - url)); w += host - url;
            memcpy(w, "***@", 4); w += 4;
            p = at + 1;
        }
    }
    /* path: Xtream credentials */
    const char *end = q ? q : url + n, *from, *to;
    const char *path = sch && sch < end ? memchr(sch + 3, '/', (size_t)(end - sch - 3)) : url;
    if (path && path >= p && url_path_login(path, end, &from, &to)) {
        memcpy(w, p, (size_t)(from - p)); w += from - p;
        memcpy(w, "***/***", 7); w += 7;
        p = to;
    }
    memcpy(w, p, (size_t)(end - p)); w += end - p;
    p = end;
    /* query */
    while (*p) {
        *w++ = *p++; /* '?' or '&' */
        const char *eq = strchr(p, '='), *amp = strchr(p, '&');
        if (!amp) amp = p + strlen(p);
        bool secret = false;
        if (eq && eq < amp)
            for (int i = 0; keys[i]; i++)
                if ((size_t)(eq - p) == strlen(keys[i]) && !strncasecmp(p, keys[i], (size_t)(eq - p))) secret = true;
        if (secret) {
            memcpy(w, p, (size_t)(eq - p + 1)); w += eq - p + 1;
            memcpy(w, "***", 3); w += 3;
        } else {
            memcpy(w, p, (size_t)(amp - p)); w += amp - p;
        }
        p = amp;
    }
    *w = 0;
    /* Live TV (Xtream): the saved login wherever else it is */
    static const char *const cred_keys[] = {"xtream_pass", "xtream_user", NULL};
    for (int i = 0; cred_keys[i]; i++) {
        char v[256];
        cfg_copy(cred_keys[i], v, sizeof v);
        if (v[0]) mask_all(o, v);
    }
    return o;
}

/* like run_capture, but without a shell: argv[0] is run directly (execvp), so arguments from the network
 * (URLs, video ids) are never interpreted as shell code. stderr is thrown away. */
char *run_capture_argv(const char *const *argv) {
    int fd[2];
    if (pipe2(fd, O_CLOEXEC) < 0) return str_dup("");
    pid_t pid = fork();
    if (pid < 0) { close(fd[0]); close(fd[1]); return str_dup(""); }
    if (pid == 0) {
        dup2(fd[1], STDOUT_FILENO);
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) { dup2(dn, STDIN_FILENO); dup2(dn, STDERR_FILENO); }
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(fd[1]);
    size_t cap = 4096, len = 0;
    char *buf = xmalloc(cap);
    ssize_t n;
    while (buf && (n = read(fd[0], buf + len, cap - len - 1)) != 0) {
        if (n < 0) { if (errno == EINTR) continue; break; }
        len += n;
        if (cap - len < 1024) {
            char *nb = realloc(buf, cap * 2);
            if (!nb) break;
            buf = nb;
            cap *= 2;
        }
    }
    if (!buf) { close(fd[0]); while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {} return str_dup(""); }
    buf[len] = 0;
    close(fd[0]);
    while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    return buf;
}

void proc_stop(int pid, int *status, int ms) {
    if (pid <= 0) return;
    int st = 0;
    kill(pid, SIGTERM);
    for (int t = 0; t < ms; t += 50) {
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid || (r < 0 && errno != EINTR)) { if (status) *status = st; return; }
        usleep(50000);
    }
    SDL_Log("proc_stop: %d did not stop on SIGTERM, SIGKILL", pid);
    kill(pid, SIGKILL);
    while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
    if (status) *status = st;
}

int run_cmd(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *cmd = NULL;
    if (vasprintf(&cmd, fmt, ap) < 0) { va_end(ap); return -1; }
    va_end(ap);
    int rc = system(cmd);
    free(cmd);
    return WIFEXITED(rc) ? WEXITSTATUS(rc) : -1;
}

/* Language: the config key language (en/da/de/es/fr); none saved = English. (Up to 1.0.11 a box with the setup
 * done but no language was taken for an old pre-language WispOS box and switched to Danish - but the setup guide
 * did not save English when it was already active, so boxes set up in English turned Danish after a restart.) */
void lang_init(void) {
    const char *l = cfg_get("language", "");
    if (!i18n_load(asset_dir(), *l ? l : "en")) SDL_Log("sprog: kunne ikke indlæse %s", l);
    setenv("NOTATV_LANG", i18n_lang(), 1); /* tvmoon and mpv's OSD script read the same language file */
}

/* Message from a helper script (English): "Text" or "Text with %s\037arg1\037arg2" (up to 3 %s).
 * Translated and filled in; the last line is used if there are several. Ring buffer: valid for a while. */
const char *tr_msg(const char *msg) {
    static char ring[4][512];
    static int ri;
    if (!msg) return "";
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", msg);
    size_t n = strlen(tmp);
    while (n && (tmp[n - 1] == '\n' || tmp[n - 1] == ' ')) tmp[--n] = 0;
    char *line = strrchr(tmp, '\n');
    line = line ? line + 1 : tmp;
    const char *a[3] = {"", "", ""};
    char *sep = strchr(line, '\037');
    bool args = sep != NULL;
    for (int i = 0; i < 3 && sep; i++) {
        *sep = 0;
        a[i] = sep + 1;
        sep = strchr(sep + 1, '\037');
    }
    if (sep) *sep = 0;
    char *out = ring[ri++ & 3];
    const char *fmt = T(line);
    bool ok = args; /* only %s and %% in the format, and at most as many %s as there are arguments (3) */
    int ns = 0;
    for (const char *p = fmt; ok && (p = strchr(p, '%')); p += 2)
        if ((p[1] != 's' && p[1] != '%') || (p[1] == 's' && ++ns > 3)) ok = false;
    if (ok) snprintf(out, 512, fmt, a[0], a[1], a[2]);
    else if (args || fmt != line) snprintf(out, 512, "%s", args ? line : fmt);
    else { /* not found: translate the parts "a · b · text: value" one by one (only the text before the colon) */
        out[0] = 0;
        for (char *seg = line, *nx; seg; seg = nx) {
            nx = strstr(seg, "·"); /* the whole UTF-8 character (strtok would split on single bytes) */
            if (nx) { *nx = 0; nx += strlen("·"); }
            while (*seg == ' ') seg++;
            size_t sl = strlen(seg);
            while (sl && seg[sl - 1] == ' ') seg[--sl] = 0;
            size_t ol = strlen(out);
            if (ol) { snprintf(out + ol, 512 - ol, " · "); ol = strlen(out); }
            const char *t = T(seg);
            char *colon = t == seg ? strstr(seg, ": ") : NULL;
            if (colon) {
                *colon = 0;
                snprintf(out + ol, 512 - ol, "%s: %s", T(seg), colon + 2); /* the value (e.g. a network name) is not translated */
            } else snprintf(out + ol, 512 - ol, "%s", t);
        }
    }
    return out;
}

/* the default subtitle/audio language follows the UI language (until the user chooses):
 * Danish = Danish subtitles and Danish audio first; English = English audio and no subtitles */
const char *lang_media_default(const char *key) {
    bool da = !strcmp(i18n_lang(), "da");
    if (!strcmp(key, "sub_lang")) return da ? "da,dan,dk,en,eng" : "no-subs";
    if (!strcmp(key, "audio_lang")) return da ? "da,dan,en,eng" : "en,eng";
    return NULL;
}

/* ---------- signing out: nothing of the account is left behind ---------- */
/* small files are overwritten with zeros first, then deleted */
void wipe_file(const char *path) {
    struct stat st;
    /* a symlink is only removed: its target is never overwritten */
    if (lstat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 && st.st_size <= (1 << 20)) {
        int fd = open(path, O_WRONLY | O_NOFOLLOW | O_CLOEXEC);
        if (fd >= 0) {
            static const char z[4096];
            for (off_t n = st.st_size; n > 0; n -= (off_t)sizeof z)
                if (write(fd, z, n > (off_t)sizeof z ? sizeof z : (size_t)n) < 0) break;
            fsync(fd);
            close(fd);
        }
    }
    unlink(path);
}
/* everything in a folder (and below), the folder itself stays */
void wipe_dir(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        struct stat st;
        if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode)) { wipe_dir(p); rmdir(p); }
        else wipe_file(p);
    }
    closedir(d);
}
/* as wipe_dir, but the file the open log points at stays and is only emptied */
static void wipe_dir_except(const char *dir, const char *keep) {
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        char p[1024];
        snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
        if (keep[0] && !strcmp(p, keep)) {
            /* the log is opened in append mode, so it can be emptied without being unlinked */
            int fd = open(p, O_WRONLY | O_TRUNC | O_CLOEXEC);
            if (fd >= 0) close(fd);
            continue;
        }
        struct stat st;
        if (lstat(p, &st) == 0 && S_ISDIR(st.st_mode)) { wipe_dir_except(p, keep); rmdir(p); }
        else wipe_file(p);
    }
    closedir(d);
}
/* leftovers in /tmp that can hold addresses, tokens or pictures from the account (mpv log, image cache, now playing) */
/* mpv as the user "media" (media_user=1, see mediarun.c): tvshell's files in /tmp that mpv reads (now playing,
   channels, posters, subtitles) get the group media and 0640. mediarun does the same when mpv starts; this is for
   files written during playback. */
void media_share_tmp(void) {
    static int gen = -1;
    static bool on;
    static gid_t gid;
    if (gen != cfg_gen()) {
        gen = cfg_gen();
        struct group *g = cfg_int("media_user", 1) ? getgrnam("media") : NULL;
        on = g != NULL;
        gid = g ? g->gr_gid : 0;
    }
    if (!on) return;
    static const char *const pats[] = {"/tmp/notatv-*.json", "/tmp/notatv-*.bgra", "/tmp/notatv-*.bgra.[1-9]", "/tmp/notatv-*.m3u", "/tmp/notatv-sub-*.srt", NULL};
    for (int i = 0; pats[i]; i++) {
        glob_t g;
        if (glob(pats[i], 0, NULL, &g) != 0) continue;
        for (size_t k = 0; k < g.gl_pathc; k++) {
            int fd = open(g.gl_pathv[k], O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
            struct stat st;
            if (fd >= 0 && fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_uid == 0 && (st.st_gid != gid || (st.st_mode & 0777) != 0640))
                if (fchown(fd, 0, gid) == 0) fchmod(fd, 0640);
            if (fd >= 0) close(fd);
        }
        globfree(&g);
    }
}

void wipe_session_traces(void) {
    /* titles removed from the home row: only those of the app that is being signed out (Settings and uninstalling name
       the app themselves). The other apps' stay hidden */
    if (*stats_current_app()) home_hidden_forget(stats_current_app());
    img_cache_clear();        /* the images in memory */
    wipe_dir("/tmp/tvimg");
    /* mpv-out.log holds the stream URLs with tokens (Plex/Jellyfin), the yt-dlp log searches, and the subtitle
       files and channel logos show what was watched */
    /* notatv-iptv.m3u has every Live TV stream address (with the Xtream login), notatv-chan.json the channels */
    static const char *const files[] = {"/tmp/mpv.log", "/tmp/mpv.log.1", "/tmp/mpv-out.log", "/tmp/yt-dlp-search.log",
                                        "/tmp/notatv-nowplaying.json", "/tmp/notatv-subs.json", "/tmp/notatv-poster-0.bgra", "/tmp/notatv-poster-1.bgra",
                                        "/tmp/notatv-poster-hdr-0.bgra", "/tmp/notatv-poster-hdr-1.bgra", "/tmp/notatv-iptv.m3u", "/tmp/notatv-chan.json",
                                        "/tmp/notatv-chan.json.part", "/tmp/notatv-media.m3u", "/tmp/uxplay.log",
                                        "/tmp/tvmoon.log", "/tmp/shairport-sync.log", NULL};
    for (int i = 0; files[i]; i++) wipe_file(files[i]);
    /* <data>/media/cookies-*: the copies of YouTube logins mediarun made for yt-dlp as the user media */
    static const char *const pats[] = {"/tmp/notatv-sub-*.srt", "/tmp/notatv-logo-*.bgra*", "/data/notatv/media/cookies-*", NULL};
    for (int i = 0; pats[i]; i++) {
        glob_t g;
        if (glob(pats[i], 0, NULL, &g) != 0) continue;
        for (size_t k = 0; k < g.gl_pathc; k++) wipe_file(g.gl_pathv[k]);
        globfree(&g);
    }
    /* the UI's own log is open right now: its old copies go, the open file is only emptied */
    glob_t g;
    if (glob("/tmp/tvshell.log*", 0, NULL, &g) == 0) {
        for (size_t k = 0; k < g.gl_pathc; k++)
            if (strcmp(g.gl_pathv[k], "/tmp/tvshell.log")) wipe_file(g.gl_pathv[k]);
        globfree(&g);
    }
    /* O_TRUNC is safe because tvshell is started with >> (see the session script): it always writes at the end */
    int lf = open("/tmp/tvshell.log", O_WRONLY | O_TRUNC | O_CLOEXEC);
    if (lf >= 0) close(lf);
    /* the kept troubleshooting logs (troubleshooting log on): the log stderr is writing to is only emptied */
    char cur[512] = "";
    ssize_t n = readlink("/proc/self/fd/2", cur, sizeof cur - 1);
    if (n > 0) cur[n] = 0;
    char logs[512];
    snprintf(logs, sizeof logs, "%s/logs", data_dir());
    wipe_dir_except(logs, cur);
    sync();
}

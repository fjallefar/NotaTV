/* NotaTV shell - problem reports (STATUS 123).
 *
 * Settings -> System -> "Send a problem report": the user may write what went wrong, sees what will be sent, and
 * only then is it sent to our Cloudflare Worker (server/stats):
 *   POST https://notatv-stats.notaapp.workers.dev/report  {"v","model","up","desc","log"}  ->  {"id":N}
 * What is sent: the description, the NotaTV version, the board (Raspberry Pi 4/5), the uptime and the last lines of
 * the user interface's log. The log is scrubbed here, before anything leaves the box: IP and MAC addresses, e-mail
 * addresses, the query part and logins of web addresses, key=value pairs whose name sounds secret (token, key,
 * password ...), and long runs of letters and digits (keys, tokens) are replaced. No settings, no box id.
 * The Worker stores no IP. TVSHELL_REPORT_URL overrides the address (testing against "wrangler dev"). */
#include "tv.h"
#include "vendor/cJSON.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define REPORT_URL "https://notatv-stats.notaapp.workers.dev/report"
#define LOG_PATH "/tmp/tvshell.log"
#define LOG_LINES 400
#define LOG_MAX 60000
#define BODY_MAX 70000 /* the Worker takes 72000 bytes */
#define BODY_PATH "/tmp/notatv-report.json"

static bool sending;
static char *pending_desc;

/* ---------- scrubbing ---------- */

/* name=value: a name that sounds secret. name: value only for real header/field names (otherwise log prefixes such
   as "input: ..." would be hidden) */
static bool secret_name(const char *name, size_t n, bool colon) {
    static const char *const words[] = {"token", "key", "pass", "secret", "auth", "cookie", "session", "sig", "pin",
                                        "code", "user", "login", "mail", NULL};
    static const char *const headers[] = {"authorization", "cookie", "set-cookie", "token", "password", "passwd",
                                          "apikey", "api_key", "api-key", "x-api-key", "x-plex-token", "x-emby-token",
                                          "x-mediabrowser-token", "access_token", "refresh_token", NULL};
    char low[64];
    if (n >= sizeof low) n = sizeof low - 1;
    for (size_t i = 0; i < n; i++) low[i] = (char)tolower((unsigned char)name[i]);
    low[n] = 0;
    if (colon) {
        for (int i = 0; headers[i]; i++) if (!strcmp(low, headers[i])) return true;
        return false;
    }
    for (int i = 0; words[i]; i++) if (strstr(low, words[i])) return true;
    return false;
}

static bool word_ch(char c) { return isalnum((unsigned char)c) || c == '_' || c == '-'; }
static bool b64_ch(char c) { return isalnum((unsigned char)c) || c == '_' || c == '-' || c == '+' || c == '/' || c == '='; }

/* hosts that are the same for everyone (a service), kept so the log says which service; any other host (the
   user's own server, a plex.direct name with the LAN address in it, an IP) becomes <host> */
static bool public_host(const char *h, size_t n) {
    static const char *const ok[] = {"plex.tv", "jellyfin.org", "github.com", "githubusercontent.com", "youtube.com",
                                     "googlevideo.com", "google.com", "dr.dk", "drtv.dk", "tv2.dk", "twitch.tv", "ttvnw.net",
                                     "energidataservice.dk", "elprisapi.dk", "openstreetmap.org", "opensubtitles.com",
                                     "workers.dev", "open-meteo.com", "apple.com", "musicbrainz.org", "raspberrypi.com",
                                     "debian.org", "immich.app", "radio-browser.info", NULL};
    char host[256];
    if (n >= sizeof host) return false;
    memcpy(host, h, n);
    host[n] = 0;
    char *c = strchr(host, ':');
    if (c) *c = 0;
    size_t hl = strlen(host);
    for (int i = 0; ok[i]; i++) {
        size_t l = strlen(ok[i]);
        if (hl >= l && !strcasecmp(host + hl - l, ok[i]) && (hl == l || host[hl - l - 1] == '.')) return true;
    }
    return false;
}

/* "name": value in JSON (also with escaped quotes): e = just after the name. The place of the value, 0 = not JSON */
static size_t json_value(const char *in, size_t e, size_t n) {
    size_t k = e;
    if (k < n && in[k] == '\\') k++;
    if (k >= n || (in[k] != '"' && in[k] != '\'')) return 0;
    k++;
    while (k < n && in[k] == ' ') k++;
    if (k >= n || in[k] != ':') return 0;
    k++;
    while (k < n && in[k] == ' ') k++;
    return k;
}

/* the length of an IPv6 address at p (0 = none): 8 groups, or fewer with "::". Not a time (12:34:56), not "::1" */
static size_t ipv6_len(const char *p) {
    size_t l = 0;
    int colons = 0, run = 0;
    bool dbl = false;
    for (; isxdigit((unsigned char)p[l]) || p[l] == ':'; l++) {
        if (p[l] == ':') { colons++; if (p[l + 1] == ':') dbl = true; run = 0; }
        else if (++run > 4) return 0;
    }
    if (l && p[l - 1] == ':' && !(l > 1 && p[l - 2] == ':')) { l--; colons--; } /* "address: text" */
    if (isalnum((unsigned char)p[l]) || p[l] == '_') return 0;
    if (p[l] == '.' && dbl) while (isdigit((unsigned char)p[l]) || (p[l] == '.' && isdigit((unsigned char)p[l + 1]))) l++; /* ::ffff:192.168.1.5 */
    if (!(dbl ? colons >= 2 && l > 3 : colons == 7)) return 0;
    return l;
}

/* a run of letters and digits as long as only keys and tokens are: s to e, split at . and / (a JWT is three such
   parts, and a token can be a part of a path) */
static bool has_key(const char *s, const char *e) {
    size_t digits = 0, alpha = 0, len = 0;
    for (; s < e; s++) {
        if (*s == '.' || *s == '/') { digits = alpha = len = 0; continue; }
        len++;
        if (isdigit((unsigned char)*s)) digits++;
        else if (isalpha((unsigned char)*s)) alpha++;
        if (len >= 24 && digits && alpha) return true;
    }
    return false;
}

/* appends to out (cap bytes), always 0-terminated */
static void put(char *out, size_t cap, size_t *o, const char *s, size_t n) {
    if (*o + n >= cap) n = cap - 1 - *o;
    memcpy(out + *o, s, n);
    *o += n;
    out[*o] = 0;
}

/* one line, scrubbed into out */
static void scrub_line(const char *in, char *out, size_t cap) {
    size_t o = 0, n = strlen(in);
    out[0] = 0;
    for (size_t i = 0; i < n && o + 1 < cap;) {
        const char *p = in + i;
        /* web address: keep scheme + host + path, drop the login (user:pass@) and the query (?...) */
        if (!strncmp(p, "://", 3)) {
            put(out, cap, &o, "://", 3);
            i += 3;
            size_t end = i;
            while (end < n && !isspace((unsigned char)in[end]) && in[end] != '"' && in[end] != '\'' && in[end] != '/') end++;
            size_t at = end;
            while (at > i && in[at - 1] != '@') at--;
            if (at == i) {
                /* "user:pa/ss@host": what follows the colon is not a port, so the login goes on after the "/" */
                size_t c = i;
                while (c < end && in[c] != ':' && in[c] != '[') c++;
                if (c < end && in[c] == ':' && c + 1 < end && !isdigit((unsigned char)in[c + 1])) {
                    size_t tok = end;
                    while (tok < n && !isspace((unsigned char)in[tok]) && in[tok] != '"' && in[tok] != '\'') tok++;
                    for (at = tok; at > i && in[at - 1] != '@';) at--;
                    if (at > i) for (end = at; end < tok && in[end] != '/';) end++;
                }
            }
            i = at; /* skip user:pass@ */
            size_t hl = end - i, colon = hl;
            size_t k0 = 0;
            if (in[i] == '[') while (k0 < hl && in[i + k0] != ']') k0++; /* [IPv6]:port */
            for (size_t k = k0; k < hl; k++) if (in[i + k] == ':') { colon = k; break; }
            if (!public_host(in + i, hl)) {
                put(out, cap, &o, "<host>", 6);
                i += colon; /* the port stays */
            }
            /* the login in the path of an Xtream stream address */
            size_t pe = end;
            while (pe < n && !isspace((unsigned char)in[pe]) && !strchr("\"'?#", in[pe])) pe++;
            const char *lf, *lt;
            if (end < pe && url_path_login(in + end, in + pe, &lf, &lt)) {
                put(out, cap, &o, in + i, (size_t)(lf - (in + i)));
                put(out, cap, &o, "<hidden>", 8);
                i = (size_t)(lt - in);
            }
            while (i < n && !isspace((unsigned char)in[i]) && in[i] != '"' && in[i] != '\'') {
                if (in[i] == '?' || in[i] == '#') {
                    put(out, cap, &o, "?…", strlen("?…"));
                    while (i < n && !isspace((unsigned char)in[i]) && in[i] != '"' && in[i] != '\'') i++;
                    break;
                }
                size_t f = i; /* one part of the path */
                while (f < n && b64_ch(in[f]) && in[f] != '/') f++;
                while (f < n && (b64_ch(in[f]) || in[f] == '.') && in[f] != '/') f++;
                if (f > i && has_key(in + i, in + f)) { put(out, cap, &o, "<hidden>", 8); i = f; continue; }
                size_t l = f > i ? f - i : 1;
                put(out, cap, &o, in + i, l);
                i += l;
            }
            continue;
        }
        /* IPv4 address */
        if (isdigit((unsigned char)*p) && (i == 0 || !isalnum((unsigned char)in[i - 1]))) {
            int a, b, c, d, len = 0;
            if (sscanf(p, "%3d.%3d.%3d.%3d%n", &a, &b, &c, &d, &len) == 4 && len > 0 && !isalnum((unsigned char)p[len])) {
                bool local = a == 127;
                put(out, cap, &o, local ? "127.x.x.x" : "x.x.x.x", local ? 9 : 7);
                i += (size_t)len;
                continue;
            }
        }
        /* MAC address xx:xx:xx:xx:xx:xx */
        if (n - i >= 17 && isxdigit((unsigned char)p[0]) && isxdigit((unsigned char)p[1]) && p[2] == ':') {
            bool mac = true;
            for (int k = 0; k < 17 && mac; k++)
                mac = (k % 3 == 2) ? p[k] == ':' : isxdigit((unsigned char)p[k]) != 0;
            if (mac) { put(out, cap, &o, "xx:xx:xx:xx:xx:xx", 17); i += 17; continue; }
        }
        /* IPv6 address */
        if ((isxdigit((unsigned char)*p) || *p == ':') && (i == 0 || (!word_ch(in[i - 1]) && in[i - 1] != ':'))) {
            size_t l = ipv6_len(p);
            if (l) { put(out, cap, &o, "x:x::x", 6); i += l; continue; }
        }
        /* a word: an e-mail address, a secret name=value / name: value, or a long key */
        if (word_ch(*p) || *p == '.') {
            size_t e = i;
            while (e < n && (word_ch(in[e]) || in[e] == '.')) e++;
            if (e < n && in[e] == '@' && e + 1 < n && word_ch(in[e + 1])) { /* e-mail: the domain ends in .letters */
                size_t f = e + 1;
                while (f < n && (word_ch(in[f]) || in[f] == '.')) f++;
                size_t dot = f;
                while (dot > e + 1 && in[dot - 1] != '.') dot--;
                bool tld = dot > e + 1 && f - dot >= 2;
                for (size_t k = dot; tld && k < f; k++) tld = isalpha((unsigned char)in[k]) != 0;
                if (tld) {
                    put(out, cap, &o, "<e-mail>", 8);
                    i = f;
                    continue;
                }
            }
            size_t wl = e - i;
            if (wl > 0 && e < n && (in[e] == '=' || in[e] == ':') && secret_name(p, wl, in[e] == ':')) {
                put(out, cap, &o, p, wl + 1);
                i = e + 1;
                if (in[e] == ':') { put(out, cap, &o, " <hidden>", 9); i = n; continue; } /* a header: the rest of the line */
                while (i < n && in[i] == ' ' && in[e] == ':') put(out, cap, &o, in + i++, 1);
                bool q = i < n && (in[i] == '"' || in[i] == '\'');
                char qc = q ? in[i] : 0;
                if (q) i++;
                while (i < n && (q ? in[i] != qc : !isspace((unsigned char)in[i]) && in[i] != '&' && in[i] != ',' && in[i] != ';')) i++;
                if (q && i < n) i++;
                put(out, cap, &o, "<hidden>", 8);
                continue;
            }
            size_t v = wl > 0 && secret_name(p, wl, false) ? json_value(in, e, n) : 0;
            if (v) {
                size_t a = v;
                if (a < n && in[a] == '\\') a++;
                bool q = a < n && in[a] == '"';
                size_t b = q ? a + 1 : v;
                bool esc = a > v; /* the quotes themselves are escaped: \"...\" */
                if (q) while (b < n && in[b] != '"') b += in[b] == '\\' && !esc && b + 1 < n ? 2 : 1;
                else while (b < n && !strchr(",}] ", in[b])) b++;
                /* a short number, true, false, null, an object: no secret (and "code": 404 is worth keeping) */
                bool plain = !q && (v >= n || !isdigit((unsigned char)in[v]) || b - v <= 3);
                put(out, cap, &o, in + i, v - i);
                i = v;
                if (!plain) { put(out, cap, &o, "\"<hidden>\"", 10); i = q && b < n ? b + 1 : b; }
                continue;
            }
            /* a long run of letters/digits (an API key, a token): hidden */
            size_t f = i;
            while (f < n && (b64_ch(in[f]) || (in[f] == '.' && f + 1 < n && b64_ch(in[f + 1])))) f++;
            if (has_key(in + i, in + f)) { put(out, cap, &o, "<hidden>", 8); i = f; continue; }
            f = i;
            while (f < n && b64_ch(in[f])) f++;
            size_t digits = 0, alpha = 0;
            for (size_t k = i; k < f; k++) { if (isdigit((unsigned char)in[k])) digits++; else if (isalpha((unsigned char)in[k])) alpha++; }
            if (f - i >= 24 && digits && alpha) { put(out, cap, &o, "<hidden>", 8); i = f; continue; }
            put(out, cap, &o, p, wl ? wl : 1);
            i += wl ? wl : 1;
            continue;
        }
        put(out, cap, &o, p, 1);
        i++;
    }
}

/* the log this program is writing right now: with the troubleshooting log on it is not the one in /tmp */
static const char *log_now(char *buf, size_t n) {
    ssize_t l = readlink("/proc/self/fd/2", buf, n - 1);
    if (l > 0) buf[l] = 0;
    struct stat st;
    return l > 0 && buf[0] == '/' && stat(buf, &st) == 0 && S_ISREG(st.st_mode) ? buf : LOG_PATH;
}

/* the last LOG_LINES lines of the log, scrubbed (caller frees) */
static char *log_tail(void) {
    const char *lp = getenv("TVSHELL_REPORT_LOG"); /* tests on a PC */
    char now[512];
    FILE *f = fopen(lp ? lp : log_now(now, sizeof now), "r");
    if (!f) return str_dup("");
    if (fseek(f, 0, SEEK_END) == 0) {
        long sz = ftell(f);
        if (sz > 200000) fseek(f, sz - 200000, SEEK_SET);
        else rewind(f);
    }
    char **lines = xcalloc(LOG_LINES, sizeof *lines);
    int head = 0, count = 0;
    char *buf = NULL; /* whole lines, however long: the rest of a line on its own does not show what it is the rest of */
    size_t bcap = 0;
    ssize_t l;
    bool first = ftell(f) > 0; /* started in the middle of a line: skip it */
    while ((l = getline(&buf, &bcap, f)) >= 0) {
        if (first) { first = false; continue; }
        while (l && (buf[l - 1] == '\n' || buf[l - 1] == '\r')) buf[--l] = 0;
        char clean[2400];
        scrub_line(buf, clean, sizeof clean);
        free(lines[head]);
        lines[head] = str_dup(clean);
        head = (head + 1) % LOG_LINES;
        if (count < LOG_LINES) count++;
    }
    free(buf);
    fclose(f);
    size_t cap = LOG_MAX + 1, o = 0;
    char *out = xcalloc(1, cap);
    /* newest last; if too long, the oldest lines are left out */
    size_t total = 0;
    int skip = 0;
    for (int k = 0; k < count; k++) total += strlen(lines[(head - count + k + LOG_LINES) % LOG_LINES]) + 1;
    while (total > LOG_MAX && skip < count) total -= strlen(lines[(head - count + skip++ + LOG_LINES) % LOG_LINES]) + 1;
    for (int k = skip; k < count; k++) {
        const char *ln = lines[(head - count + k + LOG_LINES) % LOG_LINES];
        put(out, cap, &o, ln, strlen(ln));
        put(out, cap, &o, "\n", 1);
    }
    for (int k = 0; k < LOG_LINES; k++) free(lines[k]);
    free(lines);
    return out;
}

/* /proc and /sys files say size 0, so they are read directly (not with file_read_all) */
static void first_line(const char *path, char *out, size_t n) {
    out[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (!fgets(out, (int)n, f)) out[0] = 0;
    fclose(f);
    for (char *p = out; *p; p++) if ((unsigned char)*p < 0x20) { *p = 0; break; }
}

static void board_model(char *out, size_t n) {
    first_line("/proc/device-tree/model", out, n);
    if (!out[0]) snprintf(out, n, "PC");
}

static long uptime_s(void) {
    char u[64];
    first_line("/proc/uptime", u, sizeof u);
    return atol(u);
}

/* ---------- sending ---------- */

typedef struct { char *desc; char *answer; } Job;

static void send_work(void *arg) {
    Job *j = arg;
    char model[96];
    board_model(model, sizeof model);
    char *log = log_tail();
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "v", TV_VERSION);
    cJSON_AddStringToObject(o, "model", model);
    cJSON_AddNumberToObject(o, "up", (double)uptime_s());
    cJSON_AddStringToObject(o, "desc", j->desc ? j->desc : "");
    cJSON_AddStringToObject(o, "log", log);
    char *body = cJSON_PrintUnformatted(o);
    /* quotes and line breaks take more room in JSON: the oldest lines go until it fits */
    for (const char *from = log; body && strlen(body) > BODY_MAX && *from;) {
        size_t over = strlen(body) - BODY_MAX, left = strlen(from);
        from += over < left ? over : left;
        const char *nl = strchr(from, '\n');
        from = nl ? nl + 1 : from + strlen(from);
        cJSON_ReplaceItemInObject(o, "log", cJSON_CreateString(from));
        free(body);
        body = cJSON_PrintUnformatted(o);
    }
    free(log);
    cJSON_Delete(o);
    unlink(BODY_PATH);
    FILE *f = body ? fopen(BODY_PATH, "wx") : NULL; /* new file only (not through a link someone left) */
    bool ok = f && fputs(body, f) >= 0;
    if (f && fclose(f) != 0) ok = false;
    free(body);
    if (ok) {
        const char *url = getenv("TVSHELL_REPORT_URL");
        const char *argv[] = {"curl", "-fsS", "-m", "30", "-H", "Content-Type: application/json",
                              "--data-binary", "@" BODY_PATH, url ? url : REPORT_URL, NULL};
        j->answer = run_capture_argv(argv);
    }
    unlink(BODY_PATH);
}

static void send_done(void *arg) {
    Job *j = arg;
    sending = false;
    cJSON *a = j->answer ? cJSON_Parse(j->answer) : NULL;
    cJSON *id = cJSON_GetObjectItem(a, "id");
    if (cJSON_IsNumber(id)) {
        app_toast(T("Thank you! Problem report no. %d has been sent"), id->valueint);
        SDL_Log("report: sent as no. %d", id->valueint);
    } else {
        app_toast(T("The problem report could not be sent - check the network and try again later"));
        SDL_Log("report: not sent (%s)", j->answer && *j->answer ? j->answer : "no answer");
    }
    cJSON_Delete(a);
    free(j->answer);
    free(j->desc);
    free(j);
}

static void confirm_done(void *ud, bool yes) {
    (void)ud;
    char *desc = pending_desc;
    pending_desc = NULL;
    if (!yes || sending) { free(desc); return; }
    Job *j = xcalloc(1, sizeof *j);
    j->desc = desc;
    sending = true;
    app_toast(T("Sending the problem report…"));
    job_submit(send_work, send_done, j);
}

static void desc_done(void *ud, const char *text) {
    (void)ud;
    if (!text) return; /* Back: nothing is sent */
    free(pending_desc);
    pending_desc = str_dup(text);
    str_trim(pending_desc);
    char model[96], msg[512];
    board_model(model, sizeof model);
    snprintf(msg, sizeof msg,
             T("This is sent to the NotaTV developers: your description, the version (%s), the box (%s), how long it has been on, and the last lines of the log. Addresses, codes and logins are removed first. Nothing else, and no settings."),
             TV_VERSION, model);
    confirm_open(T("Send the problem report?"), msg, T("Send"), T("Cancel"), confirm_done, NULL);
}

void report_open(void) {
    if (sending) { app_toast(T("A problem report is being sent")); return; }
    keyboard_open(T("What went wrong? (you can leave it empty)"), "", false, desc_done, NULL);
}

/* for tests (TVSHELL_REPORT_SCRUB=<file>): prints the file scrubbed, line by line */
void report_scrub_test(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return;
    char *buf = NULL, clean[2400];
    size_t bcap = 0;
    ssize_t l;
    while ((l = getline(&buf, &bcap, f)) >= 0) {
        while (l && buf[l - 1] == '\n') buf[--l] = 0;
        scrub_line(buf, clean, sizeof clean);
        printf("%s\n", clean);
    }
    free(buf);
    fclose(f);
}

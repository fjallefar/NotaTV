/* Cameras: the network side - see camnet.h. Everything blocks; called from jobs.
 * Nothing leaves the local network: the search only talks to our own subnet, and only cameras/NAS'es the user
 * set up are contacted afterwards. Passwords are never logged (ffprobe runs without a shell, its errors are parsed). */
#define _GNU_SOURCE
#include "tv.h"
#include "camnet.h"
#include "vendor/cJSON.h"
#include <arpa/inet.h>
#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* ---------- HTTP to local devices ---------- */
/* cameras and NAS'es use self-signed certificates: only accepted when the address is on the local network */
static bool local_host(const char *host) {
    struct in_addr a;
    if (!host || !*host) return false;
    if (inet_pton(AF_INET, host, &a) == 1) {
        uint32_t ip = ntohl(a.s_addr);
        return (ip >> 24) == 10 || (ip >> 24) == 127 || (ip >> 20) == (172 << 4 | 1) || (ip >> 16) == (192 << 8 | 168) ||
               (ip >> 16) == (169 << 8 | 254);
    }
    size_t n = strlen(host);
    return !strchr(host, '.') || (n > 6 && !strcasecmp(host + n - 6, ".local")) || (n > 4 && !strcasecmp(host + n - 4, ".lan"));
}
/* the host of an address ("rtsp://u:p@1.2.3.4:554/x" -> "1.2.3.4"); "" when it cannot be read */
static void url_host(const char *url, char *out, size_t n) {
    out[0] = 0;
    CURLU *u = curl_url();
    char *h = NULL;
    if (u && curl_url_set(u, CURLUPART_URL, url, CURLU_NON_SUPPORT_SCHEME) == CURLUE_OK &&
        curl_url_get(u, CURLUPART_HOST, &h, 0) == CURLUE_OK && h)
        snprintf(out, n, "%s", h);
    curl_free(h);
    curl_url_cleanup(u);
}

static size_t lan_write(char *p, size_t sz, size_t nm, void *ud) {
    LanBuf *b = ud;
    size_t n = sz * nm;
    if (b->len + n > 32u << 20) return 0; /* nothing sane is that big */
    char *d = realloc(b->data, b->len + n + 1);
    if (!d) return 0;
    memcpy(d + b->len, p, n);
    b->data = d;
    b->len += n;
    b->data[b->len] = 0;
    return n;
}

bool lan_http(const char *method, const char *url, const char *body, LanBuf *out, long timeout_s) {
    memset(out, 0, sizeof *out);
    CURL *c = curl_easy_init();
    if (!c) return false;
    char host[256];
    url_host(url, host, sizeof host);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, timeout_s < 4 ? timeout_s : 4L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, timeout_s);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L); /* a device never needs to send us elsewhere */
    curl_easy_setopt(c, CURLOPT_USERAGENT, "NotaTV/" TV_VERSION);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, lan_write);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, out);
    if (local_host(host)) {
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    }
    if (method && strcmp(method, "GET")) curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method);
    if (body) curl_easy_setopt(c, CURLOPT_POSTFIELDS, body);
    CURLcode rc = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &out->status);
    curl_easy_cleanup(c);
    if (rc != CURLE_OK) { lan_free(out); return false; }
    return true;
}
void lan_free(LanBuf *b) { free(b->data); b->data = NULL; b->len = 0; }

static cJSON *lan_json(const char *method, const char *url, const char *body, long timeout_s) {
    LanBuf b;
    if (!lan_http(method, url, body, &b, timeout_s)) return NULL;
    cJSON *j = b.data ? cJSON_Parse(b.data) : NULL;
    lan_free(&b);
    return j;
}

bool lan_fetch_jpeg(const char *url, const char *path, long timeout_s) {
    LanBuf b;
    if (!lan_http("GET", url, NULL, &b, timeout_s)) return false;
    bool ok = b.status == 200 && b.len > 100 && (((unsigned char)b.data[0] == 0xFF && (unsigned char)b.data[1] == 0xD8) ||
                                                  !memcmp(b.data, "\x89PNG", 4)); /* some Home Assistant cameras */
    if (ok) {
        char *tmp = str_printf("%s.part", path);
        FILE *f = fopen(tmp, "wb");
        ok = f && fwrite(b.data, 1, b.len, f) == b.len;
        if (f && fclose(f)) ok = false;
        if (ok) ok = rename(tmp, path) == 0;
        else unlink(tmp);
        free(tmp);
    }
    lan_free(&b);
    return ok;
}

static char *enc(const char *s) { return url_encode(s ? s : ""); }

/* ---------- streams (ffprobe) ---------- */
ProbeRes probe_stream(const char *url, Stream *out) {
    memset(out, 0, sizeof *out);
    snprintf(out->url, sizeof out->url, "%s", url);
    bool rtsp = !strncmp(url, "rtsp", 4);
    const char *argv[24];
    int n = 0;
    argv[n++] = "timeout"; argv[n++] = "12";
    argv[n++] = "ffprobe"; argv[n++] = "-v"; argv[n++] = "error"; argv[n++] = "-show_error";
    argv[n++] = "-select_streams"; argv[n++] = "v:0"; argv[n++] = "-show_entries"; argv[n++] = "stream=codec_name,width,height";
    argv[n++] = "-of"; argv[n++] = "json"; argv[n++] = "-analyzeduration"; argv[n++] = "3000000";
    if (rtsp) { argv[n++] = "-rtsp_transport"; argv[n++] = "tcp"; }
    argv[n++] = "-timeout"; argv[n++] = "6000000";
    argv[n++] = url;
    argv[n] = NULL;
    char *o = run_capture_argv(argv);
    cJSON *j = o ? cJSON_Parse(o) : NULL;
    free(o);
    ProbeRes r = PROBE_FAIL;
    cJSON *s = cJSON_GetArrayItem(cJSON_GetObjectItem(j, "streams"), 0);
    const char *codec = cJSON_GetStringValue(cJSON_GetObjectItem(s, "codec_name"));
    int w = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(s, "width")), h = (int)cJSON_GetNumberValue(cJSON_GetObjectItem(s, "height"));
    if (codec && w > 0 && h > 0) {
        snprintf(out->codec, sizeof out->codec, "%s", codec);
        out->w = w;
        out->h = h;
        r = PROBE_OK;
    } else {
        const char *e = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(j, "error"), "string"));
        if (e && (strstr(e, "401") || strstr(e, "Unauthorized"))) r = PROBE_AUTH;
    }
    cJSON_Delete(j);
    return r;
}

long stream_score(const Stream *s) {
    long px = (long)s->w * s->h;
    bool hevc = !strcmp(s->codec, "hevc"), h264 = !strcmp(s->codec, "h264");
    /* the Pi 4 decodes H.264 in hardware only up to 1080p (the Pi 5 not at all): a sharper H.264 stream stutters */
    if (h264 && (s->w > 1920 || s->h > 1088)) return px / 16;
    if (!hevc && !h264) return px / 4; /* MJPEG and the like: heavy for little picture */
    return px;
}

static void stream_info(const Stream *s, char *out, size_t n) {
    const char *c = !strcmp(s->codec, "hevc") ? "H.265" : !strcmp(s->codec, "h264") ? "H.264" : !strcmp(s->codec, "mjpeg") ? "MJPEG" : s->codec;
    snprintf(out, n, "%dx%d · %s", s->w, s->h, c);
}

/* several probes at once (one thread each) */
typedef struct { char url[512]; Stream s; ProbeRes r; } ProbeTask;
static int probe_thread(void *arg) { ProbeTask *t = arg; t->r = probe_stream(t->url, &t->s); return 0; }
static void probe_many(ProbeTask *t, int n) {
    SDL_Thread *th[16];
    for (int i = 0; i < n && i < 16; i++) th[i] = SDL_CreateThread(probe_thread, "camprobe", &t[i]);
    for (int i = 0; i < n && i < 16; i++) {
        if (th[i]) SDL_WaitThread(th[i], NULL);
        else probe_thread(&t[i]);
    }
}

/* "rtsp://user:pass@host:port" (credentials url-encoded; none when user is empty) */
static char *rtsp_prefix(const char *host, int port, const char *user, const char *pass) {
    if (!user || !*user) return str_printf("rtsp://%s:%d", host, port);
    char *u = enc(user), *p = enc(pass);
    char *r = str_printf("rtsp://%s:%s@%s:%d", u, p, host, port);
    explicit_bzero(p, strlen(p));
    free(u);
    free(p);
    return r;
}

/* the best of the streams that answered (and the smallest, for the grid's stills) */
static void pick(ProbeTask *t, int n, NewCam *c) {
    int best = -1, small = -1;
    for (int i = 0; i < n; i++) {
        if (t[i].r != PROBE_OK) continue;
        if (best < 0 || stream_score(&t[i].s) > stream_score(&t[best].s)) best = i;
        if (small < 0 || (long)t[i].s.w * t[i].s.h < (long)t[small].s.w * t[small].s.h) small = i;
    }
    if (best < 0) return;
    snprintf(c->url, sizeof c->url, "%s", t[best].url);
    stream_info(&t[best].s, c->info, sizeof c->info);
    if (small != best && (long)t[small].s.w * t[small].s.h < (long)t[best].s.w * t[best].s.h)
        snprintf(c->snap, sizeof c->snap, "%s", t[small].url);
}

/* ---------- other cameras: try the paths the common brands use ---------- */
static const char *const generic_groups[][7] = {
    {"/Streaming/Channels/101", "/Streaming/Channels/102", NULL},                                   /* Hikvision, Annke, ... */
    {"/cam/realmonitor?channel=1&subtype=0", "/cam/realmonitor?channel=1&subtype=1", NULL},         /* Dahua, Amcrest, Lorex */
    {"/stream1", "/stream2", NULL},                                                                 /* TP-Link Tapo/VIGI */
    {"/h264Preview_01_main", "/h265Preview_01_main", "/Preview_01_main", "/h264Preview_01_sub", NULL}, /* Reolink */
    {"/axis-media/media.amp", "/profile2/media.smp", "/profile3/media.smp", "/videoMain", "/videoSub", NULL}, /* Axis, Hanwha, Foscam */
    {"/unicast/c1/s0/live", "/unicast/c1/s1/live", "/media/video1", "/media/video2", "/onvif1", "/live/ch00_0", NULL},
    {"/live", "/live.sdp", "/h264", "/11", "/12", "/ch0_0.h264", "/"},
};

void generic_setup(const char *host, const char *user, const char *pass, const char *name, SetupRes *r) {
    memset(r, 0, sizeof *r);
    NewCam *c = &r->c[0];
    snprintf(c->name, sizeof c->name, "%s", name);
    snprintf(c->kind, sizeof c->kind, "rtsp");
    if (strstr(host, "://")) { /* a whole address: check it, but keep it even when the camera does not answer now */
        Stream s;
        ProbeRes pr = probe_stream(host, &s);
        if (pr == PROBE_AUTH) { r->err = SETUP_AUTH; return; }
        snprintf(c->url, sizeof c->url, "%s", host);
        if (pr == PROBE_OK) stream_info(&s, c->info, sizeof c->info);
        r->n = 1;
        return;
    }
    char h[128];
    int port = 554;
    snprintf(h, sizeof h, "%s", host);
    char *colon = strrchr(h, ':');
    if (colon && !strchr(colon, ']') && strchr(h, ':') == colon) { port = atoi(colon + 1); *colon = 0; }
    if (port <= 0) port = 554;
    char *pre = rtsp_prefix(h, port, user, pass);
    bool auth = false;
    for (size_t g = 0; g < SDL_arraysize(generic_groups) && !r->n; g++) {
        ProbeTask t[8];
        int n = 0;
        for (int i = 0; i < 7 && generic_groups[g][i]; i++, n++) {
            memset(&t[n], 0, sizeof t[n]);
            snprintf(t[n].url, sizeof t[n].url, "%s%s", pre, generic_groups[g][i]);
        }
        probe_many(t, n);
        for (int i = 0; i < n; i++) if (t[i].r == PROBE_AUTH) auth = true;
        pick(t, n, c);
        if (c->url[0]) r->n = 1;
        for (int i = 0; i < n; i++) explicit_bzero(t[i].url, sizeof t[i].url);
    }
    explicit_bzero(pre, strlen(pre));
    free(pre);
    if (!r->n) r->err = auth ? SETUP_AUTH : SETUP_NOSTREAM;
}

/* ---------- Reolink (its HTTP API: /cgi-bin/api.cgi, JSON arrays of commands) ---------- */
static cJSON *reo_cmd(const char *base, const char *token, const char *cmd, cJSON *param, int *code) {
    cJSON *arr = cJSON_CreateArray(), *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "cmd", cmd);
    cJSON_AddNumberToObject(o, "action", 0);
    cJSON_AddItemToObject(o, "param", param ? param : cJSON_CreateObject());
    cJSON_AddItemToArray(arr, o);
    char *body = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    char *url = str_printf("%s/cgi-bin/api.cgi?cmd=%s%s%s", base, cmd, token ? "&token=" : "", token ? token : "");
    cJSON *j = lan_json("POST", url, body, 8);
    if (body) explicit_bzero(body, strlen(body));
    free(body);
    free(url);
    cJSON *first = cJSON_GetArrayItem(j, 0);
    cJSON *c = cJSON_GetObjectItem(first, "code");
    if (code) *code = j ? (cJSON_IsNumber(c) ? c->valueint : -1) : -2; /* -2 = no answer (not a Reolink) */
    cJSON *v = cJSON_IsNumber(c) && c->valueint == 0 ? cJSON_DetachItemFromObject(first, "value") : NULL;
    cJSON_Delete(j);
    return v;
}
static const char *jstr(const cJSON *o, const char *k) { const char *s = cJSON_GetStringValue(cJSON_GetObjectItem(o, k)); return s ? s : ""; }
static int jint(const cJSON *o, const char *k, int def) { const cJSON *v = cJSON_GetObjectItem(o, k); return cJSON_IsNumber(v) ? v->valueint : def; }

void reolink_setup(const char *host, const char *user, const char *pass, SetupRes *r) {
    memset(r, 0, sizeof *r);
    r->err = SETUP_UNREACHABLE;
    char bases[2][160];
    int nb = 0;
    if (strstr(host, "://")) snprintf(bases[nb++], sizeof bases[0], "%s", host);
    else { snprintf(bases[nb++], sizeof bases[0], "http://%s", host); snprintf(bases[nb++], sizeof bases[0], "https://%s", host); }
    char base[160] = "", token[128] = "";
    for (int i = 0; i < nb && !token[0]; i++) {
        size_t l = strlen(bases[i]);
        while (l && bases[i][l - 1] == '/') bases[i][--l] = 0;
        cJSON *p = cJSON_CreateObject(), *u = cJSON_AddObjectToObject(p, "User");
        cJSON_AddStringToObject(u, "Version", "0");
        cJSON_AddStringToObject(u, "userName", user);
        cJSON_AddStringToObject(u, "password", pass);
        int code;
        cJSON *v = reo_cmd(bases[i], NULL, "Login", p, &code);
        const char *t = jstr(cJSON_GetObjectItem(v, "Token"), "name");
        if (*t) { snprintf(token, sizeof token, "%s", t); snprintf(base, sizeof base, "%s", bases[i]); }
        else if (code != -2) r->err = SETUP_AUTH; /* it answered as a Reolink, but said no */
        cJSON_Delete(v);
    }
    if (!token[0]) return;
    char ip[128];
    url_host(base, ip, sizeof ip);

    cJSON *dev = reo_cmd(base, token, "GetDevInfo", NULL, NULL);
    cJSON *di = cJSON_GetObjectItem(dev, "DevInfo");
    int nch = jint(di, "channelNum", 1);
    const char *dname = *jstr(di, "name") ? jstr(di, "name") : *jstr(di, "model") ? jstr(di, "model") : "Reolink";

    /* RTSP is off by default on newer firmware: turn it on (that is what the user is setting up) */
    int rtsp_port = 554;
    cJSON *np = reo_cmd(base, token, "GetNetPort", NULL, NULL);
    cJSON *port = cJSON_GetObjectItem(np, "NetPort");
    if (port) {
        rtsp_port = jint(port, "rtspPort", 554);
        cJSON *en = cJSON_GetObjectItem(port, "rtspEnable");
        if (cJSON_IsNumber(en) && en->valueint == 0) {
            cJSON *p = cJSON_CreateObject(), *cp = cJSON_Duplicate(port, true);
            cJSON_ReplaceItemInObject(cp, "rtspEnable", cJSON_CreateNumber(1));
            cJSON_AddItemToObject(p, "NetPort", cp);
            int code;
            cJSON_Delete(reo_cmd(base, token, "SetNetPort", p, &code));
            if (code == 0) { r->rtsp_turned_on = true; SDL_Delay(2500); }
        }
    }
    cJSON_Delete(np);

    /* the channels (an NVR has several, with names and an online flag) */
    int chans[16], nc = 0;
    char names[16][96];
    if (nch > 1) {
        cJSON *csv = reo_cmd(base, token, "GetChannelstatus", NULL, NULL);
        const cJSON *it;
        cJSON_ArrayForEach(it, cJSON_GetObjectItem(csv, "status")) {
            if (nc >= 16) break;
            if (!jint(it, "online", 1)) continue;
            chans[nc] = jint(it, "channel", nc);
            snprintf(names[nc], sizeof names[nc], "%s", *jstr(it, "name") ? jstr(it, "name") : dname);
            nc++;
        }
        cJSON_Delete(csv);
    }
    if (!nc) { chans[0] = 0; snprintf(names[0], sizeof names[0], "%s", dname); nc = 1; }
    cJSON_Delete(dev);

    char *pre = rtsp_prefix(ip, rtsp_port, user, pass);
    char *eu = enc(user), *ep = enc(pass);
    bool auth = false;
    for (int k = 0; k < nc && r->n < 16; k++) {
        int ch = chans[k];
        cJSON *pe = cJSON_CreateObject();
        cJSON_AddNumberToObject(pe, "channel", ch);
        cJSON *encv = reo_cmd(base, token, "GetEnc", pe, NULL);
        bool h265 = !strcmp(jstr(cJSON_GetObjectItem(cJSON_GetObjectItem(encv, "Enc"), "mainStream"), "vType"), "h265");
        cJSON_Delete(encv);
        ProbeTask t[4];
        memset(t, 0, sizeof t);
        int n = 0;
        snprintf(t[n++].url, sizeof t[0].url, "%s/%sPreview_%02d_main", pre, h265 ? "h265" : "h264", ch + 1);
        snprintf(t[n++].url, sizeof t[0].url, "%s/Preview_%02d_main", pre, ch + 1);
        snprintf(t[n++].url, sizeof t[0].url, "%s/h264Preview_%02d_sub", pre, ch + 1);
        /* one at a time (a camera allows only a few streams at once), until a main stream the Pi plays well answers;
           the sub stream is only tried when no main stream is good (e.g. 4K H.264) */
        for (int i = 0; i < n; i++) t[i].r = PROBE_FAIL;
        for (int i = 0; i < n; i++) {
            t[i].r = probe_stream(t[i].url, &t[i].s);
            if (t[i].r == PROBE_AUTH) auth = true;
            if (t[i].r == PROBE_OK && stream_score(&t[i].s) == (long)t[i].s.w * t[i].s.h) break;
        }
        NewCam *c = &r->c[r->n];
        memset(c, 0, sizeof *c);
        pick(t, n, c);
        if (!c->url[0]) { /* no RTSP: the camera's FLV stream over HTTP */
            ProbeTask f = {0};
            snprintf(f.url, sizeof f.url, "%s/flv?port=1935&app=bcs&stream=channel%d_main.bcs&user=%s&password=%s", base, ch, eu, ep);
            f.r = probe_stream(f.url, &f.s);
            pick(&f, 1, c);
            explicit_bzero(f.url, sizeof f.url);
        }
        for (int i = 0; i < n; i++) explicit_bzero(t[i].url, sizeof t[i].url);
        if (!c->url[0]) continue;
        snprintf(c->name, sizeof c->name, "%s", names[k]);
        snprintf(c->kind, sizeof c->kind, "reolink");
        /* stills over HTTP: much lighter than decoding a frame of the stream (small when the camera can) */
        const char *tmp = "/tmp/notatv-cam-probe.jpg";
        char *snap = str_printf("%s/cgi-bin/api.cgi?cmd=Snap&channel=%d&rs=notatv&user=%s&password=%s", base, ch, eu, ep);
        char *small = str_printf("%s&width=640&height=360", snap);
        if (lan_fetch_jpeg(small, tmp, 8)) snprintf(c->snap, sizeof c->snap, "%s", small);
        else if (lan_fetch_jpeg(snap, tmp, 8)) snprintf(c->snap, sizeof c->snap, "%s", snap);
        unlink(tmp);
        explicit_bzero(snap, strlen(snap));
        explicit_bzero(small, strlen(small));
        free(snap);
        free(small);
        r->n++;
    }
    explicit_bzero(pre, strlen(pre));
    explicit_bzero(ep, strlen(ep));
    free(pre);
    free(eu);
    free(ep);
    cJSON_Delete(reo_cmd(base, token, "Logout", NULL, NULL));
    explicit_bzero(token, sizeof token);
    r->err = r->n ? SETUP_OK : auth ? SETUP_AUTH : SETUP_NOSTREAM;
}

/* ---------- the search ---------- */
typedef struct { uint32_t ip; } Host;
#define MAX_HOSTS 1024
enum { P_RTSP, P_HTTP, P_HTTPS, P_SYNO, P_SYNOS, NPORTS };
static const int scan_ports[NPORTS] = {554, 80, 443, 5000, 5001};

static int scan_hosts(Host *h, int max) {
    int n = 0;
    const char *env = getenv("NOTATV_CAMSCAN_HOSTS"); /* tests: only these addresses */
    if (env && *env) {
        char *s = str_dup(env), *save = NULL;
        for (char *t = strtok_r(s, ",", &save); t && n < max; t = strtok_r(NULL, ",", &save)) {
            struct in_addr a;
            if (inet_pton(AF_INET, t, &a) == 1) h[n++].ip = ntohl(a.s_addr);
        }
        free(s);
        return n;
    }
    struct ifaddrs *ifa = NULL;
    if (getifaddrs(&ifa) < 0) return 0;
    for (struct ifaddrs *i = ifa; i; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !i->ifa_netmask) continue;
        if ((i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP)) continue;
        if (!strncmp(i->ifa_name, "docker", 6) || !strncmp(i->ifa_name, "veth", 4) || !strncmp(i->ifa_name, "br-", 3)) continue;
        uint32_t ip = ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr);
        uint32_t mask = ntohl(((struct sockaddr_in *)i->ifa_netmask)->sin_addr.s_addr);
        if (mask < 0xFFFFFC00u) mask = 0xFFFFFF00u; /* bigger than /22: only our own /24 */
        uint32_t net = ip & mask, bc = net | ~mask;
        for (uint32_t a = net + 1; a < bc && n < max; a++) if (a != ip) h[n++].ip = a;
    }
    freeifaddrs(ifa);
    return n;
}

/* which ports answer: non-blocking connects, a batch at a time */
static void port_scan(const Host *h, int nh, unsigned char *open, int off) {
    int total = nh * NPORTS;
    for (int start = 0; start < total; start += 384) {
        int cnt = total - start < 384 ? total - start : 384;
        struct pollfd pf[384];
        for (int k = 0; k < cnt; k++) {
            int idx = start + k, hi = idx / NPORTS, pi = idx % NPORTS;
            pf[k].fd = -1;
            pf[k].events = POLLOUT;
            pf[k].revents = 0;
            int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            if (fd < 0) continue;
            struct sockaddr_in sa = {.sin_family = AF_INET, .sin_port = htons(scan_ports[pi] + off), .sin_addr.s_addr = htonl(h[hi].ip)};
            if (connect(fd, (struct sockaddr *)&sa, sizeof sa) == 0) { open[idx] = 1; close(fd); continue; }
            if (errno != EINPROGRESS) { close(fd); continue; }
            pf[k].fd = fd;
        }
        double end = SDL_GetTicks() + 900;
        for (;;) {
            int left = (int)(end - SDL_GetTicks());
            if (left <= 0) break;
            int pending = 0;
            for (int k = 0; k < cnt; k++) if (pf[k].fd >= 0) pending++;
            if (!pending || poll(pf, cnt, left) <= 0) break;
            for (int k = 0; k < cnt; k++) {
                if (pf[k].fd < 0 || !pf[k].revents) continue;
                int err = 0;
                socklen_t el = sizeof err;
                getsockopt(pf[k].fd, SOL_SOCKET, SO_ERROR, &err, &el);
                if (!err && (pf[k].revents & POLLOUT)) open[start + k] = 1;
                close(pf[k].fd);
                pf[k].fd = -1;
            }
        }
        for (int k = 0; k < cnt; k++) if (pf[k].fd >= 0) close(pf[k].fd);
    }
}

static bool is_syno(const char *base, bool *has_ss) {
    char *u = str_printf("%s/webapi/query.cgi?api=SYNO.API.Info&version=1&method=query&query=SYNO.SurveillanceStation.Camera", base);
    cJSON *j = lan_json("GET", u, NULL, 4);
    free(u);
    bool ok = cJSON_IsTrue(cJSON_GetObjectItem(j, "success"));
    *has_ss = ok && cJSON_GetObjectItem(cJSON_GetObjectItem(j, "data"), "SYNO.SurveillanceStation.Camera");
    cJSON_Delete(j);
    return ok;
}
static bool is_reolink(const char *base) {
    int code;
    cJSON_Delete(reo_cmd(base, NULL, "GetDevInfo", NULL, &code));
    return code != -2; /* it answered with a Reolink reply (usually "please login first") */
}

typedef struct { uint32_t ip; const unsigned char *open; int off; Found f; bool hit; } Classify;
static int classify_thread(void *arg) {
    Classify *c = arg;
    struct in_addr a = {.s_addr = htonl(c->ip)};
    char ip[32];
    inet_ntop(AF_INET, &a, ip, sizeof ip);
    snprintf(c->f.host, sizeof c->f.host, "%s", ip);
    static const char *const sch[NPORTS] = {"", "http", "https", "http", "https"};
    for (int p = P_SYNO; p <= P_SYNOS && !c->hit; p++) {
        if (!c->open[p]) continue;
        snprintf(c->f.base, sizeof c->f.base, "%s://%s:%d", sch[p], ip, scan_ports[p] + c->off);
        bool ss;
        if (is_syno(c->f.base, &ss)) { if (!ss) return 0; c->f.kind = FOUND_SYNO; c->hit = true; } /* a NAS without Surveillance Station: no cameras */
    }
    for (int p = P_HTTP; p <= P_HTTPS && !c->hit; p++) {
        if (!c->open[p]) continue;
        if (c->off || p == P_HTTPS) snprintf(c->f.base, sizeof c->f.base, "%s://%s:%d", sch[p], ip, scan_ports[p] + c->off);
        else snprintf(c->f.base, sizeof c->f.base, "http://%s", ip);
        if (is_reolink(c->f.base)) { c->f.kind = FOUND_REOLINK; c->hit = true; }
    }
    if (!c->hit && c->open[P_RTSP]) { c->f.kind = FOUND_CAMERA; c->f.base[0] = 0; c->hit = true; }
    return 0;
}

int cam_scan(Found *out, int max) {
    Host *h = xcalloc(MAX_HOSTS, sizeof *h);
    int nh = scan_hosts(h, MAX_HOSTS);
    const char *offs = getenv("NOTATV_CAMSCAN_PORTOFF"); /* tests: mocks on 20554, 20080, 25000 ... */
    int off = offs ? atoi(offs) : 0;
    unsigned char *open = xcalloc((size_t)nh * NPORTS + 1, 1);
    port_scan(h, nh, open, off);
    /* look closer at every host with an interesting port (a thread each, a few at a time) */
    int nf = 0;
    Classify *cl = xcalloc(16, sizeof *cl);
    for (int i = 0; i < nh && nf < max;) {
        int k = 0;
        SDL_Thread *th[16];
        for (; i < nh && k < 16; i++) {
            const unsigned char *o = open + (size_t)i * NPORTS;
            if (!o[P_RTSP] && !o[P_HTTP] && !o[P_HTTPS] && !o[P_SYNO] && !o[P_SYNOS]) continue;
            memset(&cl[k], 0, sizeof cl[k]);
            cl[k].ip = h[i].ip;
            cl[k].open = o;
            cl[k].off = off;
            th[k] = SDL_CreateThread(classify_thread, "camscan", &cl[k]);
            k++;
        }
        for (int j = 0; j < k; j++) {
            if (th[j]) SDL_WaitThread(th[j], NULL);
            else classify_thread(&cl[j]);
            if (cl[j].hit && nf < max) out[nf++] = cl[j].f;
        }
    }
    free(cl);
    free(open);
    free(h);
    return nf;
}

/* ---------- Synology Surveillance Station ---------- */
static pthread_mutex_t syno_mu = PTHREAD_MUTEX_INITIALIZER;       /* the fields below; never held during a request (the UI takes it) */
static pthread_mutex_t syno_login_mu = PTHREAD_MUTEX_INITIALIZER; /* one login at a time (background threads only) */
static unsigned syno_g = 1;                                       /* counted up when the account is forgotten */
static char syno_sid[160], syno_key[400]; /* the session, and which base+user it belongs to */
/* A login that was refused is not tried again for a while: DSM blocks an address after a number of refused logins, and
   the grid asks once a second for every camera - the box would lock itself (and the user) out. A login that worked is
   not made again at once either, so one camera without a picture does not give a new session every second */
#define SYNO_WAIT_REFUSED (30 * 60 * 1000)
#define SYNO_WAIT_NET (10 * 1000)
#define SYNO_WAIT_OK (60 * 1000)
static char syno_wait_key[400]; /* the account the wait is for */
static Uint64 syno_wait;        /* no login before this time (SDL_GetTicks) */
static int syno_refused;        /* SETUP_*: why the last login was refused (SETUP_OK = it was not) */

char *syno_find_base(const char *host) {
    char cand[3][200];
    int n = 0;
    if (strstr(host, "://")) snprintf(cand[n++], sizeof cand[0], "%s", host);
    else if (strchr(host, ':')) {
        snprintf(cand[n++], sizeof cand[0], "http://%s", host);
        snprintf(cand[n++], sizeof cand[0], "https://%s", host);
    } else {
        snprintf(cand[n++], sizeof cand[0], "http://%s:5000", host);
        snprintf(cand[n++], sizeof cand[0], "https://%s:5001", host);
    }
    for (int i = 0; i < n; i++) {
        size_t l = strlen(cand[i]);
        while (l && cand[i][l - 1] == '/') cand[i][--l] = 0;
        bool ss;
        if (is_syno(cand[i], &ss)) return str_dup(cand[i]);
    }
    return NULL;
}

/* SYNO.API.Info: is Surveillance Station there, and which Auth version to use */
static int syno_auth_ver(const char *base, bool *ss) {
    char *u = str_printf("%s/webapi/query.cgi?api=SYNO.API.Info&version=1&method=query&query=SYNO.API.Auth,SYNO.SurveillanceStation.Camera", base);
    cJSON *j = lan_json("GET", u, NULL, 6);
    free(u);
    cJSON *d = cJSON_GetObjectItem(j, "data");
    int v = jint(cJSON_GetObjectItem(d, "SYNO.API.Auth"), "maxVersion", 0);
    *ss = cJSON_GetObjectItem(d, "SYNO.SurveillanceStation.Camera") != NULL;
    cJSON_Delete(j);
    return v > 6 ? 6 : v;
}

/* the login itself: SETUP_*, with the session in sid */
static int syno_auth(SynoAcc *a, const char *otp, char sid[160]) {
    sid[0] = 0;
    bool ss = false;
    int ver = syno_auth_ver(a->base, &ss);
    if (!ver) return SETUP_UNREACHABLE;
    if (!ss) return SETUP_NOSS;
    char *eu = enc(a->user), *ep = enc(a->pass), *ed = enc(a->did), *eo = enc(otp);
    char *body = str_printf("api=SYNO.API.Auth&version=%d&method=login&account=%s&passwd=%s&session=SurveillanceStation&format=sid%s%s%s%s",
                            ver, eu, ep, otp && *otp ? "&enable_device_token=yes&device_name=NotaTV&otp_code=" : "",
                            otp && *otp ? eo : "", !(otp && *otp) && a->did[0] ? "&device_id=" : "", !(otp && *otp) && a->did[0] ? ed : "");
    char *u = str_printf("%s/webapi/auth.cgi", a->base);
    cJSON *j = lan_json("POST", u, body, 15);
    explicit_bzero(body, strlen(body));
    explicit_bzero(ep, strlen(ep));
    free(body); free(u); free(eu); free(ep); free(ed); free(eo);
    if (!j) return SETUP_UNREACHABLE;
    int r;
    if (cJSON_IsTrue(cJSON_GetObjectItem(j, "success"))) {
        cJSON *d = cJSON_GetObjectItem(j, "data");
        snprintf(sid, 160, "%s", jstr(d, "sid"));
        if (*jstr(d, "did")) snprintf(a->did, sizeof a->did, "%s", jstr(d, "did"));
        r = sid[0] ? SETUP_OK : SETUP_UNREACHABLE;
    } else {
        int code = jint(cJSON_GetObjectItem(j, "error"), "code", 0);
        r = code == 403 || code == 406 ? SETUP_OTP : code == 404 ? SETUP_OTP_BAD : code == 401 || code == 402 ? SETUP_PERM : SETUP_AUTH;
    }
    cJSON_Delete(j);
    return r;
}
unsigned syno_gen(void) {
    pthread_mutex_lock(&syno_mu);
    unsigned g = syno_g;
    pthread_mutex_unlock(&syno_mu);
    return g;
}
int syno_login(SynoAcc *a, const char *otp) {
    char sid[160];
    unsigned g = syno_gen();
    pthread_mutex_lock(&syno_login_mu);
    int r = syno_auth(a, otp, sid);
    pthread_mutex_lock(&syno_mu);
    if (r == SETUP_OK && g == syno_g) {
        snprintf(syno_sid, sizeof syno_sid, "%s", sid);
        snprintf(syno_key, sizeof syno_key, "%s\n%s", a->base, a->user);
        syno_wait = 0;
        syno_refused = SETUP_OK;
    }
    pthread_mutex_unlock(&syno_mu);
    pthread_mutex_unlock(&syno_login_mu);
    explicit_bzero(sid, sizeof sid);
    return r;
}

/* the session for this account (logs in when there is none). bad: a session that was not accepted - a new one is made,
   unless another thread already did. false = no (new) session, now or for a while (see SYNO_WAIT_*) */
static bool syno_session(const SynoAcc *a, char *sid, size_t n, const char *bad) {
    char key[400];
    snprintf(key, sizeof key, "%s\n%s", a->base, a->user);
    bool ok = false, login = false;
    for (int pass = 0; pass < 2; pass++) { /* 2nd time: with the login lock - another thread may have signed in meanwhile */
        pthread_mutex_lock(&syno_mu);
        bool gone = a->gen != syno_g; /* the account was forgotten */
        ok = !gone && !strcmp(key, syno_key) && syno_sid[0] && !(bad && !strcmp(bad, syno_sid));
        if (ok) snprintf(sid, n, "%s", syno_sid);
        login = !ok && !gone && (strcmp(key, syno_wait_key) || SDL_GetTicks() >= syno_wait);
        pthread_mutex_unlock(&syno_mu);
        if (pass == 0) { if (!login) break; pthread_mutex_lock(&syno_login_mu); }
        else if (!login) pthread_mutex_unlock(&syno_login_mu);
    }
    if (!ok) sid[0] = 0;
    if (!login) return ok;
    char fresh[160];
    SynoAcc copy = *a;
    int r = syno_auth(&copy, NULL, fresh);
    explicit_bzero(&copy, sizeof copy);
    pthread_mutex_lock(&syno_mu);
    if (a->gen == syno_g) {
        ok = r == SETUP_OK;
        snprintf(syno_sid, sizeof syno_sid, "%s", ok ? fresh : "");
        snprintf(syno_key, sizeof syno_key, "%s", key);
        bool net = r == SETUP_UNREACHABLE || r == SETUP_NOSS;
        syno_refused = ok || net ? SETUP_OK : r;
        snprintf(syno_wait_key, sizeof syno_wait_key, "%s", key);
        syno_wait = SDL_GetTicks() + (ok ? SYNO_WAIT_OK : net ? SYNO_WAIT_NET : SYNO_WAIT_REFUSED);
        if (!ok && !net) SDL_Log("cameras: the Synology refused the login (%d) - next try in 30 minutes", r);
        snprintf(sid, n, "%s", ok ? syno_sid : "");
    }
    pthread_mutex_unlock(&syno_mu);
    pthread_mutex_unlock(&syno_login_mu);
    explicit_bzero(fresh, sizeof fresh);
    return ok;
}
int syno_problem(void) {
    pthread_mutex_lock(&syno_mu);
    int r = syno_refused;
    pthread_mutex_unlock(&syno_mu);
    return r;
}
void syno_retry(void) {
    pthread_mutex_lock(&syno_mu);
    syno_wait = 0;
    syno_refused = SETUP_OK;
    pthread_mutex_unlock(&syno_mu);
}

/* a call on entry.cgi; a lapsed session is renewed once */
static cJSON *syno_call(const SynoAcc *a, const char *params) {
    char sid[160], bad[160] = "";
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!syno_session(a, sid, sizeof sid, attempt ? bad : NULL)) return NULL;
        memcpy(bad, sid, sizeof bad);
        char *es = enc(sid), *body = str_printf("%s&_sid=%s", params, es), *u = str_printf("%s/webapi/entry.cgi", a->base);
        cJSON *j = lan_json("POST", u, body, 10);
        free(es); free(body); free(u);
        if (cJSON_IsTrue(cJSON_GetObjectItem(j, "success"))) return j;
        int code = jint(cJSON_GetObjectItem(j, "error"), "code", 0);
        cJSON_Delete(j);
        if (code != 105 && code != 106 && code != 107 && code != 119) return NULL;
    }
    return NULL;
}

int syno_list(const SynoAcc *a, SynoCam *out, int max) {
    cJSON *j = syno_call(a, "api=SYNO.SurveillanceStation.Camera&version=9&method=List&basic=true&privCamType=1");
    if (!j) return -1;
    int n = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, cJSON_GetObjectItem(cJSON_GetObjectItem(j, "data"), "cameras")) {
        if (n >= max) break;
        cJSON *en = cJSON_GetObjectItem(it, "enabled");
        if (cJSON_IsFalse(en)) continue;
        int id = jint(it, "id", -1);
        if (id < 0) continue;
        snprintf(out[n].id, sizeof out[n].id, "%d", id);
        const char *nm = *jstr(it, "newName") ? jstr(it, "newName") : *jstr(it, "name") ? jstr(it, "name") : NULL;
        if (nm) snprintf(out[n].name, sizeof out[n].name, "%s", nm);
        else snprintf(out[n].name, sizeof out[n].name, "Camera %d", id);
        n++;
    }
    cJSON_Delete(j);
    return n;
}

char *syno_live_url(const SynoAcc *a, const char *id) {
    char *eid = enc(id), *p = str_printf("api=SYNO.SurveillanceStation.Camera&version=9&method=GetLiveViewPath&idList=%s", eid);
    free(eid);
    cJSON *j = syno_call(a, p);
    free(p);
    const char *u = jstr(cJSON_GetArrayItem(cJSON_GetObjectItem(j, "data"), 0), "rtspPath");
    char *r = NULL;
    if (*u) { /* older versions send it in quotes */
        r = str_dup(u[0] == '"' ? u + 1 : u);
        size_t l = strlen(r);
        if (l && r[l - 1] == '"') r[l - 1] = 0;
    }
    cJSON_Delete(j);
    return r;
}

bool syno_snapshot(const SynoAcc *a, const char *id, const char *path) {
    char sid[160], bad[160] = "";
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!syno_session(a, sid, sizeof sid, attempt ? bad : NULL)) return false;
        memcpy(bad, sid, sizeof bad);
        char *es = enc(sid), *eid = enc(id);
        char *u = str_printf("%s/webapi/entry.cgi?api=SYNO.SurveillanceStation.Camera&version=9&method=GetSnapshot&id=%s&profileType=2&_sid=%s",
                             a->base, eid, es);
        bool ok = lan_fetch_jpeg(u, path, 10);
        free(es); free(eid); free(u);
        if (ok) return true;
    }
    return false;
}

void syno_forget(void) {
    pthread_mutex_lock(&syno_mu);
    explicit_bzero(syno_sid, sizeof syno_sid);
    explicit_bzero(syno_key, sizeof syno_key);
    syno_g++;
    syno_wait = 0;
    syno_refused = SETUP_OK;
    pthread_mutex_unlock(&syno_mu);
}

/* ---------- Home Assistant: HLS through the WebSocket API ---------- */
/* one whole text message (NULL on timeout/close) */
static char *ws_read(CURL *c, curl_socket_t sock, Uint64 deadline) {
    size_t cap = 64 * 1024, len = 0;
    char *buf = xmalloc(cap + 1);
    while (SDL_GetTicks() < deadline) {
        size_t rl = 0;
        const struct curl_ws_frame *m = NULL;
        CURLcode rc = curl_ws_recv(c, buf + len, cap - len, &rl, &m);
        if (rc == CURLE_AGAIN) {
            struct pollfd p = {sock, POLLIN, 0};
            poll(&p, 1, 200);
            continue;
        }
        if (rc != CURLE_OK || !m || (m->flags & CURLWS_CLOSE)) break;
        len += rl;
        if (len >= cap) break;
        if (m->bytesleft == 0 && !(m->flags & CURLWS_CONT)) { buf[len] = 0; return buf; }
    }
    free(buf);
    return NULL;
}
static bool ws_send_json(CURL *c, cJSON *o) {
    char *s = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (!s) return false;
    size_t sent = 0;
    CURLcode rc = curl_ws_send(c, s, strlen(s), &sent, 0, CURLWS_TEXT);
    explicit_bzero(s, strlen(s));
    free(s);
    return rc == CURLE_OK;
}

char *ha_hls_url(const char *base, const char *token, const char *entity) {
    if (!base || strncmp(base, "http", 4) || !token || !*token) return NULL;
    char *wsu = str_printf("ws%s/api/websocket", base + 4);
    char host[256];
    url_host(base, host, sizeof host);
    CURL *c = curl_easy_init();
    if (!c) { free(wsu); return NULL; }
    curl_easy_setopt(c, CURLOPT_URL, wsu);
    curl_easy_setopt(c, CURLOPT_CONNECT_ONLY, 2L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    if (local_host(host)) {
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 0L);
        curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 0L);
    }
    char *res = NULL, *msg = NULL;
    Uint64 deadline = SDL_GetTicks() + 12000;
    curl_socket_t sock;
    if (curl_easy_perform(c) != CURLE_OK || curl_easy_getinfo(c, CURLINFO_ACTIVESOCKET, &sock) != CURLE_OK) goto out;
    msg = ws_read(c, sock, deadline); /* auth_required */
    if (!msg || !strstr(msg, "auth_required")) goto out;
    free(msg);
    cJSON *a = cJSON_CreateObject();
    cJSON_AddStringToObject(a, "type", "auth");
    cJSON_AddStringToObject(a, "access_token", token);
    if (!ws_send_json(c, a)) { msg = NULL; goto out; }
    msg = ws_read(c, sock, deadline);
    if (!msg || !strstr(msg, "auth_ok")) goto out;
    free(msg);
    cJSON *q = cJSON_CreateObject();
    cJSON_AddNumberToObject(q, "id", 1);
    cJSON_AddStringToObject(q, "type", "camera/stream");
    cJSON_AddStringToObject(q, "entity_id", entity);
    cJSON_AddStringToObject(q, "format", "hls");
    if (!ws_send_json(c, q)) { msg = NULL; goto out; }
    /* the answer to id 1 (other messages could come first) */
    while ((msg = ws_read(c, sock, deadline))) {
        cJSON *j = cJSON_Parse(msg);
        free(msg);
        msg = NULL;
        if (jint(j, "id", 0) == 1) {
            const char *u = jstr(cJSON_GetObjectItem(j, "result"), "url");
            if (cJSON_IsTrue(cJSON_GetObjectItem(j, "success")) && *u) res = u[0] == '/' ? str_printf("%s%s", base, u) : str_dup(u);
            cJSON_Delete(j);
            break;
        }
        cJSON_Delete(j);
    }
out:
    free(msg);
    free(wsu);
    curl_easy_cleanup(c);
    return res;
}

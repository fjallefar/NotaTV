/* NotaTV app package "cameras" - Cameras: live pictures from your cameras (Debat 13).
 * Sources:
 * - Home Assistant (needs the Home Assistant app, through HomeAssistantIface): stills from /api/camera_proxy/<id>?token=,
 *   live as HLS through the WebSocket API (camera/stream: the camera's own stream, full quality), MJPEG
 *   (/api/camera_proxy_stream) when the camera has no stream
 * - Synology Surveillance Station: one login (also with 2-step codes), the cameras come from the NAS by themselves
 * - Reolink: IP + user + password; the app reads the camera (channels of an NVR, codec), turns RTSP on if it is
 *   off, and picks the best stream the Pi plays well. Stills from the camera's Snap command
 * - other cameras: IP + user + password, the paths the common brands use are tried; or a whole RTSP address
 * "Search the network" finds Synology NAS'es, Reolink cameras and other RTSP cameras on our own subnet (camnet.c).
 * OK = full screen live in mpv. The doorbell: choose a Home Assistant sensor (binary_sensor) and a camera; when it
 * turns on, a small live picture shows in the corner for 30 s (also over other apps; during video a message). */
#define _GNU_SOURCE
#include "tv.h"
#include "camnet.h"
#include "vendor/cJSON.h"
#include "json_util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

extern const NotaApp nota_app;

#define MAXC 24
#define COLS 3
#define TW 552
#define TH 310
#define GAP 36
#define PITCH (TH + 80)

typedef enum { K_HA, K_RTSP, K_REOLINK, K_SYNO } CamKind;
typedef struct {
    char name[96], id[512];   /* HA: entity id; Synology: camera id; others: the stream address */
    char token[96];           /* HA: access_token (changes now and then - refreshed with the states) */
    char snap[512];           /* others: where stills come from (an http JPEG or a smaller stream; "" = the stream) */
    char info[48];            /* "2560x1440 · H.265" */
    CamKind kind;
    char shown[600], next[600]; /* still shown, and the one loading (no blank flash between them) */
    double next_at;
    int fails;                /* stills in a row that did not come: asked for less and less often */
    bool fetching;            /* others: a still is being fetched for it right now */
} Cam;

typedef struct {
    Cam c[MAXC];
    int n, sel, chip;
    bool on_chips, loading;
    unsigned list_gen;  /* the newest list job: an older one that comes in late is dropped */
    double list_again;  /* Home Assistant's tokens are not asked for again before this */
    float scroll;
    const char *busy; /* a setup/search/opening runs: a spinner with this text, keys wait */
} Cams;

static Cams *live;
static unsigned busy_gen; /* counted up when the user leaves a busy state: its result is then dropped */
static const HomeAssistantIface *ha(void) {
    const HomeAssistantIface *h = app_iface("homeassistant");
    return h && h->signed_in() ? h : NULL;
}
static void set_busy(const char *t) { if (live) live->busy = t; }

/* the Synology account (read on the main thread, copied into the jobs) */
static SynoAcc g_syno;
static bool syno_on(void) { return *cfg_get("cam_syno_url", "") && *cfg_get("cam_syno_user", ""); }
static void syno_load(void) {
    snprintf(g_syno.base, sizeof g_syno.base, "%s", cfg_get("cam_syno_url", ""));
    snprintf(g_syno.user, sizeof g_syno.user, "%s", cfg_get("cam_syno_user", ""));
    snprintf(g_syno.pass, sizeof g_syno.pass, "%s", cfg_get("cam_syno_pass", ""));
    snprintf(g_syno.did, sizeof g_syno.did, "%s", cfg_get("cam_syno_did", ""));
    g_syno.gen = syno_gen();
}

/* the cameras shown: cfg cam_json = [{"name","url","snap","kind","info"}, ...] - every camera is chosen by the user,
   also those from Home Assistant (url = entity id) and Synology (url = the camera's id on the NAS).
   (Until 1.1.0 cam_list with \x1e/\x1f separators - but the config turns control characters into spaces, so those
   lists never survived a save) */
static const char *const kind_ids[] = {"ha", "rtsp", "reolink", "syno"};
static void own_fill(Cam *c, const char *name, const char *url, const char *snap, const char *kind, const char *info) {
    memset(c, 0, sizeof *c);
    snprintf(c->name, sizeof c->name, "%s", name ? name : "");
    snprintf(c->id, sizeof c->id, "%s", url);
    snprintf(c->snap, sizeof c->snap, "%s", snap ? snap : "");
    snprintf(c->info, sizeof c->info, "%s", info ? info : "");
    c->kind = K_RTSP;
    for (int k = 0; kind && k < 4; k++) if (!strcmp(kind, kind_ids[k])) c->kind = (CamKind)k;
}
static int own_cams(Cam *out, int max) {
    int n = 0;
    cJSON *arr = cJSON_Parse(cfg_get("cam_json", "[]"));
    const cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        const char *url = cJSON_GetStringValue(cJSON_GetObjectItem(it, "url"));
        if (n >= max || !url || !*url) continue;
        own_fill(&out[n++], cJSON_GetStringValue(cJSON_GetObjectItem(it, "name")), url,
                 cJSON_GetStringValue(cJSON_GetObjectItem(it, "snap")), cJSON_GetStringValue(cJSON_GetObjectItem(it, "kind")),
                 cJSON_GetStringValue(cJSON_GetObjectItem(it, "info")));
    }
    cJSON_Delete(arr);
    /* the old list, if a config still holds one with its separators */
    char *s = str_dup(cfg_get("cam_list", "")), *save = NULL;
    for (char *rec = strtok_r(s, "\x1e", &save); rec && n < max; rec = strtok_r(NULL, "\x1e", &save)) {
        char *us = strchr(rec, '\x1f');
        if (!us || !us[1]) continue;
        *us = 0;
        own_fill(&out[n++], rec, us + 1, "", "rtsp", "");
    }
    explicit_bzero(s, strlen(s));
    free(s);
    return n;
}
static void own_save(const Cam *c, int n) {
    cJSON *arr = cJSON_CreateArray();
    for (int i = 0; i < n; i++) {
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "name", c[i].name);
        cJSON_AddStringToObject(o, "url", c[i].id);
        if (c[i].snap[0]) cJSON_AddStringToObject(o, "snap", c[i].snap);
        cJSON_AddStringToObject(o, "kind", kind_ids[c[i].kind]);
        if (c[i].info[0]) cJSON_AddStringToObject(o, "info", c[i].info);
        cJSON_AddItemToArray(arr, o);
    }
    char *js = cJSON_PrintUnformatted(arr);
    cJSON_Delete(arr);
    cfg_set("cam_json", n && js ? js : "");
    cfg_set("cam_list", "");
    if (js) { explicit_bzero(js, strlen(js)); free(js); }
}
static void clean_field(char *s) { for (; *s; s++) if ((unsigned char)*s < 0x20) *s = ' '; }
static bool own_add(const char *name, const char *url, const char *snap, const char *kind, const char *info) {
    Cam *c = xcalloc(MAXC + 1, sizeof *c);
    int n = own_cams(c, MAXC);
    bool ok = n < MAXC && !strchr(url, '\n') && !strchr(snap, '\n');
    for (int i = 0; i < n; i++) if (!strcmp(c[i].id, url) && !strcmp(kind_ids[c[i].kind], kind)) ok = false;
    if (ok) {
        own_fill(&c[n], name, url, snap, kind, info);
        clean_field(c[n].name);
        clean_field(c[n].info);
        own_save(c, n + 1);
    }
    explicit_bzero(c, sizeof *c * (MAXC + 1));
    free(c);
    return ok;
}
static void own_remove(CamKind kind, const char *id) {
    Cam *c = xcalloc(MAXC, sizeof *c);
    int n = own_cams(c, MAXC), k = 0;
    for (int i = 0; i < n; i++) if (c[i].kind != kind || strcmp(c[i].id, id)) c[k++] = c[i];
    own_save(c, k);
    explicit_bzero(c, sizeof *c * MAXC);
    free(c);
}
static void own_rename(CamKind kind, const char *id, const char *name) {
    Cam *c = xcalloc(MAXC, sizeof *c);
    int n = own_cams(c, MAXC);
    for (int i = 0; i < n; i++)
        if (c[i].kind == kind && !strcmp(c[i].id, id)) { snprintf(c[i].name, sizeof c[i].name, "%s", name); clean_field(c[i].name); }
    own_save(c, n);
    explicit_bzero(c, sizeof *c * MAXC);
    free(c);
}
static bool own_has(CamKind kind, const char *id) {
    Cam *c = xcalloc(MAXC, sizeof *c);
    int n = own_cams(c, MAXC);
    bool yes = false;
    for (int i = 0; i < n; i++) if (c[i].kind == kind && !strcmp(c[i].id, id)) yes = true;
    explicit_bzero(c, sizeof *c * MAXC);
    free(c);
    return yes;
}

/* ---------- loading the list (the chosen cameras; Home Assistant's give their access tokens) ---------- */
typedef struct { Cam c[MAXC]; int n; bool want_ha; unsigned gen; } ListJob;
static void still_drop(char *path) { /* a still that is not shown any more */
    if (!*path) return;
    unlink(path);
    if (img_drop) img_drop(path);
    *path = 0;
}
static void list_work(void *arg) {
    ListJob *j = arg;
    const HomeAssistantIface *h = j->want_ha ? ha() : NULL;
    char *r = h ? h->call("GET", "/api/states", NULL, NULL) : NULL;
    cJSON *arr = r ? cJSON_Parse(r) : NULL;
    free(r);
    const cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(it, "entity_id"));
        const char *tok = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(it, "attributes"), "access_token"));
        if (!id || !tok || strncmp(id, "camera.", 7)) continue;
        for (int i = 0; i < j->n; i++)
            if (j->c[i].kind == K_HA && !strcmp(j->c[i].id, id)) snprintf(j->c[i].token, sizeof j->c[i].token, "%s", tok);
    }
    cJSON_Delete(arr);
}
static void list_done(void *arg) {
    ListJob *j = arg;
    Cams *v = live;
    if (v && v->list_gen == j->gen) {
        /* keep the stills that were already shown for the same camera */
        for (int k = 0; k < v->n; k++) {
            bool kept = false;
            for (int i = 0; i < j->n && !kept; i++)
                if (j->c[i].kind == v->c[k].kind && !strcmp(j->c[i].id, v->c[k].id)) {
                    kept = true;
                    memcpy(j->c[i].shown, v->c[k].shown, sizeof j->c[i].shown);
                    memcpy(j->c[i].next, v->c[k].next, sizeof j->c[i].next);
                    j->c[i].next_at = v->c[k].next_at;
                    j->c[i].fails = v->c[k].fails;
                    j->c[i].fetching = v->c[k].fetching;
                    if (!j->c[i].token[0]) memcpy(j->c[i].token, v->c[k].token, sizeof j->c[i].token); /* Home Assistant did not answer */
                    else if (strcmp(j->c[i].token, v->c[k].token)) { j->c[i].fails = 0; j->c[i].next_at = 0; } /* a new one: try at once */
                }
            if (!kept) { still_drop(v->c[k].shown); still_drop(v->c[k].next); } /* removed */
        }
        memcpy(v->c, j->c, sizeof j->c[0] * j->n);
        v->n = j->n;
        if (v->sel >= v->n) v->sel = v->n ? v->n - 1 : 0;
        v->loading = false;
    }
    explicit_bzero(j, sizeof *j);
    free(j);
}
static void load_list(Cams *v) {
    v->loading = true;
    v->list_again = app_time() + 15;
    ListJob *j = xcalloc(1, sizeof(ListJob));
    j->gen = ++v->list_gen;
    syno_load();
    j->n = own_cams(j->c, MAXC);
    for (int i = 0; i < j->n; i++) if (j->c[i].kind == K_HA) j->want_ha = true;
    if (!v->n && j->n) {
        /* show the tiles at once: the others' stills start now, Home Assistant's when its tokens are in
           (/api/states can take a while on a big Home Assistant) */
        memcpy(v->c, j->c, sizeof j->c[0] * j->n);
        v->n = j->n;
        v->sel = 0;
        v->loading = false;
    }
    job_submit_q(JQ_SLOW, list_work, list_done, j);
}

/* ---------- stills ---------- */
/* w x h: the box it is shown in (UI pixels). Home Assistant scales the JPEG down itself (to the nearest size at least
   this big), so a 2560x1440 camera does not mean a big download and a slow decode + upload on the Pi */
static char *ha_snap(const Cam *c, int w, int h) {
    const HomeAssistantIface *hi = ha();
    if (!hi) return NULL;
    float sc = gfx_scale() > 0 ? gfx_scale() : 1;
    char *tok = url_encode(c->token);
    char *u = str_printf("%s/api/camera_proxy/%s?token=%s&width=%d&height=%d&n=%ld", hi->base(), c->id, tok,
                         (int)(w * sc), (int)(h * sc), (long)time(NULL));
    free(tok);
    return u;
}

/* the others: every camera fetches its own still in its own thread (before: one HTTP still and one ffmpeg frame at
   a time for all cameras, so with 6 cameras the last tile came many seconds after the first). Capped, so the Pi
   does not run many ffmpeg's at once */
#define SNAP_MAX_HTTP 6
#define SNAP_MAX_FFMPEG 3
#define SNAP_EVERY 1.0 /* seconds between a camera's stills in the grid */
typedef struct { char id[512], src[1024], out[96]; CamKind kind; bool http; SynoAcc acc; } SnapJob;
static unsigned snap_n;
static int snap_running[2]; /* [0] ffmpeg, [1] HTTP - only touched on the main thread */
static bool ffmpeg_frame(const char *src, const char *out, bool quick) {
    /* one frame, small (the grid shows it 552 wide); no shell, so nothing in the address can be run as a command
       (the address, with its login, is in ps on the box while it runs; the log bundle masks it).
       quick: read only a little of the stream before decoding (most cameras send the codec details at once) */
    bool rtsp = !strncmp(src, "rtsp", 4);
    const char *argv[32];
    int n = 0;
    argv[n++] = "timeout"; argv[n++] = quick ? "8" : "15";
    argv[n++] = "ffmpeg"; argv[n++] = "-nostdin"; argv[n++] = "-loglevel"; argv[n++] = "error";
    if (rtsp) { argv[n++] = "-rtsp_transport"; argv[n++] = "tcp"; }
    if (quick) { argv[n++] = "-probesize"; argv[n++] = "262144"; argv[n++] = "-analyzeduration"; argv[n++] = "500000"; }
    argv[n++] = "-timeout"; argv[n++] = "5000000";
    argv[n++] = "-i"; argv[n++] = src;
    argv[n++] = "-an"; argv[n++] = "-frames:v"; argv[n++] = "1"; argv[n++] = "-vf"; argv[n++] = "scale=640:-2";
    argv[n++] = "-y"; argv[n++] = out;
    argv[n] = NULL;
    unlink(out);
    free(run_capture_argv(argv));
    return access(out, R_OK) == 0;
}
static const char *setup_err(int e);
/* tells once per visit why there are no pictures from the Synology */
static bool syno_told;
static void syno_tell(void) {
    int e = syno_problem();
    if (e == SETUP_OK) { syno_told = false; return; }
    if (syno_told) return;
    syno_told = true;
    app_toast("Synology: %s", e == SETUP_OTP ? T("Sign in again with a new 2-step code") : setup_err(e));
}
static void snap_done(void *arg);
static int snap_thread(void *arg) {
    SnapJob *j = arg;
    if (j->kind == K_SYNO) syno_snapshot(&j->acc, j->id, j->out);
    else if (j->http) lan_fetch_jpeg(j->src, j->out, 8);
    else if (!ffmpeg_frame(j->src, j->out, true)) ffmpeg_frame(j->src, j->out, false);
    job_submit_q(JQ_FAST, NULL, snap_done, j); /* snap_done runs on the main thread */
    return 0;
}
static void snap_done(void *arg) {
    SnapJob *j = arg;
    snap_running[j->http]--;
    Cams *v = live;
    bool used = false;
    for (int i = 0; v && i < v->n; i++)
        if (v->c[i].kind == j->kind && !strcmp(v->c[i].id, j->id)) {
            Cam *c = &v->c[i];
            c->fetching = false;
            /* the next one 1 s after this one is in (counted from now, so a slow camera is not asked again while
               it is still answering); a camera that gives none: 2, 4, 8 ... at most 30 s */
            bool got = access(j->out, R_OK) == 0;
            c->fails = got ? 0 : c->fails < 5 ? c->fails + 1 : 5;
            c->next_at = app_time() + (c->fails < 5 ? SNAP_EVERY * (1 << c->fails) : 30);
            if (!got && c->kind == K_SYNO) syno_tell();
            if (got && !c->next[0]) {
                snprintf(c->next, sizeof c->next, "%s", j->out);
                used = true;
            }
            break;
        }
    if (!used) unlink(j->out);
    explicit_bzero(j, sizeof *j);
    free(j);
}

static void refresh_snaps(Cams *v) {
    double now = app_time();
    for (int i = 0; i < v->n; i++) {
        Cam *c = &v->c[i];
        /* the loading one replaces the shown one once it is ready (or failed) */
        if (c->next[0]) {
            ImgState st = img_state(img_get(c->next));
            if (st == IMG_READY) {
                still_drop(c->shown);
                memcpy(c->shown, c->next, sizeof c->shown);
                c->next[0] = 0;
            } else if (st == IMG_FAILED) still_drop(c->next);
            continue;
        }
        if (now < c->next_at || c->fetching) continue;
        if (c->kind == K_HA) {
            /* its access token comes with the list, and Home Assistant changes it every few minutes */
            if ((!c->token[0] || c->fails >= 2) && now >= v->list_again && ha()) { load_list(v); return; }
            if (!c->token[0]) continue;
        }
        bool http = c->kind == K_SYNO || c->kind == K_HA || !strncmp(c->snap, "http", 4);
        if (snap_running[http] >= (http ? SNAP_MAX_HTTP : SNAP_MAX_FFMPEG)) continue;
        char *hs = c->kind == K_HA ? ha_snap(c, TW, TH) : NULL;
        if (c->kind == K_HA && !hs) continue; /* signed out of Home Assistant */
        SnapJob *j = xcalloc(1, sizeof *j);
        snprintf(j->id, sizeof j->id, "%s", c->id);
        snprintf(j->src, sizeof j->src, "%s", hs ? hs : c->snap[0] ? c->snap : c->id);
        free(hs);
        snprintf(j->out, sizeof j->out, "/tmp/notatv-cam-%u.jpg", ++snap_n);
        j->kind = c->kind;
        j->http = http;
        if (c->kind == K_SYNO) j->acc = g_syno;
        SDL_Thread *th = SDL_CreateThread(snap_thread, "camsnap", j);
        if (!th) { explicit_bzero(j, sizeof *j); free(j); c->next_at = now + 2; continue; }
        SDL_DetachThread(th);
        snap_running[http]++;
        c->fetching = true;
    }
}

/* ---------- live ----------
 * A NotaTV with vview (video in the UI): the camera opens as a popup window over the grid - the tile grows into a box
 * with the latest still, the live picture fades in over it, Back shrinks it into the tile again. The menus stay on
 * screen the whole time. An older NotaTV: the tile grows to full screen and mpv shows the camera (as in 1.1). */
#define POP_W 1280
#define POP_H 720
#define POP_X ((UI_W - POP_W) / 2)
#define POP_Y 130
#define POP_R 24
#define POP_GROW 0.32
typedef enum { HOW_RTSP, HOW_MJPEG, HOW_HLS } LiveHow;
typedef struct {
    Cam c;
    double t0, t_end, t_pic; /* opened, the closing shrink began, the first live picture */
    bool started, finished;
    bool inui;               /* vview: the popup window */
    VView *vv;
    bool wait_pre;           /* the early start's address is still being fetched: it comes to this view */
    float tx, ty;            /* the tile it grew out of */
} View;
static Screen *view_scr;
static void view_close(void) {
    View *v = view_scr ? view_scr->st : NULL;
    if (!v || v->finished) return;
    v->finished = true;
    v->t_end = app_time();
}

static void play_url(const char *name, const char *url, LiveHow how) {
    static const char *rtsp_extra[] = {"--profile=low-latency", "--rtsp-transport=tcp", "--untimed", "--cache=no", NULL};
    static const char *mjpeg_extra[] = {"--profile=low-latency", "--untimed", "--cache=no", "--demuxer-lavf-format=mpjpeg", NULL};
    PlayRequest rq = {0};
    rq.url = url;
    rq.title = name;
    rq.is_live = true;
    rq.media_hdr = 1; /* cameras are SDR: the player need not probe the stream first ("Loading…" for a second or two) */
    rq.extra = how == HOW_MJPEG ? mjpeg_extra : how == HOW_RTSP ? rtsp_extra : NULL;
    /* an older NotaTV shows Live TV's last channel banner over every live playback: not ours */
    unlink("/tmp/notatv-chan.json");
    player_run(&rq);
}
static VView *vv_open(const char *url, LiveHow how) {
    static const char *rtsp_o[] = {"profile=low-latency", "rtsp-transport=tcp", "untimed=yes", "cache=no", NULL};
    static const char *mjpeg_o[] = {"profile=low-latency", "untimed=yes", "cache=no", "demuxer-lavf-format=mpjpeg", NULL};
    /* Home Assistant's HLS: start at the live edge (ffmpeg starts 3 segments back by default - seconds of waiting
       for pictures that are old anyway) */
    static const char *hls_o[] = {"profile=low-latency", "cache=no", "demuxer-lavf-o=live_start_index=-1", NULL};
    return vview_open(url, how == HOW_MJPEG ? mjpeg_o : how == HOW_RTSP ? rtsp_o : hls_o);
}

/* Started early: OK on a camera opens its menu and connects at once (most choose Watch live), so the picture is
 * (nearly) there when the popup opens. While the menu is up it is drawn invisibly, so its pictures keep flowing
 * instead of piling up (a live picture behind time). Any other choice closes it. */
static struct {
    VView *vv;
    CamKind kind;
    char id[512];
    unsigned gen;  /* counted up when it is dropped: a job for an older one is ignored */
    bool on;       /* started for this camera (vv may still come from a job) */
} pre;
static void pre_cancel(void) {
    if (pre.vv) vview_close(pre.vv);
    pre.vv = NULL;
    pre.on = false;
    pre.gen++;
    explicit_bzero(pre.id, sizeof pre.id);
}

/* the address is known: in the popup window, or (older NotaTV) full screen in mpv until Back */
static void show_url(const char *name, const char *url, LiveHow how) {
    View *v = view_scr ? view_scr->st : NULL;
    if (v && v->inui) {
        v->vv = vv_open(url, how);
        if (!v->vv) { app_toast(T("Could not show the camera")); view_close(); }
        return;
    }
    play_url(name, url, how);
    view_close();
}

typedef struct {
    char name[96], id[512], token[96], base[512], hatok[400], *url;
    CamKind kind;
    SynoAcc acc;
    unsigned gen, pgen;
    bool pre; /* started early from the menu (pre) */
} LiveJob;
static void live_work(void *arg) {
    LiveJob *j = arg;
    if (j->kind == K_HA) j->url = ha_hls_url(j->base, j->hatok, j->id);
    else if (j->kind == K_SYNO) j->url = syno_live_url(&j->acc, j->id);
}
/* an early start's address came: to the popup if it is open by now (and waits for it), else kept in pre */
static void pre_ready(const char *url, LiveHow how) {
    View *v = view_scr ? view_scr->st : NULL;
    if (v && v->inui && v->wait_pre) {
        v->wait_pre = false;
        pre.on = false;
        show_url(v->c.name, url, how);
        return;
    }
    pre.vv = vv_open(url, how);
    if (!pre.vv) pre.on = false;
}
static void live_done(void *arg) {
    LiveJob *j = arg;
    if (j->pre) {
        if (j->pgen == pre.gen && pre.on) {
            if (j->url) pre_ready(j->url, j->kind == K_HA ? HOW_HLS : HOW_RTSP);
            else if (j->kind == K_HA && ha()) {
                char *tok = url_encode(j->token), *u = str_printf("%s/api/camera_proxy_stream/%s?token=%s", ha()->base(), j->id, tok);
                pre_ready(u, HOW_MJPEG);
                explicit_bzero(u, strlen(u));
                free(tok);
                free(u);
            } else {
                View *v = view_scr ? view_scr->st : NULL;
                if (v && v->wait_pre) { app_toast(T("Could not get the live picture from Synology")); view_close(); }
                pre.on = false;
            }
        }
        if (j->url) { explicit_bzero(j->url, strlen(j->url)); free(j->url); }
        explicit_bzero(j, sizeof *j);
        free(j);
        return;
    }
    bool mine = j->gen == busy_gen && view_scr; /* Back in the opening view drops it */
    if (mine && j->url) show_url(j->name, j->url, j->kind == K_HA ? HOW_HLS : HOW_RTSP);
    else if (mine && j->kind == K_HA) { /* no stream in Home Assistant for this camera: its MJPEG */
        const HomeAssistantIface *h = ha();
        if (h) {
            char *tok = url_encode(j->token), *u = str_printf("%s/api/camera_proxy_stream/%s?token=%s", h->base(), j->id, tok);
            show_url(j->name, u, HOW_MJPEG);
            explicit_bzero(u, strlen(u));
            free(tok);
            free(u);
        } else view_close();
    } else if (mine) { app_toast(T("Could not get the live picture from Synology")); view_close(); }
    if (j->url) { explicit_bzero(j->url, strlen(j->url)); free(j->url); }
    explicit_bzero(j, sizeof *j);
    free(j);
}
static LiveJob *live_job(const Cam *c) {
    LiveJob *j = xcalloc(1, sizeof *j);
    snprintf(j->name, sizeof j->name, "%s", c->name);
    snprintf(j->id, sizeof j->id, "%s", c->id);
    snprintf(j->token, sizeof j->token, "%s", c->token);
    j->kind = c->kind;
    j->gen = busy_gen;
    if (c->kind == K_HA) {
        const HomeAssistantIface *h = ha();
        if (!h) { free(j); return NULL; }
        snprintf(j->base, sizeof j->base, "%s", h->base());
        /* the Home Assistant app's access token (the REST interface has no WebSocket) */
        snprintf(j->hatok, sizeof j->hatok, "%s", cfg_get("ha_token", ""));
    } else j->acc = g_syno;
    return j;
}
/* OK on a camera: connect while its menu is up (a NotaTV with vview only) */
static void pre_start(const Cam *c) {
    pre_cancel();
    if (!vview_open) return;
    pre.on = true;
    pre.kind = c->kind;
    snprintf(pre.id, sizeof pre.id, "%s", c->id);
    if (c->kind == K_RTSP || c->kind == K_REOLINK) {
        pre.vv = vv_open(c->id, HOW_RTSP);
        if (!pre.vv) pre.on = false;
        return;
    }
    LiveJob *j = live_job(c);
    if (!j) { pre.on = false; return; }
    j->pre = true;
    j->pgen = pre.gen;
    job_submit_q(JQ_SLOW, live_work, live_done, j);
}
static void play_live(const Cam *c) {
    if (c->kind == K_RTSP || c->kind == K_REOLINK) { show_url(c->name, c->id, HOW_RTSP); return; }
    LiveJob *j = live_job(c);
    if (!j) { view_close(); return; }
    job_submit_q(JQ_SLOW, live_work, live_done, j);
}

/* ---------- the opening view ---------- */
static void cams_draw(Screen *s);
static const char *source_name(CamKind k);
/* an older NotaTV: the still goes to mpv's OSD script (/tmp/notatv-cover.json), shown until the first video frame */
static void cover_write(const Cam *c) {
    unlink("/tmp/notatv-cover.json");
    int w = 0, h = 0;
    if (!c->shown[0] || !img_export_bgra(c->shown, "/tmp/notatv-cover.bgra", 1280, 720, &w, &h) || w <= 0 || h <= 0) return;
    FILE *f = fopen("/tmp/notatv-cover.json", "w");
    if (!f) return;
    fprintf(f, "{\"file\":\"/tmp/notatv-cover.bgra\",\"w\":%d,\"h\":%d}", w, h);
    fclose(f);
}
static float ease(float t) { t = t < 0 ? 0 : t > 1 ? 1 : t; return 1 - (1 - t) * (1 - t) * (1 - t); }
static void view_draw(Screen *s) {
    View *v = s->st;
    if (!v->inui) { /* an older NotaTV: full screen */
        fill_rrect(0, 0, UI_W, UI_H, 0, RGB(0, 0, 0));
        bool img = v->c.shown[0] && img_draw_cover(img_get(v->c.shown), 0, 0, UI_W, UI_H, 0, 1);
        if (!v->finished && (!img || app_time() - v->t0 > 1.5)) draw_spinner(UI_W / 2, UI_H / 2, 34, RGBA(255, 255, 255, 220));
        return;
    }
    /* the grid as it is (its stills keep coming), dimmed, with the box growing out of the tile or shrinking back */
    if (live) { Screen g = {.st = live}; cams_draw(&g); }
    double now = app_time();
    float p = v->finished ? 1 - ease((float)((now - v->t_end) / POP_GROW)) : ease((float)((now - v->t0) / POP_GROW));
    fill_rrect(0, 0, UI_W, UI_H, 0, RGBA(0, 0, 0, (uint8_t)(195 * p)));
    float x = v->tx + (POP_X - v->tx) * p, y = v->ty + (POP_Y - v->ty) * p;
    float w = TW + (POP_W - TW) * p, h = TH + (POP_H - TH) * p, r = 16 + (POP_R - 16) * p;
    draw_shadow(x, y, w, h, r, 40, p);
    fill_rrect(x, y, w, h, r, RGB(0, 0, 0));
    /* the still, fitted as the video is: the live picture fades in over it (and the still out, should the shapes
       differ a little) */
    float a = v->t_pic > 0 && !v->finished ? ease((float)((now - v->t_pic) / 0.25)) : 0;
    bool img = v->c.shown[0] && img_draw(img_get(v->c.shown), x, y, w, h, r, 1 - a);
    bool pic = false;
    if (v->vv && !v->finished) {
        pic = vview_draw(v->vv, x, y, w, h, r, a);
        if (pic && v->t_pic <= 0) v->t_pic = now;
    }
    text_draw_clip(F_SEMI, 32, POP_X, POP_Y + POP_H + 26, POP_W, RGBA(255, 255, 255, (uint8_t)(255 * p)), AL_LEFT, v->c.name);
    char sub[128];
    snprintf(sub, sizeof sub, "%s%s%s", source_name(v->c.kind), v->c.info[0] ? " · " : "", v->c.info);
    text_draw_clip(F_REG, 22, POP_X, POP_Y + POP_H + 68, POP_W, RGBA(255, 255, 255, (uint8_t)(150 * p)), AL_LEFT, sub);
    if (!v->finished && !pic && (!img || now - v->t0 > 1.5)) draw_spinner(x + w / 2, y + h / 2, 34, RGBA(255, 255, 255, 220));
}
static void view_update(Screen *s, float dt) {
    View *v = s->st;
    if (!v->inui) {
        if (v->finished) { app_pop(); return; } /* (after the picture, or when it could not be opened) */
        if (!v->started && app_time() - v->t0 > 0.42) { /* the grow animation is done: now the picture */
            v->started = true;
            cover_write(&v->c);
            play_live(&v->c);
        }
        return;
    }
    if (v->finished) {
        if (v->vv) { vview_close(v->vv); v->vv = NULL; } /* (shrinks with the still) */
        if (app_time() - v->t_end >= POP_GROW) app_pop();
        return;
    }
    if (!v->started) { /* the stream started from the menu (pre), else now - it connects while the box grows */
        v->started = true;
        if (pre.on && pre.kind == v->c.kind && !strcmp(pre.id, v->c.id)) {
            if (pre.vv) { v->vv = pre.vv; pre.vv = NULL; pre.on = false; }
            else v->wait_pre = true; /* its address comes from a job (pre_ready) */
        } else {
            pre_cancel();
            play_live(&v->c);
        }
    }
    if (v->vv && vview_state(v->vv) < 0) { /* it ended or could not be played */
        if (v->t_pic <= 0) app_toast(T("Could not show the camera"));
        view_close();
    }
}
static bool view_input(Screen *s, const InputEvent *ev) {
    if (ev->a == A_BACK) { busy_gen++; view_close(); }
    return ev->a != A_HOME;
}
static void view_destroy(Screen *s) {
    View *v = s->st;
    if (view_scr == s) view_scr = NULL;
    if (v->vv) vview_close(v->vv);
    if (v->wait_pre) pre_cancel();
    unlink("/tmp/notatv-cover.json");
    unlink("/tmp/notatv-cover.bgra");
    explicit_bzero(v, sizeof *v);
    free(v);
    free(s);
}
static void view_open(Cams *g, int i) {
    if (!g || i < 0 || i >= g->n || view_scr) return;
    if (g->c[i].kind == K_HA && !ha()) { app_toast(T("Sign in to the Home Assistant app first")); pre_cancel(); return; }
    View *v = xcalloc(1, sizeof *v);
    v->c = g->c[i];
    v->t0 = app_time();
    v->inui = vview_open != NULL;
    v->tx = 96 + (i % COLS) * (TW + GAP); /* the tile's place in the grid (as cams_draw puts it) */
    v->ty = 230 + (i / COLS) * PITCH - g->scroll;
    Screen *s = xcalloc(1, sizeof *s);
    s->name = "cameras-view";
    s->st = v;
    s->draw = view_draw;
    s->update = view_update;
    s->input = view_input;
    s->destroy = view_destroy;
    view_scr = s;
    /* popup: the box grows in view_draw over the grid, so the system's opening must not zoom (a doubled grid) */
    if (app_set_origin) {
        if (v->inui) app_set_origin(0, 0, UI_W, UI_H, 0);
        else app_set_origin(v->tx, v->ty, TW, TH, 16);
    } else v->t0 -= 1; /* an older NotaTV: no growing, straight to the picture */
    app_push(s);
}

/* ---------- choosing several at once (a list with ticks) ---------- */
#define MAXPICK 32
typedef void (*PickDone)(const bool *on, int n);
typedef struct {
    char title[160], lab[MAXPICK][160], sub[MAXPICK][96];
    bool on[MAXPICK], on_btn;
    int n, sel, btn;
    float scroll;
    PickDone cb;
} Pick;
#define PICK_Y0 170
#define PICK_RH 92
#define PICK_BOTTOM (UI_H - 200)

static int pick_count(const Pick *p) { int c = 0; for (int i = 0; i < p->n; i++) c += p->on[i]; return c; }
static void pick_draw(Screen *s) {
    Pick *p = s->st;
    draw_background();
    draw_topbar(p->title);
    clip_push(0, PICK_Y0 - 20, UI_W, PICK_BOTTOM - PICK_Y0 + 20);
    for (int i = 0; i < p->n; i++) {
        float x = 96, w = UI_W - 192, h = PICK_RH - 14, y = PICK_Y0 + i * PICK_RH - p->scroll;
        if (y + h < PICK_Y0 - 20 || y > PICK_BOTTOM) continue;
        bool f = !p->on_btn && i == p->sel;
        float fa = ui_focus(&p->on[i], f);
        ui_focus_under(x, y, w, h, 18, fa);
        fill_rrect(x, y, w, h, 18, C_SURFACE);
        float cx = x + 46, cy = y + h / 2;
        fill_rrect(cx - 19, cy - 19, 38, 38, 11, p->on[i] ? C_ACCENT : RGBA(255, 255, 255, 36));
        if (p->on[i]) draw_icon(ICON_CHECK, cx, cy, 26, RGB(255, 255, 255));
        bool sub = p->sub[i][0] != 0;
        text_draw_clip(F_SEMI, 28, x + 88, y + (sub ? 10 : 22), w - 120, f ? C_TEXT : C_TEXT2, AL_LEFT, p->lab[i]);
        if (sub) text_draw_clip(F_REG, 21, x + 88, y + 46, w - 120, C_TEXT3, AL_LEFT, p->sub[i]);
        ui_focus_over(x, y, w, h, 18, fa);
    }
    clip_pop();
    int c = pick_count(p);
    char add[64];
    if (c) snprintf(add, sizeof add, T("Add %d"), c);
    else snprintf(add, sizeof add, "%s", T("Add"));
    const char *b[2] = {add, c == p->n ? T("Select none") : T("Select all")};
    draw_buttons(UI_W / 2, UI_H - 150, b, 2, p->on_btn ? p->btn : -1);
}
static void pick_update(Screen *s, float dt) {
    Pick *p = s->st;
    float vis = PICK_BOTTOM - PICK_Y0, max = p->n * PICK_RH - vis;
    float t = (p->sel - 3) * (float)PICK_RH;
    if (t > max) t = max;
    if (t < 0) t = 0;
    p->scroll = anim_to(p->scroll, t, dt, 12);
}
static bool pick_input(Screen *s, const InputEvent *ev) {
    Pick *p = s->st;
    if (p->on_btn) {
        int b = p->btn;
        if (buttons_nav(&b, 2, ev)) { p->btn = b; return true; }
        if (ev->a == A_UP) { p->on_btn = false; return true; }
        if (ev->a == A_BACK) { app_pop(); return true; }
        if (ev->a != A_OK) return ev->a != A_HOME;
        if (b == 1) { bool all = pick_count(p) == p->n; for (int i = 0; i < p->n; i++) p->on[i] = !all; return true; }
        if (!pick_count(p)) { app_toast(T("Choose at least one")); return true; }
        bool on[MAXPICK];
        memcpy(on, p->on, sizeof on);
        int n = p->n;
        PickDone cb = p->cb;
        app_pop(); /* p is gone after this */
        cb(on, n);
        return true;
    }
    switch (ev->a) {
    case A_UP: if (p->sel > 0) p->sel--; return true;
    case A_DOWN: if (p->sel + 1 < p->n) p->sel++; else { p->on_btn = true; p->btn = 0; } return true;
    case A_OK: p->on[p->sel] = !p->on[p->sel]; return true;
    case A_BACK: app_pop(); return true;
    default: return ev->a != A_HOME;
    }
}
static void pick_destroy(Screen *s) { free(s->st); free(s); }
static Pick *pick_new(const char *title, PickDone cb) {
    Pick *p = xcalloc(1, sizeof *p);
    snprintf(p->title, sizeof p->title, "%s", title);
    p->cb = cb;
    return p;
}
static void pick_show(Pick *p) {
    Screen *s = xcalloc(1, sizeof *s);
    s->name = "cameras-pick";
    s->st = p;
    s->draw = pick_draw;
    s->update = pick_update;
    s->input = pick_input;
    s->destroy = pick_destroy;
    app_push(s);
}

/* the cameras a picker offers (Home Assistant, Synology): added as they are when ticked */
static NewCam offer[MAXPICK];
static int n_offer;
static void reload(void) { if (live) load_list(live); }
static void added_toast(int added, int dup) {
    if (added == 1) app_toast(T("Camera added"));
    else if (added > 1) app_toast(T("%d cameras added"), added);
    else if (dup) app_toast(T("The camera is already added"));
}
static void offer_done(const bool *on, int n) {
    int added = 0, dup = 0;
    for (int i = 0; i < n && i < n_offer; i++) {
        if (!on[i]) continue;
        /* the picker's second line (e.g. the entity id) is only there to tell cameras apart while choosing */
        if (own_add(offer[i].name, offer[i].url, offer[i].snap, offer[i].kind, strcmp(offer[i].kind, "ha") ? offer[i].info : "")) added++;
        else dup++;
    }
    explicit_bzero(offer, sizeof offer);
    n_offer = 0;
    added_toast(added, dup);
    reload();
}
static void offer_show(const char *title, const char *none) {
    if (!n_offer) { app_toast("%s", none); return; }
    Pick *p = pick_new(title, offer_done);
    for (int i = 0; i < n_offer; i++) {
        snprintf(p->lab[i], sizeof p->lab[i], "%s", offer[i].name);
        snprintf(p->sub[i], sizeof p->sub[i], "%s", offer[i].info);
    }
    p->n = n_offer;
    pick_show(p);
}

/* ---------- Home Assistant: choose which of its cameras to show ---------- */
typedef struct { NewCam c[MAXPICK]; int n; bool ok; unsigned gen; } HaJob;
static void ha_work(void *arg) {
    HaJob *j = arg;
    const HomeAssistantIface *h = ha();
    char *r = h ? h->call("GET", "/api/states", NULL, NULL) : NULL;
    cJSON *arr = r ? cJSON_Parse(r) : NULL;
    free(r);
    j->ok = arr != NULL;
    const cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(it, "entity_id"));
        if (!id || strncmp(id, "camera.", 7) || j->n >= MAXPICK || strlen(id) >= sizeof j->c[0].url) continue;
        const char *fn = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(it, "attributes"), "friendly_name"));
        NewCam *c = &j->c[j->n++];
        snprintf(c->name, sizeof c->name, "%s", fn && *fn ? fn : id + 7);
        snprintf(c->url, sizeof c->url, "%s", id);
        snprintf(c->kind, sizeof c->kind, "ha");
        snprintf(c->info, sizeof c->info, "%s", id);
    }
    cJSON_Delete(arr);
}
static void ha_done(void *arg) {
    HaJob *j = arg;
    bool mine = j->gen == busy_gen;
    if (live && mine) live->busy = NULL;
    if (mine && !j->ok) app_toast(T("Cannot reach Home Assistant"));
    else if (mine) {
        n_offer = 0;
        for (int i = 0; i < j->n; i++) if (!own_has(K_HA, j->c[i].url)) offer[n_offer++] = j->c[i];
        if (!n_offer && j->n) app_toast(T("All the cameras from Home Assistant are added"));
        else offer_show(T("Cameras in Home Assistant"), T("Home Assistant has no cameras"));
    }
    free(j);
}
static void ha_pick_start(void) {
    if (!ha()) { app_toast(T("Sign in to the Home Assistant app first")); return; }
    HaJob *j = xcalloc(1, sizeof *j);
    j->gen = busy_gen;
    set_busy(T("Getting the cameras from Home Assistant…"));
    job_submit_q(JQ_SLOW, ha_work, ha_done, j);
}

/* ---------- Synology: choose which cameras to show (signed in) ---------- */
typedef struct { SynoAcc acc; SynoCam c[MAXPICK]; int n; unsigned gen; } SynoListJob;
static void syno_list_work(void *arg) { SynoListJob *j = arg; j->n = syno_list(&j->acc, j->c, MAXPICK); }
static void syno_list_done(void *arg) {
    SynoListJob *j = arg;
    bool mine = j->gen == busy_gen;
    if (live && mine) live->busy = NULL;
    if (mine && j->n < 0) {
        syno_told = false;
        if (syno_problem() != SETUP_OK) syno_tell(); /* the login was refused: say why */
        else app_toast(T("Could not get the cameras from Synology"));
    }
    else if (mine) {
        n_offer = 0;
        for (int i = 0; i < j->n; i++) {
            if (own_has(K_SYNO, j->c[i].id)) continue;
            NewCam *c = &offer[n_offer++];
            memset(c, 0, sizeof *c);
            snprintf(c->name, sizeof c->name, "%s", j->c[i].name);
            snprintf(c->url, sizeof c->url, "%s", j->c[i].id);
            snprintf(c->kind, sizeof c->kind, "syno");
        }
        if (!n_offer && j->n) app_toast(T("All the cameras from Synology are added"));
        else offer_show(T("Cameras in Surveillance Station"), T("Surveillance Station has no cameras"));
    }
    explicit_bzero(j, sizeof *j);
    free(j);
}
static void syno_pick_start(void) {
    syno_load();
    syno_retry();
    SynoListJob *j = xcalloc(1, sizeof *j);
    j->acc = g_syno;
    j->gen = busy_gen;
    set_busy(T("Getting the cameras from Synology…"));
    job_submit_q(JQ_SLOW, syno_list_work, syno_list_done, j);
}

/* ---------- setting up devices: Reolink, other cameras and a Synology login, one or several at once ---------- */
typedef struct { FoundKind kind; char host[200], name[96]; } Dev;
static struct {
    Dev dev[24];
    int ndev;
    bool cam_creds, want_syno, syno_creds;
    char user[96], pass[160];                        /* for the cameras */
    char syno_host[200], suser[96], spass[160];      /* for the Synology */
    SynoAcc acc;                                     /* kept between the password and the 2-step code */
} S;
static void setup_wipe(void) { explicit_bzero(&S, sizeof S); }

static const char *setup_err(int e) {
    switch (e) {
    case SETUP_AUTH: return T("Wrong username or password");
    case SETUP_NOSTREAM: return T("Found no video on the camera - check that RTSP is turned on in its settings");
    case SETUP_NOSS: return T("Surveillance Station is not installed on the Synology");
    case SETUP_PERM: return T("That user may not use Surveillance Station");
    case SETUP_OTP_BAD: return T("The code was not accepted");
    default: return T("Could not reach the device - check the address");
    }
}

typedef struct {
    Dev dev[24];
    int ndev;
    char user[96], pass[160];
    bool do_syno;
    char syno_host[200], otp[16];
    SynoAcc acc;
    NewCam out[MAXPICK];
    int nout, fails, first_err, syno_err;
    bool rtsp_on, syno_pick; /* syno_pick: a Synology already signed in was ticked - its cameras next */
    unsigned gen;
} SetupJob;
static void setup_work(void *arg) {
    SetupJob *j = arg;
    SetupRes *r = xcalloc(1, sizeof *r);
    for (int i = 0; i < j->ndev; i++) {
        if (j->dev[i].kind == FOUND_REOLINK) reolink_setup(j->dev[i].host, j->user, j->pass, r);
        else generic_setup(j->dev[i].host, j->user, j->pass, j->dev[i].name, r);
        if (r->rtsp_turned_on) j->rtsp_on = true;
        if (!r->n) { if (!j->fails++) j->first_err = r->err ? r->err : SETUP_NOSTREAM; }
        for (int k = 0; k < r->n && j->nout < MAXPICK; k++) j->out[j->nout++] = r->c[k];
    }
    explicit_bzero(r, sizeof *r);
    free(r);
    if (!j->do_syno) return;
    if (!j->acc.base[0]) {
        char *b = syno_find_base(j->syno_host);
        if (!b) { j->syno_err = SETUP_UNREACHABLE; return; }
        snprintf(j->acc.base, sizeof j->acc.base, "%s", b);
        free(b);
    }
    j->syno_err = syno_login(&j->acc, j->otp);
}
static void otp_done(void *ud, const char *text);
static void setup_done(void *arg) {
    SetupJob *j = arg;
    bool mine = j->gen == busy_gen;
    if (live && mine) live->busy = NULL;
    if (!mine) { explicit_bzero(j, sizeof *j); free(j); return; }
    if (j->ndev) {
        int added = 0, dup = 0;
        for (int i = 0; i < j->nout; i++) {
            if (own_add(j->out[i].name, j->out[i].url, j->out[i].snap, j->out[i].kind, j->out[i].info)) added++;
            else dup++;
        }
        added_toast(added, dup);
        if (j->fails && j->ndev == 1) app_toast("%s", setup_err(j->first_err));
        else if (j->fails) app_toast(T("%d of %d could not be set up: %s"), j->fails, j->ndev, setup_err(j->first_err));
        if (j->rtsp_on) app_toast(T("RTSP was off in the camera - it has been turned on"));
        if (added) reload();
    }
    if (j->do_syno) {
        if (j->syno_err == SETUP_OK) {
            cfg_set("cam_syno_url", j->acc.base);
            cfg_set("cam_syno_user", j->acc.user);
            cfg_set("cam_syno_pass", j->acc.pass);
            cfg_set("cam_syno_did", j->acc.did);
            app_toast(T("Synology is connected"));
            setup_wipe();
            syno_pick_start();
        } else if (j->syno_err == SETUP_OTP) {
            S.acc = j->acc; /* the code is asked for; the login is tried again with it */
            keyboard_open(T("2-step code from your authenticator app"), "", false, otp_done, NULL);
        } else { app_toast("%s", setup_err(j->syno_err)); setup_wipe(); }
    } else {
        setup_wipe();
        if (j->syno_pick) syno_pick_start();
    }
    explicit_bzero(j, sizeof *j);
    free(j);
}
static void setup_run(const char *otp) {
    SetupJob *j = xcalloc(1, sizeof *j);
    j->gen = busy_gen;
    if (otp) { /* only the Synology login again, now with the code */
        j->do_syno = true;
        j->acc = S.acc;
        snprintf(j->otp, sizeof j->otp, "%s", otp);
    } else {
        memcpy(j->dev, S.dev, sizeof j->dev);
        j->ndev = S.ndev;
        snprintf(j->user, sizeof j->user, "%s", S.user);
        snprintf(j->pass, sizeof j->pass, "%s", S.pass);
        j->do_syno = S.want_syno && !syno_on();
        j->syno_pick = S.want_syno && syno_on();
        snprintf(j->syno_host, sizeof j->syno_host, "%s", S.syno_host);
        snprintf(j->acc.user, sizeof j->acc.user, "%s", S.suser);
        snprintf(j->acc.pass, sizeof j->acc.pass, "%s", S.spass);
    }
    if (!j->ndev && !j->do_syno) { /* a Synology that is already signed in: straight to its cameras */
        free(j);
        bool syno = S.want_syno;
        setup_wipe();
        if (syno) syno_pick_start();
        return;
    }
    set_busy(j->ndev ? (j->ndev > 1 ? T("Setting up the cameras…") : T("Looking for the best picture from the camera…"))
                     : T("Signing in to Synology…"));
    job_submit_q(JQ_SLOW, setup_work, setup_done, j);
}

/* what is still missing before the setup can run: the cameras' login, then the Synology's */
static void setup_next(void);
static void otp_done(void *ud, const char *text) {
    if (!text || !*text) { setup_wipe(); return; }
    char code[16];
    snprintf(code, sizeof code, "%s", text);
    str_trim(code);
    setup_run(code);
}
static void cam_pass_done(void *ud, const char *text) {
    if (!text) { setup_wipe(); return; }
    snprintf(S.pass, sizeof S.pass, "%s", text);
    S.cam_creds = true;
    setup_next();
}
static void cam_user_done(void *ud, const char *text) {
    if (!text) { setup_wipe(); return; }
    snprintf(S.user, sizeof S.user, "%s", text);
    str_trim(S.user);
    keyboard_open(S.ndev > 1 ? T("Password for the cameras") : T("The camera's password"), "", true, cam_pass_done, NULL);
}
static void syno_pass_done(void *ud, const char *text) {
    if (!text) { setup_wipe(); return; }
    snprintf(S.spass, sizeof S.spass, "%s", text);
    S.syno_creds = true;
    setup_next();
}
static void syno_user_done(void *ud, const char *text) {
    if (!text) { setup_wipe(); return; }
    snprintf(S.suser, sizeof S.suser, "%s", text);
    str_trim(S.suser);
    keyboard_open(T("Synology password"), "", true, syno_pass_done, NULL);
}
static void syno_host_done(void *ud, const char *text) {
    if (!text || !*text) { setup_wipe(); return; }
    snprintf(S.syno_host, sizeof S.syno_host, "%s", text);
    str_trim(S.syno_host);
    setup_next();
}
static void setup_next(void) {
    if (S.ndev && !S.cam_creds) {
        keyboard_open(S.ndev > 1 ? T("Username for the cameras (the same for all)") : T("The camera's username"), "admin", false,
                      cam_user_done, NULL);
        return;
    }
    if (S.want_syno && !syno_on()) {
        if (!S.syno_host[0]) { keyboard_open(T("The Synology's IP address (e.g. 192.168.1.5)"), "", false, syno_host_done, NULL); return; }
        if (!S.syno_creds) { keyboard_open(T("Synology username"), "", false, syno_user_done, NULL); return; }
    }
    setup_run(NULL);
}

/* by hand: Reolink and other cameras */
static int manual_kind;
static void manual_host_done(void *ud, const char *text) {
    if (!text || !*text) { setup_wipe(); return; }
    Dev *d = &S.dev[0];
    snprintf(d->host, sizeof d->host, "%s", text);
    str_trim(d->host);
    d->kind = manual_kind == 0 ? FOUND_REOLINK : FOUND_CAMERA;
    S.ndev = 1;
    if (d->kind == FOUND_CAMERA && strstr(d->host, "://")) S.cam_creds = true; /* a whole RTSP address has its login in it */
    setup_next();
}
static void manual_name_done(void *ud, const char *text) {
    if (!text || !*text) { setup_wipe(); return; }
    snprintf(S.dev[0].name, sizeof S.dev[0].name, "%s", text);
    clean_field(S.dev[0].name);
    keyboard_open(T("The camera's IP address, or a whole RTSP address (rtsp://...)"), "", false, manual_host_done, NULL);
}
static void manual_start(int kind) { /* 0 = Reolink, 1 = other */
    setup_wipe();
    manual_kind = kind;
    if (kind == 0) keyboard_open(T("The camera's IP address (e.g. 192.168.1.20)"), "", false, manual_host_done, NULL);
    else keyboard_open(T("Camera name"), "", false, manual_name_done, NULL);
}
static void syno_start(void) {
    setup_wipe();
    S.want_syno = true;
    setup_next();
}

/* the search: tick the devices to set up */
static Found found[24];
static int n_found;
static bool found_added(const Found *f) {
    if (f->kind == FOUND_SYNO) return syno_on() && strstr(cfg_get("cam_syno_url", ""), f->host);
    Cam *c = xcalloc(MAXC, sizeof *c);
    int n = own_cams(c, MAXC);
    bool yes = false;
    char at[80], slash[80];
    snprintf(at, sizeof at, "@%s:", f->host);
    snprintf(slash, sizeof slash, "//%s", f->host);
    for (int i = 0; i < n; i++) {
        const char *p = strstr(c[i].id, slash);
        if (strstr(c[i].id, at) || (p && (p[strlen(slash)] == ':' || p[strlen(slash)] == '/'))) yes = true;
    }
    explicit_bzero(c, sizeof *c * MAXC);
    free(c);
    return yes;
}
static void found_done(const bool *on, int n) {
    setup_wipe();
    for (int i = 0; i < n && i < n_found; i++) {
        if (!on[i]) continue;
        const Found *f = &found[i];
        if (f->kind == FOUND_SYNO) {
            if (!S.want_syno) { S.want_syno = true; snprintf(S.syno_host, sizeof S.syno_host, "%s", f->base); }
            continue;
        }
        Dev *d = &S.dev[S.ndev++];
        d->kind = f->kind;
        snprintf(d->host, sizeof d->host, "%s", f->kind == FOUND_REOLINK ? f->base : f->host);
        snprintf(d->name, sizeof d->name, T("Camera %s"), f->host);
    }
    setup_next();
}
typedef struct { Found f[24]; int n; unsigned gen; } ScanJob;
static void scan_work(void *arg) { ScanJob *j = arg; j->n = cam_scan(j->f, 24); }
static void scan_done(void *arg) {
    ScanJob *j = arg;
    bool mine = j->gen == busy_gen;
    if (live && mine) live->busy = NULL;
    if (mine) {
        memcpy(found, j->f, sizeof found);
        n_found = j->n;
        if (!n_found) app_toast(T("Found no cameras on the network - add one by hand"));
        else {
            Pick *p = pick_new(T("Found on the network"), found_done);
            for (int i = 0; i < n_found && i < MAXPICK; i++) {
                const char *what = found[i].kind == FOUND_SYNO ? "Synology Surveillance Station"
                                   : found[i].kind == FOUND_REOLINK ? "Reolink" : T("Camera (RTSP)");
                snprintf(p->lab[i], sizeof p->lab[i], "%s · %s", what, found[i].host);
                if (found_added(&found[i])) snprintf(p->sub[i], sizeof p->sub[i], "%s", T("Already added"));
            }
            p->n = n_found;
            pick_show(p);
        }
    }
    free(j);
}
static void scan_start(void) {
    ScanJob *j = xcalloc(1, sizeof *j);
    j->gen = busy_gen;
    set_busy(T("Searching for cameras on the network…"));
    job_submit_q(JQ_SLOW, scan_work, scan_done, j);
}
static void disconnect_ask(void);
static void add_chosen(void *ud, int idx) {
    switch (idx) {
    case 0: scan_start(); break;
    case 1: ha_pick_start(); break;
    case 2: syno_start(); break;
    case 3: manual_start(0); break;
    case 4: manual_start(1); break;
    case 5: disconnect_ask(); break;
    default: break;
    }
}
static void add_open(void) {
    /* signed in to a Synology: the login can also be forgotten here (none of its cameras may have been added) */
    const char *items[] = {T("Search the network"), "Home Assistant", "Synology Surveillance Station", "Reolink", T("Other camera (RTSP)"),
                           T("Disconnect Synology")};
    choice_open(T("Add camera"), items, syno_on() ? 6 : 5, 0, add_chosen, NULL);
}

/* ---------- a camera's options: rename, remove (Synology: also disconnect) ---------- */
static Cam opt_cam;
static void rename_done(void *ud, const char *text) {
    if (!text || !*text) return;
    own_rename(opt_cam.kind, opt_cam.id, text);
    reload();
}
static void remove_cb(void *ud, bool yes) {
    if (!yes) return;
    own_remove(opt_cam.kind, opt_cam.id);
    reload();
}
static void disconnect_cb(void *ud, bool yes) {
    if (!yes) return;
    busy_gen++; /* a login on its way is dropped */
    cfg_set("cam_syno_url", "");
    cfg_set("cam_syno_user", "");
    cfg_set("cam_syno_pass", "");
    cfg_set("cam_syno_did", "");
    syno_forget();
    explicit_bzero(&g_syno, sizeof g_syno);
    Cam *c = xcalloc(MAXC, sizeof *c);
    int n = own_cams(c, MAXC), k = 0;
    for (int i = 0; i < n; i++) if (c[i].kind != K_SYNO) c[k++] = c[i];
    own_save(c, k);
    explicit_bzero(c, sizeof *c * MAXC);
    free(c);
    reload();
}
static void disconnect_ask(void) {
    confirm_open(T("Disconnect Synology?"), T("All the Synology cameras are removed from NotaTV, and the login is forgotten."),
                 T("Disconnect"), T("Cancel"), disconnect_cb, NULL);
}
static void options_chosen(void *ud, int idx) {
    if (idx != 0) pre_cancel(); /* not Watch live (or Back): the early start is not needed */
    if (idx-- == 0) { if (live) for (int i = 0; i < live->n; i++) if (live->c[i].kind == opt_cam.kind && !strcmp(live->c[i].id, opt_cam.id)) view_open(live, i); }
    else if (idx == 0) keyboard_open(T("Camera name"), opt_cam.name, false, rename_done, NULL);
    else if (idx == 1) {
        char t[160];
        snprintf(t, sizeof t, T("Remove %s?"), opt_cam.name);
        confirm_open(t, T("The camera is removed from NotaTV (not from the camera itself)."), T("Remove"), T("Cancel"), remove_cb, NULL);
    } else if (idx == 2) disconnect_ask();
}
static void options_open(const Cam *c) {
    opt_cam = *c;
    pre_start(c);
    const char *items[] = {T("Watch live"), T("Rename"), T("Remove camera"), T("Disconnect Synology")};
    choice_open(c->name, items, c->kind == K_SYNO ? 4 : 3, 0, options_chosen, NULL);
}

/* ---------- the doorbell ---------- */
typedef struct { char id[96], name[96]; } Opt;
static Opt bell_opts[64], cam_opts[MAXC];
static char bell_pick[96]; /* the sensor chosen; saved with the camera */
static int n_bell, n_cam;
typedef struct { Opt b[64], c[MAXC]; int nb, nc; bool ok; unsigned gen; } OptJob;
static void opt_work(void *arg) {
    OptJob *j = arg;
    const HomeAssistantIface *h = ha();
    char *r = h ? h->call("GET", "/api/states", NULL, NULL) : NULL;
    cJSON *arr = r ? cJSON_Parse(r) : NULL;
    free(r);
    j->ok = arr != NULL;
    const cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        const char *id = cJSON_GetStringValue(cJSON_GetObjectItem(it, "entity_id"));
        const char *fn = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(it, "attributes"), "friendly_name"));
        if (!id || strlen(id) >= 96) continue;
        Opt *o = NULL;
        if (!strncmp(id, "binary_sensor.", 14) && j->nb < 64) o = &j->b[j->nb++];
        else if (!strncmp(id, "camera.", 7) && j->nc < MAXC) o = &j->c[j->nc++];
        if (!o) continue;
        snprintf(o->id, sizeof o->id, "%s", id);
        snprintf(o->name, sizeof o->name, "%s", fn && *fn ? fn : id);
    }
    cJSON_Delete(arr);
}
static void cam_chosen(void *ud, int idx) {
    if (idx < 0 || idx >= n_cam || !bell_pick[0]) return;
    cfg_set("cam_bell", bell_pick);
    cfg_set("cam_bell_cam", cam_opts[idx].id);
    app_toast(T("Doorbell set up"));
}
static void bell_chosen(void *ud, int idx) {
    if (idx < 0 || idx > n_bell) return;
    if (idx == 0) { cfg_set("cam_bell", ""); app_toast(T("Doorbell turned off")); return; }
    memcpy(bell_pick, bell_opts[idx - 1].id, sizeof bell_pick);
    static const char *items[MAXC];
    for (int i = 0; i < n_cam; i++) items[i] = cam_opts[i].name;
    if (n_cam) choice_open(T("Which camera shows who is there?"), items, n_cam, 0, cam_chosen, NULL);
}
static void opt_done(void *arg) {
    OptJob *j = arg;
    if (!live || j->gen != busy_gen) { free(j); return; } /* the user left */
    live->busy = NULL;
    if (!j->ok) { free(j); app_toast(T("Cannot reach Home Assistant")); return; }
    memcpy(bell_opts, j->b, sizeof bell_opts);
    memcpy(cam_opts, j->c, sizeof cam_opts);
    n_bell = j->nb;
    n_cam = j->nc;
    free(j);
    if (!n_cam) { app_toast(T("Home Assistant has no cameras")); return; }
    static const char *items[65];
    items[0] = T("No doorbell");
    for (int i = 0; i < n_bell; i++) items[i + 1] = bell_opts[i].name;
    choice_open(T("Doorbell: which sensor turns on when someone rings?"), items, n_bell + 1, 0, bell_chosen, NULL);
}
static void setup_bell(void) {
    if (!ha()) { app_toast(T("The doorbell needs the Home Assistant app, signed in")); return; }
    OptJob *j = xcalloc(1, sizeof *j);
    j->gen = busy_gen;
    set_busy(T("Getting the cameras from Home Assistant…"));
    job_submit_q(JQ_SLOW, opt_work, opt_done, j);
}

/* the corner picture: 30 s from the ring, a new snapshot every second */
static double rang_at = -100;
static char bell_cam[96], bell_token[96]; /* the camera that rang, with its access token */
static char bell_shown[600], bell_next[600];
static double bell_next_at;
static void bell_overlay(void) {
    double age = app_time() - rang_at;
    if (age > 30) {
        app_set_overlay("cameras", NULL);
        if (img_drop) { img_drop(bell_shown); img_drop(bell_next); }
        bell_shown[0] = bell_next[0] = 0;
        return;
    }
    const HomeAssistantIface *h = ha();
    if (h && app_time() > bell_next_at && !bell_next[0]) {
        Cam c = {0};
        snprintf(c.id, sizeof c.id, "%s", bell_cam);
        memcpy(c.token, bell_token, sizeof c.token);
        char *u = ha_snap(&c, 640, 360);
        if (u) { snprintf(bell_next, sizeof bell_next, "%s", u); free(u); }
        bell_next_at = app_time() + 1;
    }
    if (bell_next[0]) {
        ImgState st = img_state(img_get(bell_next));
        if (st == IMG_READY) {
            if (img_drop) img_drop(bell_shown);
            memcpy(bell_shown, bell_next, sizeof bell_shown);
            bell_next[0] = 0;
        } else if (st == IMG_FAILED) { if (img_drop) img_drop(bell_next); bell_next[0] = 0; }
    }
    float a = age < 0.4 ? (float)(age / 0.4) : age > 29.5 ? (float)((30 - age) / 0.5) : 1;
    float w = 640, hh = 360, x = UI_W - w - 60, y = UI_H - hh - 90 + (1 - a) * 40;
    draw_shadow(x, y, w, hh, 20, 30, a);
    fill_rrect(x, y, w, hh, 20, RGBA(20, 20, 24, (uint8_t)(255 * a)));
    if (bell_shown[0]) img_draw_cover(img_get(bell_shown), x, y, w, hh, 20, a);
    fill_rrect(x + 20, y + 20, text_width(F_SEMI, 24, T("Someone is at the door")) + 40, 48, 24, RGBA(0, 0, 0, (uint8_t)(160 * a)));
    text_draw(F_SEMI, 24, x + 40, y + 30, RGBA(255, 255, 255, (uint8_t)(255 * a)), AL_LEFT, T("Someone is at the door"));
}

/* the access token of the bell camera comes with the states; fetched again when it rings */
typedef struct { char bell[96], cam[96], state[16], token[96], changed[40], was[40]; bool was_off, rang; } BellJob;
static bool bell_polling;
static char bell_last[16], bell_changed[40], bell_id[96]; /* the last answer: the state, when it changed, and for which sensor */
static double bell_last_at;
static void bell_work(void *arg) {
    BellJob *j = arg;
    const HomeAssistantIface *h = ha();
    if (!h) return;
    char path[160];
    snprintf(path, sizeof path, "/api/states/%s", j->bell);
    char *r = h->call("GET", path, NULL, NULL);
    cJSON *o = r ? cJSON_Parse(r) : NULL;
    free(r);
    const char *st = cJSON_GetStringValue(cJSON_GetObjectItem(o, "state"));
    if (st) snprintf(j->state, sizeof j->state, "%s", st);
    const char *ch = cJSON_GetStringValue(cJSON_GetObjectItem(o, "last_changed"));
    if (ch) snprintf(j->changed, sizeof j->changed, "%s", ch);
    cJSON_Delete(o);
    /* off both times, but changed in between: a short press (many bells are only on for a second) */
    j->rang = j->was_off && (!strcmp(j->state, "on") || (!strcmp(j->state, "off") && j->was[0] && j->changed[0] && strcmp(j->was, j->changed)));
    if (j->rang) { /* (st belonged to o, which is freed now) */
        snprintf(path, sizeof path, "/api/states/%s", j->cam);
        r = h->call("GET", path, NULL, NULL);
        o = r ? cJSON_Parse(r) : NULL;
        free(r);
        const char *tok = cJSON_GetStringValue(cJSON_GetObjectItem(cJSON_GetObjectItem(o, "attributes"), "access_token"));
        if (tok) snprintf(j->token, sizeof j->token, "%s", tok);
        cJSON_Delete(o);
    }
}
static void bell_done(void *arg) {
    BellJob *j = arg;
    bell_polling = false;
    if (j->state[0]) {
        snprintf(bell_last, sizeof bell_last, "%s", j->state);
        snprintf(bell_changed, sizeof bell_changed, "%s", j->changed);
        snprintf(bell_id, sizeof bell_id, "%s", j->bell);
        bell_last_at = app_time();
    }
    if (j->rang) {
        SDL_Log("cameras: dørklokken ringede");
        memcpy(bell_cam, j->cam, sizeof bell_cam);
        memcpy(bell_token, j->token, sizeof bell_token);
        double pos, dur;
        bool paused;
        if (player_state(&pos, &dur, &paused) || !j->token[0]) { if (app_notify) /* (no picture to show, or a film is on) */ app_notify(NULL, T("Someone is at the door")); }
        else { rang_at = app_time(); bell_next_at = 0; app_set_overlay("cameras", bell_overlay); }
    }
    free(j);
}
static void cam_tick(void) {
    static double next;
    if (!app_set_overlay) return; /* an older NotaTV: no doorbell picture */
    const char *bell = cfg_get("cam_bell", "");
    if (!*bell || app_time() < next || bell_polling || !ha()) return;
    next = app_time() + 2;
    bell_polling = true;
    BellJob *j = xcalloc(1, sizeof *j);
    snprintf(j->bell, sizeof j->bell, "%s", bell);
    snprintf(j->cam, sizeof j->cam, "%s", cfg_get("cam_bell_cam", ""));
    if (!strcmp(bell_id, bell)) {
        j->was_off = bell_last[0] && strcmp(bell_last, "on");
        /* the time is only compared with a fresh "off": after a break (Home Assistant restarted) every state is new */
        if (!strcmp(bell_last, "off") && app_time() - bell_last_at < 10) snprintf(j->was, sizeof j->was, "%s", bell_changed);
    }
    job_submit_q(JQ_SLOW, bell_work, bell_done, j);
}

/* ---------- the grid ---------- */
static const char *chip_label(int i) {
    static char bell[160];
    if (i == 0) return T("Add camera");
    const char *b = cfg_get("cam_bell", "");
    snprintf(bell, sizeof bell, "%s", *b ? T("Doorbell: on") : T("Doorbell: off"));
    return bell;
}
static const char *source_name(CamKind k) {
    return k == K_HA ? "Home Assistant" : k == K_SYNO ? "Synology" : k == K_REOLINK ? "Reolink" : "RTSP";
}

static void cams_draw(Screen *s) {
    Cams *v = s->st;
    if (pre.vv) vview_draw(pre.vv, POP_X, POP_Y, POP_W, POP_H, POP_R, 0); /* (invisible: keeps its pictures flowing) */
    draw_background();
    draw_topbar(T("Cameras"));
    const char *chips[2] = {chip_label(0), chip_label(1)};
    draw_chips(96, 128, chips, 2, v->on_chips ? v->chip : -1);
    if (v->busy) {
        draw_spinner(UI_W / 2, UI_H / 2 - 30, 30, C_TEXT);
        text_draw(F_SEMI, 28, UI_W / 2, UI_H / 2 + 30, C_TEXT2, AL_CENTER, v->busy);
        return;
    }
    if (!v->n) {
        if (v->loading) { draw_spinner(UI_W / 2, UI_H / 2, 30, C_TEXT); return; }
        draw_empty(T("No cameras yet"),
                   T("Choose Add camera above to search the network, or to add cameras from Home Assistant, Synology Surveillance Station, Reolink or others - several at once."));
        return;
    }
    float y0 = 230;
    clip_push(0, y0 - 30, UI_W, UI_H - y0 + 30);
    for (int i = 0; i < v->n; i++) {
        const Cam *c = &v->c[i];
        float x = 96 + (i % COLS) * (TW + GAP), y = y0 + (i / COLS) * PITCH - v->scroll;
        if (y + PITCH < y0 - 40 || y > UI_H) continue;
        bool f = !v->on_chips && i == v->sel;
        float fa = ui_focus(c, f), sc = 1 + 0.05f * fa, w = TW * sc, h = TH * sc, xx = x - (w - TW) / 2, yy = y - (h - TH) / 2;
        ui_focus_under(xx, yy, w, h, 16, fa);
        fill_rrect(xx, yy, w, h, 16, C_SURFACE);
        if (c->shown[0]) img_draw_cover(img_get(c->shown), xx, yy, w, h, 16, 1);
        else if (c->kind == K_HA && !ha())
            text_wrap_centered(F_REG, 22, xx + 30, yy + h / 2 - 14, w - 60, 2, 30, C_TEXT3, T("Sign in to the Home Assistant app first"));
        else if (c->fails >= 3) text_wrap_centered(F_REG, 22, xx + 30, yy + h / 2 - 14, w - 60, 2, 30, C_TEXT3, T("Could not show the camera"));
        else draw_spinner(xx + w / 2, yy + h / 2, 18, C_TEXT3);
        fill_rrect(xx + 16, yy + 16, 70, 32, 16, RGBA(200, 30, 40, 220));
        text_draw(F_BOLD, 18, xx + 51, yy + 22, RGB(255, 255, 255), AL_CENTER, T("LIVE"));
        ui_focus_over(xx, yy, w, h, 16, fa);
        text_draw_clip(F_SEMI, 26, x, y + TH + 16, TW, f ? C_TEXT : C_TEXT2, AL_LEFT, c->name);
        char sub[128];
        snprintf(sub, sizeof sub, "%s%s%s", source_name(c->kind), c->info[0] ? " · " : "", c->info);
        text_draw_clip(F_REG, 20, x, y + TH + 48, TW, C_TEXT3, AL_LEFT, sub);
    }
    clip_pop();
}

static void cams_update(Screen *s, float dt) {
    Cams *v = s->st;
    if (live == v) refresh_snaps(v);
    int row = v->sel / COLS;
    v->scroll = anim_to(v->scroll, row > 1 ? (row - 1) * PITCH : 0, dt, 12);
}

static bool cams_input(Screen *s, const InputEvent *ev) {
    Cams *v = s->st;
    if (v->busy) { /* Back leaves the waiting; its result is dropped */
        if (ev->a == A_BACK) { v->busy = NULL; busy_gen++; setup_wipe(); }
        return ev->a != A_HOME; /* (cams_destroy drops the result) */
    }
    if (!v->n) v->on_chips = true; /* no cameras yet: the buttons are all there is */
    if (v->on_chips) {
        int c = v->chip;
        if (buttons_nav(&c, 2, ev)) { v->chip = c; return true; }
        if (ev->a == A_LEFT && c == 0) { app_pop(); return true; }
        if (ev->a == A_DOWN) { if (v->n) v->on_chips = false; return true; }
        if (ev->a == A_OK) {
            if (v->chip == 0) add_open();
            else setup_bell();
            return true;
        }
        if (ev->a == A_BACK) { app_pop(); return true; }
        return ev->a != A_HOME;
    }
    int n = v->n;
    switch (ev->a) {
    case A_UP: if (v->sel >= COLS) v->sel -= COLS; else v->on_chips = true; return true;
    case A_DOWN:
        if (v->sel + COLS < n) { v->sel += COLS; return true; }
        if (v->sel / COLS < (n - 1) / COLS) { v->sel = n - 1; return true; }
        return false;
    case A_LEFT: if (v->sel % COLS) v->sel--; else v->on_chips = true; return true;
    case A_RIGHT: if (v->sel + 1 < n && (v->sel + 1) % COLS) v->sel++; return true;
    /* one press = the camera's options (like Live TV); Play goes straight to the picture */
    case A_OK: case A_MENU: if (n) options_open(&v->c[v->sel]); return true;
    case A_PLAY: case A_PLAYPAUSE: if (n) view_open(v, v->sel); return true;
    case A_BACK: app_pop(); return true;
    default: return false;
    }
}

static void cams_enter(Screen *s) { live = s->st; syno_told = false; load_list(live); }
static void cams_resume(Screen *s) { live = s->st; }
static void cams_destroy(Screen *s) {
    Cams *v = s->st;
    for (int i = 0; i < v->n; i++) { /* our stills in /tmp go too */
        still_drop(v->c[i].shown);
        still_drop(v->c[i].next);
    }
    if (live == v) { live = NULL; busy_gen++; setup_wipe(); }
    pre_cancel();
    explicit_bzero(v, sizeof *v);
    free(v);
    free(s);
}

static Screen *cams_screen(void) {
    if (!draw_chips || !app_set_overlay) { app_toast(T("Update NotaTV to use this app")); return NULL; } /* an older NotaTV */
    Screen *s = xcalloc(1, sizeof *s);
    s->name = "cameras";
    s->st = xcalloc(1, sizeof(Cams));
    s->enter = cams_enter;
    s->resume = cams_resume;
    s->update = cams_update;
    s->draw = cams_draw;
    s->input = cams_input;
    s->destroy = cams_destroy;
    return s;
}

static void cams_forget(void) {
    cfg_set("cam_list", "");
    cfg_set("cam_json", "");
    cfg_set("cam_bell", "");
    cfg_set("cam_bell_cam", "");
    cfg_set("cam_syno_url", "");
    cfg_set("cam_syno_user", "");
    cfg_set("cam_syno_pass", "");
    cfg_set("cam_syno_did", "");
    busy_gen++; /* answers on their way are dropped */
    if (live) { live->busy = NULL; live->list_gen++; live->n = live->sel = 0; live->loading = false; }
    pre_cancel();
    rang_at = -100; /* the doorbell picture goes too */
    bell_cam[0] = bell_token[0] = bell_id[0] = bell_last[0] = 0;
    syno_forget();
    explicit_bzero(&g_syno, sizeof g_syno);
    setup_wipe();
    explicit_bzero(&opt_cam, sizeof opt_cam);
    explicit_bzero(offer, sizeof offer);
    n_offer = 0;
    memset(cam_opts, 0, sizeof cam_opts);
    memset(found, 0, sizeof found);
    n_found = n_cam = 0;
    run_cmd("rm -f /tmp/notatv-cam-*.jpg /tmp/notatv-cam-*.jpg.part");
}

const NotaApp nota_app = {
    NOTA_API, "cameras", N_("Cameras"), N_("Live pictures from your cameras and who is at the door"), APP_VERSION, 87, 0,
    ICON_PLAY, {70, 70, 80, 255}, {30, 30, 36, 255}, {255, 255, 255, 255},
    .open = cams_screen, .tick = cam_tick, .forget = cams_forget,
};

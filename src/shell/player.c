/* NotaTV shell - player: mpv as a child process, controlled via JSON IPC */
#define _GNU_SOURCE /* execvpe */
#include "shell.h"
#include "vendor/cJSON.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define SOCK_PATH "/tmp/notatv-mpv.sock"

static int ipc_fd = -1;

/* the whole line, also when the (non-blocking) socket only takes part of it; waits at most ~0.5 s */
static void ipc_send(const char *json) {
    if (ipc_fd < 0) return;
    size_t n = strlen(json);
    char *line = malloc(n + 1);
    if (!line) return;
    memcpy(line, json, n);
    line[n++] = '\n';
    size_t off = 0;
    for (int tries = 0; off < n && tries < 50;) {
        ssize_t w = write(ipc_fd, line + off, n - off);
        if (w > 0) { off += (size_t)w; continue; }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) break;
        struct pollfd p = {ipc_fd, POLLOUT, 0};
        poll(&p, 1, 10);
        tries++;
    }
    if (off < n) SDL_Log("ipc: write fejlede");
    free(line);
}

static void ipc_cmd(const char *const *args) {
    cJSON *o = cJSON_CreateObject();
    cJSON *a = cJSON_AddArrayToObject(o, "command");
    for (int i = 0; args[i]; i++) cJSON_AddItemToArray(a, cJSON_CreateString(args[i]));
    char *s = cJSON_PrintUnformatted(o);
    ipc_send(s);
    free(s);
    cJSON_Delete(o);
}
#define CMD(...) ipc_cmd((const char *const[]){__VA_ARGS__, NULL})

/* the OSD script often reads a file the app has just written (Live TV: /tmp/notatv-chan.json and the channel logos):
   tvshell writes with umask 077, so mpv as the user media could not read it until the next share 2 s later and kept
   showing the old channel. Hand the files to the group media first, for every app */
void player_message(const char *msg, const char *arg) {
    media_share_tmp();
    CMD("script-message", msg, arg ? arg : "");
}

/* remote control during playback (DLNA etc., from rq->tick on the main thread) */
static const void *cur_state; /* MpvState for the current playback, otherwise NULL */
void player_cmd(const char *const *args) { if (cur_state && ipc_fd >= 0) ipc_cmd(args); }

void player_osd(const char *text, int ms) {
    char d[16];
    snprintf(d, sizeof d, "%d", ms);
    CMD("script-message", "notatv-toast", text, d); /* the same pill as the menus' messages (notatv-osd.lua) */
}

/* frame rate: find the connected display's preferred resolution */
static bool preferred_res(char *out, size_t n) {
    for (int card = 0; card < 4; card++) {
        char path[256];
        {
            const char *types[] = {"HDMI-A-1", "HDMI-A-2", "DP-1", "DP-2", "DP-3", "Virtual-1", "eDP-1"};
            for (size_t t = 0; t < sizeof types / sizeof types[0]; t++) {
                snprintf(path, sizeof path, "/sys/class/drm/card%d-%s/status", card, types[t]);
                FILE *f = fopen(path, "r");
                if (!f) continue;
                char st[32] = "";
                if (!fgets(st, sizeof st, f)) st[0] = 0;
                fclose(f);
                if (strncmp(st, "connected", 9) != 0) continue;
                snprintf(path, sizeof path, "/sys/class/drm/card%d-%s/modes", card, types[t]);
                f = fopen(path, "r");
                if (!f) continue;
                char m[64] = "";
                if (fgets(m, sizeof m, f)) {
                    str_trim(m);
                    snprintf(out, n, "%s", m);
                    fclose(f);
                    return out[0] != 0;
                }
                fclose(f);
            }
        }
    }
    return false;
}

static double g_probe_fps; /* result of probe_video_wait (HDR: PQ/HLG; YouTube/IPTV are not probed = SDR) */
static bool g_probe_hdr;
static int g_probe_w; /* video width (0 = unknown) */

/* frame rate and HDR in one ffprobe call (before: two calls in a row over the network, up to 12 s
 * freeze before playback). The last result is kept, since both ask about the same URL. */
static bool probe_skip(const char *url) {
    return !url || strstr(url, "youtube.com") || strstr(url, "youtu.be") || strstr(url, "googlevideo.com") ||
           strstr(url, "ytdl://") || strstr(url, "twitch") || strstr(url, ".m3u") || strstr(url, "/live/") ||
           !strncmp(url, "fd://", 5);
}

/* the ffprobe call itself (thread safe: no shared state) */
static void probe_raw(const char *url, double *fps_out, bool *hdr_out, int *w_out) {
    double fps = 0;
    bool hdr = false;
    int w = 0;
    if (!probe_skip(url)) {
        const char *argv[] = {"timeout", "6", "ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
                              "stream=width,avg_frame_rate,r_frame_rate,color_transfer", "-of", "default=nw=1", "--", url, NULL};
        char *out = run_capture_argv(argv);
        int a = 0, b = 1;
        double avg = 0, r = 0;
        char *p;
        /* "r_frame_rate=24000/1001", "avg_frame_rate=24000/1001", "color_transfer=smpte2084" */
        if ((p = strstr(out, "avg_frame_rate=")) && sscanf(p + 15, "%d/%d", &a, &b) == 2 && b) avg = (double)a / b;
        if ((p = strstr(out, "r_frame_rate=")) && sscanf(p + 13, "%d/%d", &a, &b) == 2 && b) r = (double)a / b;
        fps = avg >= 1 && avg <= 200 ? avg : r;
        if (fps <= 1 || fps >= 200) fps = 0;
        hdr = strstr(out, "smpte2084") || strstr(out, "arib-std-b67");
        if ((p = strstr(out, "width="))) w = atoi(p + 6);
        free(out);
    }
    *fps_out = fps;
    *hdr_out = hdr;
    *w_out = w;
}

/* ffprobe in a background thread, while the UI shows "Loading…" and Back can cancel (before: frozen screen for up to 6 s) */
typedef struct { char *url; double fps; bool hdr; int w; SDL_AtomicInt done, refs; } ProbeJob;
static void probe_unref(ProbeJob *j) {
    if (SDL_AddAtomicInt(&j->refs, -1) == 1) { free(j->url); free(j); }
}
static int probe_thread(void *arg) {
    ProbeJob *j = arg;
    probe_raw(j->url, &j->fps, &j->hdr, &j->w);
    SDL_SetAtomicInt(&j->done, 1);
    probe_unref(j);
    return 0;
}

/* false = the user cancelled */
static bool probe_video_wait(const char *url) {
    static char *last_url;
    static double last_fps;
    static bool last_hdr;
    static int last_w;
    if (last_url && url && !strcmp(last_url, url)) { g_probe_fps = last_fps; g_probe_hdr = last_hdr; g_probe_w = last_w; return true; }
    double fps = 0;
    bool hdr = false;
    int w = 0;
    if (!probe_skip(url)) {
        ProbeJob *j = xcalloc(1, sizeof *j);
        j->url = str_dup(url);
        SDL_SetAtomicInt(&j->refs, 2);
        SDL_Thread *t = SDL_CreateThread(probe_thread, "probe", j);
        if (!t) { probe_unref(j); probe_unref(j); return true; }
        SDL_DetachThread(t);
        bool cancelled = false;
        double t0 = app_time();
        while (!SDL_GetAtomicInt(&j->done) && !cancelled)
            cancelled = app_wait_frame(app_time() - t0 > 0.3 ? T("Loading…") : NULL); /* short probe: no spinner flash */
        fps = j->fps;
        hdr = j->hdr;
        w = j->w;
        probe_unref(j);
        if (cancelled) return false;
    }
    free(last_url);
    /* only a result with a frame rate is kept: a failed probe (e.g. the network was down) is tried again next time */
    last_url = url && fps > 0 ? str_dup(url) : NULL;
    last_fps = fps;
    last_hdr = hdr;
    last_w = w;
    g_probe_fps = fps;
    g_probe_hdr = hdr;
    g_probe_w = w;
    return true;
}

/* "always HDR" on the Pi: SDR video is drawn with the GPU and converted to HDR (PQ/BT.2020), so the TV does not
   switch to SDR; HDR video goes unchanged directly onto the display plane as always */
static bool g_sdr_to_hdr;
/* Pi, the TV gets no HDR signal (display without HDR, or HDR turned off): HDR video is drawn with the GPU and
   tone-mapped to SDR, because the direct display plane would show it unconverted (washed out) */
static bool g_hdr_to_sdr;

static double display_rate_for(double fps) {
    if (fps <= 0) return 0;
    if (fabs(fps - 23.976) < 0.02) return 23.976;
    if (fabs(fps - 24) < 0.02) return 24;
    if (fabs(fps - 25) < 0.05) return 50;
    if (fabs(fps - 29.97) < 0.03) return 59.94;
    if (fabs(fps - 30) < 0.05) return 60;
    if (fabs(fps - 50) < 0.05) return 50;
    if (fabs(fps - 59.94) < 0.03) return 59.94;
    if (fabs(fps - 60) < 0.05) return 60;
    return 0;
}

static pid_t spawn_mpv(char **argv) {
    /* static HDR light data for the TV (read by our mpv patch on the Pi; ignored otherwise).
       Read before fork: cfg uses a mutex that another thread may hold. */
    bool apple_hdr = strcmp(cfg_get("hdr_meta", "apple"), "film") != 0;
    bool keep_hdr = hdr_cfg("hdr_always", 0);
    /* mpv's environment is built here, before fork: setenv in the child of a program with many threads is not safe */
    extern char **environ;
    size_t ne = 0;
    while (environ[ne]) ne++;
    char **env = malloc(sizeof(char *) * (ne + 3));
    if (!env) return -1;
    size_t k = 0;
    for (size_t i = 0; i < ne; i++)
        if (strncmp(environ[i], "NOTATV_HDR_STATIC=", 18) && strncmp(environ[i], "NOTATV_KEEP_HDR=", 16)) env[k++] = environ[i];
    if (apple_hdr) env[k++] = "NOTATV_HDR_STATIC=1000,0.005,4000,1000";
    /* "always HDR": mpv must not set the TV back to SDR when it closes */
    if (keep_hdr) env[k++] = "NOTATV_KEEP_HDR=1";
    env[k] = NULL;
    pid_t pid = fork();
    if (pid == 0) {
        int dn = open("/dev/null", O_RDWR);
        dup2(dn, 0);
        int lf = open("/tmp/mpv-out.log", O_WRONLY | O_CREAT | O_TRUNC, 0600); /* has URLs with tokens */
        if (lf >= 0) { fchmod(lf, 0600); dup2(lf, 1); dup2(lf, 2); }
        setsid();
        prctl(PR_SET_PDEATHSIG, SIGTERM); /* tvshell died: the display must become free for the next one */
        execvpe("mpv", argv, env);
        _exit(127);
    }
    free(env);
    return pid;
}

static int ipc_connect(void) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    snprintf(a.sun_path, sizeof a.sun_path, "%s", SOCK_PATH);
    if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0) { close(fd); return -1; }
    fcntl(fd, F_SETFL, O_NONBLOCK);
    return fd;
}

typedef struct {
    double pos, dur;
    bool paused, eof, have_dur;
    int plpos;
    bool pl_started; /* mpv has reported a real playlist position (see playlist-pos) */
    bool menu;             /* the settings menu in mpv is open */
    char quality[32];      /* anmodet kvalitet */
    bool subsearch, goto_channel;
    int action;            /* app item that stops playback: idx + 1 (0 = none) */
    int subpick;           /* -1 = none */
    int zap;               /* live: channel being browsed to (-1 = none) */
    double zap_t;
    bool zap_dim;          /* the picture is fading out ahead of the switch */
    double scrub;          /* seeking: target time in seconds (-1 = none) */
    double scrub_t;
    int scrub_n, scrub_dir;
    PlaySkip skip;         /* markers and "next episode" (rq->skip_info) */
    bool skip_ready;       /* skip is filled in (the thread is done) */
    bool skip_probed;
    /* Home during a film: the home screen comes in over it (leave_tick) */
    int leave;             /* LEAVE_*, 0 = no */
    double leave_t;
    int leave_step;
    bool leave_ok, leave_hdr; /* the OSD script has cleared the picture; the TV is in HDR */
    bool leave_now;        /* a key was pressed: no more waiting */
    InputEvent leave_key;  /* ... and is for the home screen */
    bool leave_hush, was_paused;
    bool leave_soft;       /* the still comes from a second player */
    bool seamless;         /* the home screen is on the picture: no fade to black */
    int shot;              /* the answer to the screenshot: 1 ok, -1 failed */
    char hwdec[32], gamma[24];
    int prompt;            /* button on screen: 0 none, 1 skip intro, 2 skip credits, 3 next episode */
    double prompt_to;      /* where the button leads: seconds, or -1 = the end (finish) */
} MpvState;

/* from the phone page: go to a time, choose subtitles or sound. The tracks' names come from notatv-osd.lua, which has
   them for its own menu (notatv-tracks) */
static char tracks[8192]; /* JSON: {"sub":[{"id":1,"l":"Dansk","on":true}],"audio":[...]}, "" = not known */
static bool cur_live;
bool player_phone(const char *cmd, const char *arg) {
    MpvState *st = (MpvState *)cur_state;
    if (!st || ipc_fd < 0) return false;
    if (st->leave) return true; /* on the way to the home screen */
    if (!strcmp(cmd, "seek")) {
        if (cur_live || !st->have_dur) return true;
        double to = atof(arg);
        if (to > st->dur - 5) to = st->dur - 5;
        st->scrub = to > 0 ? to : 0;
        st->scrub_t = app_time() - 0.55; /* the finger has let go: jump almost right away */
        st->scrub_n = 0;
        char a[32];
        snprintf(a, sizeof a, "%.1f", st->scrub);
        CMD("script-message", "notatv-scrub", a, "0");
    } else if (!strcmp(cmd, "sub") || !strcmp(cmd, "audio")) {
        bool sub = cmd[0] == 's';
        char id[16];
        snprintf(id, sizeof id, "%d", atoi(arg));
        if (sub || atoi(arg) > 0) CMD("set", sub ? "sid" : "aid", atoi(arg) > 0 ? id : "no");
        CMD("script-message", "notatv-track-osd", cmd);
    }
    return true;
}

bool player_state(double *pos, double *dur, bool *paused) {
    const MpvState *st = cur_state;
    if (!st) return false;
    if (pos) *pos = st->pos;
    if (dur) *dur = st->dur;
    if (paused) *paused = st->paused;
    return true;
}

/* seeking: presses are gathered into one jump. Quick presses in the same direction accelerate, and the target is shown on
   the timeline right away, but mpv only jumps when you stop (LG's CEC sends no "hold") */
static void scrub(MpvState *st, int dir, bool big) {
    /* smooth ramp-up: every ~0.25 s (LG hold) the jump gets a little bigger, without big leaps in speed
       (25 between 20 and 30: every speed comes about one step later, so it builds up a little slower) */
    static const double steps[] = {10, 10, 15, 20, 25, 30, 40, 60, 80, 120, 180, 300, 600};
    enum { N_STEPS = sizeof steps / sizeof steps[0] };
    double now = app_time();
    bool cont = st->scrub >= 0 && now - st->scrub_t < 1.5 && st->scrub_dir == dir;
    if (st->scrub < 0) st->scrub = st->pos;
    st->scrub_n = cont ? st->scrub_n + 1 : 0;
    st->scrub_dir = dir;
    int i = st->scrub_n + (big ? 7 : 0); /* FF/REW starts at 60 s as before */
    double step = steps[i < N_STEPS ? i : N_STEPS - 1];
    st->scrub += dir * step;
    if (st->scrub < 0) st->scrub = 0;
    if (st->have_dur && st->scrub > st->dur - 5) st->scrub = st->dur > 5 ? st->dur - 5 : 0;
    st->scrub_t = now;
    char a[32], b[16];
    snprintf(a, sizeof a, "%.1f", st->scrub);
    snprintf(b, sizeof b, "%.0f", dir * step);
    CMD("script-message", "notatv-scrub", a, b);
}

/* skip intro / skip credits / next episode: which button belongs at the current position */
static int skip_kind(const MpvState *st, double *to) {
    const PlaySkip *k = &st->skip;
    *to = -1;
    if (!st->have_dur || st->dur <= 0) return 0;
    bool credits_seen = false;
    for (int i = 0; i < k->n; i++) {
        const PlayMarker *m = &k->m[i];
        credits_seen |= m->credits;
        if (st->pos < m->start || st->pos >= m->end - 1.0) continue;
        if (!m->credits) { *to = m->end; return 1; }
        if (m->end >= st->dur - 30) return k->has_next ? 3 : 2; /* the final credits: to the end */
        *to = m->end;
        return 2;
    }
    if (k->has_next && !credits_seen && st->dur > 300 && st->pos >= st->dur - 25) return 3;
    return 0;
}

static void skip_update(MpvState *st) {
    double to = -1;
    int kind = st->menu ? 0 : skip_kind(st, &to);
    st->prompt_to = to;
    if (kind == st->prompt) return;
    st->prompt = kind;
    if (!kind) { CMD("script-message", "notatv-prompt", "", ""); return; }
    CMD("script-message", "notatv-prompt", kind == 1 ? T("Skip intro") : kind == 2 ? T("Skip credits") : T("Next episode"),
        kind == 3 ? st->skip.next_title : "");
}

/* OK on the button */
static void skip_press(MpvState *st, bool *quit) {
    if (st->prompt_to >= 0) {
        char a[32];
        snprintf(a, sizeof a, "%.1f", st->prompt_to);
        CMD("seek", a, "absolute");
    } else { /* finished: the source continues with the next episode (if any) */
        st->eof = true;
        *quit = true;
    }
    st->prompt = 0;
    CMD("script-message", "notatv-prompt", "", "");
}

/* live channel change: quick presses are gathered, and mpv only switches when you stop - otherwise
   mpv opens every stream in between and freezes */
static void zap(const PlayRequest *rq, MpvState *st, int d) {
    if (rq->playlist_n <= 0) { CMD(d > 0 ? "playlist-next" : "playlist-prev"); return; }
    int n = rq->playlist_n, base = st->zap >= 0 ? st->zap : st->plpos;
    st->zap = ((base + d) % n + n) % n;
    st->zap_t = app_time();
    if (st->zap_dim) { CMD("script-message", "notatv-zapcancel"); st->zap_dim = false; } /* still browsing */
    if (rq->channel_preview) rq->channel_preview(rq->ud, st->zap);
}

/* the app's own menu items (player_set_actions): set for the next player_run, then taken by it */
static struct { int n; PlayActionLabel label; PlayAction act; void *ud; } pact_next, pact;
static int pact_result;
void player_set_actions(int n, PlayActionLabel label, PlayAction act, void *ud) {
    pact_next.n = label && act ? (n < 0 ? 0 : n > 4 ? 4 : n) : 0;
    pact_next.label = label;
    pact_next.act = act;
    pact_next.ud = ud;
}
int player_action(void) { return pact_result; }

/* the app searches subtitles without an OpenSubtitles key (player_set_sub_keyless): set for the next player_run */
static bool sub_keyless_next, sub_keyless;
void player_set_sub_keyless(bool on) { sub_keyless_next = on; }

/* how the app plays this title again (player_set_again): for the next player_run */
typedef struct { char app[40]; PlayAgain fn; double offset; } AgainReq;
static AgainReq again_next, again_cur;
void player_set_again(const char *app_id, PlayAgain fn, double offset) {
    snprintf(again_next.app, sizeof again_next.app, "%s", app_id ? app_id : "");
    again_next.fn = app_id ? fn : NULL;
    again_next.offset = offset;
}

static cJSON *actions_json(void) {
    cJSON *a = cJSON_CreateArray();
    for (int i = 0; i < pact.n; i++) {
        const char *l = pact.label(pact.ud, i);
        cJSON_AddItemToArray(a, cJSON_CreateString(l ? l : ""));
    }
    return a;
}

/* the labels as a JSON array for notatv-osd.lua */
static void send_actions(void) {
    if (pact.n <= 0) return;
    cJSON *a = actions_json();
    char *js = cJSON_PrintUnformatted(a);
    if (js) CMD("script-message", "notatv-actions", js);
    free(js);
    cJSON_Delete(a);
}

#define SHOT_ID 7001 /* the request id of the screenshot (leave_tick) */
static char ipc_buf[65536];
static size_t ipc_blen; /* reset with every new connection (no half line from the previous mpv) */
static bool ipc_skip;   /* a line longer than the buffer: dropped up to its end */
static void ipc_read(MpvState *st, const PlayRequest *rq) {
    char *buf = ipc_buf;
    for (;;) {
        if (ipc_blen >= sizeof ipc_buf - 1) { ipc_blen = 0; ipc_skip = true; } /* full without a line end */
        ssize_t n = read(ipc_fd, buf + ipc_blen, sizeof ipc_buf - ipc_blen - 1);
        if (n <= 0) break;
        ipc_blen += n;
        buf[ipc_blen] = 0;
        char *line = buf, *nl;
        while ((nl = strchr(line, '\n'))) {
            *nl = 0;
            if (ipc_skip) { ipc_skip = false; line = nl + 1; continue; } /* the end of a too long line */
            cJSON *j = cJSON_Parse(line);
            if (j) {
                cJSON *ev = cJSON_GetObjectItem(j, "event");
                cJSON *name = cJSON_GetObjectItem(j, "name");
                cJSON *data = cJSON_GetObjectItem(j, "data");
                if (cJSON_IsString(ev) && strcmp(ev->valuestring, "property-change") == 0 && cJSON_IsString(name)) {
                    const char *nm = name->valuestring;
                    if (!strcmp(nm, "time-pos") && cJSON_IsNumber(data)) st->pos = data->valuedouble;
                    else if (!strcmp(nm, "duration") && cJSON_IsNumber(data)) { st->dur = data->valuedouble; st->have_dur = true; }
                    else if (!strcmp(nm, "pause")) st->paused = cJSON_IsTrue(data);
                    else if (!strcmp(nm, "hwdec-current")) snprintf(st->hwdec, sizeof st->hwdec, "%s", cJSON_IsString(data) ? data->valuestring : "");
                    else if (!strcmp(nm, "video-params/gamma")) snprintf(st->gamma, sizeof st->gamma, "%s", cJSON_IsString(data) ? data->valuestring : "");
                    else if (!strcmp(nm, "eof-reached")) st->eof = cJSON_IsTrue(data);
                    else if (!strcmp(nm, "playlist-pos") && cJSON_IsNumber(data)) {
                        int p = data->valueint;
                        /* mpv first reports 0 = the playlist file itself, before it jumps to --playlist-start:
                           that is not a channel change (it put channel 1 in "recent" and on the banner) */
                        if (p == 0 && rq->playlist_start > 0 && !st->pl_started) p = -1;
                        else if (p >= 0) st->pl_started = true;
                        if (p != st->plpos && p >= 0) {
                            st->plpos = p;
                            if (rq->channel_changed) rq->channel_changed(rq->ud, p);
                        }
                    }
                } else if (cJSON_IsString(ev) && !strcmp(ev->valuestring, "client-message")) {
                    /* messages from notatv-osd.lua */
                    cJSON *args = cJSON_GetObjectItem(j, "args");
                    cJSON *a0 = cJSON_GetArrayItem(args, 0), *a1 = cJSON_GetArrayItem(args, 1);
                    const char *m = cJSON_IsString(a0) ? a0->valuestring : "";
                    const char *v = cJSON_IsString(a1) ? a1->valuestring : "";
                    if (!strcmp(m, "notatv-menu")) {
                        st->menu = !strcmp(v, "1");
                        if (st->menu) send_actions();
                    }
                    else if (!strcmp(m, "notatv-action") && *v && atoi(v) >= 0 && atoi(v) < pact.n) {
                        char msg[160] = "";
                        int idx = atoi(v);
                        if (pact.act(pact.ud, idx, msg, sizeof msg)) {
                            if (msg[0]) player_osd(msg, 2500);
                            send_actions(); /* the label may have changed (e.g. Remove from favorites) */
                        } else st->action = idx + 1;
                    }
                    else if (!strcmp(m, "notatv-leaving")) { st->leave_ok = true; st->leave_hdr = !strcmp(v, "1"); }
                    else if (!strcmp(m, "notatv-tracks")) snprintf(tracks, sizeof tracks, "%s", strlen(v) < sizeof tracks ? v : "");
                    else if (!strcmp(m, "notatv-quality")) snprintf(st->quality, sizeof st->quality, "%s", v);
                    else if (!strcmp(m, "notatv-subsearch")) st->subsearch = true;
                    else if (!strcmp(m, "notatv-subpick")) st->subpick = atoi(v);
                    else if (!strcmp(m, "notatv-channel")) st->goto_channel = true;
                    else if (!strcmp(m, "notatv-chat-set")) { /* "Chat" in the menu: the app (Twitch) follows tw_chat */
                        cfg_set_int("tw_chat", atoi(v) != 0);
                        CMD("script-message", "notatv-chat-show", atoi(v) ? "1" : "0");
                    }
                    else if (!strcmp(m, "notatv-scrub-stop") && st->scrub >= 0 && *v) {
                        /* the key was released: the OSD has braked the marker - jump there shortly */
                        st->scrub = atof(v);
                        st->scrub_t = app_time() - 0.55;
                    }
                } else if (cJSON_IsString(ev) && strcmp(ev->valuestring, "end-file") == 0) {
                    cJSON *reason = cJSON_GetObjectItem(j, "reason");
                    if (cJSON_IsString(reason) && strcmp(reason->valuestring, "eof") == 0) st->eof = true;
                } else if (cJSON_IsNumber(cJSON_GetObjectItem(j, "request_id")) && cJSON_GetObjectItem(j, "request_id")->valueint == SHOT_ID) {
                    cJSON *err = cJSON_GetObjectItem(j, "error");
                    st->shot = cJSON_IsString(err) && !strcmp(err->valuestring, "success") ? 1 : -1;
                }
                cJSON_Delete(j);
            }
            line = nl + 1;
        }
        ipc_blen = strlen(line);
        memmove(buf, line, ipc_blen + 1);
    }
}

static void add_arg(char ***argv, int *n, const char *s) {
    char **na = realloc(*argv, sizeof(char *) * (*n + 2));
    char *ns = str_dup(s); /* NULL input stays NULL (the old behaviour); NULL from malloc is a failure */
    /* the argv feeds execvpe: a silently truncated command is worse than stopping, so give up here */
    if (!na || (!ns && s)) { fprintf(stderr, "player: out of memory building argv\n"); _exit(1); }
    *argv = na;
    (*argv)[(*n)++] = ns;
    (*argv)[*n] = NULL;
}

static void build_args(const PlayRequest *rq, const char *mode, char ***out, int *n) {
    char **argv = NULL;
    *n = 0;
    add_arg(&argv, n, "mpv");
    add_arg(&argv, n, "--fs");
    add_arg(&argv, n, "--input-ipc-server=" SOCK_PATH);
    add_arg(&argv, n, "--input-terminal=no");
    add_arg(&argv, n, "--force-window=immediate");
    add_arg(&argv, n, "--keep-open=no");
    { char *s = str_printf("--log-file=%s", mpv_log_path()); add_arg(&argv, n, s); free(s); }
    if (rq->title) { char *s = str_printf("--force-media-title=%s", rq->title); add_arg(&argv, n, s); free(s); }
    if (rq->start > 1) { char *s = str_printf("--start=%.1f", rq->start); add_arg(&argv, n, s); free(s); }
    if (rq->playlist_start > 0) { char *s = str_printf("--playlist-start=%d", rq->playlist_start); add_arg(&argv, n, s); free(s); }
    if (mode && *mode) { char *s = str_printf("--drm-mode=%s", mode); add_arg(&argv, n, s); free(s); }

    /* audio */
    const char *adev = cfg_get("audio_device", "");
    if (*adev) { char *s = str_printf("--audio-device=%s", adev); add_arg(&argv, n, s); free(s); }
    if (audio_cfg("audio_passthrough", 0, DA_AC3)) {
        /* only the formats the TV/receiver lists - an unsupported one (e.g. E-AC-3 to an AC-3-only receiver) gives silence */
        bool pt_hd = audio_cfg("pt_hd", 0, DA_HD);
        char *s = str_printf("--audio-spdif=ac3%s%s%s%s", display_audio_ok(DA_EAC3) ? ",eac3" : "",
                             audio_cfg("pt_dts", 1, DA_DTS) ? ",dts" : "",
                             pt_hd && display_audio_ok(DA_DTSHD) ? ",dts-hd" : "",
                             pt_hd && display_audio_ok(DA_TRUEHD) ? ",truehd" : "");
        add_arg(&argv, n, s);
        free(s);
        /* ARC (without HD passthrough): multichannel audio that cannot be sent unchanged (TrueHD, AAC/FLAC/PCM 5.1)
         * is re-encoded to Dolby Digital 5.1 - stereo stays PCM (minch=3) */
        if (!pt_hd) add_arg(&argv, n, "--af=lavcac3enc=tospdif=yes:bitrate=640:minch=3");
    }
    int delay = cfg_int("audio_delay_ms", 0);
    if (delay) { char *s = str_printf("--audio-delay=%.3f", delay / 1000.0); add_arg(&argv, n, s); free(s); }
    /* picture */
    if (g_sdr_to_hdr) {
        add_arg(&argv, n, "--gpu-hwdec-interop=drmprime");
        add_arg(&argv, n, "--target-trc=pq");
        add_arg(&argv, n, "--target-prim=bt.2020");
    }
    if (g_hdr_to_sdr) {
        add_arg(&argv, n, "--gpu-hwdec-interop=drmprime");
        add_arg(&argv, n, "--target-trc=srgb");
        add_arg(&argv, n, "--target-prim=bt.709");
    }
    if (hdr_cfg("hdr", 1)) add_arg(&argv, n, "--target-colorspace-hint=yes");
    else { /* the Pi's mpv.conf turns the hint on, so it must be turned off explicitly */
        add_arg(&argv, n, "--target-colorspace-hint=no");
        add_arg(&argv, n, "--tone-mapping=auto");
    }
    if (g_hdr_to_sdr) { /* the cheapest path: the Pi 4's GPU only just manages 4K (mobius/reinhard drop frames) */
        static const char *const cheap[] = {"--tone-mapping=clip", "--gamut-mapping-mode=clip", "--hdr-compute-peak=no",
            "--dither-depth=no", "--scale=bilinear", "--cscale=bilinear", "--dscale=bilinear", "--correct-downscaling=no",
            "--linear-downscaling=no", "--sigmoid-upscaling=no", "--deband=no"};
        for (size_t i = 0; i < SDL_arraysize(cheap); i++) add_arg(&argv, n, cheap[i]);
        /* 4K: draw in 900p and let the display plane scale up (39 ms -> ~32 ms per frame, room for subtitles) */
        if (g_probe_w == 0 || g_probe_w > 1920) add_arg(&argv, n, "--drm-draw-surface-size=1600x900");
        /* brightness: 100 nits become full white (HDR reference white is 203). HDR movies are mastered darker
           than SDR; this looks closest to an SDR version, at the cost of clipping the brightest highlights */
        add_arg(&argv, n, "--target-peak=100");
    }
    /* sprog */
    { char *s = str_printf("--slang=%s", cfg_get("sub_lang", lang_media_default("sub_lang"))); add_arg(&argv, n, s); free(s); }
    { char *s = str_printf("--alang=%s", cfg_get("audio_lang", lang_media_default("audio_lang"))); add_arg(&argv, n, s); free(s); }
    if (rq->is_live) {
        add_arg(&argv, n, "--cache=yes");
        add_arg(&argv, n, "--demuxer-max-back-bytes=64MiB");
        add_arg(&argv, n, "--deinterlace=auto");
        add_arg(&argv, n, "--osd-playing-msg="); /* the banner shows the channel: no raw title in the corner at every change */
    }
    /* yt-dlp only for what needs it (YouTube, Twitch: they pass --ytdl-... options or a ytdl:// address).
       Otherwise mpv's ytdl hook tries yt-dlp after a failed open - for a server that does not answer that is
       20-25 s more of "Loading…" before the error is shown */
    bool ytdl = rq->url && (strstr(rq->url, "ytdl://") || strstr(rq->url, "youtube.com") || strstr(rq->url, "youtu.be") || strstr(rq->url, "twitch.tv"));
    for (int i = 0; rq->extra && rq->extra[i] && !ytdl; i++) ytdl = !strncmp(rq->extra[i], "--ytdl", 6) && strcmp(rq->extra[i], "--ytdl=no");
    if (!ytdl) add_arg(&argv, n, "--ytdl=no");
    for (int i = 0; rq->extra && rq->extra[i]; i++) add_arg(&argv, n, rq->extra[i]);
    add_arg(&argv, n, "--");
    add_arg(&argv, n, rq->url);
    *out = argv;
}

static void free_args(char **argv) {
    for (int i = 0; argv && argv[i]; i++) free(argv[i]);
    free(argv);
}

/* ---------- Home during a film ----------
   The film goes on while the home screen comes in over it, with the film as its background. After a moment it stops,
   its last frame stays as the background, and "Continue" plays on from there (again.c). mpv keeps the display all the
   time, so tvshell draws the home screen to a picture and the OSD script lays it over the video.
   Only for titles whose app said how to play them again (player_set_again). */
enum { LEAVE_NO, LEAVE_ASKED, LEAVE_FADE, LEAVE_HOLD, LEAVE_FREEZE };
#define LEAVE_STEPS 7
#define LEAVE_HOLD_S 2.5
static uint8_t *leave_pic; /* the home screen, premultiplied BGRA */
static struct { pid_t pid; char dir[64], path[64]; } still;

static bool can_leave(const PlayRequest *rq, const MpvState *st) {
    return again_cur.fn && !rq->is_live && st->have_dur && st->pos + again_cur.offset > 30 && st->dur - st->pos > 30 &&
           st->scrub < 0 && cfg_int("home_film", 0);
}
static void leave_start(MpvState *st) {
    st->leave = LEAVE_ASKED;
    st->leave_t = app_time();
    st->leave_ok = st->leave_now = st->leave_hush = false;
    st->leave_key = (InputEvent){0};
    st->leave_step = st->shot = 0;
    st->leave_soft = !strncmp(st->hwdec, "drm", 3) || !strcmp(st->gamma, "pq"); /* see still_spawn */
    st->was_paused = st->paused;
    st->prompt = 0;
    CMD("script-message", "notatv-leave");
}

/* The last frame. mpv can save it when the decoder's pictures are ordinary memory. HEVC on the Pi is not: its frames are
   in the video chip's own column layout. Then a second mpv decodes the key frame nearest to it in software. (Not to
   JPEG: mpv gets the colours of HDR wrong there.) */
static void still_spawn(const PlayRequest *rq, double pos) {
    static int k;
    snprintf(still.dir, sizeof still.dir, "/tmp/notatv-frame-%d", ++k);
    char **a = NULL;
    int n = 0;
    static const char *const fixed[] = {"mpv", "--no-config", "--no-terminal", "--hwdec=no", "--aid=no", "--sid=no", "--sub-auto=no",
        "--vo=image", "--vo-image-format=png", "--vo-image-png-compression=1", "--frames=1", "--hr-seek=no", "--load-scripts=no",
        "--vd-lavc-skiploopfilter=all", "--vf=scale=1920:-2", "--network-timeout=8"};
    add_arg(&a, &n, fixed[0]);
    for (size_t i = 1; i < SDL_arraysize(fixed); i++) add_arg(&a, &n, fixed[i]);
    char t[128];
    snprintf(t, sizeof t, "--vo-image-outdir=%s", still.dir);
    add_arg(&a, &n, t);
    snprintf(t, sizeof t, "--start=%.1f", pos);
    add_arg(&a, &n, t);
    bool ytdl = false;
    for (int i = 0; rq->extra && rq->extra[i]; i++) /* what it takes to open the address: logins */
        if (!strncmp(rq->extra[i], "--http-", 7) || !strncmp(rq->extra[i], "--ytdl", 6) || !strncmp(rq->extra[i], "--user-agent", 12) ||
            !strncmp(rq->extra[i], "--referrer", 10)) { add_arg(&a, &n, rq->extra[i]); ytdl |= !strncmp(rq->extra[i], "--ytdl", 6); }
    if (!ytdl) add_arg(&a, &n, "--ytdl=no");
    add_arg(&a, &n, "--");
    add_arg(&a, &n, rq->url);
    still.pid = fork();
    if (still.pid == 0) {
        int dn = open("/dev/null", O_RDWR);
        dup2(dn, 0); dup2(dn, 1); dup2(dn, 2);
        setsid();
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (nice(5) == -1) { /* the film comes first */ }
        execvp("mpv", a);
        _exit(127);
    }
    free_args(a);
}
static void still_drop(void) {
    if (still.pid > 0) { int s; proc_stop(still.pid, &s, 300); }
    still.pid = 0;
    if (still.dir[0]) { wipe_dir(still.dir); rmdir(still.dir); still.dir[0] = 0; }
    still.path[0] = 0;
}

/* lay the home screen over the film, a of 0..1 there */
static void leave_show(double a, int step) {
    static int k;
    char path[64];
    snprintf(path, sizeof path, "/tmp/notatv-home-%d.bgra", k ^= 1);
    unlink(path); /* mpv may still have the old one mapped */
    size_t n = (size_t)1920 * 1080 * 4;
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    FILE *f = fd >= 0 ? fdopen(fd, "wb") : NULL;
    static uint8_t row[1920 * 4 * 8];
    unsigned m = (unsigned)(a * 256 + .5);
    for (size_t i = 0; f && i < n; i += sizeof row) {
        for (size_t j = 0; j < sizeof row; j++) row[j] = (uint8_t)(leave_pic[i + j] * m >> 8);
        if (fwrite(row, 1, sizeof row, f) != sizeof row) break;
    }
    if (f) fclose(f);
    media_share_tmp();
    char s[8];
    snprintf(s, sizeof s, "%d", step);
    CMD("script-message", "notatv-home", path, s);
}
static void leave_clean(void) {
    free(leave_pic);
    leave_pic = NULL;
    unlink("/tmp/notatv-home-0.bgra");
    unlink("/tmp/notatv-home-1.bgra");
}
/* not after all: back into the film (stay), or the ordinary way out */
static void leave_cancel(MpvState *st, bool stay) {
    if (st->leave > LEAVE_ASKED) app_over_end(true);
    if (stay) CMD("script-message", "notatv-stay");
    still_drop();
    leave_clean();
    again_forget(NULL);
    st->leave = LEAVE_NO;
}
static void leave_remember(const PlayRequest *rq, const MpvState *st, const char *pic) {
    again_set(again_cur.app, again_cur.fn, again_cur.offset + st->pos, again_cur.offset + st->dur, rq->title, rq->subtitle, pic);
}

static void leave_tick(const PlayRequest *rq, MpvState *st, bool *quit) {
    double now = app_time(), t = now - st->leave_t;
    switch (st->leave) {
    case LEAVE_ASKED:
        if (!st->leave_ok && t < .5) return;
        leave_remember(rq, st, NULL);
        st->leave = LEAVE_FADE; /* app_over_end is needed from here on */
        if (!app_over_begin(st->leave_hdr) || !app_over_picture(&leave_pic)) {
            leave_cancel(st, false);
            *quit = true;
            input_push(A_HOME, 0, false);
            return;
        }
        if (st->leave_soft) still_spawn(rq, st->pos + (st->paused ? 0 : LEAVE_HOLD_S));
        st->leave_t = app_time();
        return;
    case LEAVE_FADE:
        if (t < st->leave_step * .06) return;
        st->leave_step++;
        leave_show(1 - pow(1 - (double)st->leave_step / LEAVE_STEPS, 2), st->leave_step);
        if (st->leave_step == LEAVE_STEPS) { st->leave = LEAVE_HOLD; st->leave_t = app_time(); }
        return;
    case LEAVE_HOLD: {
        double hold = st->was_paused ? .3 : LEAVE_HOLD_S;
        if (!st->leave_hush && !st->was_paused && t > hold - .45) { st->leave_hush = true; CMD("script-message", "notatv-hush"); }
        if (t < hold && !st->leave_now) return;
        CMD("set", "pause", "yes");
        st->leave = LEAVE_FREEZE;
        st->leave_t = now;
        if (st->leave_soft) return;
        again_still_path(still.path, sizeof still.path);
        cJSON *o = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(o, "command");
        const char *const args[] = {"screenshot-to-file", still.path, "video"};
        for (int i = 0; i < 3; i++) cJSON_AddItemToArray(a, cJSON_CreateString(args[i]));
        cJSON_AddNumberToObject(o, "request_id", SHOT_ID);
        char *s = cJSON_PrintUnformatted(o);
        ipc_send(s);
        free(s);
        cJSON_Delete(o);
        return;
    }
    case LEAVE_FREEZE: {
        bool got = false;
        if (st->leave_soft) {
            int s;
            if (still.pid > 0) {
                if (waitpid(still.pid, &s, WNOHANG) == still.pid) still.pid = 0;
                else if (t < 2) return;
            }
            char src[96], dst[64];
            snprintf(src, sizeof src, "%s/00000001.png", still.dir);
            again_still_path(dst, sizeof dst);
            got = again_still_convert(src, dst, !strcmp(st->gamma, "pq"));
            if (got) snprintf(still.path, sizeof still.path, "%s", dst);
            else SDL_Log("home over film: no still from the second player");
        } else {
            if (!st->shot && t < 1.5) return;
            got = st->shot == 1 && access(still.path, R_OK) == 0;
            if (!got) { /* a decoder whose pictures mpv cannot read */
                SDL_Log("home over film: no screenshot (%s)", st->hwdec);
                unlink(still.path);
                still_spawn(rq, st->pos);
                st->leave_soft = true;
                st->leave_t = now;
                return;
            }
        }
        leave_remember(rq, st, got ? still.path : NULL); /* without a still the app's own artwork is shown */
        still.path[0] = 0;
        still_drop();
        leave_clean();
        st->leave = LEAVE_NO;
        app_over_end(false);
        st->seamless = true;
        *quit = true;
        input_push(A_HOME, 0, false);
        if (st->leave_key.a) input_push(st->leave_key.a, st->leave_key.ch, false);
        return;
    }
    }
}
/* a key while the home screen comes in; false = not for us */
static bool leave_press(MpvState *st, const InputEvent *ev) {
    switch (ev->a) {
    case A_VOLUP: case A_VOLDOWN: case A_MUTE: return false;
    case A_OK: case A_PLAY: case A_PLAYPAUSE: /* "Continue": the film never stopped */
        if (!ev->repeat && st->leave < LEAVE_FREEZE) {
            leave_cancel(st, true);
            if (st->was_paused) CMD("set", "pause", "no");
        }
        return true;
    default:
        if (ev->repeat) return true;
        st->leave_now = true;
        if (ev->a != A_HOME && ev->a != A_BACK && ev->a != A_STOP) st->leave_key = *ev;
        return true;
    }
}

static void go_home(const PlayRequest *rq, MpvState *st, bool *quit) {
    if (can_leave(rq, st)) { leave_start(st); return; }
    *quit = true;
    input_push(A_HOME, 0, false);
}

static void handle_action(const InputEvent *ev, const PlayRequest *rq, MpvState *st, bool *quit,
                          char *digits, double *digit_t) {
    if (st->leave && leave_press(st, ev)) return;
    if (st->menu) { /* the menu in mpv is controlled with the arrow keys */
        const char *k = NULL;
        switch (ev->a) {
        case A_UP: k = "up"; break;
        case A_DOWN: k = "down"; break;
        case A_LEFT: k = "left"; break;
        case A_RIGHT: k = "right"; break;
        case A_OK: k = ev->repeat ? NULL : "ok"; break;
        case A_BACK: case A_MENU: k = "back"; break;
        case A_HOME: st->menu = false; go_home(rq, st, quit); return;
        default: break;
        }
        if (k) CMD("script-message", "notatv-key", k);
        if (ev->a != A_VOLUP && ev->a != A_VOLDOWN && ev->a != A_MUTE) return; /* the volume works in the menu too */
    }
    if (ev->a == A_UP || ev->a == A_DOWN || ev->a == A_CHUP || ev->a == A_CHDOWN) digits[0] = 0; /* not the number that was being typed */
    switch (ev->a) {
    case A_OK: case A_PLAYPAUSE:
        if (ev->repeat) break; /* held OK: no pause/play over and over */
        if (ev->a == A_OK && st->prompt) { skip_press(st, quit); break; }
        CMD("cycle", "pause");
        CMD("script-message", "notatv-show");
        break;
    case A_PLAY: CMD("set", "pause", "no"); CMD("script-message", "notatv-show"); break;
    case A_PAUSE: CMD("set", "pause", "yes"); CMD("script-message", "notatv-show"); break;
    case A_BACK: case A_STOP: *quit = true; break;
    case A_HOME: go_home(rq, st, quit); break;
    case A_LEFT:
        if (!rq->is_live) scrub(st, -1, false);
        else CMD("script-message", "notatv-show");
        break;
    case A_RIGHT: /* live: up/down change channel, so the menu (also Menu/Red) is on the right arrow */
        if (!rq->is_live) scrub(st, 1, false);
        else CMD("script-message", "notatv-menu-open");
        break;
    case A_FF: if (!rq->is_live) scrub(st, 1, true); break;
    case A_REW: if (!rq->is_live) scrub(st, -1, true); break;
    case A_UP:
        if (rq->is_live) zap(rq, st, -1);
        else CMD("script-message", "notatv-show");
        break;
    case A_DOWN:
        if (rq->is_live) zap(rq, st, 1);
        else CMD("script-message", "notatv-menu-open");
        break;
    case A_CHUP:
        if (rq->is_live) zap(rq, st, -1);
        else CMD("add", "chapter", "1");
        break;
    case A_CHDOWN:
        if (rq->is_live) zap(rq, st, 1);
        else CMD("add", "chapter", "-1");
        break;
    case A_NEXT:
        if (!rq->is_live && st->skip.has_next) { st->eof = true; *quit = true; }
        else CMD("playlist-next");
        break;
    case A_PREV: CMD("playlist-prev"); break;
    case A_INFO: CMD("script-message", "notatv-show", "8"); break;
    case A_SUBTITLE:
        CMD("cycle", "sub");
        CMD("script-message", "notatv-track-osd", "sub"); /* names as in the menu (notatv-osd.lua) */
        break;
    case A_MENU: CMD("script-message", "notatv-menu-open"); break;
    case A_AUDIO:
        CMD("cycle", "audio");
        CMD("script-message", "notatv-track-osd", "audio");
        break;
    case A_YELLOW: /* shortcut: Twitch chat on/off (remembered) - also "Chat" in the menu */
        if (rq->chat) {
            int on = !cfg_int("tw_chat", 1);
            cfg_set_int("tw_chat", on);
            CMD("script-message", "notatv-chat-show", on ? "1" : "0");
            CMD("script-message", "notatv-toast", on ? T("Chat: on") : T("Chat: off"), "1500");
        }
        break;
    case A_VOLUP: CMD("add", "volume", "5"); CMD("script-message", "notatv-toast", T("Volume: ${volume}%"), "1500"); break;
    case A_VOLDOWN: CMD("add", "volume", "-5"); CMD("script-message", "notatv-toast", T("Volume: ${volume}%"), "1500"); break;
    case A_MUTE: CMD("cycle", "mute"); break;
    case A_DIGIT: case A_CHAR:
        if (!rq->is_live && ev->ch >= '0' && ev->ch <= '9' && st->have_dur) { /* 1-9: 10-90 %, 0: start */
            st->scrub = (ev->ch - '0') * 0.1 * st->dur;
            st->scrub_t = app_time() - 0.3; /* jump almost right away */
            st->scrub_n = 0;
            char a[32];
            snprintf(a, sizeof a, "%.1f", st->scrub);
            CMD("script-message", "notatv-scrub", a, "0");
            break;
        }
        if (rq->is_live && ev->ch >= '0' && ev->ch <= '9') {
            size_t l = strlen(digits);
            if (l < 4) { digits[l] = (char)ev->ch; digits[l + 1] = 0; }
            *digit_t = app_time();
            char t[32];
            snprintf(t, sizeof t, T("Channel %s_"), digits);
            player_osd(t, 1600);
        }
        break;
    default: break;
    }
    (void)st;
}

/* /tmp/notatv-nowplaying.json for the OSD script (written whole, so it never reads half a file) */
static void write_nowplaying(const char *js) {
    FILE *f = fopen("/tmp/notatv-nowplaying.json.tmp", "w");
    if (!f) return;
    fputs(js, f);
    struct stat st; /* written again for the poster while mpv runs: it must be able to read it at once (media_share_tmp) */
    if (stat("/tmp/notatv-nowplaying.json", &st) == 0 && fchown(fileno(f), (uid_t)-1, st.st_gid) == 0) fchmod(fileno(f), st.st_mode & 0777);
    if (fclose(f) == 0) rename("/tmp/notatv-nowplaying.json.tmp", "/tmp/notatv-nowplaying.json");
}
static SDL_AtomicInt np_gen; /* counted up per playback: a late poster never lands in the next one's file */
typedef struct { char *url, *json; int gen; } PosterJob;
static int poster_thread(void *arg) {
    PosterJob *pj = arg;
    int pw, ph;
    char path[64], path_hdr[64]; /* two sets: a late poster for the film before never overwrites this one's */
    snprintf(path, sizeof path, "/tmp/notatv-poster-%d.bgra", pj->gen & 1);
    snprintf(path_hdr, sizeof path_hdr, "/tmp/notatv-poster-hdr-%d.bgra", pj->gen & 1);
    /* two versions: the OSD script picks the HDR version when the TV is in HDR (PQ) */
    if (img_export_bgra(pj->url, path, 420, 630, &pw, &ph)) {
        cJSON *m = cJSON_Parse(pj->json);
        if (m) {
            if (img_export_bgra_ex(pj->url, path_hdr, 420, 630, &pw, &ph, true))
                cJSON_AddStringToObject(m, "poster_hdr", path_hdr);
            cJSON_AddStringToObject(m, "poster", path);
            cJSON_AddNumberToObject(m, "poster_w", pw);
            cJSON_AddNumberToObject(m, "poster_h", ph);
            char *js = cJSON_PrintUnformatted(m);
            if (js && SDL_GetAtomicInt(&np_gen) == pj->gen) write_nowplaying(js);
            free(js);
            cJSON_Delete(m);
        }
    }
    free(pj->url);
    free(pj->json);
    free(pj);
    return 0;
}

/* rq->skip_info (markers, next episode) in a thread; the result is copied in the playback loop */
static struct {
    bool running;
    SDL_Thread *t;
    SDL_AtomicInt done;
    const PlayRequest *rq;
    PlaySkip out;
} skipjob;
static int skip_thread(void *arg) {
    (void)arg;
    skipjob.rq->skip_info(skipjob.rq->ud, &skipjob.out);
    SDL_SetAtomicInt(&skipjob.done, 1);
    return 0;
}
static void skip_start(const PlayRequest *rq) {
    memset(&skipjob.out, 0, sizeof skipjob.out);
    skipjob.rq = rq;
    SDL_SetAtomicInt(&skipjob.done, 0);
    skipjob.t = SDL_CreateThread(skip_thread, "skipinfo", NULL);
    skipjob.running = skipjob.t != NULL;
}

/* OpenSubtitles search/download for the playback (one thread at a time) */
static struct {
    bool running, fetch;
    SDL_Thread *t;
    SDL_AtomicInt done;
    const PlayRequest *rq;
    int idx, n;
    char **labels, *path;
} subjob;
static int sub_thread(void *arg) {
    (void)arg;
    if (subjob.fetch) subjob.path = subjob.rq->sub_fetch(subjob.rq->ud, subjob.idx);
    else subjob.n = subjob.rq->sub_search(subjob.rq->ud, &subjob.labels);
    SDL_SetAtomicInt(&subjob.done, 1);
    return 0;
}
static void sub_start(const PlayRequest *rq, bool fetch, int idx) {
    subjob.rq = rq;
    subjob.fetch = fetch;
    subjob.idx = idx;
    subjob.n = 0;
    subjob.labels = NULL;
    subjob.path = NULL;
    SDL_SetAtomicInt(&subjob.done, 0);
    subjob.t = SDL_CreateThread(sub_thread, "subs", NULL);
    subjob.running = subjob.t != NULL;
    if (!subjob.running) player_osd(T("Could not download subtitles"), 3000);
}

static PlayResult player_run_inner(const PlayRequest *rq);

/* AirPlay/Bluetooth music pauses while a video plays. In the background (shell + script + D-Bus took time off
   the start of every video and the way back to the menu). */
/* background audio (e.g. Radio): the Pi's HDMI audio device takes one player at a time, so the app that plays while
   the UI runs is stopped before video or game streaming starts. Its stop function must have released the device
   when it returns. */
static void (*bg_stop)(void);
void audio_bg_set(void (*stop)(void)) { bg_stop = stop; }
void audio_bg_take(void) {
    void (*f)(void) = bg_stop;
    bg_stop = NULL;
    if (f) { SDL_Log("player: stopper baggrundslyd"); f(); }
}

PlayResult player_run(const PlayRequest *rq) {
    static bool active;
    if (active) { /* e.g. a background job that wants to play while something plays: never two players at once */
        SDL_Log("player: spiller allerede - %s ignoreret", rq && rq->title ? rq->title : "afspilning");
        PlayResult r = {0};
        r.cancelled = true;
        pact_next.n = 0; /* its menu items are not for the next playback */
        sub_keyless_next = false;
        again_next.fn = NULL;
        return r;
    }
    active = true;
    pact = pact_next; /* the app's menu items count for this playback only */
    pact_next.n = 0;
    sub_keyless = sub_keyless_next;
    sub_keyless_next = false;
    again_cur = again_next;
    again_next.fn = NULL;
    again_forget(NULL); /* something else plays now */
    pact_result = 0;
    audio_bg_take();
    char *qmusic = str_printf("%s/music", helper_path()), *qm = shell_quote(qmusic);
    free(qmusic);
    run_cmd("%s pause >/dev/null 2>&1 &", qm);
    double t_play = app_time();
    PlayResult res = player_run_inner(rq);
    phone_state_play_end();
    /* Live TV's channel banner belongs to that playback only: the OSD script reads it for every live playback,
       so a camera or DR TV live stream afterwards showed the last Live TV channel at the bottom */
    unlink("/tmp/notatv-chan.json");
    /* the same for the Cameras app's still that is shown until the first frame (notatv-osd.lua) */
    unlink("/tmp/notatv-cover.json");
    unlink("/tmp/notatv-cover.bgra");
    if (!res.cancelled) stats_played(rq->title, rq->subtitle, app_time() - t_play);
    pact.n = 0;
    run_cmd("%s resume >/dev/null 2>&1 &", qm);
    free(qm);
    active = false;
    return res;
}

/* probe the video if needed (frame rate, HDR) and choose the display modes mpv tries, the empty one last;
   sets g_probe_* and the HDR conversion flags. -1 = the user backed out while probing */
static int playback_modes(const PlayRequest *rq, char modes[2][48]) {
    /* frame rate and HDR are only checked if they are used */
    bool want_rate = cfg_int("match_rate", 1) && input_evdev_active() && !rq->is_live;
    bool want_hdr = hdr_cfg("hdr_always", 0);
    g_probe_fps = 0;
    g_probe_hdr = false;
    g_probe_w = 0;
    /* the TV gets no HDR signal (display without HDR, or HDR turned off), so HDR video must be converted by the
       GPU - the direct display plane would show it unconverted (washed out). Live TV is SDR. */
    bool sdr_out = !rq->is_live && !hdr_cfg("hdr", 1);
    if (!want_rate && rq->media_hdr) { /* the source already knows (e.g. Plex): no ffprobe needed */
        g_probe_hdr = rq->media_hdr == 2;
        g_probe_w = rq->media_w;
    } else if ((want_rate || want_hdr || sdr_out) && !probe_video_wait(rq->url)) {
        return -1;
    }

    /* frame rate match: only a mode the display really has (display_mode_for reads its mode list), so mpv
       does not have to fail and start again. The empty mode last is the safety net if mpv still fails. */
    int n_modes = 0;
    if (cfg_int("match_rate", 1) && input_evdev_active()) {
        char res_s[32];
        int w = 0, h = 0;
        /* the resolution the menus ran in (chosen by display_pick_mode), else the display's preferred one */
        if (kms_present_last_mode(&w, &h) || (preferred_res(res_s, sizeof res_s) && sscanf(res_s, "%dx%d", &w, &h) == 2)) {
            double rate = rq->is_live ? cfg_int("iptv_rate", 50) : display_rate_for(g_probe_fps);
            /* menus in 4K60 4:2:0: video gets an ordinary mode - 4K at the video's rate, else 1080p at it */
            if (rate > 0 && (display_mode_for(w, h, rate, modes[n_modes], sizeof modes[n_modes]) ||
                             (kms_present_rgb_mode()[0] && display_mode_for(1920, 1080, rate, modes[n_modes], sizeof modes[n_modes]))))
                n_modes++;
        }
    }
    /* the safety net: the current mode - unless that is the packed 4:2:0 one, which mpv cannot draw into */
    snprintf(modes[n_modes++], 48, "%s", kms_present_rgb_mode());
    g_sdr_to_hdr = want_hdr && !g_probe_hdr;
    g_hdr_to_sdr = sdr_out && g_probe_hdr;
    if (g_hdr_to_sdr) SDL_Log("player: HDR-video tone-mappes til SDR (skærmen får ikke HDR)");
    if (g_sdr_to_hdr) SDL_Log("player: SDR-video omregnes til HDR");
    return n_modes;
}

/* metadata for media controls/pause screen (notatv-osd.lua) */
static void write_osd_metadata(const PlayRequest *rq) {
    cJSON *m = cJSON_CreateObject();
    if (rq->title) cJSON_AddStringToObject(m, "title", rq->title);
    if (rq->subtitle) cJSON_AddStringToObject(m, "subtitle", rq->subtitle);
    if (rq->description) cJSON_AddStringToObject(m, "description", rq->description);
    cJSON_AddBoolToObject(m, "live", rq->is_live);
    cJSON_AddBoolToObject(m, "sdr_to_hdr", g_sdr_to_hdr); /* video is converted -> the TV in HDR */
    if (rq->qualities) {
        cJSON *qa = cJSON_AddArrayToObject(m, "qualities");
        for (int i = 0; rq->qualities[i]; i++) cJSON_AddItemToArray(qa, cJSON_CreateString(rq->qualities[i]));
        cJSON_AddStringToObject(m, "quality", rq->quality ? rq->quality : rq->qualities[0]);
    }
    if (rq->speed) cJSON_AddBoolToObject(m, "speed", true);
    if (rq->channel) cJSON_AddStringToObject(m, "channel", rq->channel);
    if (pact.n > 0) cJSON_AddItemToObject(m, "actions", actions_json()); /* first labels; sent again when the menu opens */
    if (rq->sub_search) cJSON_AddBoolToObject(m, "subsearch", true);
    /* without a key the menu explains where to add it instead of searching */
    if (rq->sub_search && !sub_keyless && !*cfg_get("os_apikey", "")) cJSON_AddBoolToObject(m, "subnokey", true);
    char *js = cJSON_PrintUnformatted(m);
    write_nowplaying(js);
    /* the poster (for the pause screen) is made in a thread while mpv starts - it may have to be fetched */
    int gen = SDL_AddAtomicInt(&np_gen, 1) + 1;
    if (rq->poster) {
        PosterJob *pj = calloc(1, sizeof *pj);
        if (pj) {
            pj->url = str_dup(rq->poster);
            pj->json = js;
            js = NULL;
            pj->gen = gen;
            SDL_Thread *t = SDL_CreateThread(poster_thread, "poster", pj);
            if (t) SDL_DetachThread(t);
            else { free(pj->url); free(pj->json); free(pj); }
        }
    }
    free(js);
    cJSON_Delete(m);
}

/* mpv stopped before playback got going: say why if mpv's log knows */
static void explain_failure(const PlayRequest *rq) {
    /* mpv's log says why: a server that never answered is worth saying (it is not the box) */
    bool no_answer = false, http_error = false; /* an answer like 401/404 is not "did not answer" */
    FILE *lf = fopen(mpv_log_path(), "r");
    if (lf) {
        char line[1024];
        while (fgets(line, sizeof line, lf))
            if (strstr(line, "][e][stream] Failed to open http") || strstr(line, "Connection timed out") || strstr(line, "Connection refused"))
                no_answer = true;
            else if (strstr(line, "HTTP error")) http_error = true;
        fclose(lf);
    }
    const char *what = rq->title && *rq->title ? rq->title : T("the video");
    if (no_answer && !http_error) app_toast(T("The server did not send %s in time - check that it is running and the network"), what);
    else app_toast(T("Could not play %s"), what);
}

/* a thread of the playback that has ended, e.g. a subtitle search: wait with the screen drawn. Keys that are on their
   way to the screen (Home, which ended the film) are kept for it */
static void wait_job(SDL_AtomicInt *done) {
    InputEvent keep[16];
    int n = 0;
    while (n < 16 && input_next(&keep[n])) n++;
    while (!SDL_GetAtomicInt(done)) app_wait_frame(T("Stopping…"));
    for (int i = 0; i < n; i++) input_push(keep[i].a, keep[i].ch, keep[i].repeat);
}

static PlayResult player_run_inner(const PlayRequest *rq) {
    PlayResult res = {0};
    unlink(SOCK_PATH);
    { /* the previous playback's log is kept as .1 (e.g. the one that failed, before you tried again) */
        char *old = str_printf("%s.1", mpv_log_path());
        rename(mpv_log_path(), old);
        free(old);
    }
    bt_media("Pause"); /* Bluetooth: pause the phone, so the music does not keep playing into nothing */

    char modes[2][48] = {"", ""};
    int n_modes = playback_modes(rq, modes);
    if (n_modes < 0) {
        res.cancelled = true;
        return res;
    }

    write_osd_metadata(rq);
    double t_handover = app_time();
    bool video_off = app_video_suspend();
    SDL_Log("player: skærmen sluppet efter %.0f ms", (app_time() - t_handover) * 1000);
    MpvState st = {.plpos = rq->playlist_start};
    cur_state = &st;
    int attempt = 0, status = 0;
    bool user_quit = false;
    for (; attempt < n_modes; attempt++) {
        memset(&st, 0, sizeof st);
        st.plpos = rq->playlist_start;
        st.subpick = -1;
        st.zap = -1;
        st.scrub = -1;
        tracks[0] = 0;
        cur_live = rq->is_live;
        status = 0;
        char **argv;
        int argc;
        build_args(rq, modes[attempt], &argv, &argc);
        { char *lu = log_url(rq->url); SDL_Log("player: mpv %s (mode '%s')", lu, modes[attempt]); free(lu); }
        unlink(SOCK_PATH);
        /* mpv runs as media: the files its OSD script reads from the start (the camera still,
           the metadata) must be shared before it starts, not 2 s later (the still was never read) */
        media_share_tmp();
        pid_t pid = spawn_mpv(argv);
        free_args(argv);
        double started = app_time();
        SDL_Log("player: mpv startet %.0f ms efter at overgangen begyndte", (started - t_handover) * 1000);
        /* connect IPC (up to 8 s) */
        ipc_fd = -1;
        ipc_blen = 0;
        ipc_skip = false;
        while (app_time() - started < 8) {
            ipc_fd = ipc_connect();
            if (ipc_fd >= 0) break;
            if (waitpid(pid, &status, WNOHANG) == pid) { pid = -1; break; }
            usleep(50000);
        }
        if (pid > 0 && ipc_fd >= 0) {
            /* observe_property needs a numeric id: send raw JSON */
            ipc_send("{\"command\":[\"observe_property\",1,\"time-pos\"]}");
            ipc_send("{\"command\":[\"observe_property\",2,\"duration\"]}");
            ipc_send("{\"command\":[\"observe_property\",3,\"pause\"]}");
            ipc_send("{\"command\":[\"observe_property\",4,\"eof-reached\"]}");
            ipc_send("{\"command\":[\"observe_property\",5,\"playlist-pos\"]}");
            ipc_send("{\"command\":[\"observe_property\",6,\"hwdec-current\"]}");
            ipc_send("{\"command\":[\"observe_property\",7,\"video-params/gamma\"]}");
            CMD("script-message", "notatv-tracks-get"); /* already loaded: sent before we were listening */
        }
        bool quit = false;
        double last_prog = app_time();
        char digits[8] = "";
        double digit_t = 0;
        while (pid > 0) {
            struct pollfd pfd[40];
            int fds[40];
            int nf = input_fds(fds, 38);
            for (int i = 0; i < nf; i++) pfd[i] = (struct pollfd){fds[i], POLLIN, 0};
            if (ipc_fd >= 0) pfd[nf++] = (struct pollfd){ipc_fd, POLLIN, 0};
            poll(pfd, nf, st.zap >= 0 || st.leave ? 15 : 100); /* channel change: on time for the fade */
            if (ipc_fd >= 0) ipc_read(&st, rq);
            phone_state_play(rq->title, rq->subtitle, st.pos, st.dur, st.paused, rq->is_live); /* only copied */
            phone_state_media(rq->poster, tracks);
            /* markers and next episode: fetched in a thread (a slow server must not freeze the keys) */
            if (!rq->is_live && rq->skip_info && !skipjob.running && !st.skip_probed && st.have_dur && st.pos > 3) {
                st.skip_probed = true;
                skip_start(rq);
            }
            if (skipjob.running && SDL_GetAtomicInt(&skipjob.done)) {
                SDL_WaitThread(skipjob.t, NULL);
                skipjob.running = false;
                st.skip = skipjob.out;
                st.skip_ready = true;
            }
            if (st.skip_ready && !st.leave) skip_update(&st);
            input_poll();
            if (!input_evdev_active()) { /* PC development: SDL events (mpv has its own window) */
                SDL_Event e;
                while (SDL_PollEvent(&e)) input_handle_sdl(&e);
            }
            InputEvent ev;
            /* stop at quit: Home is pushed back for the menus after playback - draining on would take it again forever */
            while (!quit && input_next(&ev)) handle_action(&ev, rq, &st, &quit, digits, &digit_t);
            if (st.leave && !quit) leave_tick(rq, &st, &quit);
            if (rq->tick) rq->tick(rq->ud);
            app_background_tick(true); /* jobs, phone page, Bluetooth, App Store installs keep running */
            { /* mpv as the user media (media_user=1): files rewritten during playback (channels) stay readable for it */
                static double next_share;
                if (app_time() > next_share) { next_share = app_time() + 2; media_share_tmp(); }
            }
            if (st.scrub >= 0 && app_time() - st.scrub_t > 0.7) {
                char a[32];
                snprintf(a, sizeof a, "%.1f", st.scrub);
                CMD("seek", a, "absolute+keyframes");
                CMD("script-message", "notatv-scrub", "", "");
                st.scrub = -1;
            }
            /* the fade-out starts while the old channel still plays, so the picture is black when mpv
               closes it (closing removes the picture at once) */
            if (st.zap >= 0 && !st.zap_dim && st.zap != st.plpos && app_time() - st.zap_t > 0.1) {
                CMD("script-message", "notatv-zapfade");
                st.zap_dim = true;
            }
            if (st.zap >= 0 && app_time() - st.zap_t > 0.25) {
                st.zap_dim = false;
                if (st.zap != st.plpos) {
                    char idx[16];
                    snprintf(idx, sizeof idx, "%d", st.zap);
                    CMD("script-message", "notatv-zap", idx); /* the OSD script fades out, then switches */
                }
                st.zap = -1;
            }
            if (digits[0] && app_time() - digit_t > 1.6) {
                int num = atoi(digits);
                digits[0] = 0;
                if (num > 0 && (rq->playlist_n <= 0 || num <= rq->playlist_n)) {
                    char idx[16];
                    snprintf(idx, sizeof idx, "%d", num - 1);
                    if (rq->is_live) CMD("script-message", "notatv-zap", idx);
                    else CMD("playlist-play-index", idx);
                }
            }
            if (quit) {
                user_quit = true;
                /* the picture fades to black before mpv closes (the UI fades in from black afterwards) */
                double t_quit = app_time();
                if (st.leave) leave_cancel(&st, false); /* stopped by something else meanwhile */
                if (!st.seamless) {
                    CMD("script-message", "notatv-fadeout");
                    usleep(260000);
                }
                CMD("quit");
                /* give mpv time, otherwise kill it */
                for (int i = 0; i < 40 && waitpid(pid, &status, WNOHANG) == 0; i++) usleep(50000);
                if (waitpid(pid, &status, WNOHANG) == 0) proc_stop(pid, &status, 2000);
                SDL_Log("player: mpv lukket %.0f ms efter Tilbage", (app_time() - t_quit) * 1000);
                pid = -1;
                break;
            }
            /* menuens anmodninger */
            if (st.quality[0] || st.goto_channel || st.action) {
                snprintf(res.quality, sizeof res.quality, "%s", st.quality);
                res.goto_channel = st.goto_channel;
                pact_result = st.action;
                quit = true;
                continue;
            }
            /* OpenSubtitles: search and download in a thread (up to 15 s) - the keys and mpv's menu keep working.
               One at a time; the thread's result is taken here when it is done. */
            if (!subjob.running && st.subsearch && rq->sub_search) {
                st.subsearch = false;
                sub_start(rq, false, 0);
            } else if (!subjob.running && st.subpick >= 0 && rq->sub_fetch) {
                int idx = st.subpick;
                st.subpick = -1;
                sub_start(rq, true, idx);
            }
            if (subjob.running && SDL_GetAtomicInt(&subjob.done)) {
                SDL_WaitThread(subjob.t, NULL);
                subjob.running = false;
                if (!subjob.fetch) {
                    cJSON *arr = cJSON_CreateArray();
                    for (int i = 0; i < subjob.n; i++) { cJSON_AddItemToArray(arr, cJSON_CreateString(subjob.labels[i])); free(subjob.labels[i]); }
                    free(subjob.labels);
                    char *js = cJSON_PrintUnformatted(arr);
                    cJSON_Delete(arr);
                    FILE *f = fopen("/tmp/notatv-subs.json", "w");
                    if (f) { fputs(js, f); fclose(f); }
                    free(js);
                    media_share_tmp();
                    CMD("script-message", "notatv-subresults");
                } else if (subjob.path) { media_share_tmp(); CMD("sub-add", subjob.path, "select"); player_osd(T("Subtitles loaded"), 2000); free(subjob.path); }
                else player_osd(T("Could not download subtitles"), 3000);
                subjob.labels = NULL;
                subjob.path = NULL;
            }
            if (rq->progress && app_time() - last_prog > 10 && st.have_dur) {
                rq->progress(rq->ud, st.pos, st.dur, false, st.paused);
                last_prog = app_time();
            }
            if (waitpid(pid, &status, WNOHANG) == pid) pid = -1;
        }
        if (st.leave) { leave_cancel(&st, false); input_push(A_HOME, 0, false); } /* mpv ended while the home screen came in */
        if (ipc_fd >= 0) close(ipc_fd);
        ipc_fd = -1;
        res.exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
        /* mpv failed before playback got going (e.g. the display mode does not exist): try the next one */
        if (res.quality[0] || res.goto_channel || pact_result) break;
        bool failed_early = !user_quit && res.exit_code != 0 && !st.have_dur && app_time() - started < 20;
        if (failed_early && attempt < n_modes - 1) {
            SDL_Log("player: mpv fejlede (kode %d) med mode '%s' - prøver igen", res.exit_code, modes[attempt]);
            continue;
        }
        break;
    }
    cur_state = NULL;
    res.pos = st.pos;
    res.dur = st.dur;
    res.eof = st.eof || (st.dur > 0 && st.pos > st.dur - 3);
    if (rq->progress && st.have_dur) rq->progress(rq->ud, st.pos, st.dur, true, false);
    if (video_off) app_video_resume();
    /* rq->ud must outlive the threads. The screen is back by now: a slow subtitle server shows as a spinner, not as black */
    if (skipjob.running) {
        wait_job(&skipjob.done);
        SDL_WaitThread(skipjob.t, NULL);
        skipjob.running = false;
    }
    if (subjob.running) {
        wait_job(&subjob.done);
        SDL_WaitThread(subjob.t, NULL);
        subjob.running = false;
        for (int i = 0; i < subjob.n; i++) free(subjob.labels[i]);
        free(subjob.labels);
        free(subjob.path);
        subjob.labels = NULL;
        subjob.path = NULL;
    }
    if (!user_quit && !res.quality[0] && !res.goto_channel && !pact_result && res.exit_code != 0 && !st.have_dur) {
        explain_failure(rq);
    }
    /* what was played had its address in these, often with a login: the user media (yt-dlp, UxPlay ...) has no more
       business with them */
    if (chown(mpv_log_path(), 0, 0) != 0) { /* a PC, or no log */ }
    if (!strncmp(rq->url, "/tmp/notatv-", 12) && still.pid <= 0) unlink(rq->url); /* our own playlist: written again each time */
    return res;
}

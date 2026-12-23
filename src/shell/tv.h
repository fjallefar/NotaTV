/* NotaTV shell - shared definitions */
#ifndef TV_H
#define TV_H

#include <SDL3/SDL.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "i18n.h"

/* A function added to this header after the current NOTA_API (below) came out is marked NOTA_NEW: an app must
   check that it is there before calling it (if (app_close) ...), because an older NotaTV with the same NOTA_API
   gives NULL. That way an app can use it and still run on boxes that are not updated yet. */
#define NOTA_NEW __attribute__((weak))

/* Checked allocation (audit 11/11 B3): out of memory = log and end tvshell, which the session starts again.
   _exit, not abort(): the crash guard would count a SIGABRT as the app's fault and skip the app. Static inline,
   so an app using them needs no new symbol from tvshell (runs on older boxes with the same NOTA_API). Use the
   plain functions where a failure is handled (e.g. big image buffers). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
static inline _Noreturn void x_oom(size_t n) {
    SDL_Log("out of memory (%zu bytes) - restarting", n);
    fflush(NULL);
    _exit(70);
}
static inline void *xmalloc(size_t n) { void *p = malloc(n ? n : 1); if (!p) x_oom(n); return p; }
static inline void *xcalloc(size_t n, size_t s) { void *p = calloc(n ? n : 1, s ? s : 1); if (!p) x_oom(n * s); return p; }
static inline void *xrealloc(void *o, size_t n) { void *p = realloc(o, n ? n : 1); if (!p) x_oom(n); return p; }
static inline char *xstrdup(const char *s) { char *p = strdup(s); if (!p) x_oom(strlen(s) + 1); return p; }
static inline char *xstrndup(const char *s, size_t n) { char *p = strndup(s, n); if (!p) x_oom(n + 1); return p; }
/* A playlist for mpv: "#EXTINF:-1,<n> <name>" + url per entry (Live TV, DRTV). Line breaks in a name or url are
   left out, so one entry is always two lines and the playlist index stays the channel's. Static inline as above */
static inline bool m3u_write(const char *path, int n, const char *const *names, const char *const *urls) {
    FILE *f = fopen(path, "w");
    if (!f) return false;
    fputs("#EXTM3U\n", f);
    for (int i = 0; i < n; i++) {
        fprintf(f, "#EXTINF:-1,%d ", i + 1);
        for (const char *p = names[i] ? names[i] : ""; *p; p++) if (*p != '\n' && *p != '\r') fputc(*p, f);
        fputc('\n', f);
        for (const char *p = urls[i] ? urls[i] : ""; *p; p++) if (*p != '\n' && *p != '\r') fputc(*p, f);
        fputc('\n', f);
    }
    return fclose(f) == 0;
}
/* s as one single-quoted shell word for run_cmd ('it'\''s'); free it. Static inline for the same reason */
static inline char *shell_quote(const char *s) {
    char *o = xmalloc(strlen(s) * 4 + 3), *w = o;
    *w++ = '\'';
    for (const char *p = s; *p; p++) {
        if (*p == '\'') { memcpy(w, "'\\''", 4); w += 4; }
        else *w++ = *p;
    }
    *w++ = '\'';
    *w = 0;
    return o;
}
#ifndef TV_VERSION
#define TV_VERSION "dev" /* set from VERSION by the build (tvshell.mk / Makefile) */
#endif
#define UI_W 1920
/* LG over CEC: a held key = repeated presses (the first after ~0.5 s); the same key again within this = held */
#define HOLD_GAP 0.6
#define UI_H 1080

/* ---------- Farver / tema ---------- */
typedef struct { uint8_t r, g, b, a; } Color;
#define RGBA(r, g, b, a) ((Color){(r), (g), (b), (a)})
#define RGB(r, g, b) RGBA(r, g, b, 255)
extern const Color C_BG, C_BG2, C_SURFACE, C_SURFACE2, C_TEXT, C_TEXT2, C_TEXT3,
    C_ACCENT, C_FOCUS, C_DANGER, C_OK;
#define C_INK RGB(26, 13, 18)
#define C_APP(app) ((app)->c1)
Color color_alpha(Color c, float a);
static inline Color bg_fade(float alpha) { return color_alpha(C_BG, alpha); }
Color color_mix(Color a, Color b, float t);

/* ---------- Input ---------- */
typedef enum {
    A_NONE, A_UP, A_DOWN, A_LEFT, A_RIGHT, A_OK, A_BACK, A_HOME, A_MENU,
    A_PLAYPAUSE, A_PLAY, A_PAUSE, A_STOP, A_FF, A_REW, A_NEXT, A_PREV,
    A_CHUP, A_CHDOWN, A_INFO, A_RED, A_GREEN, A_YELLOW, A_BLUE,
    A_DIGIT, A_CHAR, A_BACKSPACE, A_POWER, A_VOLUP, A_VOLDOWN, A_MUTE,
    A_SUBTITLE, A_AUDIO, A_SEARCH,
} Action;

typedef struct { Action a; uint32_t ch; bool repeat; } InputEvent;
/* a typed character as text (UTF-8, b holds at least 5 bytes): the first letter of a search. Inline, so an app that uses
   it also runs on an older NotaTV */
static inline const char *ch_text(uint32_t c, char *b) {
    int n = 0;
    if (c < 0x80) b[n++] = (char)c;
    else if (c < 0x800) { b[n++] = (char)(0xC0 | c >> 6); b[n++] = (char)(0x80 | (c & 63)); }
    else if (c < 0x10000) { b[n++] = (char)(0xE0 | c >> 12); b[n++] = (char)(0x80 | (c >> 6 & 63)); b[n++] = (char)(0x80 | (c & 63)); }
    else { b[n++] = (char)(0xF0 | c >> 18); b[n++] = (char)(0x80 | (c >> 12 & 63)); b[n++] = (char)(0x80 | (c >> 6 & 63)); b[n++] = (char)(0x80 | (c & 63)); }
    b[n] = 0;
    return b;
}
/* a number for the screen: "2.30" becomes "2,30" where the language writes it so. Only a point between two digits, so a
   whole text can be given ("1.3 MB"). Never for a number that goes to a server or into a file. Inline as above */
static inline char *num_text(char *s) {
    if (!strcmp(i18n_lang(), "da"))
        for (char *p = s; *p; p++)
            if (*p == '.' && p > s && p[-1] >= '0' && p[-1] <= '9' && p[1] >= '0' && p[1] <= '9') *p = ',';
    return s;
}

void input_init(bool use_evdev);
void input_shutdown(void);
bool input_evdev_active(void);
/* Reads evdev devices (non-blocking) and puts events in the queue */
void input_poll(void);
void input_push(Action a, uint32_t ch, bool repeat);
bool input_next(InputEvent *ev);
void input_handle_sdl(const SDL_Event *e);
int input_fds(int *fds, int max);
double input_last_activity(void);
void input_touch(void); /* counts as a key press (activity) - e.g. after game streaming, where tvmoon had the input */

/* ---------- Grafik ---------- */
typedef enum { F_REG, F_SEMI, F_BOLD,
    F_SANS, F_SANS_SEMI, F_SERIF, /* the home screen's own; for apps in a HomeChartFn, and F_TITLE */
    F_COUNT } FontId;
typedef enum { AL_LEFT, AL_CENTER, AL_RIGHT } Align;

bool gfx_init(SDL_Renderer *r, int out_w, int out_h);
void gfx_shutdown(void);
void gfx_lost(void); /* the renderer disappeared - all textures are invalid */
void gfx_set_hdr(bool on);
bool gfx_get_hdr(void);
void fill_vgrad_dither(float x, float y, float w, float h, Color top, Color bot); /* without banding */
void gfx_stats(int *geom, int *tex_new, int *imgs);
void gfx_overdraw(double *solid, double *tex, double *grid); /* painted area / screen since the last call (P3) */
int gfx_batches(void); /* real GPU draw calls since the last call (P6): texture/clip/target changes */
void gfx_frame_begin(void); /* start of every drawn frame: uploads the glyphs made last frame */
void gfx_idle_tick(void);   /* once per frame: makes the learned text sizes' atlases in idle time */
void gfx_frame_times(double *glyph_ms, double *img_ms, double *mip_ms, int *n_glyph, int *n_img, int *n_mip); /* this frame's texture work (and reset) */
/* own display presentation on the Pi (kms_present.c): UI in 1080p, scaled by the display hardware */
bool kms_present_init(SDL_Renderer *ren, int w, int h);
void kms_present_quit(void);
bool kms_present_active(void);
SDL_Texture *kms_present_target(void);
void kms_present_begin(SDL_Renderer *ren); /* before drawing a frame: the display buffer it goes into */
bool kms_present_display_changed(void); /* every few seconds: true = the display changed, set the video up again */
bool kms_present_last_mode(int *w, int *h); /* size of the mode the menus last ran in */
bool kms_present_y420(void);               /* the menus run in 4K60 as packed YCbCr 4:2:0 (SDR only) */
uint32_t kms_present_y420_id(void);        /* that TV's EDID checksum (0 = not in 4:2:0) */
uint32_t kms_present_hdmi20_doubt(void);  /* EDID checksum of a TV that did not switch on HDMI 2.0 (0: none) */
const char *kms_present_rgb_mode(void);    /* while they do: "WxH@R" mpv uses when no other mode fits, else "" */
bool kms_present_copy_shown(SDL_Renderer *ren); /* the frame on screen into the current target; false = copy K.ui */
void kms_present_frame(SDL_Renderer *ren); /* debugging: count since the last call */ /* draw the UI in HDR10 (PQ/BT.2020) when the TV is always in HDR */
SDL_Renderer *gfx_renderer(void);
float gfx_scale(void);

void fill_rect(float x, float y, float w, float h, Color c);
void fill_rrect(float x, float y, float w, float h, float r, Color c);
void fill_rrect_vgrad(float x, float y, float w, float h, float r, Color top, Color bot);
void stroke_rrect(float x, float y, float w, float h, float r, float t, Color c);
void fill_vgrad(float x, float y, float w, float h, Color top, Color bot);
void fill_hgrad(float x, float y, float w, float h, Color l, Color r);
void fill_circle(float cx, float cy, float rad, Color c);
NOTA_NEW void gfx_tex_rrect(SDL_Texture *t, float x, float y, float w, float h, float r, float alpha); /* a whole texture with round corners */
/* the next screen opened (app_push) grows out of this rectangle, and shrinks back into it when it closes */
NOTA_NEW void app_set_origin(float x, float y, float w, float h, float r);
/* the app's own icon art (assets/icons/<id>.png, made by scripts/gen-icons.py), cropped to fill the rectangle.
   false = there is none (or it is still loading): draw the colored tile with the glyph instead */
NOTA_NEW bool draw_app_art(const char *id, float x, float y, float w, float h, float r, float alpha);
NOTA_NEW void draw_glow(float x, float y, float w, float h, float r, float spread, Color c, float alpha);
void draw_shadow(float x, float y, float w, float h, float r, float spread, float alpha);
void fill_tri(float x1, float y1, float x2, float y2, float x3, float y3, Color c);

float text_draw(FontId f, float size, float x, float y, Color c, Align al, const char *s);
float text_draw_clip(FontId f, float size, float x, float y, float maxw, Color c, Align al, const char *s);
int text_draw_wrap(FontId f, float size, float x, float y, float w, int maxlines,
                   float lh, Color c, const char *s);
NOTA_NEW int text_draw_wrap_center(FontId f, float size, float x, float y, float w, int maxlines, float lh, Color c,
                                   const char *s); /* each line centered in [x, x + w] (NotaTV 1.0.25+) */
/* for apps: centered where the box has it, otherwise as before (an older NotaTV) */
static inline int text_wrap_centered(FontId f, float size, float x, float y, float w, int maxlines, float lh, Color c,
                                     const char *s) {
    return text_draw_wrap_center ? text_draw_wrap_center(f, size, x, y, w, maxlines, lh, c, s)
                                 : text_draw_wrap(f, size, x, y, w, maxlines, lh, c, s);
}
float text_width(FontId f, float size, const char *s);
void clip_push(float x, float y, float w, float h);
void clip_pop(void);

typedef enum { IMG_LOADING, IMG_READY, IMG_FAILED } ImgState;
typedef struct Image Image;
Image *img_get(const char *url);
/* a channel logo, cleaned so it can stand on a dark background without a box: white background removed, dark
   text made light, empty frame cut away. img_export_bgra with "logo:<url>" gives the same logo with transparency */
NOTA_NEW Image *img_get_logo(const char *url);
ImgState img_state(Image *im);
bool img_draw(Image *im, float x, float y, float w, float h, float radius, float alpha);
/* draw with "cover" cropping (fills the whole rectangle) */
bool img_draw_cover(Image *im, float x, float y, float w, float h, float radius, float alpha);
void img_cache_trim(void);
NOTA_NEW void img_drop(const char *url); /* a picture that is not shown again (a new still replaced it) */
void img_cache_clear(void);
/* save an image (from the cache or fetched now) as raw BGRA scaled to max w*h - for the mpv overlay */
bool img_export_bgra(const char *url, const char *path, int maxw, int maxh, int *ow, int *oh);
bool img_export_bgra_ex(const char *url, const char *path, int maxw, int maxh, int *ow, int *oh, bool hdr);
bool img_cached(const char *url);
typedef struct Layer Layer;
Layer *layer_new(int w, int h);
bool layer_valid(const Layer *l);
bool layer_begin(Layer *l); /* draw into the layer until layer_end */
void layer_end(Layer *l);
void layer_draw(Layer *l, float x, float y, float alpha);
void layer_set_opaque(Layer *l, bool on); /* the layer covers everything: drawn without blending */
void layer_free(Layer *l);
NOTA_NEW bool layer_resume(Layer *l); /* draw more on top of what is in the layer already, until layer_end */
/* OLED burn-in protection that glides: drawing (screen coordinates, inside the area) until gfx_drift_end is shown moved
   by (ox, oy), fractions of a pixel too. Not nested; false = draw as usual */
NOTA_NEW bool gfx_drift_begin(float x, float y, float w, float h);
NOTA_NEW void gfx_drift_end(float ox, float oy);
bool img_size(Image *im, int *w, int *h);
/* title logo at the bottom left of a 16:9 image; false if it is not ready */
bool draw_title_logo(const char *url, float x, float y, float maxw, float maxh, float alpha); /* in memory or on disk (can be exported without network) */

typedef enum {
    ICON_TV, ICON_PLEX, ICON_YOUTUBE, ICON_FOLDER, ICON_GEAR,
    ICON_PLAY, ICON_WIFI, ICON_ETH, ICON_STAR, ICON_SEARCH, ICON_POWER,
    ICON_MOON, ICON_BACK, ICON_USB, ICON_MUSIC, ICON_FILM, ICON_CHECK, ICON_LOCK, ICON_CLOCK,
    ICON_RESTART, /* NotaTV after 1.0.4 (an app using it on an older box gets no icon) */
} IconId;
void draw_icon(IconId id, float cx, float cy, float size, Color c);

/* ---------- Jobs (background threads) ---------- */
typedef void (*JobFn)(void *arg);
void jobs_init(int nthreads);
void jobs_shutdown(void);
/* work runs in a background thread, done runs on the main thread */
void job_submit(JobFn work, JobFn done, void *arg); /* fast queue */
typedef enum { JQ_FAST, JQ_IMAGE, JQ_SLOW, JQ_COUNT } JobQueueId;
void job_submit_q(JobQueueId q, JobFn work, JobFn done, void *arg);
void jobs_pump(void);

/* ---------- HTTP ---------- */
typedef struct { char *data; size_t len; long status; } HttpBuf;
void http_init(void);
/* headers: NULL-terminated list "Name: value" */
bool http_request(const char *method, const char *url, const char *const *headers,
                  const char *body, HttpBuf *out, long timeout_s);
bool http_get(const char *url, const char *const *headers, HttpBuf *out);
bool http_request_cookies(const char *method, const char *url, const char *const *headers,
                          const char *body, HttpBuf *out, long timeout_s, const char *cookie_jar);
bool http_download(const char *url, const char *path, long timeout_s);
bool http_download_ua(const char *url, const char *path, long timeout_s, const char *ua);
void http_free(HttpBuf *b);
void http_cookies_forget(void) NOTA_NEW; /* sign-out: drop the cookies http_request_cookies keeps in memory */
char *url_encode(const char *s);

/* ---------- Configuration ---------- */
void cfg_load(void);
const char *cfg_get(const char *key, const char *def);
int cfg_int(const char *key, int def);
void cfg_set(const char *key, const char *val);
void cfg_set_int(const char *key, int v);
int cfg_gen(void);   /* changes whenever a setting changes - for values read every frame */
void cfg_flush(void); /* fsync the settings now (shutdown); cfg_set leaves that to a thread */
void cfg_unset(const char *key); /* the default applies again */
void cfg_reap(void); /* main loop: zero replaced values a minute after (PV3) */
const char *data_dir(void);
/* troubleshooting log (Settings → System, cfg debug_log): more details (every network request), and the logs of
   the user interface and playback are kept in <data>/logs, so they survive a restart. The phone page offers
   them for download with secrets masked (cgi-bin/logs). */
bool debug_log_on(void);
void debug_log_apply(void);      /* after cfg debug_log has changed (and at start) */
const char *mpv_log_path(void);  /* where mpv writes its log for the next playback */
const char *asset_dir(void); /* fonts, icons and language files (lang/) */
void lang_init(void);        /* language from the settings (language), before anything is drawn */
const char *lang_media_default(const char *key); /* sub_lang/audio_lang default based on the UI language */
const char *tr_msg(const char *msg);
bool i18n_load_extra(const char *dir); /* an app package's translations: <dir>/lang/<language>.po */ /* translate a message from a helper script (see util.c) */

/* ---------- Systemkald ---------- */
char *run_capture(const char *cmd); /* malloc'ed output */
char *run_capture_argv(const char *const *argv); /* without a shell (NULL-terminated argv) */
char *log_url(const char *url);  /* URL without tokens/passwords for log files (malloc'ed) */
bool url_path_login(const char *path, const char *end, const char **from, const char **to); /* the login in an Xtream stream address (util.c) */
int run_cmd(const char *fmt, ...);
/* SIGTERM, wait up to ms, then SIGKILL and reap: a hung child (mpv, UxPlay) can never block the UI for good.
   status may be NULL. */
void proc_stop(int pid, int *status, int ms);
const char *helper_path(void);

/* ---------- Player ---------- */
/* skip intro / skip credits / next episode (filled in by the source, e.g. Plex markers, once playback has started).
   Times are in mpv's own timeline (seconds). */
typedef struct { double start, end; bool credits; } PlayMarker;
typedef struct {
    PlayMarker m[6];
    int n;
    bool has_next;         /* an episode follows: "Next episode" is offered at the end/credits */
    char next_title[160];
} PlaySkip;
typedef struct {
    const char *url;          /* file/URL or playlist */
    const char *title;
    const char *subtitle;     /* e.g. "Series · S1 E2" or a channel */
    const char *description;  /* shown on the pause screen */
    const char *poster;       /* image URL for the pause screen */
    double start;             /* seconds */
    const char *const *extra; /* extra mpv arguments (NULL-terminated) */
    bool is_live;             /* IPTV: channel change with up/down */
    int playlist_start;
    /* called about every 10 seconds and at the end: pos/dur in seconds */
    void (*progress)(void *ud, double pos, double dur, bool ended, bool paused);
    void (*channel_changed)(void *ud, int idx);
    int playlist_n;                                /* live: number of channels (channel changes are gathered, see zap) */
    void (*channel_preview)(void *ud, int idx);    /* live: show the channel while browsing */
    void (*tick)(void *ud);                        /* called often from the playback loop */
    void (*skip_info)(void *ud, PlaySkip *out);    /* called once shortly after the start (may block briefly) */
    /* settings menu during playback */
    const char *const *qualities; /* NULL-terminated, e.g. {"Original","1080p","720p"} */
    const char *quality;          /* current */
    bool speed;                   /* show speed (YouTube) */
    const char *channel;          /* "Go to channel" (YouTube) */
    bool chat;                    /* Twitch: yellow toggles the chat panel (cfg tw_chat) */
    int (*sub_search)(void *ud, char ***labels);   /* search subtitles: number of results */
    char *(*sub_fetch)(void *ud, int idx);         /* fetch the chosen one: local file path (malloc) */
    void *ud;
    int media_hdr;            /* known by the source: 0 = unknown (ffprobe checks), 1 = SDR, 2 = HDR (PQ/HLG) */
    int media_w;              /* video width if known (0 = unknown) */
} PlayRequest;
typedef struct {
    double pos, dur;
    bool eof;
    int exit_code;
    char quality[32];  /* the user chose a new quality: the caller restarts at pos */
    bool goto_channel; /* the user chose "Go to channel" */
    bool cancelled;    /* cancelled before playback started (Back during "Loading…") */
} PlayResult;
void player_message(const char *msg, const char *arg); /* script-message to mpv's OSD script */
void player_cmd(const char *const *args);   /* mpv command during playback (e.g. {"seek","30","absolute",NULL}) */
bool player_state(double *pos, double *dur, bool *paused); /* false = nothing is playing */
PlayResult player_run(const PlayRequest *rq);
/* The app's own items at the top of the player menu (e.g. "Info and comments", "Add to favorites"), for the next
   player_run only. label: asked each time the menu opens (it may change with the channel); act: true = playback goes
   on (msg = a short message, may stay empty), false = playback stops and player_action() says which (at most 4 items).
   Functions, not PlayRequest fields: an app built against an older tv.h passes a smaller struct. */
typedef const char *(*PlayActionLabel)(void *ud, int idx);
typedef bool (*PlayAction)(void *ud, int idx, char *msg, size_t n);
NOTA_NEW void player_set_actions(int n, PlayActionLabel label, PlayAction act, void *ud);
NOTA_NEW int player_action(void); /* after player_run: the item that stopped playback, index + 1 (0 = none) */
/* The app's sub_search also works without an OpenSubtitles key (its server searches, e.g. Plex/Jellyfin), for the
   next player_run only: the menu then searches instead of saying a key is needed. */
NOTA_NEW void player_set_sub_keyless(bool on);
/* "Continue" on the home screen: how to play this title again from pos (seconds), for the next player_run only. With it,
   Home during a film keeps the film as the home screen's background, frozen where you left it, until something else is
   opened (again.c). again runs on the main thread long after player_run has returned: the app keeps what it needs itself
   (a copy of the item). offset is added to the player's position (a transcoded stream that starts in the middle). */
typedef void (*PlayAgain)(double pos);
NOTA_NEW void player_set_again(const char *app_id, PlayAgain again, double offset);
/* Video in the UI (libmpv): drawn by the app like an image, e.g. a camera's popup window - the menus stay on screen
   (no handing the display to mpv). opts: NULL-terminated mpv options "name=value" (e.g. "rtsp-transport=tcp").
   vview_state: 0 starting, 1 pictures, -1 ended or failed (then vview_close it). vview_draw fits the video into the
   box (round corners r) and returns false until there is a picture - draw a still or a spinner meanwhile. No sound. */
typedef struct VView VView;
NOTA_NEW VView *vview_open(const char *url, const char *const *opts);
NOTA_NEW int vview_state(VView *v);
NOTA_NEW bool vview_draw(VView *v, float x, float y, float w, float h, float r, float alpha);
NOTA_NEW void vview_close(VView *v);
void vview_gfx_lost(void); /* the system: the display goes away */
void drm_reset_hdr(void);
bool display_hdr_ok(void);                 /* false if the connected display's EDID has no HDR support */
bool display_known(void);                  /* a display is connected and its EDID could be read */
bool hdr_cfg(const char *key, int def);    /* HDR setting that only counts if the display supports HDR */
typedef enum { DA_AC3, DA_EAC3, DA_DTS, DA_DTSHD, DA_TRUEHD, DA_HD } DisplayAudio; /* HD = TrueHD or DTS-HD */
bool display_audio_ok(DisplayAudio a);     /* false if the display's EDID lists no such audio format */
bool audio_cfg(const char *key, int def, DisplayAudio a); /* passthrough setting that only counts if the display accepts it */
void drm_set_ui_hdr(bool on); /* the TV in HDR10 for the UI (on) or back to SDR (off) */
bool display_mode_for(int w, int h, double hz, char *out, size_t n); /* "WxH@R" of an existing display mode that fits hz (same rate, exact multiple or almost the same); false = none */
struct _drmModeConnector;
struct _drmModeModeInfo;
bool display_pick_mode(int fd, const struct _drmModeConnector *c, struct _drmModeModeInfo *out, bool *no_4k60); /* the mode the menus run in: 4K60 on a 4K TV, never 24/30 Hz unless the display has nothing else */
double display_mode_hz(const struct _drmModeModeInfo *m);
uint32_t display_y420_id(void); /* checksum of the EDID of the TV last checked for 4:2:0 */
bool display_is_y420(const struct _drmModeModeInfo *m); /* the 4K60 4:2:0 mode (1920x2160 packed, see drm_util.c) */
bool display_hdmi20(void); /* modes above 340 MHz allowed (hdmi20 in notatv.conf, default 1; not on a TV in hdmi20_bad) */
uint32_t display_edid_id(void); /* EDID checksum of the TV display_pick_mode last looked at (0: none) */
void display_hdmi20_off(uint32_t id); /* no HDMI 2.0 for that TV until restart */
bool display_needs_hdmi20(const struct _drmModeModeInfo *m); /* above 340 MHz: the TV must switch on scrambling (SCDC) */
/* OpenSubtitles */
int subs_search(int tmdb, const char *query, int season, int episode, char ***labels);
char *subs_fetch(int idx);
void player_osd(const char *text, int ms);
/* background audio (NotaTV 1.0.7+): an app that plays audio while the UI runs (Radio) registers its stop function; the
   system calls it (once) before video or game streaming needs the audio device. The function must have released the
   device when it returns. NULL = nothing plays */
NOTA_NEW void audio_bg_set(void (*stop)(void));
void audio_bg_take(void); /* the system: stop background audio now (player_run, moon_run) */

/* ---------- App / screens ---------- */
typedef struct Screen Screen;
struct Screen {
    const char *name;
    void (*enter)(Screen *s);
    void (*leave)(Screen *s);
    void (*resume)(Screen *s); /* when the screen comes back on top */
    void (*update)(Screen *s, float dt);
    void (*draw)(Screen *s);
    bool (*input)(Screen *s, const InputEvent *ev);
    void (*destroy)(Screen *s);
    void *st;
    float anim;   /* 0..1 fade-in */
    bool overlay; /* drawn on top of the screen underneath */
};

void app_push(Screen *s);
void app_pop(void);
void app_home(void);
Screen *app_top(void);
void app_close(Screen *s) NOTA_NEW;      /* close s even when it is not on top (e.g. from its own update()) */
void app_replace(Screen *s, Screen *with) NOTA_NEW; /* with takes s's place in the stack (freed if s is gone) */
/* a small layer an app draws on top of every screen (Music: the "Now playing" box). One per app id; NULL removes it.
   Not drawn while the app is uninstalled, during video, or with the screensaver on */
void app_set_overlay(const char *app_id, void (*draw)(void)) NOTA_NEW;
/* an overlay in the top bar: w wide, wants to end at right; returns its x, left of the overlays drawn before it
   in this frame (so they never overlap). w may grow while it fades in, so the others slide aside */
float app_overlay_place(float right, float w) NOTA_NEW;
void app_toast(const char *fmt, ...);
void app_toast_secret(const char *fmt, ...); /* shown on screen, but not written to the log (codes) */
void app_request_redraw(void);
double app_time(void);
bool app_video_suspend(void);
/* moon.c: game streaming via tvmoon (gives up the display meanwhile) */
int moon_run(char *const *argv, void (*on_line)(const char *line, void *ud), void *ud);
void moon_inbox(const char *args);
/* run a program that takes over the display (RetroArch for the app "retro"); Home on the remote, or Back held 2 s,
   stops it (SIGTERM, so it can save). NotaTV after 1.0.30: check it is not NULL */
NOTA_NEW int app_run_fullscreen(const char *path, char *const *argv, const char *log);
void app_video_resume(void);
void app_quit(void);
const char *app_ip(void);
/* the phone page's address for a QR code, with the key that lets the phone send logins (encrypted). part = where on
   the page ("youtube" = Add a YouTube account) or NULL. false: no address (the page is off, no network) */
NOTA_NEW bool phone_page_url(char *out, size_t n, const char *part);
/* something new to play (an app or a service): waiting is asked on the main thread during playback only,
   must be cheap and consume nothing; true = leave the playback so it can start. Check it is not NULL (older
   NotaTV has no symbol). Same app_id replaces; waiting = NULL removes. */
NOTA_NEW void cast_set_waiting(const char *app_id, bool (*waiting)(void));
float app_boot_time(void);
int app_cfg_gen(void); /* counted up when the configuration is changed from outside (phone) */
void app_cfg_changed(void); /* count it up (e.g. an app saved something that came from the phone) */

/* ---------- Apps ----------
 * Everything on the home screen is an app. An app describes itself with a NotaApp; the system (apps.c) keeps a
 * register of them, and the home screen, Settings → Apps, the App Store and sign-out all work from that register.
 * Settings and the App Store are compiled into tvshell; every other app is a package, a folder in /usr/lib/notatv/apps/<id>/ (manifest.json +
 * app.so + lang/<code>.po) that are loaded at start. app.so exports `const NotaApp nota_app` and may use everything
 * in this header (tvshell exports its symbols). Bump NOTA_API whenever anything an app uses here changes. */
#define NOTA_API 2
#ifndef APP_VERSION
#define APP_VERSION "0" /* an app's version, from its manifest.json (src/apps/Makefile) */
#endif

/* one line in Settings (also used by apps for their own settings) */
typedef enum { IT_INFO, IT_TOGGLE, IT_CYCLE, IT_ACTION, IT_TEXT, IT_SUB } ItemType; /* IT_SUB: opens sub-section number .sub */
typedef struct {
    const char *label;
    ItemType type;
    const char *key, *def;
    const char *const *opts, *const *labels;
    void (*action)(void);
    const char *info_cmd; /* helper command that gives the value (IT_INFO) */
    void (*changed)(void);
    const char *help;
    const char *(*value)(void); /* value computed when drawing (IT_INFO/IT_ACTION) */
    int sub;                    /* IT_SUB: index in the section's subs */
    const char *(*locked)(void); /* not NULL = the item cannot be changed, and the text is shown instead of the control;
                                    "" (ITEM_HIDDEN) = the item is not shown at all (e.g. "Sign out" when nobody is signed in) */
} Item;
#define ITEM_HIDDEN "" /* returned by Item.locked: hide the item (older NotaTV shows it empty and locked) */
extern const char *const set_onoff[]; /* {"0","1",NULL} for IT_TOGGLE */
const char *set_hdr_locked(void);     /* "Not supported by the display" when the display has no HDR */
/* the app's own settings (NotaApp.settings) opened from inside the app - e.g. "Settings" in its side menu - so they
   are where they are used; Back returns to the app. false = nothing to show (NotaTV 1.0.16+: check it is not NULL) */
NOTA_NEW bool app_settings_open(const char *id);
/* "Sign out of <app>?" - confirmed, forget() runs and a toast says so */
void app_ask_signout(const char *app, void (*forget)(void));

/* Optional snapshots for the home tiles. Called on the UI thread, no I/O.
   Copy into the supplied storage. Keep NotaApp and HomeItem binary compatible. */
typedef struct {
    char value[48], next[3][48], image[512];
    char headline[192], detail[256];
} HomePreview;
typedef void (*HomePreviewFn)(HomePreview *out);
NOTA_NEW void app_set_preview(const char *id, HomePreviewFn fn);

/* What the home screen tells at the bottom right when the app is in focus, and the app's number at the top. The home
   screen draws the texts, so every app looks the same. Filled on the UI thread with stored data only, no I/O.
   false = nothing to tell (not signed in, no data yet): the app's name and description are shown. */
typedef struct {
    char icon[16];             /* "car", "bolt" or "cloud" (assets/home/icon-<name>.png), "" = none */
    char status[24];           /* at the top: "78 %". "" = not shown there */
    char label[96];            /* small, above the title: "Right now" (the app's name follows) */
    char title[160], aside[160]; /* large: "1.36 kr", and small next to it */
    float progress, mark;      /* a bar under the title, 0..1, and a mark on it; less than 0 = none (preset) */
    char left[96], right[96];  /* the line under the bar */
} HomePanel;
typedef bool (*HomePanelFn)(HomePanel *out);
/* the app's own small chart where the bar and the line are, drawn straight on the photograph. NULL = the bar.
   Use F_SANS and F_SANS_SEMI, HOME_TEXT and HOME_FOCUS there */
typedef void (*HomeChartFn)(float x, float y, float w, float h);
NOTA_NEW void app_set_panel(const char *id, HomePanelFn fill, HomeChartFn chart);
/* the title of a page, a film or a series: the home screen's serif (a system before 1.0.44 has no such font) */
#define F_TITLE (app_set_panel ? F_SERIF : F_BOLD)
#define HOME_TEXT RGB(253, 243, 234)
#define HOME_FOCUS RGB(255, 148, 102)
#define HOME_DARK RGB(18, 6, 15)

typedef struct HomeItem HomeItem;
enum {
    APP_SYSTEM = 1,      /* part of the system: always installed, not in the App Store (Settings, App Store) */
    APP_DEFAULT_OFF = 2, /* not installed from the start */
    APP_ROW_LOGOS = 4,   /* the home row shows logos on a light surface (channel logos) */
    APP_ROW_ASK = 8,     /* personal pictures: the home row is off until it is turned on in the app's settings */
    APP_ROW_OPENS = 16,  /* OK on an item of the home row opens a page: the button says "Show", not "Play" */
};
typedef struct NotaApp {
    int api;                   /* NOTA_API when the app was built */
    const char *id;            /* short, unique: "twitch" (folder name, cfg app_<id>, data folder) */
    const char *name, *desc;   /* English source text (translated with T) */
    const char *version;       /* app version: APP_VERSION (from manifest.json, set by src/apps/Makefile) */
    int order;                 /* place on the home screen (lowest first) */
    unsigned flags;
    IconId icon;
    Color c1, c2, fg;          /* tile gradient and icon color */
    Screen *(*open)(void);
    void (*init)(void);        /* once per run of tvshell, when installed (also after install). Not again after an
                                  uninstall + install in the same run: forget() must leave the app ready to be used
                                  again (threads/mutexes made in init stay) */
    void (*tick)(void);        /* every frame while installed (background services) */
    void (*apply)(void);       /* installed/uninstalled or settings changed: start/stop background services */
    void (*forget)(void);      /* delete everything saved (sign out, uninstall); NULL = nothing saved */
    const Item *settings;      /* Settings → Apps → <name>, and from inside the app with app_settings_open; NULL = none */
    int n_settings;
    /* the row under the apps on the home screen (all optional) */
    const char *row_title;                         /* "Continue watching" */
    const char *shelf_label;                       /* above the title in the big top: "CONTINUE IN PLEX" */
    int (*row)(HomeItem **items);                  /* the items (the app keeps them; copied by the home screen) */
    void (*row_refresh)(void);                     /* ask for fresh items (async) */
    void (*row_open)(const HomeItem *it, int idx); /* OK on an item */
    bool (*draw_shelf)(float x, float y);          /* own big top instead of icon + description; false = default */
    /* a message from the phone page or a script (/tmp/notatv-inbox/<name>); true = taken */
    bool (*inbox)(const char *name, const char *val);
    const void *iface;         /* functions other parts use, see "Interfaces" below (NULL = none) */
} NotaApp;

/* Interfaces: what an app offers the system or other apps through NotaApp.iface. They are reached with
   app_iface("<id>"), which gives NULL when the app is not installed - so callers simply skip the feature. */
typedef struct { /* "music": Bluetooth playback info from bt.c for "Now playing" */
    void (*bt_state)(bool active, bool playing, const char *sender, bool new_session);
    void (*bt_track)(const char *title, const char *artist, const char *album, double dur);
    void (*bt_pos)(double pos);
} MusicIface;
typedef struct { /* "seerr": IMDb/Rotten Tomatoes ratings (Plex uses them when its server has none) */
    void (*ratings)(bool tv, int tmdb, void (*cb)(void *ud, int rt_critic, int rt_audience, int imdb10), void *ud);
} SeerrIface;
typedef struct { /* "immich": photos for the screensaver */
    bool (*signed_in)(void);
    /* up to n random photos (preview size, ready for img_get), in the background; cb runs on the main thread and
       owns nothing: copy what it needs. n_urls 0 = none (no server, no network) */
    void (*random_photos)(int n, void (*cb)(void *ud, const char *const *urls, int n_urls), void *ud);
} ImmichIface;
/* "plex" and "jellyfin": the whole library as a flat list, for Channels (own TV channels). library() blocks (call it
   from a job) and returns every movie and episode on the enabled servers with a direct play address (login included:
   keep it in memory only). The caller frees *out */
typedef struct {
    char title[160], series[128], genre[64];
    int year, season, episode;
    double dur;            /* seconds */
    bool movie;
    char url[700];
} LibItem;
typedef struct {
    bool (*signed_in)(void);
    int (*library)(LibItem **out);
} LibraryIface;
typedef struct { /* "homeassistant": the connection, for Cameras (camera entities, the doorbell) */
    bool (*signed_in)(void);
    /* a REST call to Home Assistant (path like "/api/states"), in the calling thread (use it from a job):
       the body as text (free it) and the HTTP status, NULL on failure */
    char *(*call)(const char *method, const char *path, const char *body, long *status);
    const char *(*base)(void); /* "http://homeassistant.local:8123" - images with ?token= need no login header */
} HomeAssistantIface;
const void *app_iface(const char *id);

int app_count(void);
const NotaApp *app_at(int i);            /* sorted by order */
const NotaApp *app_find(const char *id);
bool app_installed(const NotaApp *a);
bool app_on(const char *id);             /* installed (false for unknown ids) */
bool app_packaged(const NotaApp *a);     /* loaded from a package (not compiled into tvshell) */
const char *app_pkg_dir(const NotaApp *a); /* the package folder ("" for built-in apps) */
const char *app_version(const NotaApp *a);      /* the version that runs (from manifest.json) */
const char *app_next_version(const NotaApp *a); /* a newer version downloaded, used after a restart ("" = none) */
void app_set_next_version(const NotaApp *a, const char *ver);
const char *app_data(const NotaApp *a);  /* the app's own data folder, created when asked for */
void app_install(const NotaApp *a);
void app_uninstall(const NotaApp *a);    /* forget() + the data folder is wiped; background services stop */
void apps_init(void);
const char *apps_pkg_root(void);          /* <data>/apps-pkg: the packages downloaded from the App Store */
const NotaApp *apps_load_pkg(const char *id); /* load <apps-pkg>/<id> right after it was downloaded */
/* the app crashed tvshell at start and is skipped (apps.c crash guard); version NULL = any, else true only when
   the catalog has the same version that crashed */
bool apps_crash_skipped(const char *id, const char *version);

/* App Store catalog (appcat.c): the apps that can be downloaded from GitHub, and installing them */
typedef struct {
    char id[40], version[24], file[128], sha[72], name[96], desc[300];
    IconId icon;
    Color c1, c2, fg;
    int order;
    bool def;  /* was on by default in NotaTV 1.0 (used when moving such boxes to App Store apps) */
    long size;  /* download size, bytes */
    long isize; /* size on the box once installed, bytes (older catalogs: 0) */
    /* what is new in this version (manifest "changes", translated): one short line and a few points */
    char news[200], points[4][160];
    int n_points;
    bool nonfree; /* needs closed software (e.g. a DRM module): only listed when cfg store_nonfree=1 */
    char icon_file[96], icon_sha[72]; /* the app's own tile picture in the release ("" = none) */
    bool experimental; /* not fully tested yet: listed under "Experimental apps" in the App Store */
} CatApp;
typedef enum { CAT_NONE, CAT_LOADING, CAT_OK, CAT_ERROR } CatState;
CatState appcat_state(void);
const char *appcat_error(void);
void appcat_refresh(void);                 /* fetch the catalog (in the background) */
int appcat_count(void);
const CatApp *appcat_at(int i);
const CatApp *appcat_find(const char *id);
bool appcat_has_update(const char *id);    /* installed, and the catalog has a newer version (not downloaded yet) */
int appcat_updates(void);                  /* how many installed apps have an update */
void appcat_update_all(void);              /* queue every update */
void appcat_install(const char *id);       /* download + load + install (queued, one at a time) */
int appcat_pending(const char *id);        /* 0 = not queued, 1 = waiting, 2 = being installed */
bool appcat_busy(int *done, int *total, const char **current); /* installs left; progress of this round */
bool appcat_restart_needed(void);          /* an app was updated while loaded: the new version needs a restart */
void appcat_tick(void);
bool appcat_icon_path(const CatApp *c, char *out, size_t n); /* where its downloaded picture is (false = none in the catalog) */
void app_art_changed(void); /* gfx.c: an app's picture may have appeared (installed, downloaded): look again */
IconId icon_by_name(const char *name);
int version_cmp(const char *a, const char *b);
void apps_tick(void);
int apps_gen(void);                      /* changes when apps are loaded, installed or uninstalled */
bool apps_inbox(const char *name, const char *val); /* gives an inbox message to the app that takes it */
Screen *appstore_screen(void);
/* what is new in a system update (the summary at the top of its release text, update_notice.c) */
#define UPDATE_NEWS_MAX 5
typedef struct { char summary[300], points[UPDATE_NEWS_MAX][200]; int n; } UpdateNews;
bool update_news(const char *ver, UpdateNews *n); /* false = the release says nothing short (or is not known) */

/* shared UI helpers */
float anim_to(float cur, float target, float dt, float speed);
/* a spring (position + speed): moves to target with a small overshoot, like a physical object.
   SPRING_SNAPPY is for focus (lift/scale), SPRING_SOFT for things that slide (highlights, panels) */
typedef struct { float x, v; } Spring;
#define SPRING_SNAPPY 420.0f, 30.0f
#define SPRING_SOFT 260.0f, 30.0f
NOTA_NEW float spring_to(Spring *s, float target, float dt, float stiffness, float damping);
/* Focus on cards (posters, tiles, buttons): the same lift everywhere.
     float f = ui_focus(item, focused);              0..1, animated (spring)
     float sc = 1 + 0.07f * f;                       lift: draw the card this much bigger, centered
     ui_focus_under(x, y, w, h, r, f);  draw the card;  ui_focus_over(x, y, w, h, r, f);
   On an older NotaTV the wrappers fall back to the white focus ring. */
NOTA_NEW float focus_amt(const void *key, bool on);
NOTA_NEW float slide_to(const void *key, float target); /* a position gliding to target (first call: jumps) */
NOTA_NEW void draw_panel(float x, float y, float w, float h, float r, float alpha); /* dialog: dark glass */
NOTA_NEW void focus_under(float x, float y, float w, float h, float r, float f);
NOTA_NEW void focus_over(float x, float y, float w, float h, float r, float f);
NOTA_NEW void draw_selection(float x, float y, float w, float h, float alpha);
NOTA_NEW void draw_brand(float x, float y, float scale, float alpha);
NOTA_NEW Image *home_art(const char *name);
/* the app's photograph for home_art: "bg-<id>" (kind "bg") or "thumb-<id>"; "coast" for an app without one */
const char *home_photo(const NotaApp *a, const char *kind, char *buf, size_t n);
bool home_photo_id(const char *id, const char *kind, char *buf, size_t n); /* false = no photograph for this id */
void draw_background(void);
void draw_topbar(const char *title);
void draw_hint(float x, float y, const char *keys, const char *label);
/* the color keys' actions as buttons at the bottom (↓ from the bottom row gives focus; the screen's input must
   return false for A_DOWN when there is nothing more below). Green=A_INFO, Yellow=A_YELLOW, Blue=A_SEARCH, Red=A_MENU */
float draw_keybar(float x, float y, const char *ok, const char *green, const char *yellow, const char *blue, const char *red);
bool keybar_focused(void); /* the key bar has focus (the screen can dim its own focus) */
void draw_spinner(float cx, float cy, float r, Color c);
void draw_empty(const char *title, const char *msg); /* title and message centered (left-aligned message before 1.0.25) */
/* the same with an icon above and buttons below (sel = the focused one, -1 = none) - one look for empty screens and
   errors in every app (U2). Move between the buttons with buttons_nav. NotaTV 1.0.25+: check it is not NULL */
NOTA_NEW void draw_empty_ex(IconId icon, Color icon_c, const char *title, const char *msg, const char *const *btns, int nb, int sel);
/* one frame while the main thread waits for something (e.g. ffprobe): draws the screen + spinner; true = Back pressed */
bool app_wait_frame(const char *msg);
/* button row on login/setup screens (centered on cx); sel = the button in focus, -1 = none */
void draw_buttons(float cx, float y, const char *const *labels, int n, int sel);
/* left/right between the buttons; false when left is pressed on the first button (then the side menu can open) */
bool buttons_nav(int *sel, int n, const InputEvent *ev);
/* a row of small buttons ("chips") on a screen, left-aligned from x: the screen's own actions and choices, e.g.
   "East (DK2)" · "Grid company: N1" in Electricity price. sel = the chip in focus, -1 = none. Returns the x after
   the last one. Use buttons_nav for left/right. Everything a screen can do must be reachable like this (or in a
   list/sheet) with the arrows, OK and Back - the color keys and Menu are only shortcuts (docs/navigation-redesign.md) */
NOTA_NEW float draw_chips(float x, float y, const char *const *labels, int n, int sel);
char *fmt_duration(double secs, char *buf, size_t n);
char *str_dup(const char *s);
char *file_read_all(const char *path, long max); /* whole file, 0-terminated; NULL if missing or > max */
char *str_printf(const char *fmt, ...);
void str_trim(char *s);
/* which Raspberry Pi this is: 4 (BCM2711: Pi 4, Pi 400, CM4), 5 (BCM2712: Pi 5, Pi 500, CM5), 0 = other/unknown.
   One image runs on both; use this where they differ (video decoders, overclock limits) */
NOTA_NEW int board_pi(void);

/* Dialogs / keyboard */
typedef void (*KbDone)(void *ud, const char *text); /* text NULL = cancelled */
void keyboard_open(const char *title, const char *initial, bool password, KbDone cb, void *ud);
void keyboard_inject(const char *text);
/* the phone page (STATUS 135): mode 0 = as before (text + toast), 1 = live while typing on the phone (no toast,
   nothing if no keyboard is open), 2 = the text and Done */
void keyboard_inject_ex(const char *text, int mode);
/* the open on-screen keyboard, if it is the top screen: its id (a new one for each keyboard, 0 = none), title, password */
int keyboard_info(char *title, size_t n, bool *password);
typedef void (*ConfirmDone)(void *ud, bool yes);
void confirm_open(const char *title, const char *msg, const char *yes, const char *no,
                  ConfirmDone cb, void *ud);
/* close the question again without an answer, if it is still on top (e.g. the phone gave up). tvshell's own files only */
void confirm_dismiss(ConfirmDone cb);
/* "what's new": a small heading, a title, one short summary and up to 8 points; no = "" gives one button */
void notes_open(const char *kicker, const char *title, const char *summary, const char *const *points, int n,
                const char *yes, const char *no, ConfirmDone cb, void *ud);
typedef void (*ChoiceDone)(void *ud, int idx); /* -1 = cancelled */
/* a list to choose from (a sheet over the screen). "Title\nExplanation" shows a short explanation under the title
   (NotaTV 1.0.16+; older ones show it on one line) */
void choice_open(const char *title, const char *const *items, int n, int sel, ChoiceDone cb, void *ud);

/* "Next episode" countdown overlay (auto-advance). play=true: the user pressed OK or the countdown ran out;
   play=false: the user pressed Back. */
typedef void (*NextUpDone)(void *ud, bool play);
void nextup_open(const char *poster, const char *title, const char *subtitle, int seconds, NextUpDone cb, void *ud);

/* Side menu: a narrow icon bar that slides out when you press left from the content */
#define SIDE_W 112      /* bredde lukket */
#define SIDE_OPEN_W 440 /* width when open */
typedef struct { char label[128]; IconId icon; bool gap_before; } SideItem;
typedef struct {
    char title[64], subtitle[128];
    IconId logo;
    Color accent;
    SideItem items[40];
    int n, sel, active;
    bool open;
    float t, scroll;
} SideMenu;
void side_init(SideMenu *m, const char *title, IconId logo, Color accent);
void side_clear(SideMenu *m);
int side_add(SideMenu *m, const char *label, IconId icon, bool gap_before);
void side_update(SideMenu *m, float dt);
void side_draw(SideMenu *m);
/* when the menu is open: returns true if the event was used; *activated = chosen item (otherwise -1) */
bool side_input(SideMenu *m, const InputEvent *ev, int *activated);
void side_open(SideMenu *m);

/* IMDb / Rotten Tomatoes badges; -1 = unknown. Returns x after the last badge */
float draw_ratings(float x, float y, int rt_critic, int rt_audience, int imdb10);

/* QR code for the screen (e.g. a phone link) */
void draw_qr(const char *text, float x, float y, float size);

/* Screens of the system (the apps' own screens are in their packages, src/apps) */
Screen *home_screen(void);
/* stats.c: viewing statistics, only on this box (Debat 20) */
typedef struct { char name[160], app[40]; double secs; int count; } StatRow;
void stats_init(void);
void stats_app_enter(const char *id);
void stats_app_leave(void);
void stats_pause(bool idle); /* the screensaver: the time until a key is pressed again does not count */
const char *stats_current_app(void);
void stats_played(const char *title, const char *subtitle, double secs);
void stats_forget(const char *id);
void stats_forget_all(void);
int stats_read(long since, StatRow **apps, int *n_apps, StatRow **groups, int *n_groups, double *total_play);
Screen *stats_screen(void); /* ui_stats.c */
/* notify.c: a small notification at the top right for 8 s (also over the screensaver); during video the player's
   message line. title may be NULL. NotaTV after 1.0.30: check it is not NULL */
NOTA_NEW void app_notify(const char *title, const char *text);
void notify_draw(void);
bool notify_active(void);
/* screensaver.c (main.c runs it) */
void screensaver_begin(void);
void screensaver_end(void);
bool screensaver_animated(void);
void screensaver_draw(float a, double t);
Screen *settings_screen(void);
void settings_wifi(void);         /* search for and choose Wi-Fi (from Settings) */
void settings_apply_name(void);   /* device name changed: restart AirPlay/CEC/BT/DLNA */
void update_install_open(const char *ver); /* update_notice.c: install the GitHub update with a progress bar, then offer a restart */
void app_background_tick(bool playing); /* main.c: jobs, inbox, Bluetooth, installs (+ services when not playing) */
void power_warn_tick(void);       /* power_warn.c: notification once per start on under-voltage (STATUS 125) */
void report_open(void);           /* report.c: Settings -> System -> Send a problem report (STATUS 123) */
void report_scrub_test(const char *path); /* TVSHELL_REPORT_SCRUB: prints a file scrubbed like a report's log */
void phone_state_tick(void);      /* phone_state.c: what the phone page may know (only while a phone asks) */
void phone_state_play(const char *title, const char *sub, double pos, double dur, bool paused, bool live);
void phone_state_play_end(void);
void phone_state_media(const char *poster, const char *tracks); /* the poster's URL, the tracks as JSON (NULL = none) */
bool player_phone(const char *cmd, const char *arg); /* player.c: seek/sub/audio from the phone; false = nothing plays */
const NotaApp *home_app_at(int i);                   /* ui_home.c: the apps in the home screen's order, NULL = no more */
void usage_ping_tick(void);       /* usage_ping.c: anonymous daily version ping (cfg usage_ping) */
void update_tick(void);           /* update_notice.c: looks for updates on GitHub and reminds every other day */
Screen *setup_screen(void);       /* setup guide (first boot) */
const char *phone_pin(void);      /* code for the phone page (created if missing) */
void phone_pin_new(void);
void phone_pin_change(void (*done)(void)); /* new random one / choose your own */
Screen *netwatch_screen(void); /* Settings → Network: who the box talks to */
/* Bluetooth (bt.c): agent for pairing (the code is shown on the TV), playback info and control via D-Bus/BlueZ */
void bt_init(void);
void bt_tick(void);
void bt_apply(void);              /* bt_enabled / device name changed */
void bt_wake(double secs);        /* turn the radio on for at least secs seconds (only when in use, cfg bt_ondemand) */
void bt_media(const char *cmd);   /* "Play", "Pause", "Next", "Previous" to the phone */
Screen *bt_pair_screen(void);
Screen *bt_pad_screen(void); /* pair a controller, keyboard or mouse: the box searches for it */
/* DLNA/UPnP receiver (dlna.c): apps can send video/music/pictures to the TV */
void dlna_tick(void);
void dlna_apply(void);
/* Time zone (tz.c): country/region is chosen manually; tz_dst = follow summer/winter time */
void tz_init(void);
void tz_apply(void);
const char *tz_label(void);
const char *tz_country_name(const char *code);
bool kb_layout_da(void); /* Danish keyboard layout: Danish UI or country DK/GL/FO */
bool tz_zone_has_dst(const char *zone);
void tz_pick(void (*done)(void *ud, bool ok), void *ud); /* country -> region; saves and applies */

/* Find servers on the local network (netdisc.c): Plex (GDM 32414 + port 32400), Jellyfin (UDP 7359 + port 8096).
   Runs in the background; cb is called on the main thread. */
typedef enum { DISC_PLEX, DISC_JELLYFIN } DiscKind;
typedef struct { char name[128], url[160], id[96]; } DiscServer;
typedef void (*DiscDone)(void *ud, const DiscServer *s, int n);
void netdisc_start(DiscKind kind, DiscDone cb, void *ud);

/* screen mirroring (mirror.c): AirPlay via UxPlay + Android (own app, MPEG-TS on port 7400) */
void mirror_tick(void);
void mirror_apply(void);
const char *airplay_pin(void); /* the code a phone enters the first time it mirrors (made once per box) */
typedef struct { char path[128], name[128]; bool connected, input; } BtDevice; /* input: controller/keyboard (Icon input-*) */
int bt_devices(BtDevice *out, int max); /* paired devices (blocking, short timeout) */
void bt_connect(const char *path);      /* the box calls the phone: the music moves to the TV */
void bt_disconnect(void);               /* disconnect the phone that is playing */
void bt_forget_all(void);
void bt_forget(const char *path);       /* forget one paired device */
void power_menu_open(void);
NOTA_NEW void quick_open(void); /* the quick panel from the right (sleep timer, settings shortcuts, power) */
void quick_tick(bool playing); /* the sleep timer */
void sleep_timer_set(int minutes); /* 0 = off */
int sleep_timer_left(void);    /* minutes, rounded up; 0 = off */
bool sleep_timer_due(void);    /* for games and full-screen apps, which have their own loop: time to stop */
void soft_sleep_wake(void); /* a key press while the box is softly asleep (quick.c): clears /run/notatv/sleeping */
void idle_sleep_tick(bool playing); /* automatic sleep after cfg auto_sleep hours without a key press (quick.c) */

/* Shared data for the home screen */
struct HomeItem { char *title, *subtitle, *image, *key; double progress; char *logo; /* title logo (PNG) */ };
/* a home row that owns its texts, for NotaApp.row */
typedef struct { HomeItem it[16]; int n; } HomeRow;
static inline void home_row_clear(HomeRow *r) {
    for (int i = 0; i < r->n; i++) { HomeItem *h = &r->it[i]; free(h->title); free(h->subtitle); free(h->image); free(h->key); free(h->logo); }
    memset(r, 0, sizeof *r);
}
static inline HomeItem *home_row_add(HomeRow *r, const char *title, const char *subtitle, const char *image, const char *key, double progress) {
    if (r->n >= (int)(sizeof r->it / sizeof r->it[0])) return NULL;
    HomeItem *h = &r->it[r->n++];
    *h = (HomeItem){str_dup(title), str_dup(subtitle), str_dup(image), str_dup(key), progress, NULL};
    return h;
}
/* the app's row on the home screen: cfg home_row_<id> (ui_home.c). An older NotaTV does not know APP_ROW_ASK and shows
   every row: an app with that flag leaves its row empty when this is NULL */
NOTA_NEW bool home_row_on(const NotaApp *a);
void wipe_file(const char *path);        /* overwrite (small files) and delete */
void wipe_dir(const char *dir);          /* everything in a folder */
void wipe_session_traces(void);          /* /tmp leftovers: mpv log, image cache */
void media_share_tmp(void);              /* mpv as the user media (media_user=1): /tmp files it reads get group media */
/* again.c: the film you left with Home */
typedef struct { char app[40]; PlayAgain fn; double pos, dur; char *title, *subtitle, *still; } Again; /* still: its last frame, NULL = none */
const Again *again_get(void);            /* NULL = none */
void again_set(const char *app, PlayAgain fn, double pos, double dur, const char *title, const char *subtitle, const char *still);
void again_forget(const char *app);      /* NULL = whatever it is */
void again_play(void);
void again_still_path(char *out, size_t n); /* a new name for a still */
/* its frame by other means: a second mpv decodes the nearest key frame in software (see player.c) */
bool again_still_convert(const char *src, const char *dst, bool hdr);
/* main.c: the home screen over a running film */
bool app_over_begin(bool hdr);           /* a renderer without the display, when the player has it */
bool app_over_picture(uint8_t **bgra);   /* the home screen, see-through (UI_W x UI_H, premultiplied, malloc'ed) */
void app_over_end(bool stay);            /* stay: back into the film */
void home_over(bool on);                 /* ui_home.c: draw without the background */
bool home_pictures_there(void);          /* the small pictures are loaded and drawn */
bool home_backdrop_there(void);
void home_show_again(void);              /* focus on the film you left */
void home_hidden_forget(const char *app); /* what was removed from the home row (NULL = all apps) */
void subs_forget(void);

/* the focus wrappers (see focus_amt above) - inline, so an app works on a NotaTV without them */
static inline float ui_focus(const void *key, bool on) { return focus_amt ? focus_amt(key, on) : (on ? 1.0f : 0.0f); }
static inline void ui_focus_under(float x, float y, float w, float h, float r, float f) {
    if (focus_under) focus_under(x, y, w, h, r, f);
    else if (f > 0.5f) draw_shadow(x, y, w, h, r, 26, 1);
}
static inline void ui_focus_over(float x, float y, float w, float h, float r, float f) {
    if (focus_over) focus_over(x, y, w, h, r, f);
    else if (f > 0.5f) stroke_rrect(x - 4, y - 4, w + 8, h + 8, r + 4, 4, C_FOCUS);
}

/* ---------- The picture behind a page ----------
   A film's artwork (or an app's photograph) with its shading over the whole screen. The Pi 4's GPU is limited by how many
   pixels are painted, so each picture is painted with its shading ONCE, into a layer. A page then costs one full-screen
   picture per frame, and two while one picture fades into the next. Use it for every page with a picture behind it.
   Inline, so an app that uses it also runs on an older NotaTV. Zero it before use, backdrop_free when the page closes.
     key    what the picture is; a new key fades over to the new picture as soon as it is loaded
     paint  paints the whole screen, opaque. im is NULL when there is no picture, or it could not be fetched
     empty  shown until there is a first picture; alpha 0 = the page background
   Returns true when the picture on screen belongs to key. */
typedef void (*BackdropPaint)(Image *im, void *ud);
typedef struct {
    Layer *shown, *under;  /* the picture, and what it fades in over */
    bool has_under;
    char key[600], want[600];
    double want_t, t0;     /* when want came, when the fade began */
    float hold;            /* set by the page: seconds a key must stay before the picture follows (quick browsing) */
    bool cut;              /* set by the page: the next picture is there at once, no fade */
} Backdrop;
#define BACKDROP_FADE 0.5
static inline float backdrop_fade(const Backdrop *b) { /* 0..1, fast first */
    float left = 1 - (float)((app_time() - b->t0) / BACKDROP_FADE);
    return left <= 0 ? 1 : left >= 1 ? 0 : 1 - left * left * left;
}
static inline void backdrop_empty(Color empty) {
    if (empty.a) fill_rect(0, 0, UI_W, UI_H, empty);
    else draw_background();
}
static inline bool backdrop_draw(Backdrop *b, const char *key, Image *im, BackdropPaint paint, void *ud, Color empty) {
    ImgState st = img_state(im);
    char k[600];
    snprintf(k, sizeof k, "%d%s", st != IMG_FAILED, key);
    if (strcmp(k, b->want)) { memcpy(b->want, k, sizeof k); b->want_t = app_time(); }
    bool there = layer_valid(b->shown), same = there && !strcmp(k, b->key);
    /* drawn outside the screen: true once the picture is on the GPU (a big one gets there over a few frames) */
    if (!same && (!there || app_time() - b->want_t >= b->hold) &&
        (st == IMG_FAILED || (st == IMG_READY && img_draw_cover(im, 0, UI_H, UI_W, UI_H, 0, 0)))) {
        float f = backdrop_fade(b);
        bool again = b->cut || !strcmp(k, b->key); /* the layers were lost (the display was given to the player): no fade */
        if (there && f < 1) { /* in the middle of a fade: what is on screen now is what the next one fades in over */
            if (!b->under) { b->under = layer_new(UI_W, UI_H); layer_set_opaque(b->under, true); }
            bool old = b->has_under && layer_valid(b->under);
            if (old ? layer_resume && layer_resume(b->under) : layer_begin(b->under)) {
                if (!old) backdrop_empty(empty);
                layer_draw(b->shown, 0, 0, f);
                layer_end(b->under);
                b->has_under = true;
            }
        } else {
            Layer *l = b->under;
            b->under = b->shown;
            b->shown = l;
            b->has_under = there;
        }
        if (!b->shown) { b->shown = layer_new(UI_W, UI_H); layer_set_opaque(b->shown, true); }
        if (layer_begin(b->shown)) {
            paint(st == IMG_READY ? im : NULL, ud);
            layer_end(b->shown);
            memcpy(b->key, k, sizeof k);
            b->t0 = app_time() - (again ? BACKDROP_FADE : 0);
            b->cut = false;
            there = same = true;
        } else there = false;
    }
    float f = there ? backdrop_fade(b) : 0;
    if (f < 1) {
        if (b->has_under && layer_valid(b->under)) layer_draw(b->under, 0, 0, 1);
        else backdrop_empty(empty);
    }
    if (f > 0) layer_draw(b->shown, 0, 0, f);
    return same;
}
/* forget the pictures (another account): the next one comes in over empty */
static inline void backdrop_reset(Backdrop *b) {
    layer_free(b->shown);
    layer_free(b->under);
    b->shown = b->under = NULL;
    b->has_under = false;
    b->key[0] = b->want[0] = 0;
}
#define backdrop_free backdrop_reset

/* The page of one film or series: the artwork dimmed, dark at the left and at the bottom where the texts are */
static inline void backdrop_page_paint(Image *im, void *ud) {
    (void)ud;
    if (!im) { draw_background(); return; }
    fill_rect(0, 0, UI_W, UI_H, C_BG);
    img_draw_cover(im, 0, 0, UI_W, UI_H, 0, .5f);
    fill_hgrad(0, 0, UI_W * .8f, UI_H, bg_fade(.98f), bg_fade(0));
    fill_vgrad(0, UI_H * .45f, UI_W, UI_H * .55f, bg_fade(0), bg_fade(.95f));
}
static inline void backdrop_page(Backdrop *b, const char *url) {
    backdrop_draw(b, url ? url : "", url && *url ? img_get(url) : NULL, backdrop_page_paint, NULL, RGBA(0, 0, 0, 0));
}
/* Above rows of films: the artwork of the one in focus in the top h pixels, gone where the rows begin */
static inline void backdrop_shelf_paint(Image *im, void *ud) {
    float h = *(const float *)ud;
    draw_background();
    if (!im) return;
    img_draw_cover(im, 0, 0, UI_W, h, 0, 1);
    fill_hgrad(0, 0, UI_W * .75f, h, bg_fade(.92f), bg_fade(0));
    fill_vgrad(0, h - 330, UI_W, 330, bg_fade(0), C_BG);
}
static inline void backdrop_shelf(Backdrop *b, const char *url, float h) {
    b->hold = .1f;
    backdrop_draw(b, url ? url : "", url && *url ? img_get(url) : NULL, backdrop_shelf_paint, &h, RGBA(0, 0, 0, 0));
}

#endif

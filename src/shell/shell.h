/* NotaTV shell - what tvshell's own files share and no app uses. What apps may use is in tv.h, which this includes:
 * a change there can need a new system release before the apps' own release, a change here cannot.
 * An app needs something from here? Move it to tv.h (it has been in tvshell since before, but not promised to stay). */
#pragma once
#include "tv.h"

void input_init(bool use_evdev);
bool input_evdev_active(void);
/* Reads evdev devices (non-blocking) and puts events in the queue */
void input_poll(void);

bool input_next(InputEvent *ev);
void input_handle_sdl(const SDL_Event *e);
int input_fds(int *fds, int max);

void input_touch(void); /* counts as a key press (activity) - e.g. after game streaming, where tvmoon had the input */

bool gfx_init(SDL_Renderer *r, int out_w, int out_h);
void gfx_lost(void); /* the renderer disappeared - all textures are invalid */
void gfx_set_hdr(bool on); /* draw the UI in HDR10 (PQ/BT.2020) when the TV is always in HDR */
bool gfx_get_hdr(void);

void gfx_stats(int *geom, int *tex_new, int *imgs);
void gfx_overdraw(double *solid, double *tex, double *grid); /* painted area / screen since the last call (P3) */
int gfx_batches(void); /* real GPU draw calls since the last call (P6): texture/clip/target changes */
void gfx_frame_begin(void); /* start of every drawn frame: uploads the glyphs made last frame */
uint64_t gfx_frame_sig(bool on); /* of the last frame (0 = not known): the same = it looks the same. on: make it for the next */
void gfx_changed(void);     /* a texture got new pixels while the frame was drawn (gfx_frame_sig cannot see that) */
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
void kms_present_frame(SDL_Renderer *ren);

void img_cache_trim(void);

void jobs_init(int nthreads);
void jobs_shutdown(void);

void jobs_pump(void);

void http_init(void);

void cfg_load(void);

void cfg_flush(void); /* fsync the settings now (shutdown); cfg_set leaves that to a thread */

void cfg_reap(void); /* main loop: zero replaced values a minute after (PV3) */

/* troubleshooting log (Settings → System, cfg debug_log): more details (every network request), and the logs of
   the user interface and playback are kept in <data>/logs, so they survive a restart. The phone page offers
   them for download with secrets masked (cgi-bin/logs). */
bool debug_log_on(void);
void debug_log_apply(void);      /* after cfg debug_log has changed (and at start) */
const char *mpv_log_path(void);  /* where mpv writes its log for the next playback */
const char *asset_dir(void); /* fonts, icons and language files (lang/) */
void lang_init(void);        /* language from the settings (language), before anything is drawn */

bool i18n_load_extra(const char *dir); /* an app package's translations: <dir>/lang/<language>.po */

char *log_url(const char *url);  /* URL without tokens/passwords for log files (malloc'ed) */
bool url_path_login(const char *path, const char *end, const char **from, const char **to); /* the login in an Xtream stream address (util.c) */

/* SIGTERM, wait up to ms, then SIGKILL and reap: a hung child (mpv, UxPlay) can never block the UI for good.
   status may be NULL. */
void proc_stop(int pid, int *status, int ms);

void vview_gfx_lost(void); /* the system: the display goes away */
void drm_reset_hdr(void);

bool display_known(void);                  /* a display is connected and its EDID could be read */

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

void audio_bg_take(void); /* the system: stop background audio now (player_run, moon_run) */

bool app_video_suspend(void);

void moon_inbox(const char *args);

void app_video_resume(void);
void app_quit(void);

int app_count(void);
const NotaApp *app_at(int i);            /* sorted by order */
const NotaApp *app_find(const char *id);
bool app_installed(const NotaApp *a);

bool app_packaged(const NotaApp *a);     /* loaded from a package (not compiled into tvshell) */

const char *app_version(const NotaApp *a);      /* the version that runs (from manifest.json) */
const char *app_next_version(const NotaApp *a); /* a newer version downloaded, used after a restart ("" = none) */
void app_set_next_version(const NotaApp *a, const char *ver);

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

/* the app's photograph for home_art: "bg-<id>" (kind "bg") or "thumb-<id>"; "coast" for an app without one */
const char *home_photo(const NotaApp *a, const char *kind, char *buf, size_t n);
bool home_photo_id(const char *id, const char *kind, char *buf, size_t n); /* false = no photograph for this id */

void keyboard_inject(const char *text);
/* the phone page: mode 0 = as before (text + toast), 1 = live while typing on the phone (no toast,
   nothing if no keyboard is open), 2 = the text and Done */
void keyboard_inject_ex(const char *text, int mode);
/* the open on-screen keyboard, if it is the top screen: its id (a new one for each keyboard, 0 = none), title, password */
int keyboard_info(char *title, size_t n, bool *password);

/* close the question again without an answer, if it is still on top (e.g. the phone gave up). tvshell's own files only */
void confirm_dismiss(ConfirmDone cb);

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
void power_warn_tick(void);       /* power_warn.c: notification once per start on under-voltage */
void report_open(void);           /* report.c: Settings -> System -> Send a problem report */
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

Screen *bt_pad_screen(void); /* pair a controller, keyboard or mouse: the box searches for it */
/* DLNA/UPnP receiver (dlna.c): apps can send video/music/pictures to the TV */
void dlna_tick(void);
void dlna_apply(void);
/* Time zone (tz.c): country/region is chosen manually; tz_dst = follow summer/winter time */
void tz_init(void);
void tz_apply(void);
const char *tz_label(void);

bool kb_layout_da(void); /* Danish keyboard layout: Danish UI or country DK/GL/FO */
bool tz_zone_has_dst(const char *zone);
void tz_pick(void (*done)(void *ud, bool ok), void *ud); /* country -> region; saves and applies */

/* screen mirroring (mirror.c): AirPlay via UxPlay + Android (own app, MPEG-TS on port 7400) */
void mirror_tick(void);
void mirror_apply(void);
const char *airplay_pin(void); /* the code a phone enters the first time it mirrors (made once per box) */

void bt_forget_all(void);
void bt_forget(const char *path);       /* forget one paired device */
void power_menu_open(void);
void quick_open(void); /* the quick panel from the right (sleep timer, settings shortcuts, power) */
void quick_tick(bool playing); /* the sleep timer */
void sleep_timer_set(int minutes); /* 0 = off */
int sleep_timer_left(void);    /* minutes, rounded up; 0 = off */
bool sleep_timer_due(void);    /* for games and full-screen apps, which have their own loop: time to stop */
void soft_sleep_wake(void); /* a key press while the box is softly asleep (quick.c): clears /run/notatv/sleeping */
void idle_sleep_tick(bool playing); /* automatic sleep after cfg auto_sleep hours without a key press (quick.c) */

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

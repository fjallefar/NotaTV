/* NotaTV shell - settings */
#define _GNU_SOURCE /* memrchr */
#include "tv.h"
#include "settings.h"
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define MAX_ITEMS 32 /* the most items in one section (System has 20) */
#include <time.h>
#include <unistd.h>


typedef struct Section { const char *name; IconId icon; const Item *items; int n; const struct Section *subs; } Section;

void home_begin_edit(void); /* ui_home.c */
void phone_qr_open(void); /* ui_setup.c */

/* ---------- handlinger ---------- */
static void helper_bg(const char *args) { run_cmd("%s/%s >/dev/null 2>&1 &", helper_path(), args); }

/* busy overlay while a job runs */
typedef struct { char title[128]; bool done; double t0; int id; } Busy;
static Screen *busy_screen;
static int busy_id; /* counted up per overlay: a helper that answers late never closes a newer one */
static void busy_draw(Screen *s) {
    Busy *b = s->st;
    fill_rect(0, 0, UI_W, UI_H, RGBA(0, 0, 0, (uint8_t)(190 * s->anim)));
    draw_panel(UI_W / 2 - 420, UI_H / 2 - 150, 840, 300, 32, 1);
    draw_spinner(UI_W / 2, UI_H / 2 - 40, 30, C_TEXT);
    text_draw(F_SEMI, 30, UI_W / 2, UI_H / 2 + 30, C_TEXT, AL_CENTER, b->title);
    FILE *f = fopen("/tmp/notatv-progress", "r");
    if (f) {
        char line[200] = "";
        if (fgets(line, sizeof line, f)) { str_trim(line); text_draw(F_REG, 22, UI_W / 2, UI_H / 2 + 80, C_TEXT2, AL_CENTER, tr_msg(line)); }
        fclose(f);
    }
    if (app_time() - b->t0 > 30) /* BUSY_BACK_AFTER */
        text_draw(F_REG, 22, UI_W / 2, UI_H / 2 + 112, C_TEXT3, AL_CENTER, T("This takes longer than expected - Back closes it"));
}
#define BUSY_BACK_AFTER 30 /* s: then Back closes the overlay, if a helper hangs */
static bool busy_input(Screen *s, const InputEvent *ev) {
    Busy *b = s->st;
    if (ev->a == A_BACK && app_time() - b->t0 > BUSY_BACK_AFTER) {
        if (busy_screen == s) busy_screen = NULL;
        app_close(s);
    }
    return true;
}
static void busy_destroy(Screen *s) {
    if (busy_screen == s) busy_screen = NULL;
    free(s->st);
    free(s);
}
/* the return value goes to run_async as ud, and from there to busy_close */
static void *busy_open(const char *title) {
    unlink("/tmp/notatv-progress");
    Screen *s = xcalloc(1, sizeof *s);
    Busy *b = xcalloc(1, sizeof *b);
    snprintf(b->title, sizeof b->title, "%s", title);
    b->t0 = app_time();
    b->id = ++busy_id;
    s->name = "busy";
    s->st = b;
    s->draw = busy_draw;
    s->input = busy_input;
    s->destroy = busy_destroy;
    s->overlay = true;
    busy_screen = s;
    app_push(s);
    return (void *)(intptr_t)b->id;
}
/* also when something was opened on top of it meanwhile. false = the user closed it before the answer came */
static bool busy_close(void *ud) {
    Screen *s = busy_screen;
    if (!s || ((Busy *)s->st)->id != (int)(intptr_t)ud) return false;
    busy_screen = NULL;
    app_close(s);
    return true;
}

/* run a helper in a background thread and call done with the output */
typedef struct { char *cmd, *out; void (*done)(char *out, void *ud); void *ud; } CmdJob;
static void cmd_work(void *arg) { CmdJob *j = arg; j->out = run_capture(j->cmd); }
static void cmd_done(void *arg) {
    CmdJob *j = arg;
    if (j->done) j->done(j->out, j->ud);
    free(j->out);
    free(j->cmd);
    free(j);
}
static void run_async(void (*done)(char *, void *), void *ud, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    char *args = NULL;
    if (vasprintf(&args, fmt, ap) < 0) { va_end(ap); return; }
    va_end(ap);
    CmdJob *j = xcalloc(1, sizeof *j);
    j->cmd = str_printf("%s/%s 2>&1", helper_path(), args);
    free(args);
    j->done = done;
    j->ud = ud;
    job_submit(cmd_work, cmd_done, j);
}

static char *sq(const char *s) { /* shell-citering */
    size_t n = strlen(s);
    char *o = malloc(n * 4 + 3), *w = o;
    *w++ = '\'';
    for (; *s; s++) {
        if (*s == '\'') { memcpy(w, "'\\''", 4); w += 4; } else *w++ = *s;
    }
    *w++ = '\'';
    *w = 0;
    return o;
}

/* linjer -> array */
static int split_lines(char *out, char ***lines) {
    int n = 0;
    *lines = NULL;
    char *sv_l;
    for (char *l = strtok_r(out, "\n", &sv_l); l; l = strtok_r(NULL, "\n", &sv_l)) {
        if (!*l) continue;
        *lines = realloc(*lines, sizeof(char *) * (n + 1));
        (*lines)[n++] = l;
    }
    return n;
}

/* --- Wi-Fi --- */
/* wpa_cli writes network names with bytes outside printable ASCII as \xNN (and " \ as \" \\): "S\xc3\xb8ren".
   That form is kept for "wifi connect" (it hands it to wpa_supplicant as P"..."), and decoded here for the screen. */
static int hex_val(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}
static void wpa_unescape(char *s) {
    char *w = s;
    for (const char *r = s; *r; r++) {
        if (*r != '\\' || !r[1]) { *w++ = *r; continue; }
        r++;
        int h1, h2;
        if (*r == 'x' && (h1 = hex_val(r[1])) >= 0 && (h2 = hex_val(r[2])) >= 0) { *w++ = (char)(h1 * 16 + h2); r += 2; }
        else if (*r == 'n' || *r == 'r' || *r == 't' || *r == 'e') *w++ = ' '; /* control characters: a space on screen */
        else *w++ = *r; /* \" \\ */
    }
    *w = 0;
}
static char wifi_ssid[128];
static void wifi_connected(char *out, void *ud) {
    busy_close(ud);
    str_trim(out);
    wpa_unescape(out); /* "Connected to S\xc3\xb8ren" */
    app_toast("%s", *out ? tr_msg(out) : T("Done"));
}
static void wifi_pw(void *ud, const char *pw) {
    (void)ud;
    if (!pw) return;
    /* the password in a file only root can read: on the command line every process could see it while it connects */
    static const char psk[] = "/tmp/notatv-wifi.psk";
    unlink(psk);
    int fd = open(psk, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    size_t len = strlen(pw);
    bool saved = fd >= 0 && write(fd, pw, len) == (ssize_t)len;
    if (fd >= 0) close(fd);
    if (!saved) { unlink(psk); app_toast("%s", T("Could not save")); return; }
    char *a = sq(wifi_ssid);
    void *busy = busy_open(T("Connecting to Wi-Fi…"));
    run_async(wifi_connected, busy, "wifi connect %s --psk-file %s", a, psk);
    free(a);
}
static char **scan_ssids;
static bool *scan_open;
static int n_scan;
static void wifi_pick(void *ud, int idx) {
    (void)ud;
    if (idx < 0 || idx >= n_scan) return;
    snprintf(wifi_ssid, sizeof wifi_ssid, "%s", scan_ssids[idx]);
    if (scan_open[idx]) wifi_pw(NULL, "");
    else {
        char t[200];
        char shown[128];
        snprintf(shown, sizeof shown, "%s", wifi_ssid);
        wpa_unescape(shown);
        snprintf(t, sizeof t, T("Password for %s"), shown);
        keyboard_open(t, "", true, wifi_pw, NULL);
    }
}
static void wifi_scanned(char *out, void *ud) {
    if (!busy_close(ud)) return;
    for (int i = 0; i < n_scan; i++) free(scan_ssids[i]);
    free(scan_ssids);
    free(scan_open);
    char **lines;
    int n = split_lines(out, &lines);
    scan_ssids = xcalloc(n + 1, sizeof(char *));
    scan_open = xcalloc(n + 1, sizeof(bool));
    char **labels = xcalloc(n + 1, sizeof(char *));
    n_scan = 0;
    for (int i = 0; i < n; i++) {
        char *sv_ssid = NULL;
        char *ssid = strtok_r(lines[i], "\t", &sv_ssid), *sig = strtok_r(NULL, "\t", &sv_ssid), *sec = strtok_r(NULL, "\t", &sv_ssid);
        if (!ssid || !*ssid) continue;
        scan_ssids[n_scan] = str_dup(ssid);
        scan_open[n_scan] = !sec || !strcmp(sec, "open");
        char shown[128];
        snprintf(shown, sizeof shown, "%s", ssid);
        wpa_unescape(shown);
        labels[n_scan] = str_printf("%s   %s%%%s", shown, sig ? sig : "?", scan_open[n_scan] ? "" : T("  · secured"));
        n_scan++;
    }
    if (n_scan == 0) app_toast(T("No Wi-Fi networks found"));
    else choice_open(T("Choose Wi-Fi network"), (const char *const *)labels, n_scan, 0, wifi_pick, NULL);
    for (int i = 0; i < n_scan; i++) free(labels[i]);
    free(labels);
    free(lines);
}
static void act_wifi(void) {
    void *busy = busy_open(T("Searching for Wi-Fi networks…"));
    run_async(wifi_scanned, busy, "wifi scan");
}
void settings_wifi(void) { act_wifi(); }
static void forgot(char *out, void *ud) { (void)ud; str_trim(out); app_toast("%s", *out ? tr_msg(out) : T("Wi-Fi forgotten")); }
static void act_wifi_forget(void) { run_async(forgot, NULL, "wifi forget"); }
static void act_phone_pin(void) { phone_pin_change(NULL); }
static void act_netwatch(void) { app_push(netwatch_screen()); }
static void act_bt_pair(void) { app_push(bt_pair_screen()); }
static void act_bt_pad(void) { app_push(bt_pad_screen()); }
/* Forget paired devices: choose one device or all of them, then confirm */
static BtDevice fg_dev[16];
static int fg_n, fg_sel; /* fg_sel = fg_n: all devices */
static void forget_cb(void *ud, bool yes) {
    (void)ud;
    if (!yes) return;
    if (fg_sel >= fg_n) { bt_forget_all(); return; }
    bt_forget(fg_dev[fg_sel].path);
    app_toast(T("%s forgotten"), fg_dev[fg_sel].name);
}
static void forget_pick(void *ud, int idx) {
    (void)ud;
    if (idx < 0 || idx > fg_n) return;
    fg_sel = idx;
    char title[192];
    if (idx == fg_n) snprintf(title, sizeof title, "%s", T("Forget all Bluetooth devices?"));
    else snprintf(title, sizeof title, T("Forget %s?"), fg_dev[idx].name);
    confirm_open(title, idx == fg_n ? T("The phones will need to be paired again afterwards.") : T("It will need to be paired again afterwards."),
                 T("Forget"), T("Cancel"), forget_cb, NULL);
}
static void act_bt_forget(void) {
    fg_n = bt_devices(fg_dev, 16);
    if (fg_n <= 0) { fg_n = 0; app_toast(T("No paired devices")); return; }
    const char *items[17];
    for (int i = 0; i < fg_n; i++) items[i] = fg_dev[i].name[0] ? fg_dev[i].name : fg_dev[i].path;
    items[fg_n] = T("All devices");
    choice_open(T("Forget which device?"), items, fg_n + 1, 0, forget_pick, NULL);
}

/* --- name / text fields --- */
static const Item *text_item;
static void text_done(void *ud, const char *t) {
    (void)ud;
    if (!t || !text_item) return;
    char *v = str_dup(t);
    str_trim(v);
    cfg_set(text_item->key, v);
    free(v);
    if (text_item->changed) text_item->changed();
}

static void apply_ssh(void) { helper_bg(cfg_int("ssh_enabled", 0) ? "ssh on" : "ssh off"); }
static const char *airplay_off(void) { return cfg_int("airplay_mirror", 1) ? NULL : ITEM_HIDDEN; }
static const char *ssh_off(void) { return cfg_int("ssh_enabled", 0) ? NULL : ITEM_HIDDEN; }
static void restart_music(void) { helper_bg("music restart"); }
static void apply_name(void) { helper_bg("music restart"); helper_bg("cec setup"); bt_apply(); dlna_apply(); mirror_apply(); }
void settings_apply_name(void) { apply_name(); }
static void apply_share(void) { helper_bg("automount"); if (*cfg_get("media_share", "")) app_toast(T("Mounting network drive…")); }
/* smb address with "user:password@" keeps the login in the address - otherwise ask and save it in the settings */
/* the @ that ends the login: the last one before the path (a password may have an @ in it), NULL = no login */
static const char *share_at(const char *s) {
    const char *sch = strstr(s, "://");
    return sch ? memrchr(sch + 3, '@', strcspn(sch + 3, "/")) : NULL;
}
/* the address without its login, for the screen */
const char *share_shown(const char *s, char *out, size_t n) {
    const char *sch = strstr(s, "://"), *at = share_at(s);
    if (at) snprintf(out, n, "%.*s%s", (int)(sch + 3 - s), s, at + 1);
    else snprintf(out, n, "%s", s);
    return out;
}
static bool share_login_in(const char *s) {
    const char *at = share_at(s), *sch = strstr(s, "://");
    return at && memchr(sch + 3, ':', at - (sch + 3)) != NULL;
}
/* a login in the address would still win - remove it so the saved login is used */
static void share_strip_login(void) {
    const char *s = cfg_get("media_share", "");
    const char *sch = strstr(s, "://"), *at = share_at(s);
    if (!at) return;
    char *v = str_dup(s);
    memmove(v + (sch - s) + 3, v + (at - s) + 1, strlen(at + 1) + 1);
    cfg_set("media_share", v);
    free(v);
}
static void share_pass_done(void *ud, const char *t) {
    (void)ud;
    if (!t) { apply_share(); return; } /* the address is saved already: tried with the login it has */
    share_strip_login();
    char *v = str_dup(t);
    cfg_set("media_share_pass", v);
    free(v);
    apply_share();
}
static void share_user_done(void *ud, const char *t) {
    (void)ud;
    if (!t) { apply_share(); return; }
    char *v = str_dup(t);
    str_trim(v);
    cfg_set("media_share_user", v);
    free(v);
    keyboard_open(T("Password"), cfg_get("media_share_pass", ""), true, share_pass_done, NULL);
}
static void share_login_start(void) {
    keyboard_open(T("Username (leave empty for guest)"), cfg_get("media_share_user", ""), false, share_user_done, NULL);
}
static void share_changed(void) {
    const char *s = cfg_get("media_share", "");
    if (!strncmp(s, "smb://", 6) && !share_login_in(s)) share_login_start();
    else apply_share();
}
static const char *share_login_off(void) { return !strncmp(cfg_get("media_share", ""), "smb://", 6) ? NULL : ITEM_HIDDEN; }
static void act_share_login(void) { share_login_start(); }
static void apply_cec(void) { helper_bg("cec setup"); }

/* --- audio devices --- */
static char **adev_ids;
static int n_adev;
static void adev_pick(void *ud, int idx) {
    (void)ud;
    if (idx < 0 || idx >= n_adev) return;
    cfg_set("audio_device", idx == 0 ? "" : adev_ids[idx]);
    app_toast(T("Audio output saved"));
}
static bool adev_asking;
static void adev_listed(char *out, void *ud) {
    (void)ud;
    adev_asking = false;
    for (int i = 0; i < n_adev; i++) free(adev_ids[i]);
    free(adev_ids);
    char **lines;
    int n = split_lines(out, &lines);
    adev_ids = xcalloc(n + 2, sizeof(char *));
    char **labels = xcalloc(n + 2, sizeof(char *));
    adev_ids[0] = str_dup("");
    labels[0] = str_dup(T("Automatic"));
    n_adev = 1;
    int sel = 0;
    for (int i = 0; i < n; i++) {
        char *sv_id = NULL;
        char *id = strtok_r(lines[i], "\t", &sv_id), *name = strtok_r(NULL, "\t", &sv_id);
        if (!id) continue;
        adev_ids[n_adev] = str_dup(id);
        labels[n_adev] = str_dup(name ? name : id);
        if (!strcmp(id, cfg_get("audio_device", ""))) sel = n_adev;
        n_adev++;
    }
    choice_open(T("Audio output"), (const char *const *)labels, n_adev, sel, adev_pick, NULL);
    for (int i = 0; i < n_adev; i++) free(labels[i]);
    free(labels);
    free(lines);
}
static void act_audio_dev(void) {
    if (adev_asking) return; /* one list at a time: the ids belong to the list on screen */
    adev_asking = true;
    run_async(adev_listed, NULL, "audio list");
}
static void act_audio_test(void) { helper_bg("audio test"); app_toast(T("Playing test sound…")); }

/* --- CEC --- */
static void cec_done(char *out, void *ud) { (void)ud; str_trim(out); app_toast("%s", *out ? tr_msg(out) : T("Sent")); }
static void act_cec_on(void) { run_async(cec_done, NULL, "cec tv-on"); }
static void act_cec_off(void) { run_async(cec_done, NULL, "cec tv-off"); }


/* sign out of an app: confirm first, then everything saved for the account is deleted (see the *_forget functions) */
static void (*signout_fn)(void);
static const char *signout_app;
static void signout_confirmed(void *ud, bool yes) {
    (void)ud;
    if (!yes || !signout_fn) return;
    signout_fn();
    for (int i = 0; i < app_count(); i++) /* its viewing statistics and what was hidden on the home screen go too */
        if (app_at(i)->forget == signout_fn) {
            stats_forget(app_at(i)->id);
            home_hidden_forget(app_at(i)->id);
            if (!strcmp(stats_current_app(), app_at(i)->id)) app_home(); /* its pages below still show the account */
        }
    app_toast(T("Signed out of %s"), signout_app);
}
void app_ask_signout(const char *app, void (*fn)(void)) {
    char t[120];
    snprintf(t, sizeof t, T("Sign out of %s?"), app);
    signout_fn = fn;
    signout_app = app;
    confirm_open(t, T("Everything saved for the account on this box is deleted."), T("Sign out"), T("Cancel"), signout_confirmed, NULL);
}
/* the logs are downloaded from the phone page (with the code), so they never leave the box by themselves */
static void act_logs(void) {
    const char *ip = app_ip();
    char msg[400];
    if (!cfg_int("phone_enabled", 1)) snprintf(msg, sizeof msg, "%s", T("Turn on the phone page first (Settings → Network → Phone page)."));
    else if (!ip[0]) snprintf(msg, sizeof msg, "%s", T("The box is not on a network."));
    else snprintf(msg, sizeof msg, T("Open http://%s on a phone or computer on the same network, enter the code %s and press Download logs at the bottom. Passwords and logins are removed from the files."), ip, phone_pin());
    confirm_open(T("Get the logs"), msg, "OK", "", NULL, NULL);
}
static void act_os_logout(void) { app_ask_signout("OpenSubtitles", subs_forget); }
static const char *os_signed_out(void) {
    return *cfg_get("os_apikey", "") || *cfg_get("os_user", "") || *cfg_get("os_pass", "") ? NULL : ITEM_HIDDEN;
}

/* --- system --- */
static void reboot_cb(void *ud, bool yes) { (void)ud; if (yes) helper_bg("power reboot"); }

/* update from GitHub releases: check -> ask -> install with a progress bar -> restart now or later (update_notice.c) */
static char gh_ver[32];
static void gh_install_cb(void *ud, bool yes) {
    (void)ud;
    if (yes) update_install_open(gh_ver);
}
static void gh_checked(char *out, void *ud) {
    if (!busy_close(ud)) return;
    str_trim(out);
    if (!strncmp(out, "NY ", 3)) {
        char t[96];
        snprintf(gh_ver, sizeof gh_ver, "%s", out + 3);
        snprintf(t, sizeof t, T("NotaTV %s is available"), gh_ver);
        UpdateNews news;
        if (update_news(gh_ver, &news)) { /* what is new, from the release */
            const char *pts[UPDATE_NEWS_MAX];
            for (int i = 0; i < news.n; i++) pts[i] = news.points[i];
            notes_open(T("WHAT'S NEW"), t, news.summary, pts, news.n, T("Update"), T("Later"), gh_install_cb, NULL);
        } else
            confirm_open(t, T("The update will be downloaded and installed. Everything you have set up stays as it is."), T("Update"), T("Later"), gh_install_cb, NULL);
    } else if (!strncmp(out, "NYESTE ", 7)) app_toast(T("You have the latest version (%s)"), out + 7);
    else app_toast("%s", *out ? tr_msg(out) : T("Could not check for updates"));
}
static void act_update_gh(void) {
    void *busy = busy_open(T("Checking for updates…"));
    run_async(gh_checked, busy, "update check");
}
/* undo the last GitHub update (Pi): the files it replaced are kept in /data/notatv/update-backup */
static void rollback_done(char *out, void *ud) {
    busy_close(ud);
    str_trim(out);
    if (!strcmp(out, "OK") || (strlen(out) > 3 && !strcmp(out + strlen(out) - 3, "\nOK")))
        confirm_open(T("Previous version restored"), T("Restart to use it."), T("Restart now"), T("Later"), reboot_cb, NULL);
    else app_toast("%s", *out ? tr_msg(out) : T("Could not restore the previous version"));
}
static void rollback_cb(void *ud, bool yes) {
    (void)ud;
    if (!yes) return;
    void *busy = busy_open(T("Restoring the previous version…"));
    run_async(rollback_done, busy, "update rollback");
}
static void act_rollback(void) {
    confirm_open(T("Undo last update?"), T("NotaTV goes back to the version from before the last update. Everything you have set up stays as it is."),
                 T("Undo"), T("Cancel"), rollback_cb, NULL);
}
static void reset_cb(void *ud, bool yes) {
    (void)ud;
    if (yes) helper_bg("factory-reset");
}
static void act_reset(void) {
    confirm_open(T("Reset to factory settings?"), T("All settings, logins and playlists will be deleted, and the box will restart."), T("Reset"), T("Cancel"), reset_cb, NULL);
}
/* overclock (Pi): the helper tries the new frequency once via tryboot and only makes it
 * permanent once the box has run for a minute - if it does not start, a power cycle restores the old one */
static void oc_done(char *out, void *ud) { (void)ud; str_trim(out); if (*out) app_toast("%s", tr_msg(out)); }
static void oc_cb(void *ud, bool yes) { (void)ud; if (yes) run_async(oc_done, NULL, "oc apply"); }
/* the setting per board (an SD card can move between a Pi 4 and a Pi 5): Pi 4 cpu_mhz (1500), Pi 5 cpu_mhz5 (2400) */
static const char *oc_key(void) { return board_pi() == 5 ? "cpu_mhz5" : "cpu_mhz"; }
static void act_oc_apply(void) {
    char title[96];
    snprintf(title, sizeof title, T("Restart at %s MHz?"), cfg_get(oc_key(), board_pi() == 5 ? "2400" : "1500"));
    confirm_open(title, T("If the box does not start (black screen for more than 2 minutes): turn it off and on again, and it will continue at the old frequency."), T("Restart"), T("Cancel"), oc_cb, NULL);
}

static void act_sleep(void) { helper_bg("power sleep"); }
static void act_reboot(void) { helper_bg("power reboot"); }
static void act_poweroff(void) { helper_bg("power poweroff"); }

/* ---------- sektioner ---------- */
const char *const set_onoff[] = {"0", "1", NULL};
#define onoff set_onoff
/* live TV: 50 Hz (Europe), 60 Hz (USA) or "Do not change" (mixed channel lists: the screen keeps its rate) */
static const char *const rate_o[] = {"50", "60", "0", NULL}, *const rate_l[] = {"50 Hz", "60 Hz", N_("Do not change"), NULL};
static const char *const lang_o[] = {"da,dan,dk,en,eng", "en,eng,da,dan", "sv,swe,en,eng", "no,nor,nob,en,eng", "de,deu,ger,en,eng", "no-subs", NULL};
static const char *const lang_l[] = {N_("Danish"), N_("English"), N_("Swedish"), N_("Norwegian"), N_("German"), N_("None"), NULL};
static const char *const alang_o[] = {"da,dan,en,eng", "en,eng", "sv,swe,en,eng", "no,nor,en,eng", "de,deu,ger,en,eng", NULL};
static const char *const alang_l[] = {N_("Danish"), N_("English"), N_("Swedish"), N_("Norwegian"), N_("German"), NULL};
static const char *const ss_o[] = {"0", "5", "10", "30", NULL}, *const ss_l[] = {N_("Off"), "5 min", "10 min", "30 min", NULL};
static const char *const as_o[] = {"0", "2", "4", "8", NULL}, *const as_l[] = {N_("Off"), N_("2 hours"), N_("4 hours"), N_("8 hours"), NULL};
static const char *const delay_o[] = {"-300", "-200", "-150", "-100", "-50", "0", "50", "100", "150", "200", "300", NULL};
static const char *const delay_l[] = {"-300 ms", "-200 ms", "-150 ms", "-100 ms", "-50 ms", "0 ms", "+50 ms", "+100 ms", "+150 ms", "+200 ms", "+300 ms", NULL};

/* STATUS 106: the everyday things first, the technical ones last (Advanced). Each section holds one subject, so a
   setting is where a non-technical user would look for it. The order is SetSec in settings.h. */
static const Item net_items[] = {
    {N_("Connection"), IT_INFO, .info_cmd = "net status"},
    {N_("IP address"), IT_INFO, .info_cmd = "net ip"},
    {N_("Wi-Fi network"), IT_ACTION, .action = act_wifi, .help = N_("Search for and connect to a wireless network")},
    {N_("Forget Wi-Fi"), IT_ACTION, .action = act_wifi_forget},
    {N_("Phone page"), IT_TOGGLE, "phone_enabled", "1", onoff, .help = N_("Control the box and type text from your phone's browser (http://<box IP>). Locked with the code below")},
    {N_("Connect a phone"), IT_ACTION, .action = phone_qr_open,
     .help = N_("A QR code for the phone's camera: the phone page then sends everything encrypted, also logins")},
    {N_("Phone page code"), IT_ACTION, .action = act_phone_pin, .value = phone_pin, .help = N_("Logins and server addresses sent from the phone must still be approved on the TV")},
    {N_("Network monitor"), IT_ACTION, .action = act_netwatch, .help = N_("See live which programs on the box talk to the internet, and to whom")},
};
static void apply_hdr_always(void) { if (app_video_suspend()) app_video_resume(); }
const char *set_hdr_locked(void) { return display_hdr_ok() ? NULL : T("Not supported by the display"); }
#define hdr_locked set_hdr_locked
/* audio: the TV only lists the formats it accepts right now - often only after "Bitstream"/"Pass through" is
   chosen in its own sound settings (also for a soundbar on ARC) */
static const char *ac3_locked(void) { return display_audio_ok(DA_AC3) ? NULL : T("The TV does not accept it (check its sound output, e.g. Bitstream)"); }
static const char *dts_locked(void) { return display_audio_ok(DA_DTS) ? NULL : T("The TV does not accept it (check its sound output, e.g. Bitstream)"); }
static const char *hd_locked(void) { return display_audio_ok(DA_HD) ? NULL : T("The TV does not accept it (check its sound output, e.g. Bitstream)"); }
/* to the home screen in edit mode (as from the control center); the input handler returns right after an action */
static void act_home_edit(void) { app_home(); home_begin_edit(); }
static const char *const view_o[] = {"list", "grid", NULL}, *const view_l[] = {N_("List"), N_("Grid"), NULL};
static const Item home_items[] = {
    {N_("Layout"), IT_CYCLE, "home_view", "list", view_o, view_l,
     .help = N_("List: the apps down the left side. Grid: six apps in a row, with the app in focus told about above")},
    {N_("Keep the film on the home screen"), IT_TOGGLE, "home_film", "0", onoff,
     .help = N_("Home during a film: it goes on behind the home screen for a moment and then waits there, ready to continue. Off: it stops at once")},
    {N_("Edit home screen"), IT_ACTION, .action = act_home_edit,
     .help = N_("Move apps or remove them from the home screen. Also from the control center")},
};
static const char *const hdrm_o[] = {"apple", "film", NULL}, *const hdrm_l[] = {N_("Like Apple TV"), N_("From the movie"), NULL};
static const Item pic_items[] = {
    {N_("Display"), IT_INFO, .info_cmd = "display info"},
    {"HDR", IT_TOGGLE, "hdr", "1", onoff, .help = N_("Send an HDR signal to the TV for HDR content"), .locked = hdr_locked},
    {N_("Always HDR"), IT_TOGGLE, "hdr_always", "0", onoff, .changed = apply_hdr_always,
     .help = N_("The TV stays in HDR all the time - menus too - so it never switches. Menus are converted to HDR"), .locked = hdr_locked},
    {N_("Match frame rate"), IT_TOGGLE, "match_rate", "1", onoff, .help = N_("Switch the TV to the movie's frame rate (e.g. 23.976 Hz) - avoids judder")},
    {N_("Frame rate for live TV"), IT_CYCLE, "iptv_rate", "50", rate_o, rate_l},
};
static const Item sound_items[] = {
    {N_("Audio output"), IT_ACTION, .action = act_audio_dev},
    {N_("Surround passthrough"), IT_TOGGLE, "audio_passthrough", "0", onoff, .help = N_("Send Dolby/DTS unchanged to a receiver or soundbar"), .locked = ac3_locked},
    {N_("DTS passthrough"), IT_TOGGLE, "pt_dts", "1", onoff, .locked = dts_locked},
    {"TrueHD / DTS-HD (Atmos)", IT_TOGGLE, "pt_hd", "0", onoff, .help = N_("Requires a receiver or soundbar that supports HD audio"), .locked = hd_locked},
    {N_("Audio delay (lip sync)"), IT_CYCLE, "audio_delay_ms", "0", delay_o, delay_l, .help = N_("If voices come before or after the lips move")},
    {N_("Play test sound"), IT_ACTION, .action = act_audio_test},
};
static const char *time_now(void) {
    static char b[96];
    static const char *const dag[] = {N_("Sunday"), N_("Monday"), N_("Tuesday"), N_("Wednesday"), N_("Thursday"), N_("Friday"), N_("Saturday")};
    static const char *const mdr[] = {N_("January"), N_("February"), N_("March"), N_("April"), N_("May"), N_("June"), N_("July"), N_("August"), N_("September"), N_("October"), N_("November"), N_("December")};
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    char off[8];
    strftime(off, sizeof off, "%z", &tm);
    char d[64];
    /* TRANSLATORS: date: 1 = weekday, 2 = day of the month, 3 = month, 4 = year */
    snprintf(d, sizeof d, T("%1$s, %3$s %2$d, %4$d"), T(dag[tm.tm_wday]), tm.tm_mday, T(mdr[tm.tm_mon]), tm.tm_year + 1900);
    snprintf(b, sizeof b, "%02d:%02d   %s   (UTC%.3s:%.2s)", tm.tm_hour, tm.tm_min, d, off, off + 3);
    return b;
}
static const char *dst_note(void) {
    const char *z = cfg_get("tz_zone", "");
    return *z && !tz_zone_has_dst(z) ? T("This region has no daylight saving time") : "";
}
static void act_stats(void) { app_push(stats_screen()); }
static void stats_toggled(void) { if (!cfg_int("stats_on", 1)) stats_forget_all(); }
/* the photo choice only when Immich is signed in (there are no photos to show otherwise) */
static const char *ss_photos_locked(void) {
    const ImmichIface *im = app_iface("immich");
    return im && im->signed_in() ? NULL : ITEM_HIDDEN;
}
static const char *dst_note_off(void) { return *dst_note() ? NULL : ITEM_HIDDEN; } /* no empty row in the list */
static void act_tz(void) { tz_pick(NULL, NULL); }
static void act_setup(void) { app_push(setup_screen()); }
/* language: saved and the user interface is restarted (init starts it again), so all texts change */
static const char *lang_value(void) {
    for (const LangInfo *l = i18n_langs; l->code; l++) if (!strcmp(l->code, i18n_lang())) return l->name;
    return "English";
}
static void lang_pick(void *ud, int idx) {
    (void)ud;
    if (idx < 0 || !i18n_langs[idx].code || !strcmp(i18n_langs[idx].code, i18n_lang())) return;
    cfg_set("language", i18n_langs[idx].code);
    app_quit();
}
static void act_language(void) {
    static const char *names[8];
    int n = 0, sel = 0;
    for (const LangInfo *l = i18n_langs; l->code && n < 8; l++, n++) {
        names[n] = l->name;
        if (!strcmp(l->code, i18n_lang())) sel = n;
    }
    choice_open(T("Language"), names, n, sel, lang_pick, NULL);
}
static const char *const kbstyle_o[] = {"row", "grid", NULL}, *const kbstyle_l[] = {N_("One row"), N_("Grid"), NULL};
static const Item lang_items[] = {
    {N_("Language"), IT_ACTION, .action = act_language, .value = lang_value, .help = N_("The language of the menus. The user interface restarts when you change it")},
    {N_("Subtitle language"), IT_CYCLE, "sub_lang", "da,dan,dk,en,eng", lang_o, lang_l, .help = N_("The subtitles the player picks when a movie has several")},
    {N_("Audio language"), IT_CYCLE, "audio_lang", "da,dan,en,eng", alang_o, alang_l, .help = N_("The audio track the player picks when a movie has several")},
    {N_("On-screen keyboard"), IT_CYCLE, "kb_style", "row", kbstyle_o, kbstyle_l,
     .help = N_("One row: move along the letters, hold the arrow to go faster. Grid: all the keys at once")},
    {N_("OpenSubtitles API key"), IT_TEXT, "os_apikey", "", .help = N_("Free: create an account on opensubtitles.com → Consumers → new API key. Needed for \"Search for subtitles\" in the player")},
    {N_("OpenSubtitles username"), IT_TEXT, "os_user", ""},
    {N_("OpenSubtitles password"), IT_TEXT, "os_pass", ""},
    {N_("Sign out of OpenSubtitles"), IT_ACTION, .action = act_os_logout, .locked = os_signed_out},
};
/* the TV's remote over HDMI-CEC first, then Bluetooth devices */
static const Item dev_items[] = {
    {N_("TV remote (HDMI-CEC)"), IT_INFO, .info_cmd = "cec status"},
    {N_("Turn on TV when the box turns on"), IT_TOGGLE, "cec_wake_tv", "1", onoff, .changed = apply_cec},
    {N_("Switch TV to the box's input"), IT_TOGGLE, "cec_active_source", "1", onoff, .changed = apply_cec},
    {N_("Sleep when the TV turns off"), IT_TOGGLE, "cec_standby", "1", onoff, .changed = apply_cec},
    {N_("Turn off TV when the box goes to sleep"), IT_TOGGLE, "cec_tv_off", "1", onoff},
    {N_("Turn on TV now (test)"), IT_ACTION, .action = act_cec_on},
    {N_("Turn off TV now (test)"), IT_ACTION, .action = act_cec_off},
    {"Bluetooth", IT_TOGGLE, "bt_enabled", "1", onoff, .changed = bt_apply, .help = N_("Controllers, keyboards, and phones that play music on the TV")},
    {N_("Pair a controller or keyboard"), IT_ACTION, .action = act_bt_pad, .help = N_("Put the controller, keyboard or mouse in pairing mode - the TV finds it and pairs it")},
    {N_("Pair a phone"), IT_ACTION, .action = act_bt_pair, .help = N_("Makes the TV visible for 3 minutes. The code is confirmed here on the TV")},
    {N_("Forget paired devices"), IT_ACTION, .action = act_bt_forget, .help = N_("Choose a phone, controller or keyboard to forget - or all of them")},
    {N_("Only visible while Music is open"), IT_TOGGLE, "bt_ondemand", "1", onoff, .changed = bt_apply,
     .help = N_("Phones can only find and connect to the TV while Music or \"Pair a phone\" is open (and for 2 min. after). Paired controllers and keyboards can always connect. Turn off if phones should be able to connect on their own")},
    {N_("Cover art for Bluetooth music"), IT_TOGGLE, "music_cover_lookup", "1", onoff, .help = N_("Looks up cover art at Apple (iTunes) and in MusicBrainz (open music database). Sends artist and album there")},
};
static const Item cast_items[] = {
    {N_("AirPlay (music from phone)"), IT_TOGGLE, "airplay_enabled", "1", onoff, .changed = restart_music, .help = N_("iPhone, iPad and Mac can play music on the TV. Local network only")},
    {N_("AirPlay screen mirroring"), IT_TOGGLE, "airplay_mirror", "1", onoff, .changed = mirror_apply, .help = N_("iPhone/iPad/Mac can mirror the screen to the TV (shown as \"<name> (screen)\"). The first time, the phone asks for the code below")},
    {N_("AirPlay code"), IT_INFO, .value = airplay_pin, .locked = airplay_off},
    {N_("Android screen mirroring"), IT_TOGGLE, "android_mirror", "1", onoff, .help = N_("Android phones can mirror the screen and sound to the TV with the NotaTV app. Encrypted with the phone page's QR code, so it needs no code or confirmation")},
    {N_("DLNA (send from apps)"), IT_TOGGLE, "dlna_enabled", "1", onoff, .changed = dlna_apply, .help = N_("Apps like BubbleUPnP and \"Cast to Device\" in Windows can send video, music and pictures. Local network only")},
    {N_("Network drive"), IT_TEXT, "media_share", "", .changed = share_changed, .help = N_("For the Media app: smb://user:password@server/share or nfs://server/path")},
    {N_("Network drive login"), IT_ACTION, .action = act_share_login, .locked = share_login_off},
};
/* NotaTV is updated from GitHub releases */
static const Item sys_items[] = {
    {N_("Device name"), IT_TEXT, "device_name", "NotaTV", .changed = apply_name, .help = N_("The name shown in AirPlay, Plex and on the TV")},
    {N_("Current time"), IT_INFO, .value = time_now},
    {N_("Country and region"), IT_ACTION, .action = act_tz, .value = tz_label, .help = N_("Chosen here on the box - nothing is looked up online")},
    {N_("Daylight saving time"), IT_TOGGLE, "tz_dst", "1", onoff, .changed = tz_apply,
     .help = N_("On: the clock switches between summer and winter time by the region's rules. Off: standard time all year")},
    {"", IT_INFO, .value = dst_note, .locked = dst_note_off},
    {N_("Screensaver"), IT_CYCLE, "screensaver_min", "10", ss_o, ss_l},
    {N_("Photos in the screensaver"), IT_TOGGLE, "screensaver_photos", "1", onoff, .locked = ss_photos_locked,
     .help = N_("Random photos from Immich instead of the clock on black")},
    {N_("Automatic sleep"), IT_CYCLE, "auto_sleep", "4", as_o, as_l,
     .help = N_("When no key has been pressed for this long, the box and the TV go to sleep (after a warning). Not while music or radio plays")},
    {N_("Update NotaTV"), IT_ACTION, .action = act_update_gh, .help = N_("Looks for a new version on GitHub and installs it")},
    {N_("Update reminders"), IT_TOGGLE, "update_notify", "1", onoff,
     .help = N_("Looks for a new version on GitHub twice a day and reminds you every other day. Off: NotaTV never checks by itself")},
    {N_("Send anonymous usage count"), IT_TOGGLE, "usage_ping", "1", onoff,
     .help = N_("Once a day the box sends only its version number, so we can see how many use NotaTV. No name, account or address")},
    {N_("Send a problem report"), IT_ACTION, .action = report_open,
     .help = N_("Tell us what went wrong. You see what is sent first: your text, the version and the last lines of the log, without addresses, codes and logins")},
    {N_("Undo last update"), IT_ACTION, .action = act_rollback, .help = N_("Goes back to the version from before the last update")},
    {N_("Version"), IT_INFO, .info_cmd = "sys version"},
    {N_("Hardware"), IT_INFO, .info_cmd = "sys hw"},
    {N_("Boot time"), IT_INFO, .info_cmd = "sys boottime"},
    {N_("Uptime"), IT_INFO, .info_cmd = "sys uptime"},
    {N_("Your viewing"), IT_ACTION, .action = act_stats, .help = N_("Hours watched, time per app and what you watch most. Only saved on this box")},
    {N_("Keep viewing statistics"), IT_TOGGLE, "stats_on", "1", onoff, .changed = stats_toggled,
     .help = N_("Off: nothing is saved, and what was saved is deleted")},
    {N_("Get the logs"), IT_ACTION, .action = act_logs, .help = N_("Download them on a phone or computer to send to whoever helps you")},
    {N_("Run the setup guide again"), IT_ACTION, .action = act_setup, .help = N_("Language, country, time, network, name and apps - like the first start")},
    {N_("Sleep"), IT_ACTION, .action = act_sleep},
    {N_("Restart"), IT_ACTION, .action = act_reboot},
    {N_("Power off"), IT_ACTION, .action = act_poweroff},
    {N_("Reset to factory settings"), IT_ACTION, .action = act_reset},
};
/* Advanced: rarely needed, for troubleshooting and tinkering. The overclock line is set for the board we run on
   (an SD card can move between a Pi 4 and a Pi 5): Pi 4 cpu_mhz (1500), Pi 5 cpu_mhz5 (2400, over_voltage_delta above
   that - see libexec/notatv/oc) */
static const char *const cpu_o[] = {"1500", "1600", "1700", "1800", "1900", "2000", "2100", "2147", NULL};
static const char *const cpu_l[] = {N_("1500 MHz (default)"), "1600 MHz", "1700 MHz", "1800 MHz", "1900 MHz", "2000 MHz", "2100 MHz", N_("2147 MHz (max - often unstable)"), NULL};
static const char *const cpu5_o[] = {"2400", "2600", "2800", "3000", NULL};
static const char *const cpu5_l[] = {N_("2400 MHz (default)"), "2600 MHz", "2800 MHz", N_("3000 MHz (max - often unstable)"), NULL};
/* P1: beta channel (update looks among pre-releases, the App Store at apps-beta); fetch the catalog again now */
static void beta_changed(void) { appcat_refresh(); }
#define ADV_CPU 1 /* the index of "CPU frequency" in adv_items */
static Item adv_items[] = { /* not const: ADV_CPU is set for the board in rebuild_apps */
    {N_("Overclock"), IT_INFO, .info_cmd = "oc status"},
    {N_("CPU frequency"), IT_CYCLE, "cpu_mhz", "1500", cpu_o, cpu_l,
     .help = N_("Above 1500 MHz the voltage is raised (over_voltage=6). Requires good cooling and a 5.1 V/3 A power supply")},
    {N_("Apply and restart"), IT_ACTION, .action = act_oc_apply,
     .help = N_("The new frequency is tried once first and saved after the box has run fine for a minute")},
    {N_("HDR brightness metadata"), IT_CYCLE, "hdr_meta", "apple", hdrm_o, hdrm_l,
     .help = N_("Like Apple TV: fixed values (MaxCLL 4000) - brighter on many TVs. From the movie: exactly as the movie was mastered"),
     .locked = hdr_locked},
    {N_("Beta updates"), IT_TOGGLE, "update_beta", "0", onoff, .changed = beta_changed,
     .help = N_("Get new versions and apps before everyone else, to test them. They can have errors. Off: only versions that have been tested")},
    {N_("Show FPS"), IT_TOGGLE, "show_fps", "0", onoff, .help = N_("Frames per second and slowest frame (ms) in the top right - for troubleshooting")},
    {N_("Troubleshooting log"), IT_TOGGLE, "debug_log", "0", onoff, .changed = debug_log_apply,
     .help = N_("Saves more details about playback and the network, also across restarts. Turn it off again when the problem is found")},
    {N_("Developer mode (SSH)"), IT_TOGGLE, "ssh_enabled", "0", onoff, .changed = apply_ssh,
     .help = N_("SSH login as root with the password shown below. Every box has its own password")},
    {N_("SSH password"), IT_INFO, .info_cmd = "ssh password", .locked = ssh_off, .help = N_("Log in with ssh root@<the box's address>")},
};
static void set_cpu_item(void) {
    Item *it = &adv_items[ADV_CPU];
    bool p5 = board_pi() == 5;
    it->key = p5 ? "cpu_mhz5" : "cpu_mhz";
    it->def = p5 ? "2400" : "1500";
    it->opts = p5 ? cpu5_o : cpu_o;
    it->labels = p5 ? cpu5_l : cpu_l;
    it->help = p5 ? N_("Above 2400 MHz the voltage is raised a little. Requires the active cooler and a 5 V/5 A power supply")
                  : N_("Above 1500 MHz the voltage is raised (over_voltage=6). Requires good cooling and a 5.1 V/3 A power supply");
}
#define NI(a) (int)(sizeof(a) / sizeof(a[0]))
/* Settings → Apps: the installed apps that have settings (from the app register).
   Built when Settings opens (apps can be installed and uninstalled meanwhile). */
#define MAX_APP_SECS 32
static Item apps_links[MAX_APP_SECS];
static Section app_subs[MAX_APP_SECS];
static int n_app_links;
static bool item_hidden(const Item *it) {
    const char *l = it->locked ? it->locked() : NULL;
    return l && !*l;
}
static bool any_shown(const Item *items, int n) {
    for (int i = 0; i < n; i++)
        if (!item_hidden(&items[i])) return true;
    return false;
}
/* "Show on the home screen" comes first in the settings of every app that has something to show there. An app's list
   is then a copy with that line in front */
static struct { Item items[MAX_ITEMS]; char key[48]; } app_lists[MAX_APP_SECS];
static const NotaApp *app_sub_of[MAX_APP_SECS]; /* whose settings app_subs[i] is */
static void build_app_sections(void) {
    int n = 0;
    for (int i = 0; i < app_count() && n < MAX_APP_SECS; i++) {
        const NotaApp *a = app_at(i);
        /* an app whose items are all hidden right now (e.g. only "Sign out", and nobody is signed in) is left out */
        if (!app_installed(a) || (!a->row && (!a->settings || a->n_settings <= 0 || !any_shown(a->settings, a->n_settings)))) continue;
        apps_links[n] = (Item){a->name, IT_SUB, .sub = n};
        /* the list has room for MAX_ITEMS (an app with more would be read past the end): the rest is left out */
        Item *l = app_lists[n].items;
        int row = 0, own = a->settings ? a->n_settings : 0;
        if (a->row) {
            snprintf(app_lists[n].key, sizeof app_lists[n].key, "home_row_%s", a->id);
            l[row++] = (Item){N_("Show on the home screen"), IT_TOGGLE, app_lists[n].key, a->flags & APP_ROW_ASK ? "0" : "1", set_onoff,
                .help = N_("What you can continue or what is new in the app, when it is in focus on the home screen. Off: only its name and picture")};
        }
        int ni = own > MAX_ITEMS - row ? MAX_ITEMS - row : own;
        if (ni) memcpy(l + row, a->settings, sizeof *l * (size_t)ni);
        if (ni < own) SDL_Log("app %s: %d indstillinger, kun de første %d vises", a->id, a->n_settings, ni);
        app_subs[n] = (Section){a->name, a->icon, l, row + ni};
        app_sub_of[n] = a;
        n++;
    }
    if (!n) apps_links[n++] = (Item){N_("None of the installed apps have settings"), IT_INFO}; /* never an empty list */
    n_app_links = n;
}
static Section sections[] = { /* not const: the number of Apps items is set when Settings opens. Order = SetSec */
    [SET_HOME] = {N_("Home screen"), ICON_TV, home_items, NI(home_items)},
    [SET_NET] = {N_("Network"), ICON_WIFI, net_items, NI(net_items)},
    [SET_PICTURE] = {N_("Picture"), ICON_FILM, pic_items, NI(pic_items)},
    [SET_SOUND] = {N_("Sound"), ICON_MUSIC, sound_items, NI(sound_items)},
    [SET_LANG] = {N_("Language and subtitles"), ICON_SEARCH, lang_items, NI(lang_items)},
    [SET_DEVICES] = {N_("Remotes and devices"), ICON_USB, dev_items, NI(dev_items)},
    [SET_CAST] = {N_("Cast and sharing"), ICON_PLAY, cast_items, NI(cast_items)},
    [SET_APPS] = {N_("Apps"), ICON_STAR, apps_links, 1, app_subs}, /* n is set by build_app_sections */
    [SET_SYSTEM] = {N_("System"), ICON_GEAR, sys_items, NI(sys_items)},
    [SET_ADVANCED] = {N_("Advanced"), ICON_POWER, adv_items, NI(adv_items)},
};
#define N_SEC NI(sections)
_Static_assert(N_SEC == SET_N, "sections[] and SetSec do not match");
static void rebuild_apps(void) {
    build_app_sections();
    set_cpu_item();
    sections[SET_APPS].n = n_app_links;
}

_Static_assert(NI(net_items) <= MAX_ITEMS && NI(home_items) <= MAX_ITEMS && NI(pic_items) <= MAX_ITEMS && NI(sound_items) <= MAX_ITEMS &&
               NI(lang_items) <= MAX_ITEMS && NI(dev_items) <= MAX_ITEMS && NI(cast_items) <= MAX_ITEMS && NI(sys_items) <= MAX_ITEMS &&
               NI(adv_items) <= MAX_ITEMS && MAX_APP_SECS <= MAX_ITEMS, "øg MAX_ITEMS");

/* ---------- screen ---------- */
typedef struct {
    int col, sec, item;
    int sub;     /* open app section under Apps, -1 = the list */
    float scroll;
    char *info[MAX_ITEMS];
    int info_sec;  /* which list the info values belong to (see sec_id) */
    double info_t;
    bool info_loading;
    Spring hl_sec;
    float col_f;            /* 0 = the menu on the left has focus, 1 = the list */
    int hl_sec_id;          /* the list the item pill belongs to (it jumps, not slides, to a new list) */
    bool direct;            /* opened from an app (app_settings_open): leaving its list closes Settings */
} Settings;

typedef struct { Settings *s; int id; const Section *cs; char *vals[MAX_ITEMS]; int token; } InfoJob;

/* the list of items on the right: the section, or an app's section under Apps */
static const Section *cur_sec(const Settings *s) {
    const Section *sec = &sections[s->sec];
    return sec->subs && s->sub >= 0 ? &sec->subs[s->sub] : sec;
}
static int sec_id(const Settings *s) { return s->sec * (MAX_APP_SECS + 1) + s->sub + 1; }
static int settings_token;

static void info_work(void *arg) {
    InfoJob *j = arg;
    const Section *sc = j->cs;
    for (int i = 0; i < sc->n && i < MAX_ITEMS; i++) {
        if (sc->items[i].type != IT_INFO || !sc->items[i].info_cmd) continue;
        char *cmd = str_printf("%s/%s 2>/dev/null", helper_path(), sc->items[i].info_cmd);
        j->vals[i] = run_capture(cmd);
        str_trim(j->vals[i]);
        if (!strcmp(sc->items[i].info_cmd, "net status")) wpa_unescape(j->vals[i]); /* "Wi-Fi: S\xc3\xb8ren" */
        free(cmd);
    }
}

static void info_done(void *arg) {
    InfoJob *j = arg;
    if (j->token == settings_token && j->s->info_sec == j->id) {
        for (int i = 0; i < MAX_ITEMS; i++) { free(j->s->info[i]); j->s->info[i] = j->vals[i]; }
        j->s->info_loading = false;
    } else {
        for (int i = 0; i < MAX_ITEMS; i++) free(j->vals[i]);
    }
    free(j);
}

static void info_refresh(Settings *s) {
    if (s->info_loading) return;
    s->info_loading = true;
    s->info_t = app_time();
    InfoJob *j = xcalloc(1, sizeof *j);
    j->s = s;
    j->id = s->info_sec = sec_id(s);
    j->cs = cur_sec(s);
    j->token = settings_token;
    job_submit(info_work, info_done, j);
}

static void settings_enter(Screen *sc) {
    Settings *s = sc->st;
    settings_token++;
    if (s->sub < 0) { /* back from an app (e.g. signed in): the list of apps with settings may have changed */
        rebuild_apps();
        if (sections[s->sec].items == apps_links && s->item >= n_app_links) s->item = n_app_links - 1;
    }
    s->info_sec = -1;
    s->info_loading = false; /* a job from before resume belongs to the previous token */
    info_refresh(s);
}

static void settings_destroy(Screen *sc) {
    Settings *s = sc->st;
    settings_token++;
    for (int i = 0; i < MAX_ITEMS; i++) free(s->info[i]);
    free(s);
    free(sc);
}

/* the row an item is drawn in (hidden items take no row) */
static int item_row(const Section *sec, int idx) {
    int r = 0;
    for (int i = 0; i < idx && i < sec->n; i++)
        if (!item_hidden(&sec->items[i])) r++;
    return r;
}
static bool selectable(const Section *sec, int i) {
    return i >= 0 && i < sec->n && sec->items[i].type != IT_INFO && !item_hidden(&sec->items[i]);
}
static int next_selectable(const Section *sec, int from, int dir) {
    int i = from + dir;
    while (i >= 0 && i < sec->n && !selectable(sec, i)) i += dir;
    return i >= 0 && i < sec->n ? i : from;
}
static int first_selectable(const Section *sec) {
    int i = next_selectable(sec, -1, 1);
    return i < 0 ? 0 : i;
}

/* Back/Left: out of an app's settings to the list of apps, otherwise to the side menu */
static bool leave_item(Settings *s) {
    if (s->sub >= 0 && s->direct) { app_pop(); return true; } /* back to the app it was opened from */
    if (s->sub >= 0) {
        s->item = s->sub;
        s->sub = -1;
        rebuild_apps(); /* an app may have nothing left to show (signed out) */
        if (s->item >= n_app_links) s->item = n_app_links - 1;
        return true;
    }
    s->col = 0;
    return true;
}

/* the page: a menu at the left, the rows of the section in the middle, help below */
#define MENU_X 83.0f
#define MENU_Y 218.0f
#define MENU_STEP 66.0f
#define PAGE_X 660.0f
#define PAGE_R 1784.0f
#define ROWS_Y 302.0f
#define ROW_STEP 74.0f
#define ROWS_SEEN 8
static void settings_update(Screen *sc, float dt) {
    Settings *s = sc->st;
    /* the focused item disappeared (e.g. signed out): move to the nearest one still there */
    if (s->col == 1) {
        const Section *sec = cur_sec(s);
        /* an app's page with nothing left on it (signed out of an app whose only item was "Sign out"): back to the list */
        if (s->sub >= 0 && !any_shown(sec->items, sec->n) && app_top() == sc) { leave_item(s); sec = cur_sec(s); }
        if (!selectable(sec, s->item)) {
            int i = next_selectable(sec, s->item, 1);
            if (i == s->item) i = next_selectable(sec, s->item, -1);
            s->item = i;
        }
    }
    if (s->info_sec != sec_id(s) || app_time() - s->info_t > 4) {
        if (s->info_sec != sec_id(s)) {
            for (int i = 0; i < MAX_ITEMS; i++) { free(s->info[i]); s->info[i] = NULL; }
            s->info_loading = false;
        }
        info_refresh(s);
    }
    const Section *page = cur_sec(s);
    int row = s->col ? item_row(page, s->item) : 0;
    int count = item_row(page, page->n);
    int first = row > ROWS_SEEN - 2 ? row - (ROWS_SEEN - 2) : 0;
    if (first > count - ROWS_SEEN) first = count > ROWS_SEEN ? count - ROWS_SEEN : 0;
    /* Include trailing read-only information, which cannot take focus. */
    if (s->col && count > ROWS_SEEN && next_selectable(page, s->item, 1) == s->item && count - row <= ROWS_SEEN)
        first = count - ROWS_SEEN;
    float target = first * ROW_STEP;
    if (s->hl_sec_id != sec_id(s)) { s->hl_sec_id = sec_id(s); s->scroll = target; }
    s->scroll = anim_to(s->scroll, target, dt, 14);
    spring_to(&s->hl_sec, s->sec * MENU_STEP, dt, SPRING_SOFT);
    s->col_f = anim_to(s->col_f, (float)s->col, dt, 14);
}

static const char *item_def(const Item *it) {
    const char *d = it->key ? lang_media_default(it->key) : NULL;
    return d ? d : it->def;
}
static int opt_index(const Item *it) {
    const char *v = cfg_get(it->key, item_def(it));
    for (int i = 0; it->opts[i]; i++)
        if (!strcmp(it->opts[i], v)) return i;
    return 0;
}

/* Use a small set of atlas sizes even with long labels and changing values. */
static void setting_text(float x, float cy, float width, const char *label, bool bold, Color c, Align align) {
    FontId font = bold ? F_BOLD : F_REG;
    float size = 34;
    if (text_width(font, size, label) > width) size = 30;
    if (text_width(font, size, label) > width) size = 26;
    text_draw_clip(font, size, x, cy - size * .52f, width, c, align, label);
}

static void setting_row(const Settings *s, const Item *it, int i, float y, float light) {
    bool selected = s->col && s->item == i;
    const char *lock = it->locked ? it->locked() : NULL;
    const char *value = lock;
    bool dim = lock != NULL, arrow = false;
    char shown[300];
    if (!lock) switch (it->type) {
    case IT_INFO:
        value = it->value ? it->value() : s->info[i] && *s->info[i] ? tr_msg(s->info[i]) : s->info_loading ? "…" : "–";
        break;
    case IT_TOGGLE:
        dim = !cfg_int(it->key, atoi(it->def));
        value = dim ? T("Off") : T("On");
        break;
    case IT_CYCLE: {
        int k = opt_index(it);
        value = it->labels ? T(it->labels[k]) : it->opts[k];
        dim = !strcmp(value, T("Off"));
        break;
    }
    case IT_TEXT: {
        const char *v = cfg_get(it->key, it->def);
        /* Strip credentials before truncating a network path. */
        if (share_at(v)) v = share_shown(v, shown, sizeof shown);
        value = !*v ? T("Not set") : strstr(it->key, "pass") ? "••••••••" : v;
        break;
    }
    case IT_ACTION: case IT_SUB:
        arrow = true;
        value = it->value ? it->value() : "";
        break;
    }
    if (!value) value = "";
    Color vc = color_mix(dim ? C_TEXT2 : C_TEXT, C_INK, light);
    Color lc = color_mix(lock ? C_TEXT3 : C_TEXT, C_INK, light);
    float right = arrow ? PAGE_R - 32 : PAGE_R, cy = y + ROW_STEP / 2;
    float vw = fminf(*it->label ? 620 : PAGE_R - PAGE_X, text_width(selected ? F_BOLD : F_REG, 34, value) + 2);
    if (*it->label) setting_text(PAGE_X, cy, right - PAGE_X - vw - 32, T(it->label), selected, lc, AL_LEFT);
    setting_text(right, cy, vw, value, selected, vc, AL_RIGHT);
    if (arrow) {
        text_draw(F_REG, 46, PAGE_R + 2, cy - 27, vc, AL_RIGHT, "›");
    }
}

static void settings_draw(Screen *sc) {
    Settings *s = sc->st;
    const Section *sec = cur_sec(s);
    draw_background();
    draw_topbar(T("Settings"));
    float my = MENU_Y + s->hl_sec.x;
    draw_selection(MENU_X - 24, my - 28, 470, 56, 1 - s->col_f);
    for (int i = 0; i < N_SEC; i++) {
        float cy = MENU_Y + i * MENU_STEP;
        bool active = i == s->sec;
        float light = fmaxf(0, 1 - fabsf(cy - my) / MENU_STEP) * (1 - s->col_f);
        setting_text(MENU_X, cy, 420, T(sections[i].name), active,
                     color_mix(active ? color_mix(C_TEXT, C_FOCUS, s->col_f) : C_TEXT2, C_INK, light), AL_LEFT);
    }
    const char *title = T(sec->name);
    text_draw_clip(F_SERIF, 92, PAGE_X, MENU_Y - 52, PAGE_R - PAGE_X, C_TEXT, AL_LEFT, title);

    int count = item_row(sec, sec->n);
    float target = item_row(sec, s->item) * ROW_STEP - s->scroll;
    float bar = ROWS_Y + slide_to(sec, target);
    float alpha = selectable(sec, s->item) ? s->col_f : 0;
    clip_push(PAGE_X - 60, ROWS_Y - 6, PAGE_R - PAGE_X + 150, ROWS_SEEN * ROW_STEP + 12);
    draw_selection(PAGE_X - 28, bar + 6, PAGE_R - PAGE_X + 56, ROW_STEP - 12, alpha);
    int row = 0;
    for (int i = 0; i < sec->n; i++) {
        const Item *it = &sec->items[i];
        if (item_hidden(it)) continue;
        float y = ROWS_Y + row++ * ROW_STEP - s->scroll;
        if (y + ROW_STEP <= ROWS_Y || y >= ROWS_Y + ROWS_SEEN * ROW_STEP) continue;
        setting_row(s, it, i, y, fmaxf(0, 1 - fabsf(y - bar) / ROW_STEP) * alpha);
    }
    clip_pop();
    if (count > ROWS_SEEN) {
        float h = ROWS_SEEN * ROW_STEP;
        fill_rrect(PAGE_R + 60, ROWS_Y, 4, h, 2, color_alpha(C_TEXT2, .16f));
        fill_rrect(PAGE_R + 60, ROWS_Y + s->scroll / ROW_STEP * h / count, 4, h * ROWS_SEEN / count, 2, color_alpha(C_TEXT, .7f));
    }
    if (s->col && selectable(sec, s->item)) {
        const Item *it = &sec->items[s->item];
        const char *help = it->locked ? it->locked() : NULL;
        if (!help && it->help) help = T(it->help);
        if (help) text_draw_wrap(F_REG, 28, PAGE_X, ROWS_Y + ROWS_SEEN * ROW_STEP + 28, 1000, 3, 38, C_TEXT2, help);
    }
}

static bool settings_input(Screen *sc, const InputEvent *ev) {
    Settings *s = sc->st;
    const Section *sec = cur_sec(s);
    if (s->col == 0) {
        switch (ev->a) {
        case A_UP: if (s->sec > 0) s->sec--; s->item = 0; s->sub = -1; return true;
        case A_DOWN: if (s->sec < N_SEC - 1) s->sec++; s->item = 0; s->sub = -1; return true;
        case A_RIGHT: case A_OK: {
            s->col = 1;
            s->item = first_selectable(sec);
            return true;
        }
        default: return false;
        }
    }
    if (!selectable(sec, s->item)) { /* nothing to focus in this list */
        if (ev->a == A_BACK || ev->a == A_LEFT) return leave_item(s);
        return ev->a != A_HOME;
    }
    const Item *it = &sec->items[s->item];
    if (it->locked && it->locked()) { /* locked item: cannot be changed; Left/Back still leave it */
        if (ev->a == A_LEFT) return leave_item(s);
        if (ev->a == A_OK || ev->a == A_RIGHT) return true;
    }
    switch (ev->a) {
    case A_UP: s->item = next_selectable(sec, s->item, -1); return true;
    case A_DOWN: s->item = next_selectable(sec, s->item, 1); return true;
    case A_BACK: return leave_item(s);
    case A_LEFT: case A_RIGHT:
        if (it->type == IT_CYCLE) {
            int k = opt_index(it), n = 0;
            while (it->opts[n]) n++;
            k = (k + (ev->a == A_RIGHT ? 1 : n - 1)) % n;
            cfg_set(it->key, it->opts[k]);
            if (it->changed) it->changed();
            return true;
        }
        if (it->type == IT_TOGGLE) {
            bool on = ev->a == A_RIGHT;
            if ((cfg_int(it->key, atoi(it->def)) != 0) == on) return true; /* already so: nothing to apply (would e.g. redo the video setup) */
            cfg_set_int(it->key, on);
            if (it->changed) it->changed();
            return true;
        }
        if (ev->a == A_LEFT) return leave_item(s);
        return true;
    case A_OK:
        if (ev->repeat) return true; /* a held key: not into the keyboard it opened, and not on/off over and over */
        switch (it->type) {
        case IT_TOGGLE:
            cfg_set_int(it->key, !cfg_int(it->key, atoi(it->def)));
            if (it->changed) it->changed();
            break;
        case IT_CYCLE: {
            int k = opt_index(it), n = 0;
            while (it->opts[n]) n++;
            cfg_set(it->key, it->opts[(k + 1) % n]);
            if (it->changed) it->changed();
            break;
        }
        case IT_TEXT:
            text_item = it;
            keyboard_open(T(it->label), cfg_get(it->key, it->def), strstr(it->key, "pass") != NULL, text_done, NULL);
            break;
        case IT_SUB:
            s->sub = it->sub;
            s->item = 0;
            s->scroll = 0;
            s->item = first_selectable(cur_sec(s));
            break;
        case IT_ACTION:
            if (it->action) it->action();
            break;
        default: break;
        }
        return true;
    default: return false;
    }
}

Screen *settings_screen(void) {
    rebuild_apps();
    Screen *s = xcalloc(1, sizeof *s);
    s->name = "settings";
    Settings *st = xcalloc(1, sizeof(Settings));
    st->sub = -1;
    st->hl_sec_id = -999; /* the item pill starts on the right row (no slide from the top) */
    s->st = st;
    s->enter = settings_enter;
    s->resume = settings_enter;
    s->update = settings_update;
    s->draw = settings_draw;
    s->input = settings_input;
    s->destroy = settings_destroy;
    return s;
}

/* an app's own settings (the same list as Settings → Apps → <app>), opened from inside the app: Back/Left returns
   to the app. false = the app has nothing to show right now */
bool app_settings_open(const char *id) {
    const NotaApp *a = app_find(id);
    if (!a || (!a->settings && !a->row)) return false;
    Screen *s = settings_screen(); /* builds the Apps list */
    Settings *st = s->st;
    for (int i = 0; i < N_SEC; i++) {
        if (sections[i].items != apps_links) continue;
        for (int k = 0; k < n_app_links; k++) {
            if (app_sub_of[k] != a) continue;
            st->sec = i;
            st->sub = k;
            st->col = 1;
            st->col_f = 1;
            st->direct = true;
            st->hl_sec = (Spring){i * 78.0f, 0};
            st->item = first_selectable(cur_sec(st));
            app_push(s);
            return true;
        }
    }
    settings_destroy(s);
    return false;
}

/* Settings opened on one section (SetSec in settings.h) with the list in focus */
Screen *settings_screen_at(int sec) {
    Screen *s = settings_screen();
    Settings *st = s->st;
    if (sec >= 0 && sec < N_SEC) {
        st->sec = sec;
        st->col = 1;
        st->col_f = 1;
        st->hl_sec = (Spring){sec * MENU_STEP, 0};
        st->item = first_selectable(cur_sec(st));
    }
    return s;
}

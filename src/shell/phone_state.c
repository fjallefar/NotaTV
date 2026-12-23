/* NotaTV shell - what the phone page may know about the TV (STATUS 135, the new phone page).
 *
 * The page asks the box (libexec/notatv/phone/state, a long poll of at most 20 s) and gets one small JSON:
 *   {"g":7,"name":"Stue","kb":{"id":3,"title":"Search","pw":false},"play":{"t":"Film","s":"S1 E2","pos":12,
 *    "dur":3600,"paused":false,"live":false,"seek":true,"art":2,"sub":[{"id":1,"l":"Dansk","on":true}],"audio":[]},
 *    "timer":30,"apps":[{"id":"plex","n":"Plex","c":"e5a00d"}],"mirror":true}
 * kb = the on-screen keyboard is open (the page then shows its own text field), play = something plays. seek, art, sub,
 * audio, timer (minutes left, 0 = off), apps (home screen order) and mirror (this box can receive screen mirroring
 * from the Android app: Android screen mirroring is on) also tell the page what this box can do: a page
 * or app newer than the box simply does not show what is missing here.
 * art = the poster is ready as <dir>/phone-art.jpg (libexec/notatv/phone/art); the number is a new one per picture.
 * It is made in a thread, and only while a phone looks.
 * Never the text in the keyboard, never addresses or accounts.
 *
 * Nothing runs while no phone looks: the state handler touches <dir>/phone-watch on each request, and only while
 * that file is younger than 30 s is the JSON written (<dir>/phone-state.json, 0600, read by phone-agent as root).
 * Otherwise this is one stat() a second. The position is only written again when it jumps (seek, pause), the page
 * counts the seconds itself - so a playing film does not wake the phone every second.
 * <dir> is /run/notatv, TVSHELL_PHONE_DIR overrides it (PC tests with scripts/mocks/phone-mock.py). */
#include "tv.h"
#include "vendor/cJSON.h"
#include "vendor/stb_image_write.h"
#include <fcntl.h>
#include <sys/stat.h>
#include <time.h>

#define WATCH_FOR 30.0 /* s after the last request from a phone */

static struct {
    bool on;
    char title[160], sub[160];
    double pos, dur;
    bool paused, live;
} play;

static char poster[1024];     /* of what plays now ("" = none) */
static const char *play_tracks; /* player.c's own buffer */
#define ART_MAX 240           /* px: the card on the phone; well below the 64 KB phonebox can seal */
static struct {
    char url[1024];           /* the poster in phone-art.jpg, or on its way there */
    int gen;
    bool busy, ok;
    SDL_AtomicInt done;       /* set by the thread: 1 = made, -1 = failed */
} art;

static char *last_json;  /* the last written state without "g" */
static int gen;
static double w_pos, w_t; /* the position written last, and when */
static bool w_paused;

void phone_state_play(const char *title, const char *sub, double pos, double dur, bool paused, bool live) {
    play.on = true;
    snprintf(play.title, sizeof play.title, "%s", title ? title : "");
    snprintf(play.sub, sizeof play.sub, "%s", sub ? sub : "");
    play.pos = pos;
    play.dur = dur;
    play.paused = paused;
    play.live = live;
}

void phone_state_play_end(void) {
    play.on = false;
    play_tracks = NULL;
    poster[0] = 0;
}

void phone_state_media(const char *url, const char *tracks) {
    play_tracks = tracks;
    if (!url || strlen(url) >= sizeof poster) url = "";
    if (strcmp(url, poster)) snprintf(poster, sizeof poster, "%s", url);
}

static const char *dir(void) {
    const char *d = getenv("TVSHELL_PHONE_DIR");
    return d && *d ? d : "/run/notatv";
}

static int art_thread(void *arg) {
    char *url = arg, raw[512], jpg[512], tmp[520];
    snprintf(raw, sizeof raw, "%s/phone-art.raw", dir());
    snprintf(jpg, sizeof jpg, "%s/phone-art.jpg", dir());
    snprintf(tmp, sizeof tmp, "%s.tmp", jpg);
    int w = 0, h = 0;
    bool ok = false;
    if (img_export_bgra(url, raw, ART_MAX, ART_MAX, &w, &h)) {
        size_t n = (size_t)w * h * 4;
        unsigned char *px = malloc(n);
        FILE *f = fopen(raw, "rb");
        if (px && f && fread(px, 1, n, f) == n) {
            for (size_t i = 0; i < n; i += 4) { unsigned char b = px[i]; px[i] = px[i + 2]; px[i + 2] = b; }
            ok = stbi_write_jpg(tmp, w, h, 4, px, 82) && rename(tmp, jpg) == 0;
        }
        if (f) fclose(f);
        free(px);
        unlink(raw);
    }
    free(url);
    SDL_SetAtomicInt(&art.done, ok ? 1 : -1);
    return 0;
}

/* the poster of what plays as a small JPEG; one at a time */
static void art_tick(void) {
    int d = SDL_GetAtomicInt(&art.done);
    if (art.busy && d) {
        art.busy = false;
        art.ok = d > 0;
        if (art.ok) art.gen++;
    }
    if (art.busy || !play.on || !poster[0] || !strcmp(poster, art.url)) return;
    snprintf(art.url, sizeof art.url, "%s", poster);
    art.ok = false;
    SDL_SetAtomicInt(&art.done, 0);
    char *u = str_dup(poster);
    SDL_Thread *t = SDL_CreateThread(art_thread, "phone-art", u);
    if (t) { SDL_DetachThread(t); art.busy = true; }
    else free(u);
}

/* the apps as JSON; made again every 2 s at most (installed, moved, another language) */
static const char *apps_json(void) {
    static char *js;
    static double next;
    double now = app_time();
    if (js && now < next) return js;
    next = now + 2;
    cJSON *a = cJSON_CreateArray();
    const NotaApp *p;
    for (int i = 0; (p = home_app_at(i)); i++) {
        if (!app_installed(p) || !p->open) continue;
        char c[8];
        snprintf(c, sizeof c, "%02x%02x%02x", p->c1.r, p->c1.g, p->c1.b);
        cJSON *o = cJSON_CreateObject();
        cJSON_AddStringToObject(o, "id", p->id);
        cJSON_AddStringToObject(o, "n", T(p->name));
        cJSON_AddStringToObject(o, "c", c);
        cJSON_AddItemToArray(a, o);
    }
    cJSON_free(js);
    js = cJSON_PrintUnformatted(a);
    cJSON_Delete(a);
    return js;
}

static bool watched(void) {
    static double next_stat, until;
    double now = app_time();
    if (now >= next_stat) {
        next_stat = now + 1;
        char p[512];
        struct stat st;
        snprintf(p, sizeof p, "%s/phone-watch", dir());
        if (stat(p, &st) == 0) {
            double age = difftime(time(NULL), st.st_mtime);
            if (age >= -5 && age < WATCH_FOR) until = now + WATCH_FOR - (age > 0 ? age : 0);
        }
    }
    return now < until;
}

static void write_state(const char *body) {
    char p[512], tmp[520];
    snprintf(p, sizeof p, "%s/phone-state.json", dir());
    snprintf(tmp, sizeof tmp, "%s.tmp", p);
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return;
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); return; }
    fprintf(f, "{\"g\":%d,%s\n", gen, body + 1); /* body starts with "{" */
    bool ok = fclose(f) == 0;
    if (ok) rename(tmp, p);
    else unlink(tmp);
}

void phone_state_tick(void) {
    static double next;
    if (last_json) { /* "phone/state" deletes the file when no phone has asked for a while: the next one gets it at once */
        char p[512];
        snprintf(p, sizeof p, "%s/phone-state.json", dir());
        if (access(p, F_OK)) { free(last_json); last_json = NULL; }
    }
    if (!watched()) {
        if (last_json) { free(last_json); last_json = NULL; } /* the next phone gets a fresh file at once */
        return;
    }
    double now = app_time();
    if (now < next) return;
    next = now + 0.1;
    art_tick();

    /* the position: written again only when it is not where the page would count it to */
    bool jump = false;
    if (play.on) {
        double expect = w_pos + (w_paused ? 0 : now - w_t);
        if (play.paused != w_paused || play.pos < expect - 2.5 || play.pos > expect + 2.5) jump = true;
    }

    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", cfg_get("device_name", "NotaTV"));
    char kt[128];
    bool pw;
    int kid = keyboard_info(kt, sizeof kt, &pw);
    if (kid) {
        cJSON *k = cJSON_AddObjectToObject(o, "kb");
        cJSON_AddNumberToObject(k, "id", kid);
        cJSON_AddStringToObject(k, "title", kt);
        cJSON_AddBoolToObject(k, "pw", pw);
    }
    cJSON *pl = NULL;
    if (play.on) {
        pl = cJSON_AddObjectToObject(o, "play");
        cJSON_AddStringToObject(pl, "t", play.title);
        cJSON_AddStringToObject(pl, "s", play.sub);
        cJSON_AddNumberToObject(pl, "dur", (int)play.dur);
        cJSON_AddBoolToObject(pl, "paused", play.paused);
        cJSON_AddBoolToObject(pl, "live", play.live);
        cJSON_AddBoolToObject(pl, "seek", !play.live && play.dur > 0);
        if (art.ok && !strcmp(poster, art.url)) cJSON_AddNumberToObject(pl, "art", art.gen);
        cJSON *tr = play_tracks && *play_tracks ? cJSON_Parse(play_tracks) : NULL;
        for (int i = 0; i < 2; i++) {
            const char *k = i ? "audio" : "sub";
            cJSON *l = cJSON_DetachItemFromObject(tr, k);
            if (cJSON_IsArray(l)) cJSON_AddItemToObject(pl, k, l);
            else cJSON_Delete(l);
        }
        cJSON_Delete(tr);
    }
    cJSON_AddNumberToObject(o, "timer", sleep_timer_left());
    const char *apps = apps_json();
    if (apps) cJSON_AddRawToObject(o, "apps", apps);
    if (cfg_int("android_mirror", 1)) cJSON_AddBoolToObject(o, "mirror", true);
    char *key = cJSON_PrintUnformatted(o); /* what is compared: everything but the position */
    if (key && (jump || !last_json || strcmp(key, last_json))) {
        if (pl) {
            cJSON_AddNumberToObject(pl, "pos", (int)play.pos);
            w_pos = play.pos;
            w_t = now;
            w_paused = play.paused;
        }
        char *js = cJSON_PrintUnformatted(o);
        if (js) {
            gen++;
            write_state(js);
            free(js);
        }
        free(last_json);
        last_json = key;
    } else free(key);
    cJSON_Delete(o);
}

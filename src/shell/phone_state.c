/* NotaTV shell - what the phone page may know about the TV (STATUS 135, the new phone page).
 *
 * The page asks the box (libexec/notatv/phone/state, a long poll of at most 20 s) and gets one small JSON:
 *   {"g":7,"name":"Stue","kb":{"id":3,"title":"Search","pw":false},"play":{"t":"Film","s":"S1 E2","pos":12,
 *    "dur":3600,"paused":false,"live":false}}
 * kb = the on-screen keyboard is open (the page then shows its own text field), play = something plays.
 * Never the text in the keyboard, never addresses or accounts.
 *
 * Nothing runs while no phone looks: the state handler touches <dir>/phone-watch on each request, and only while
 * that file is younger than 30 s is the JSON written (<dir>/phone-state.json, 0600, read by phone-agent as root).
 * Otherwise this is one stat() a second. The position is only written again when it jumps (seek, pause), the page
 * counts the seconds itself - so a playing film does not wake the phone every second.
 * <dir> is /run/notatv, TVSHELL_PHONE_DIR overrides it (PC tests with scripts/mocks/phone-mock.py). */
#include "tv.h"
#include "vendor/cJSON.h"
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

void phone_state_play_end(void) { play.on = false; }

static const char *dir(void) {
    const char *d = getenv("TVSHELL_PHONE_DIR");
    return d && *d ? d : "/run/notatv";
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
    }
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

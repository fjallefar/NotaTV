/* NotaTV app package "tesla" - the car view: a battery card, a place card with a dark map and four tiles, and a side
 * menu (Left on the first car, or Red) to choose what is shown (cfg tesla_f_<name>), and which cars are at the top
 * of the home screen (cfg tesla_home). Left/right change car (tabs at the top when there are several). */
#define _GNU_SOURCE
#include "tesla.h"
#include "vendor/cJSON.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define NO_ICON ((IconId)99) /* draw_icon draws nothing for it: a feature that is off */
#define WARN RGB(240, 120, 90)
#define GOOD RGB(90, 200, 120)

/* ---------- formatting ---------- */

const char *tm_ctx(const char *t) {
    const char *p = strchr(t, '|');
    return p ? p + 1 : t;
}
#define OPEN tm_ctx(T("door|Open"))

bool tm_true(const char *v) { return v && !strcmp(v, "true"); }
bool tm_has(const char *v) { return v && *v; }

const char *tm_num(char *buf, size_t n, const char *v, int d) {
    if (!tm_has(v)) { snprintf(buf, n, "-"); return buf; }
    snprintf(buf, n, "%.*f", d, atof(v));
    if (!strcmp(i18n_lang(), "da")) for (char *p = buf; *p; p++) if (*p == '.') *p = ',';
    return buf;
}

static const char *numf(char *buf, size_t n, double v, int d) {
    char t[32];
    snprintf(t, sizeof t, "%f", v);
    return tm_num(buf, n, t, d);
}

const char *tm_num_unit(char *buf, size_t n, const char *v, int d, const char *unit) {
    char t[48];
    if (!tm_has(v)) snprintf(buf, n, "-");
    else snprintf(buf, n, "%s %s", tm_num(t, sizeof t, v, d), unit);
    return buf;
}

/* "2026-11-02T14:32:10.123Z" -> local "14:32" (today) or "2/11 14:32" */
const char *tm_since(char *buf, size_t n, const char *iso) {
    buf[0] = 0;
    struct tm tm = {0};
    if (!tm_has(iso) || !strptime(iso, "%Y-%m-%dT%H:%M:%S", &tm)) return buf;
    time_t t = timegm(&tm), now = time(NULL);
    struct tm lt, ln;
    localtime_r(&t, &lt);
    localtime_r(&now, &ln);
    if (lt.tm_yday == ln.tm_yday && lt.tm_year == ln.tm_year) strftime(buf, n, "%H:%M", &lt);
    else snprintf(buf, n, "%d/%d %02d:%02d", lt.tm_mday, lt.tm_mon + 1, lt.tm_hour, lt.tm_min);
    return buf;
}

static const char *minutes_text(char *buf, size_t n, int m) {
    if (m <= 0) snprintf(buf, n, "-");
    else if (m < 60) snprintf(buf, n, T("%d min"), m);
    else snprintf(buf, n, T("%d h %d min"), m / 60, m % 60);
    return buf;
}

/* hours as a float ("1.25") -> "1 h 15 min" */
const char *tm_hours_text(char *buf, size_t n, const char *v) {
    if (!tm_has(v)) { snprintf(buf, n, "-"); return buf; }
    return minutes_text(buf, n, (int)lround(atof(v) * 60));
}

const char *tm_state_text(const TmCar *c) {
    const char *s = tm_get(c, "state");
    if (!strcmp(s, "charging")) return T("Charging");
    if (!strcmp(s, "driving")) return T("Driving");
    if (!strcmp(s, "asleep")) return T("Asleep");
    if (!strcmp(s, "offline")) return T("Offline");
    if (!strcmp(s, "suspended")) return T("Falling asleep");
    if (!strcmp(s, "updating")) return T("Installing a software update");
    if (!strcmp(s, "online")) return T("Parked");
    if (!strcmp(s, "start")) return T("Starting");
    return tm_has(s) ? s : T("Unknown");
}

Color tm_state_color(const TmCar *c) {
    const char *s = tm_get(c, "state");
    if (!strcmp(s, "charging")) return RGB(64, 196, 110);
    if (!strcmp(s, "driving")) return RGB(70, 150, 240);
    if (!strcmp(s, "updating")) return RGB(238, 170, 50);
    if (!strcmp(s, "asleep") || !strcmp(s, "offline") || !strcmp(s, "suspended")) return C_TEXT3;
    return C_TEXT2;
}

const char *tm_car_name(const TmCar *c) {
    const char *n = tm_get(c, "display_name");
    if (tm_has(n)) return n;
    const char *m = tm_get(c, "model");
    static char buf[32];
    if (tm_has(m)) { snprintf(buf, sizeof buf, "Model %s", m); return buf; }
    return "Tesla";
}

const char *tm_range(const TmCar *c) {
    const char *r = tm_get(c, "rated_battery_range_km");
    return tm_has(r) ? r : tm_get(c, "est_battery_range_km");
}

/* "MidnightSilver" -> "Midnight Silver", "Gemini19" -> "Gemini 19" */
static void split_words(char *out, size_t n, const char *in) {
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 2 < n; i++) {
        bool brk = i > 0 && ((isupper((unsigned char)in[i]) && islower((unsigned char)in[i - 1])) ||
                             (isdigit((unsigned char)in[i]) && isalpha((unsigned char)in[i - 1])));
        if (brk) out[o++] = ' ';
        out[o++] = in[i] == '_' ? ' ' : in[i];
    }
    out[o] = 0;
}

/* the paint as a color for the drawing (Tesla's names, e.g. PearlWhite, DeepBlue, MidnightCherryRed) */
Color tm_paint(const TmCar *c) {
    char l[64];
    snprintf(l, sizeof l, "%s", tm_get(c, "exterior_color"));
    for (char *p = l; *p; p++) *p = tolower((unsigned char)*p);
    if (strstr(l, "white")) return RGB(232, 234, 236);
    if (strstr(l, "black") || strstr(l, "obsidian")) return RGB(34, 35, 40);
    if (strstr(l, "blue")) return RGB(36, 72, 150);
    if (strstr(l, "cherry")) return RGB(110, 18, 30);
    if (strstr(l, "red")) return RGB(178, 24, 32);
    if (strstr(l, "midnight") || strstr(l, "stealth") || strstr(l, "grey") || strstr(l, "gray") || strstr(l, "pewter"))
        return RGB(84, 88, 96);
    if (strstr(l, "silver")) return RGB(168, 172, 178);
    return RGB(120, 124, 132);
}

/* ---------- features (cfg tesla_f_<key>) ---------- */

static const struct { const char *key, *label; bool def; } feats[TF_COUNT] = {
    [TF_CHARGING] = {"charging", N_("feature|Charging"), true},
    [TF_CURRENT] = {"current", N_("feature|Charge current"), true},
    [TF_CLIMATE] = {"climate", N_("feature|Climate"), true},
    [TF_TYRES] = {"tyres", N_("feature|Tyres"), true},
    [TF_SECURITY] = {"security", N_("feature|Locks and doors"), true},
    [TF_TOPVIEW] = {"topview", N_("feature|Car from above"), true},
    [TF_WHERE] = {"where", N_("feature|Where"), true},
    [TF_DRIVE] = {"drive", N_("feature|Gear and direction"), true},
    [TF_ROUTE] = {"route", N_("feature|Route"), true},
    [TF_MAP] = {"map", N_("feature|Map"), false},
    [TF_CAR] = {"car", N_("feature|Model and software"), true},
    [TF_DISPLAY] = {"display", N_("feature|Dog mode etc."), true},
    [TF_USABLE] = {"usable", N_("feature|Usable battery"), true},
};

static char feat_cfg[TF_COUNT][32];
static const char *feat_key(int f) {
    if (!feat_cfg[f][0]) snprintf(feat_cfg[f], sizeof feat_cfg[f], "tesla_f_%s", feats[f].key);
    return feat_cfg[f];
}
bool tm_feat(int f) { return cfg_int(feat_key(f), feats[f].def) != 0; }
static void feat_toggle(int f) {
    cfg_set_int(feat_key(f), !tm_feat(f));
    if (f == TF_MAP && tm_feat(f)) app_toast(T("The map comes from OpenStreetMap: their servers see roughly where the car is"));
}
void tm_feat_forget(void) { for (int f = 0; f < TF_COUNT; f++) cfg_unset(feat_key(f)); }

/* ---------- the cars at the top of the home screen (cfg tesla_home: unset = the first car, "none" = none) ---------- */

static int home_ids(int *ids, int max) {
    const char *v = cfg_get("tesla_home", "");
    int n = 0;
    if (!*v) return -1; /* automatic */
    for (const char *p = v; *p && n < max;) {
        char *e;
        long id = strtol(p, &e, 10);
        if (e == p) { p++; continue; }
        if (id > 0) ids[n++] = (int)id;
        p = e;
    }
    return n;
}

int tm_home_cars(const TmCar *cars, int n, const TmCar **out) {
    int ids[TM_HOME_MAX], k = home_ids(ids, TM_HOME_MAX), m = 0;
    if (k < 0) { if (n > 0) out[m++] = &cars[0]; return m; }
    for (int i = 0; i < k; i++)
        for (int j = 0; j < n; j++)
            if (cars[j].id == ids[i] && m < TM_HOME_MAX) out[m++] = &cars[j];
    return m;
}

static bool home_has(const TmCar *cars, int n, int id) {
    const TmCar *h[TM_HOME_MAX];
    int m = tm_home_cars(cars, n, h);
    for (int i = 0; i < m; i++) if (h[i]->id == id) return true;
    return false;
}

static void home_toggle(const TmCar *cars, int n, int id) {
    const TmCar *h[TM_HOME_MAX];
    int m = tm_home_cars(cars, n, h), ids[TM_HOME_MAX], k = 0;
    bool had = false;
    for (int i = 0; i < m; i++) {
        if (h[i]->id == id) had = true;
        else ids[k++] = h[i]->id;
    }
    if (!had) {
        if (k >= TM_HOME_MAX) { app_toast(T("At most %d cars at the top of the home screen"), TM_HOME_MAX); return; }
        ids[k++] = id;
    }
    char v[64] = "";
    for (int i = 0; i < k; i++) { size_t l = strlen(v); snprintf(v + l, sizeof v - l, "%s%d", i ? "," : "", ids[i]); }
    cfg_set("tesla_home", k ? v : "none");
}

/* ---------- drawing helpers ----------
 * The view is laid out for the UI's 1920x1080 (720p and 4K displays scale the whole picture): car tabs at the top
 * (more than one car), a battery card and a place card with a dark map, four tiles (charging, climate, locks and
 * doors, tyres) and one line about the car at the bottom. Everything fits on one screen. */

#define CARD_R 26
#define TILE_GAP 24
#define LEFT (SIDE_W + 48)
#define RIGHT (UI_W - 96)
#define LBL C_TEXT3
static float HERO_H = 340, TILE_H = 310; /* a little taller with one car (no tabs) */

static void panel(float x, float y, float w, float h) { fill_rrect(x, y, w, h, CARD_R, C_SURFACE); }

static void heading(float x, float y, const char *t) { text_draw(F_SEMI, 20, x, y, LBL, AL_LEFT, t); }

/* label on the left, value on the right (one line in a tile) */
static float row(float x, float y, float w, const char *label, const char *val, Color vc) {
    float vw = fminf(text_width(F_SEMI, 24, val), w * 0.62f);
    text_draw_clip(F_SEMI, 24, x + w, y, w * 0.62f, vc, AL_RIGHT, val);
    text_draw_clip(F_REG, 23, x, y + 1, w - vw - 14, C_TEXT2, AL_LEFT, label);
    return y + 34;
}
/* bad: 1 = "yes" is the one to notice (a door open), -1 = "no" is (not locked), 0 = neither */
static float row_bool(float x, float y, float w, const char *label, const char *v, const char *yes, const char *no, int bad) {
    if (!tm_has(v)) return row(x, y, w, label, "-", C_TEXT3);
    bool t = tm_true(v);
    return row(x, y, w, label, t ? yes : no, (bad > 0 && t) || (bad < 0 && !t) ? WARN : C_TEXT);
}

void tm_battery_bar(float x, float y, float w, float h, float pct, float limit, bool charging, float a) {
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    fill_rrect(x, y, w, h, h / 2, color_alpha(C_SURFACE2, a));
    Color c = pct <= 10 ? RGB(232, 72, 60) : pct <= 20 ? RGB(238, 170, 50) : charging ? RGB(64, 196, 110) : RGB(225, 228, 235);
    if (pct > 0) fill_rrect(x, y, fmaxf(h, w * pct / 100), h, h / 2, color_alpha(c, a));
    if (limit > 0 && limit < 100) fill_rect(x + w * limit / 100 - 2, y - h / 5, 4, h * 1.4f, color_alpha(C_TEXT2, a));
}

/* a pill: colored text on a faint background of the same color */
static float pill(float x, float y, const char *t, Color c, int size) {
    float w = text_width(F_SEMI, size, t) + size * 1.3f, h = size * 1.75f;
    fill_rrect(x, y, w, h, h / 2, color_alpha(c, 0.18f));
    text_draw(F_SEMI, size, x + size * 0.65f, y + size * 0.36f, c, AL_LEFT, t);
    return w;
}

/* center_display_state (Tesla's numbers) -> text; NULL = nothing worth showing */
static const char *display_text(const char *v, bool *special) {
    *special = false;
    if (!tm_has(v)) return NULL;
    switch (atoi(v)) {
    case 0: return T("Screen off");
    case 2: case 4: return T("Screen on");
    case 3: case 5: return T("Charging screen");
    case 6: return T("Ready to unlock");
    case 7: *special = true; return T("Sentry mode is on");
    case 8: *special = true; return T("Dog mode is on");
    case 9: *special = true; return T("Camp mode is on");
    default: return NULL;
    }
}

/* active_route: {"destination":..,"minutes_to_arrival":..,"miles_to_arrival":..,"energy_at_arrival":..,
   "traffic_minutes_delay":..}; false when there is no route */
typedef struct { char dest[160]; double minutes, km, energy, delay; bool has_energy; } Route;
static bool route_of(const TmCar *c, Route *r) {
    memset(r, 0, sizeof *r);
    cJSON *j = cJSON_Parse(tm_get(c, "active_route"));
    cJSON *d = cJSON_GetObjectItem(j, "destination");
    bool ok = cJSON_IsString(d) && d->valuestring[0];
    if (ok) {
        snprintf(r->dest, sizeof r->dest, "%s", d->valuestring);
        cJSON *v;
        if (cJSON_IsNumber(v = cJSON_GetObjectItem(j, "minutes_to_arrival"))) r->minutes = v->valuedouble;
        if (cJSON_IsNumber(v = cJSON_GetObjectItem(j, "miles_to_arrival"))) r->km = v->valuedouble * 1.609344;
        if (cJSON_IsNumber(v = cJSON_GetObjectItem(j, "energy_at_arrival"))) { r->energy = v->valuedouble; r->has_energy = true; }
        if (cJSON_IsNumber(v = cJSON_GetObjectItem(j, "traffic_minutes_delay"))) r->delay = v->valuedouble;
    } else if (tm_has(tm_get(c, "active_route_destination")) && !strchr(tm_get(c, "active_route"), '{')) {
        snprintf(r->dest, sizeof r->dest, "%s", tm_get(c, "active_route_destination")); /* older TeslaMate */
        ok = true;
    }
    cJSON_Delete(j);
    return ok;
}

static bool is_charging(const TmCar *c) { return !strcmp(tm_get(c, "state"), "charging"); }
static bool is_plugged(const TmCar *c) { return tm_true(tm_get(c, "plugged_in")) || is_charging(c); }
static const char *screen_text(const TmCar *c, bool *special) {
    *special = false;
    return tm_feat(TF_DISPLAY) ? display_text(tm_get(c, "center_display_state"), special) : NULL;
}
static const char *const tyre_warn[4] = {"tpms_soft_warning_fl", "tpms_soft_warning_fr", "tpms_soft_warning_rl", "tpms_soft_warning_rr"};
static bool tyre_warning(const TmCar *c) {
    for (int i = 0; i < 4; i++) if (tm_true(tm_get(c, tyre_warn[i]))) return true;
    return false;
}

/* what is open, as "Trunk, Driver's door" ("" = nothing; *known = TeslaMate says anything about doors) */
static void open_parts(const TmCar *c, char *t, size_t n) {
    bool fl = tm_true(tm_get(c, "driver_front_door_open")), rl = tm_true(tm_get(c, "driver_rear_door_open")),
         fr = tm_true(tm_get(c, "passenger_front_door_open")), rr = tm_true(tm_get(c, "passenger_rear_door_open"));
    bool any_door = tm_true(tm_get(c, "doors_open")) && !(fl || rl || fr || rr); /* older TeslaMate: only "a door" */
    const char *parts[9];
    int np = 0;
    if (fl || any_door) parts[np++] = any_door ? T("A door") : T("Driver's door");
    if (rl) parts[np++] = T("Rear left door");
    if (fr) parts[np++] = T("Passenger door");
    if (rr) parts[np++] = T("Rear right door");
    if (tm_true(tm_get(c, "frunk_open"))) parts[np++] = T("Frunk");
    if (tm_true(tm_get(c, "trunk_open"))) parts[np++] = T("Trunk");
    if (tm_true(tm_get(c, "windows_open"))) parts[np++] = T("Windows");
    if (tm_true(tm_get(c, "charge_port_door_open"))) parts[np++] = T("Charge port");
    t[0] = 0;
    for (int i = 0; i < np; i++) { size_t l = strlen(t); snprintf(t + l, n - l, "%s%s", i ? ", " : "", parts[i]); }
}

/* the car from above in its own paint, s = scale (1: 104 x 226): open doors, trunk, frunk, windows and the charge
   port in orange */
static void car_top(float cx, float top, float s, const TmCar *c, bool marks) {
    Color paint = tm_paint(c), edge = color_mix(paint, RGB(255, 255, 255), 0.25f), glass = RGB(20, 24, 32);
    float bw = 104 * s, bh = 226 * s, bx = cx - bw / 2;
    bool fl = tm_true(tm_get(c, "driver_front_door_open")), rl = tm_true(tm_get(c, "driver_rear_door_open")),
         fr = tm_true(tm_get(c, "passenger_front_door_open")), rr = tm_true(tm_get(c, "passenger_rear_door_open"));
    bool trunk = tm_true(tm_get(c, "trunk_open")), frunk = tm_true(tm_get(c, "frunk_open")),
         win = tm_true(tm_get(c, "windows_open")), port = tm_true(tm_get(c, "charge_port_door_open"));
    bool any_door = tm_true(tm_get(c, "doors_open")) && !(fl || rl || fr || rr);
    if (!marks) fl = rl = fr = rr = trunk = frunk = win = port = any_door = false;
    Color tyre = RGB(10, 10, 12);
    float ww = 14 * s, wh = 38 * s;
    fill_rrect(bx - 9 * s, top + 34 * s, ww, wh, 5 * s, tyre);
    fill_rrect(bx + bw - 5 * s, top + 34 * s, ww, wh, 5 * s, tyre);
    fill_rrect(bx - 9 * s, top + bh - 72 * s, ww, wh, 5 * s, tyre);
    fill_rrect(bx + bw - 5 * s, top + bh - 72 * s, ww, wh, 5 * s, tyre);
    fill_rrect(bx, top, bw, bh, 40 * s, paint);
    stroke_rrect(bx, top, bw, bh, 40 * s, 2, edge);
    fill_rrect(bx + 14 * s, top + 60 * s, bw - 28 * s, 114 * s, 19 * s, win ? color_mix(glass, WARN, 0.45f) : glass);
    fill_rect(bx + 14 * s, top + 110 * s, bw - 28 * s, 3 * s, color_alpha(paint, 0.9f));
    if (frunk) fill_rrect(bx + 16 * s, top - 24 * s, bw - 32 * s, 33 * s, 9 * s, WARN);
    if (trunk) fill_rrect(bx + 16 * s, top + bh - 9 * s, bw - 32 * s, 33 * s, 9 * s, WARN);
    float dy[2] = {top + 66 * s, top + 116 * s};
    bool left[2] = {fl, rl}, right[2] = {fr, rr};
    for (int i = 0; i < 2; i++) {
        if (left[i] || (any_door && i == 0)) fill_rrect(bx - 30 * s, dy[i], 26 * s, 43 * s, 5 * s, WARN);
        if (right[i]) fill_rrect(bx + bw + 4 * s, dy[i], 26 * s, 43 * s, 5 * s, WARN);
    }
    if (port) fill_circle(bx + 5 * s, top + bh - 40 * s, 7 * s, WARN);
}

static const char *compass(double deg) {
    static const char *const d[8] = {N_("compass|N"), N_("compass|NE"), N_("compass|E"), N_("compass|SE"),
                                     N_("compass|S"), N_("compass|SW"), N_("compass|W"), N_("compass|NW")};
    int i = (int)lround(fmod(fmod(deg, 360) + 360, 360) / 45) % 8;
    return tm_ctx(T(d[i]));
}

/* ---------- the battery card: level, range, charge limit, state, and the route while driving ---------- */

static void card_battery(float x, float y, float w, float h, const TmCar *c) {
    char b1[64], b2[64], b3[200];
    panel(x, y, w, h);
    float pct = atof(tm_get(c, "battery_level")), limit = atof(tm_get(c, "charge_limit_soc"));
    bool charging = is_charging(c);
    const char *bl = tm_get(c, "battery_level");
    float px = x + 40;
    float tw = text_draw(F_BOLD, 132, px - 4, y + 22, C_TEXT, AL_LEFT, tm_has(bl) ? tm_num(b1, sizeof b1, bl, 0) : "-");
    text_draw(F_SEMI, 52, px + tw + 8, y + 82, C_TEXT2, AL_LEFT, "%");
    /* range on the right */
    text_draw(F_BOLD, 52, x + w - 40, y + 46, C_TEXT, AL_RIGHT, tm_num_unit(b2, sizeof b2, tm_range(c), 0, "km"));
    /* "range  ·  Usable 63 %  ·  ideal 330 km" under it */
    snprintf(b3, sizeof b3, "%s", T("range"));
    if (tm_feat(TF_USABLE)) {
        const char *u = tm_get(c, "usable_battery_level"), *ir = tm_get(c, "ideal_battery_range_km");
        size_t l = strlen(b3);
        if (tm_has(u)) { snprintf(b3 + l, sizeof b3 - l, "  ·  "); l = strlen(b3); snprintf(b3 + l, sizeof b3 - l, T("Usable %s %%"), tm_num(b1, sizeof b1, u, 0)); }
        l = strlen(b3);
        if (tm_has(ir)) snprintf(b3 + l, sizeof b3 - l, "  ·  %s %s", T("ideal"), tm_num_unit(b2, sizeof b2, ir, 0, "km"));
    }
    text_draw(F_REG, 22, x + w - 40, y + 112, C_TEXT3, AL_RIGHT, b3);
    /* the bar with the charge limit */
    float by = y + 168;
    tm_battery_bar(px, by, w - 80, 24, pct, limit, charging, 1);
    if (limit > 0) {
        snprintf(b3, sizeof b3, T("Charge limit %s %%"), tm_num(b1, sizeof b1, tm_get(c, "charge_limit_soc"), 0));
        text_draw(F_REG, 21, x + w - 40, by + 36, C_TEXT3, AL_RIGHT, b3);
    }
    /* the state: a pill, since when, and Dog/Camp/Sentry */
    float sy = by + 62;
    Color sc = tm_state_color(c);
    if (sc.r == C_TEXT3.r && sc.g == C_TEXT3.g) sc = C_TEXT2;
    char st[200];
    const char *s = tm_get(c, "state");
    if (!strcmp(s, "driving") && tm_has(tm_get(c, "speed")))
        snprintf(st, sizeof st, "%s  ·  %s", tm_state_text(c), tm_num_unit(b2, sizeof b2, tm_get(c, "speed"), 0, "km/h"));
    else if (charging && tm_has(tm_get(c, "charger_power")))
        snprintf(st, sizeof st, "%s  ·  %s", tm_state_text(c), tm_num_unit(b2, sizeof b2, tm_get(c, "charger_power"), 0, "kW"));
    else snprintf(st, sizeof st, "%s", tm_state_text(c));
    float sx = px + pill(px, sy, st, sc, 26) + 18;
    const char *since = tm_since(b1, sizeof b1, tm_get(c, "since"));
    if (*since) {
        snprintf(b3, sizeof b3, T("since %s"), since);
        sx += text_draw(F_REG, 24, sx, sy + 10, C_TEXT3, AL_LEFT, b3) + 18;
    }
    bool special;
    const char *ds = screen_text(c, &special);
    if (ds && special) pill(sx, sy, ds, RGB(250, 190, 90), 22);
    /* on the way: destination, arrival, distance, battery at arrival, traffic */
    Route r;
    if (tm_feat(TF_ROUTE) && route_of(c, &r)) {
        float ry = sy + 60, rx = px;
        fill_rect(px, ry - 12, w - 80, 1, RGBA(255, 255, 255, 18));
        rx += text_draw(F_SEMI, 24, rx, ry, RGB(110, 170, 250), AL_LEFT, T("ON THE WAY")) + 16;
        rx += text_draw_clip(F_SEMI, 26, rx, ry - 2, (w - 80) * 0.34f, C_TEXT, AL_LEFT, r.dest) + 22;
        char t[240] = "";
        if (r.minutes > 0) {
            time_t eta = time(NULL) + (time_t)(r.minutes * 60);
            struct tm lt;
            localtime_r(&eta, &lt);
            char clk[16];
            strftime(clk, sizeof clk, "%H:%M", &lt);
            snprintf(t, sizeof t, T("Arrives %s"), clk);
        }
        if (r.km > 0) { size_t l = strlen(t); snprintf(t + l, sizeof t - l, "%s%s km", l ? "  ·  " : "", numf(b2, sizeof b2, r.km, r.km < 10 ? 1 : 0)); }
        if (r.has_energy) {
            size_t l = strlen(t);
            char e[64];
            snprintf(e, sizeof e, T("%s %% at arrival"), numf(b1, sizeof b1, r.energy, 0));
            snprintf(t + l, sizeof t - l, "%s%s", l ? "  ·  " : "", e);
        }
        if (r.delay >= 1) {
            size_t l = strlen(t);
            char e[64];
            snprintf(e, sizeof e, T("+%s traffic"), minutes_text(b1, sizeof b1, (int)lround(r.delay)));
            snprintf(t + l, sizeof t - l, "%s%s", l ? "  ·  " : "", e);
        }
        text_draw_clip(F_REG, 22, rx, ry + 2, x + w - 40 - rx, C_TEXT2, AL_LEFT, t);
    }
}

/* ---------- the place card: a dark map (when it is on) with the place on top ---------- */

/* OpenStreetMap's tiles, zoom 15, drawn faint on the dark card: a calm, dark map that suits the view (dark tile
   services all need an account or a key) */
static bool map_tiles(float x, float y, float w, float h, double lat, double lon) {
    const int z = 15;
    double n = 1 << z, xt = (lon + 180) / 360 * n, lr = lat * M_PI / 180;
    double yt = (1 - asinh(tan(lr)) / M_PI) / 2 * n;
    float cx = x + w / 2, cy = y + h * 0.42f; /* the car a little above the middle: the text is at the bottom */
    int tx0 = (int)floor(xt - (cx - x) / 256.0), tx1 = (int)floor(xt + (x + w - cx) / 256.0);
    int ty0 = (int)floor(yt - (cy - y) / 256.0), ty1 = (int)floor(yt + (y + h - cy) / 256.0);
    bool all = true;
    for (int ty = ty0; ty <= ty1; ty++)
        for (int tx = tx0; tx <= tx1; tx++) {
            if (ty < 0 || ty >= (int)n) continue;
            int wx = ((tx % (int)n) + (int)n) % (int)n;
            char url[128];
            snprintf(url, sizeof url, "https://tile.openstreetmap.org/%d/%d/%d.png", z, wx, ty);
            all &= img_draw(img_get(url), cx + (float)((tx - xt) * 256), cy + (float)((ty - yt) * 256), 256, 256, 0, 0.32f);
        }
    /* the car: a soft ring and a dot in Tesla red */
    fill_circle(cx, cy, 30, RGBA(214, 32, 40, 50));
    fill_circle(cx, cy, 14, RGB(255, 255, 255));
    fill_circle(cx, cy, 10, RGB(214, 32, 40));
    return all;
}

static void card_place(float x, float y, float w, float h, const TmCar *c) {
    char b1[48], b2[48], t[200];
    const char *lat = tm_get(c, "latitude"), *lon = tm_get(c, "longitude");
    bool loc = tm_has(lat) && tm_has(lon), map = loc && tm_feat(TF_MAP);
    panel(x, y, w, h);
    if (map) { /* inset in the card, so the card keeps its round corners */
        float m = 8;
        clip_push(x + m, y + m, w - 2 * m, h - 2 * m);
        fill_rect(x + m, y + m, w - 2 * m, h - 2 * m, RGB(12, 14, 19));
        bool all = map_tiles(x + m, y + m, w - 2 * m, h - 2 * m, atof(lat), atof(lon));
        fill_vgrad(x + m, y + h * 0.45f, w - 2 * m, h * 0.55f - m, RGBA(22, 24, 30, 0), RGBA(22, 24, 30, 245));
        if (!all) draw_spinner(x + 40, y + 40, 12, C_TEXT2);
        clip_pop();
        text_draw(F_REG, 15, x + w - 22, y + 22, RGBA(255, 255, 255, 150), AL_RIGHT, "© OpenStreetMap");
    } else {
        heading(x + 30, y + 26, T("WHERE"));
    }
    /* the place at the bottom */
    const char *geo = tm_get(c, "geofence");
    float ty = map ? y + h - 128 : y + 72; /* without the map: at the top, under the heading */
    text_draw_clip(F_BOLD, 36, x + 30, ty, w - 60, C_TEXT, AL_LEFT, tm_has(geo) ? geo : loc ? T("No saved place") : T("Unknown place"));
    ty += 50;
    t[0] = 0;
    if (!strcmp(tm_get(c, "state"), "driving")) {
        snprintf(t, sizeof t, "%s  ·  %s", tm_num_unit(b1, sizeof b1, tm_get(c, "speed"), 0, "km/h"),
                 tm_num_unit(b2, sizeof b2, tm_get(c, "power"), 0, "kW"));
    } else if (loc) snprintf(t, sizeof t, "%.5f, %.5f", atof(lat), atof(lon));
    if (t[0]) text_draw_clip(F_REG, 22, x + 30, ty, w - 60, C_TEXT2, AL_LEFT, t);
    ty += 34;
    if (tm_feat(TF_DRIVE)) {
        t[0] = 0;
        const char *g = tm_get(c, "shift_state"), *hd = tm_get(c, "heading"), *el = tm_get(c, "elevation");
        if (tm_has(g)) snprintf(t, sizeof t, "%s %s", T("Gear"), g);
        if (tm_has(hd)) { size_t l = strlen(t); snprintf(t + l, sizeof t - l, "%s%s %d°", l ? "  ·  " : "", compass(atof(hd)), atoi(hd)); }
        if (tm_has(el)) { size_t l = strlen(t); snprintf(t + l, sizeof t - l, "%s%s", l ? "  ·  " : "", tm_num_unit(b1, sizeof b1, el, 0, "m")); }
        if (t[0]) text_draw_clip(F_REG, 20, x + 30, ty, w - 60, C_TEXT3, AL_LEFT, t);
    }
}

/* ---------- the four tiles ---------- */

/* a tile: heading, a big value with a line under it; returns the y where its rows start */
static float tile(float x, float y, float w, const char *title, const char *big, Color bc, const char *sub, Color sc) {
    panel(x, y, w, TILE_H);
    heading(x + 28, y + 24, title);
    text_draw_clip(F_BOLD, 40, x + 28, y + 56, w - 56, bc, AL_LEFT, big);
    if (sub && *sub) text_draw_clip(F_REG, 22, x + 28, y + 108, w - 56, sc, AL_LEFT, sub);
    return y + 146;
}

static void tile_charging(float x, float y, float w, const TmCar *c) {
    char b1[48], b2[64], sub[96];
    bool charging = is_charging(c), plugged = is_plugged(c);
    const char *big;
    Color bc = C_TEXT;
    sub[0] = 0;
    if (charging) {
        big = tm_num_unit(b2, sizeof b2, tm_get(c, "charger_power"), 0, "kW");
        bc = RGB(64, 196, 110);
        snprintf(sub, sizeof sub, "%s %s", T("Full in"), tm_hours_text(b1, sizeof b1, tm_get(c, "time_to_full_charge")));
    } else if (plugged) {
        big = T("Plugged in");
        snprintf(sub, sizeof sub, "%s", T("Plugged in, not charging"));
    } else {
        big = T("Not plugged in");
        bc = C_TEXT2;
        const char *sch = tm_get(c, "scheduled_charging_start_time");
        if (tm_has(sch)) snprintf(sub, sizeof sub, "%s %s", T("Scheduled start"), tm_since(b1, sizeof b1, sch));
    }
    float ix = x + 28, iw = w - 56, ly = tile(x, y, w, T("CHARGING"), big, bc, sub, C_TEXT2);
    if (plugged) {
        ly = row(ix, ly, iw, T("Added"), tm_num_unit(b1, sizeof b1, tm_get(c, "charge_energy_added"), 1, "kWh"), C_TEXT);
        const char *a = tm_get(c, "charger_actual_current"), *ph = tm_get(c, "charger_phases");
        if (tm_has(a)) {
            if (tm_has(ph) && atoi(ph) > 1) snprintf(b2, sizeof b2, "%s A × %d", tm_num(b1, sizeof b1, a, 0), atoi(ph));
            else snprintf(b2, sizeof b2, "%s A", tm_num(b1, sizeof b1, a, 0));
            ly = row(ix, ly, iw, T("Current"), b2, C_TEXT);
        }
        ly = row(ix, ly, iw, T("Voltage"), tm_num_unit(b1, sizeof b1, tm_get(c, "charger_voltage"), 0, "V"), C_TEXT);
    }
    if (tm_feat(TF_CURRENT) && tm_has(tm_get(c, "charge_current_request")) && ly <= y + TILE_H - 62) {
        const char *rq = tm_get(c, "charge_current_request"), *rqm = tm_get(c, "charge_current_request_max");
        char m[24];
        if (tm_has(rqm)) snprintf(b2, sizeof b2, "%s / %s A", tm_num(b1, sizeof b1, rq, 0), tm_num(m, sizeof m, rqm, 0));
        else snprintf(b2, sizeof b2, "%s A", tm_num(b1, sizeof b1, rq, 0));
        ly = row(ix, ly, iw, tm_ctx(T("charging|Requested")), b2, C_TEXT);
    }
    if (ly < y + TILE_H - 40) row_bool(ix, ly, iw, T("Charge port"), tm_get(c, "charge_port_door_open"), OPEN, T("Closed"), 0);
}

static void tile_climate(float x, float y, float w, const TmCar *c) {
    char b1[48];
    const char *on = tm_get(c, "is_climate_on");
    const char *sub = tm_has(tm_get(c, "inside_temp")) ? T("Inside") : "";
    float ix = x + 28, iw = w - 56;
    float ly = tile(x, y, w, T("CLIMATE"), tm_num_unit(b1, sizeof b1, tm_get(c, "inside_temp"), 1, "°C"), C_TEXT, sub, C_TEXT2);
    ly = row(ix, ly, iw, T("Outside"), tm_num_unit(b1, sizeof b1, tm_get(c, "outside_temp"), 1, "°C"), C_TEXT);
    row(ix, ly, iw, T("Climate"), tm_true(tm_get(c, "is_preconditioning")) ? T("Preconditioning") : !tm_has(on) ? "-" :
        tm_true(on) ? T("On") : T("Off"), C_TEXT);
}

static void tile_locks(float x, float y, float w, const TmCar *c) {
    char open[200], sub[240];
    open_parts(c, open, sizeof open);
    const char *lk = tm_get(c, "locked");
    const char *big = !tm_has(lk) ? "-" : tm_true(lk) ? T("Locked") : T("Unlocked");
    Color bc = !tm_has(lk) ? C_TEXT3 : tm_true(lk) ? RGB(64, 196, 110) : WARN;
    if (open[0]) snprintf(sub, sizeof sub, T("Open: %s"), open);
    else snprintf(sub, sizeof sub, "%s", tm_has(tm_get(c, "doors_open")) ? T("Everything is closed") : "");
    bool top = tm_feat(TF_TOPVIEW);
    float dw = top ? 104 : 0; /* room for the car (and its open doors) on the right */
    panel(x, y, w, TILE_H);
    heading(x + 28, y + 24, T("LOCKS AND DOORS"));
    text_draw_clip(F_BOLD, 40, x + 28, y + 56, w - 56 - dw, bc, AL_LEFT, big);
    text_draw_wrap(F_REG, 22, x + 28, y + 108, w - 56 - dw, 2, 28, open[0] ? WARN : C_TEXT2, sub);
    float ix = x + 28, iw = w - 56, ly = y + 192;
    ly = row_bool(ix, ly, iw, T("Sentry mode"), tm_get(c, "sentry_mode"), T("On"), T("Off"), 0);
    ly = row_bool(ix, ly, iw, T("Someone in the car"), tm_get(c, "is_user_present"), T("Yes"), T("No"), 0);
    bool special;
    const char *ds = screen_text(c, &special);
    if (ds) row(ix, ly, iw, T("Screen"), ds, special ? RGB(250, 190, 90) : C_TEXT);
    if (top) car_top(x + w - 28 - 34, y + 66, 0.5f, c, true);
}

static void tile_tyres(float x, float y, float w, const TmCar *c) {
    static const char *const pk[4] = {"tpms_pressure_fl", "tpms_pressure_fr", "tpms_pressure_rl", "tpms_pressure_rr"};
    char b1[32];
    bool warn = tyre_warning(c);
    bool any = false;
    for (int i = 0; i < 4; i++) any |= tm_has(tm_get(c, pk[i]));
    panel(x, y, w, TILE_H);
    heading(x + 28, y + 24, T("TYRES (BAR)"));
    text_draw_clip(F_BOLD, 40, x + 28, y + 56, w - 56, warn ? WARN : any ? C_TEXT : C_TEXT3, AL_LEFT,
                   warn ? T("Check the pressure") : any ? T("Pressure OK") : "-");
    /* the four pressures around a small car */
    float cx = x + w / 2, top = y + 128;
    car_top(cx, top, 0.6f, c, false);
    for (int i = 0; i < 4; i++) {
        bool wi = tm_true(tm_get(c, tyre_warn[i]));
        float tx = i % 2 ? cx + 62 : cx - 62, ty = top + (i / 2 ? 98 : 14);
        text_draw(F_SEMI, 30, tx, ty, wi ? WARN : C_TEXT, i % 2 ? AL_LEFT : AL_RIGHT, tm_num(b1, sizeof b1, tm_get(c, pk[i]), 1));
    }
}

/* one line about the car at the bottom: model, paint, wheels, odometer, software, and an update / a health warning */
static void car_line(float x, float y, float w, const TmCar *c) {
    char t[400] = "", b1[48], b3[160];
    const char *model = tm_get(c, "model"), *trim = tm_get(c, "trim_badging");
    if (tm_has(model)) snprintf(t, sizeof t, tm_has(trim) ? "Model %s %s" : "Model %s", model, trim);
    const char *keys[3] = {"exterior_color", "wheel_type", "spoiler_type"};
    for (int i = 0; i < 3; i++) {
        const char *v = tm_get(c, keys[i]);
        if (!tm_has(v) || !strcmp(v, "None")) continue;
        split_words(b3, sizeof b3, v);
        size_t l = strlen(t);
        snprintf(t + l, sizeof t - l, "%s%s", l ? "  ·  " : "", b3);
    }
    const char *odo = tm_get(c, "odometer"), *ver = tm_get(c, "version");
    if (tm_has(odo)) { size_t l = strlen(t); snprintf(t + l, sizeof t - l, "%s%s", l ? "  ·  " : "", tm_num_unit(b1, sizeof b1, odo, 0, "km")); }
    if (tm_has(ver)) { size_t l = strlen(t); snprintf(t + l, sizeof t - l, "%s%s %s", l ? "  ·  " : "", T("Software"), ver); }
    float px = x + w;
    const char *hl = tm_get(c, "healthy");
    if (tm_has(hl) && !tm_true(hl)) {
        float pw = text_width(F_SEMI, 20, T("TeslaMate reports a problem")) + 26;
        px -= pw;
        pill(px, y - 6, T("TeslaMate reports a problem"), WARN, 20);
        px -= 14;
    }
    if (tm_true(tm_get(c, "update_available"))) {
        const char *uv = tm_get(c, "update_version");
        snprintf(b3, sizeof b3, "%s %s", T("Update ready"), tm_has(uv) ? uv : "");
        float pw = text_width(F_SEMI, 20, b3) + 26;
        px -= pw;
        pill(px, y - 6, b3, GOOD, 20);
        px -= 14;
    }
    text_draw_clip(F_REG, 22, x, y, px - x - 10, C_TEXT3, AL_LEFT, t);
}

/* ---------- the car tabs (more than one car): paint, name, battery and state ---------- */

static void car_tabs(float x, float y, const TmCar *cars, int n, int sel) {
    char b1[24], t[120];
    for (int i = 0; i < n; i++) {
        const TmCar *c = &cars[i];
        snprintf(t, sizeof t, "%s %%", tm_num(b1, sizeof b1, tm_get(c, "battery_level"), 0));
        float nw = text_width(F_SEMI, 26, tm_car_name(c)), bw = text_width(F_REG, 22, t);
        float w = 22 + 20 + 14 + nw + 16 + bw + 14 + 10 + 22, h = 58;
        bool on = i == sel;
        float f = focus_amt(&cars[i], on);
        fill_rrect(x, y, w, h, h / 2, on ? RGB(240, 242, 246) : RGBA(255, 255, 255, (uint8_t)(18 + 10 * f)));
        Color paint = tm_paint(c);
        fill_circle(x + 22 + 10, y + h / 2, 10, paint);
        stroke_rrect(x + 22, y + h / 2 - 10, 20, 20, 10, 1.5f, on ? RGBA(0, 0, 0, 60) : RGBA(255, 255, 255, 80));
        float tx = x + 22 + 20 + 14;
        text_draw(F_SEMI, 26, tx, y + 14, on ? RGB(16, 16, 20) : C_TEXT, AL_LEFT, tm_car_name(c));
        tx += nw + 16;
        text_draw(F_REG, 22, tx, y + 18, on ? RGB(70, 72, 80) : C_TEXT2, AL_LEFT, t);
        tx += bw + 14;
        fill_circle(tx + 5, y + h / 2, 5, tm_state_color(c));
        x += w + 14;
    }
}

/* the whole car view from y; returns the bottom */
static float layout_draw(const TmCar *c, float y) {
    float W = RIGHT - LEFT;
    bool place = tm_feat(TF_WHERE) || tm_feat(TF_MAP);
    float pw = place ? 560 : 0, bw = W - pw - (place ? TILE_GAP : 0);
    card_battery(LEFT, y, bw, HERO_H, c);
    if (place) card_place(LEFT + bw + TILE_GAP, y, pw, HERO_H, c);
    y += HERO_H + TILE_GAP;
    typedef void (*TileFn)(float, float, float, const TmCar *);
    TileFn tiles[4];
    int nt = 0;
    if (tm_feat(TF_CHARGING)) tiles[nt++] = tile_charging;
    if (tm_feat(TF_CLIMATE)) tiles[nt++] = tile_climate;
    if (tm_feat(TF_SECURITY) || tm_feat(TF_TOPVIEW)) tiles[nt++] = tile_locks;
    if (tm_feat(TF_TYRES)) tiles[nt++] = tile_tyres;
    if (nt) {
        float tw = (W - (nt - 1) * TILE_GAP) / nt;
        for (int i = 0; i < nt; i++) tiles[i](LEFT + i * (tw + TILE_GAP), y, tw, c);
        y += TILE_H + TILE_GAP;
    }
    if (tm_feat(TF_CAR)) { car_line(LEFT + 4, y + 6, W - 8, c); y += 40; }
    return y;
}

/* ---------- the side menu ---------- */

enum { P_MAIN, P_FEATS, P_HOME };

static TmCar vbuf[TM_MAX_CARS]; /* the screen's copy (main thread only) */

static void side_build(TView *v, const TmCar *cars, int n) {
    side_clear(&v->side);
    v->side.active = -1;
    if (v->page == P_MAIN) { /* the car is chosen with the tabs (left/right), not here */
        v->it_feats = side_add(&v->side, T("What is shown"), ICON_GEAR, false);
        v->it_home = side_add(&v->side, T("On the home screen"), ICON_TV, false);
        v->it_server = side_add(&v->side, T("Change server"), ICON_SEARCH, false);
    } else if (v->page == P_FEATS) {
        side_add(&v->side, T("Back"), ICON_BACK, false);
        for (int f = 0; f < TF_COUNT; f++) side_add(&v->side, tm_ctx(T(feats[f].label)), tm_feat(f) ? ICON_CHECK : NO_ICON, f == 0);
    } else {
        side_add(&v->side, T("Back"), ICON_BACK, false);
        for (int i = 0; i < n; i++)
            side_add(&v->side, tm_car_name(&cars[i]), home_has(cars, n, cars[i].id) ? ICON_CHECK : NO_ICON, i == 0);
        if (!n) side_add(&v->side, T("No cars yet"), NO_ICON, true);
    }
    snprintf(v->side.subtitle, sizeof v->side.subtitle, "%s",
             v->page == P_FEATS ? T("OK turns it on or off") : v->page == P_HOME ? T("Up to 3 cars at the top") : "");
}

void view_init(TView *v) {
    side_init(&v->side, "Tesla", ICON_POWER, RGB(214, 32, 40));
    v->page = P_MAIN;
    v->car = 0;
    v->scroll = v->scroll_to = 0;
    v->opened = app_time();
}

void view_update(TView *v, float dt) {
    int n = tm_cars(vbuf, TM_MAX_CARS);
    if (!v->side.open && v->side.t < 0.05f && v->page != P_MAIN) v->page = P_MAIN;
    int keep = v->side.sel;
    side_build(v, vbuf, n);
    v->side.sel = keep;
    side_update(&v->side, dt);
    v->scroll = anim_to(v->scroll, v->scroll_to, dt, 14);
}

static void draw_status(TmState st, bool known) {
    char t[300];
    const char *s = "";
    switch (st) {
    case TM_LIVE: s = T("Live from TeslaMate"); break;
    case TM_CONNECTING: s = T("Connecting to TeslaMate…"); break;
    case TM_AUTH: s = T("The server refused the username or password"); break;
    case TM_UNREACHABLE: s = known ? T("Can't reach the server - showing what was last known") : T("Can't reach the server"); break;
    default: break;
    }
    snprintf(t, sizeof t, "%s  ·  %s", s, cfg_get("tesla_host", ""));
    Color c = st == TM_LIVE ? RGB(64, 196, 110) : st == TM_CONNECTING ? C_TEXT3 : RGB(238, 150, 60);
    fill_circle(LEFT + 9, 131, 7, c);
    text_draw(F_REG, 24, LEFT + 26, 118, C_TEXT3, AL_LEFT, t);
}

void view_draw(TView *v) {
    int n = tm_cars(vbuf, TM_MAX_CARS);
    TmState st = tm_state();
    if (v->car >= n) v->car = n > 0 ? n - 1 : 0;
    const TmCar *c = n ? &vbuf[v->car] : NULL;
    text_draw(F_TITLE, 44, LEFT, 56, C_TEXT, AL_LEFT, c ? tm_car_name(c) : "Tesla");
    draw_topbar(NULL);
    draw_status(st, n > 0);
    if (c) {
        float y = 172;
        HERO_H = 372;
        TILE_H = 340;
        if (n > 1) { car_tabs(LEFT, 160, vbuf, n, v->car); y = 244; HERO_H = 340; TILE_H = 310; }
        layout_draw(c, y);
        if (n > 1) draw_hint(LEFT, 1004, "◀ ▶", T("Change car - left on the first car opens the menu"));
        else draw_hint(LEFT, 1004, "◀", T("Menu: car, what is shown, home screen"));
    } else {
        if (st == TM_AUTH)
            draw_empty(T("Login refused"), T("The MQTT server did not accept the username or password. Press left to open the menu and choose the server again."));
        else if (st == TM_UNREACHABLE)
            draw_empty(T("Can't reach the server"), T("Check that the machine running TeslaMate is on and that its MQTT port (1883) can be reached from the network. NotaTV keeps trying."));
        else if (st == TM_LIVE && app_time() - v->opened > 5)
            draw_empty(T("No data from TeslaMate"), T("Connected, but TeslaMate has sent nothing yet. Check that MQTT is turned on in TeslaMate (it is by default)."));
        else draw_spinner(UI_W / 2, 480, 30, C_TEXT2);
        draw_hint(LEFT, 1004, "◀", T("Menu"));
    }
    side_draw(&v->side);
}


/* returns VIEW_SERVER when the user wants another server, VIEW_CLOSE on Back, else 0 */
int view_input(TView *v, const InputEvent *ev) {
    int n = tm_cars(vbuf, TM_MAX_CARS);
    if (v->side.open) {
        if (ev->a == A_BACK && v->page != P_MAIN) { v->page = P_MAIN; v->side.sel = 0; return 0; }
        int act;
        if (!side_input(&v->side, ev, &act)) return ev->a == A_HOME ? -1 : 0;
        if (act < 0) return 0;
        if (v->page == P_MAIN) {
            if (act == v->it_feats || act == v->it_home) {
                v->page = act == v->it_feats ? P_FEATS : P_HOME;
                side_build(v, vbuf, n);
                v->side.open = true;
                v->side.sel = 1;
            } else if (act == v->it_server) return VIEW_SERVER;
        } else {
            side_build(v, vbuf, n);
            v->side.open = true; /* stays open: turn several on or off */
            v->side.sel = act;
            if (act == 0) { v->page = P_MAIN; v->side.sel = 0; }
            else if (v->page == P_FEATS && act - 1 < TF_COUNT) feat_toggle(act - 1);
            else if (v->page == P_HOME && act - 1 < n) home_toggle(vbuf, n, vbuf[act - 1].id);
        }
        return 0;
    }
    switch (ev->a) {
    case A_RIGHT: /* the next car (the tabs at the top) */
        if (n > 1 && v->car < n - 1) v->car++;
        return 0;
    case A_LEFT:
        if (n > 1 && v->car > 0) { v->car--; return 0; }
        /* left on the first car opens the menu */
        __attribute__((fallthrough));
    case A_MENU:
        v->page = P_MAIN;
        side_build(v, vbuf, n);
        side_open(&v->side);
        if (v->side.sel < 0) v->side.sel = 0; /* older NotaTV: side_open could pick item -1 */
        return 0;
    case A_BACK: return VIEW_CLOSE;
    case A_HOME: return -1;
    default: return 0;
    }
}

/* ---------- the top of the home screen: up to 3 small cars ---------- */

static TmCar hbuf[TM_MAX_CARS];

void tm_home_overlay(void) {
    Screen *t = app_top();
    if (!t || !t->name || strcmp(t->name, "home")) return;
    int n = tm_cars(hbuf, TM_MAX_CARS);
    const TmCar *cs[TM_HOME_MAX];
    int m = tm_home_cars(hbuf, n, cs);
    if (!m) return;
    float a = tm_state() == TM_LIVE ? 1 : 0.6f;
    char l1[TM_HOME_MAX][64], l2[TM_HOME_MAX][120], b1[24], b2[32];
    float wd[TM_HOME_MAX], total = 0;
    for (int i = 0; i < m; i++) {
        snprintf(l1[i], sizeof l1[i], "%s %%  ·  %s", tm_num(b1, sizeof b1, tm_get(cs[i], "battery_level"), 0),
                 tm_num_unit(b2, sizeof b2, tm_range(cs[i]), 0, "km"));
        snprintf(l2[i], sizeof l2[i], "%s", tm_car_name(cs[i]));
        float w1 = text_width(F_SEMI, 20, l1[i]),
              w2 = text_width(F_REG, 16, l2[i]) + text_width(F_REG, 16, tm_state_text(cs[i])) + 24;
        float tw = w1 > w2 ? w1 : w2;
        if (tw > 230) tw = 230;
        wd[i] = 16 + 30 + 12 + tw + 18;
        total += wd[i] + (i ? 12 : 0);
    }
    /* in the top bar between the date and the network icon / key hint */
    float right = UI_W - 310 - 36 - text_width(F_REG, 22, T("Move app")) - 28, y = 50, h = 58;
    float x = app_overlay_place ? app_overlay_place(right, total) : right - total; /* not on top of Music's "Now playing" */
    for (int i = 0; i < m; i++) {
        const TmCar *c = cs[i];
        fill_rrect(x, y, wd[i], h, h / 2, RGBA(18, 20, 28, (uint8_t)(205 * a)));
        stroke_rrect(x, y, wd[i], h, h / 2, 1, RGBA(255, 255, 255, (uint8_t)(22 * a)));
        /* a small battery */
        float bx = x + 16, by = y + 15, pct = atof(tm_get(c, "battery_level"));
        bool chg = !strcmp(tm_get(c, "state"), "charging");
        stroke_rrect(bx, by, 26, 14, 3, 1.5f, color_alpha(C_TEXT2, a));
        fill_rect(bx + 26, by + 4, 3, 6, color_alpha(C_TEXT2, a));
        Color fc = pct <= 10 ? RGB(232, 72, 60) : pct <= 20 ? RGB(238, 170, 50) : chg ? RGB(64, 196, 110) : RGB(225, 228, 235);
        if (pct > 0) fill_rrect(bx + 2.5f, by + 2.5f, fmaxf(2, 21 * fminf(pct, 100) / 100), 9, 1.5f, color_alpha(fc, a));
        float tx = bx + 30 + 12;
        text_draw_clip(F_SEMI, 20, tx, y + 8, 230, color_alpha(C_TEXT, a), AL_LEFT, l1[i]);
        float nw = text_draw_clip(F_REG, 16, tx, y + 33, 150, color_alpha(C_TEXT3, a), AL_LEFT, l2[i]);
        fill_circle(tx + nw + 10, y + 42, 3.5f, color_alpha(tm_state_color(c), a));
        Color sc = tm_state_color(c);
        text_draw_clip(F_REG, 16, tx + nw + 19, y + 33, 230 - nw - 19, color_alpha(sc.r == C_TEXT3.r ? C_TEXT3 : sc, a), AL_LEFT,
                       tm_state_text(c));
        x += wd[i] + 12;
    }
}

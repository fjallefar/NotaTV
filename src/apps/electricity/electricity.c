/* NotaTV app package "electricity" - the Danish electricity spot price per hour, today and tomorrow (from about 13:00),
 * from Energi Data Service (Energinet's open data, no key or account): the price now, the cheapest hours and a
 * chart. With the grid company chosen the price is the full one: spot price + the grid company's hourly
 * tariff + Energinet's tariffs + electricity tax (all from Energi Data Service's DatahubPricelist), with VAT, plus the
 * supplier's surcharge if one is set (it cannot be fetched). Without a grid company it is the spot price with VAT.
 * Price area West (DK1) or East (DK2): guessed from the Weather app's town. Area, grid company and surcharge are
 * chosen with the chips at the top (also in Settings); the first time the app asks for the grid company.
 * Built as app.so (see src/apps/README.md). */
#include "tv.h"
#include "vendor/cJSON.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define tlog(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#define EL_GREEN RGB(52, 199, 89)
#define EL_YELLOW RGB(255, 196, 54)
#define EL_RED RGB(255, 84, 72)
#define REFRESH_S (6 * 3600) /* and at 13:15, see next_refresh */
#define RETRY_S (5 * 60)     /* after a failed fetch (the service limits how often it may be asked) */
#define MAX_H 72

typedef struct {
    time_t t;   /* the hour's start (UTC) */
    float spot; /* the hour's average spot price, kr/kWh without VAT */
    float kr;   /* the price shown: kr/kWh with VAT, tariffs and surcharge (see el_recalc) */
} Hour;
typedef struct {
    bool ok;
    char area[4];
    Hour h[MAX_H];
    int n;
} Prices;
static Prices P;
static time_t next_fetch; /* wall clock, so it also holds across sleep; 0 = as soon as possible */
static bool fetching;
static int el_gen;

/* ---------- the grid company and the tariffs ---------- */
#ifndef EDS_BASE /* the test build points it at a local mock */
#define EDS_BASE "https://api.energidataservice.dk"
#endif
#define ENERGINET_GLN "5790000432752" /* Energinet: transmission grid tariff, system tariff and electricity tax */
static const char *const en_codes[] = {"40000", "41000", "EA-001", NULL};
/* the household tariff (C customers, hourly) of each grid company: GLN, the tariff's ChargeTypeCode, a discount
   code that is added too (Konstant). One GLN when a company has several with the same tariff (N1, Konstant) */
typedef struct { const char *gln, *code, *code2; } Grid;
static const char *const grid_o[] = {"", "5790001095451", "5790000705184", "5790000610099", "5790000836239",
    "5790001100520", "5790000392551", "5790001088309", "5790000681105", "5790001090166", "5790000682102",
    "5790000704842", "5790001090111", "5790001103460", "5790001089023", "5790000611003", "5790000395620",
    "5790000681358", "5790000610877", "5790000681327", "5790000705689", "5790000836727", "5790001095444",
    "5790000706419", "5790000392261", "5790000706686", "5790001088217", "5790000610976", "5790001089375", NULL};
static const char *const grid_l[] = {N_("Not chosen"), "Aal El-Net", "Cerius", "Dinel", "Elektrus",
    "Elnet Midt", "FLOW Elnet", "Forsyning Elnet", "Grindsted Elnet", "Hammel Elforsyning Net", "Ikast El Net",
    "Konstant Net", "L-Net", "Læsø Elnet", "Midtfyns Elforsyning", "N1", "NOE Net",
    "Netselskabet Elværk", "Nord Energi Net", "RAH Net", "Radius Elnet", "Ravdex", "Sunds Net",
    "Tarm Elværk Net", "TREFOR El-net", "TREFOR El-net Øst", "Veksel", "Vores Elnet", "Zeanet", NULL};
static const Grid grids[] = {
    {"5790001095451", "AAL-NT-05", NULL}, {"5790000705184", "30TR_C_ET", "30RE_C_ET"}, {"5790000610099", "TCL<100_02", NULL},
    {"5790000836239", "6000091", NULL}, {"5790001100520", "T3001", NULL}, {"5790000392551", "FE1 NT-01", NULL},
    {"5790001088309", "STR-NT-03", NULL}, {"5790000681105", "GEV-NT-01", NULL}, {"5790001090166", "C-Tarif", NULL},
    {"5790000682102", "IEV-NT-01", NULL}, {"5790000704842", "C_FBTNTR_B", "C_FBTNTR_R"}, {"5790001090111", "3000", NULL},
    {"5790001103460", "43100", NULL}, {"5790001089023", "TNT15000", NULL}, {"5790000611003", "T-C-F-F-TD", NULL},
    {"5790000395620", "30030", NULL}, {"5790000681358", "5NCFF", NULL}, {"5790000610877", "TAC", NULL},
    {"5790000681327", "RAH-C", NULL}, {"5790000705689", "DT_C_01", NULL}, {"5790000836727", "NT-C", NULL},
    {"5790001095444", "SEF-NT-05", NULL}, {"5790000706419", "TEV-NT-01T", NULL}, {"5790000392261", "C", NULL},
    {"5790000706686", "46", NULL}, {"5790001088217", "NT-01", NULL}, {"5790000610976", "TNT1009", NULL},
    {"5790001089375", "43110", NULL},
};
static const Grid *grid(void) {
    const char *g = cfg_get("el_grid", "");
    for (size_t i = 0; i < sizeof grids / sizeof grids[0]; i++)
        if (!strcmp(grids[i].gln, g)) return &grids[i];
    return NULL;
}
static const char *grid_name(void) {
    const char *g = cfg_get("el_grid", "");
    for (int i = 1; grid_o[i]; i++) if (!strcmp(grid_o[i], g)) return grid_l[i];
    return "";
}
/* the supplier's surcharge, kr/kWh with VAT (on the bill; it cannot be fetched) */
static const char *const fee_o[] = {"0", "0.05", "0.10", "0.15", "0.20", "0.25", "0.30", "0.40", "0.50", "0.75", "1.00", NULL};
static const char *const fee_l[] = {N_("None"), "5 øre", "10 øre", "15 øre", "20 øre", "25 øre", "30 øre", "40 øre",
    "50 øre", "75 øre", "1 kr", NULL};

/* one price list entry: a tariff's prices per local hour (kr/kWh without VAT) in [from, to) local time */
typedef struct { char code[16], from[20], to[20]; float p[24]; } Tariff;
#define MAX_TR 600
#define TR_REFRESH_S (6 * 3600)
static Tariff *TR;
static int n_tr;
static bool tr_ok, tr_fetching;
static char tr_key[16]; /* the GLN the tariffs (or the last try) are for */
static double tr_next;
static int tr_gen;

/* West (DK1) or East (DK2): chosen, or guessed from the Weather app's town (Jutland and Funen are West of the
   Great Belt, about 11° East) */
static const char *area(void) {
    const char *a = cfg_get("el_area", "");
    if (!strcmp(a, "DK1") || !strcmp(a, "DK2")) return a;
    const char *lon = cfg_get("wx_lon", "");
    return *lon && atof(lon) < 11.0 ? "DK1" : "DK2";
}
static const char *area_name(const char *a) { return !strcmp(a, "DK1") ? T("West Denmark (DK1)") : T("East Denmark (DK2)"); }

/* ---------- fetching ---------- */
typedef struct { int gen; char area[4], start[16], end[16]; Prices out; } Job;

static time_t iso_utc(const char *s) {
    struct tm tm = {0};
    if (!s || sscanf(s, "%d-%d-%dT%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min) != 5) return 0;
    tm.tm_year -= 1900;
    tm.tm_mon--;
    return timegm(&tm);
}

static void fetch_work(void *arg) {
    Job *j = arg;
    char *url = str_printf(EDS_BASE "/dataset/DayAheadPrices?start=%s&end=%s"
                           "&filter=%%7B%%22PriceArea%%22:%%5B%%22%s%%22%%5D%%7D&sort=TimeUTC%%20asc&limit=500",
                           j->start, j->end, j->area);
    HttpBuf b;
    memset(&b, 0, sizeof b);
    cJSON *d = NULL;
    if (http_request("GET", url, NULL, NULL, &b, 20) && b.status == 200 && b.data) d = cJSON_Parse(b.data);
    http_free(&b);
    free(url);
    if (!d) return;
    /* the prices come per quarter (from October 2025) or per hour: averaged per hour */
    double sum[MAX_H] = {0};
    int cnt[MAX_H] = {0};
    time_t first = 0;
    cJSON *r;
    cJSON_ArrayForEach(r, cJSON_GetObjectItem(d, "records")) {
        cJSON *pr = cJSON_GetObjectItem(r, "DayAheadPriceDKK");
        time_t t = iso_utc(cJSON_GetStringValue(cJSON_GetObjectItem(r, "TimeUTC")));
        if (!cJSON_IsNumber(pr) || !t) continue;
        t -= t % 3600;
        if (!first) first = t;
        int i = (int)((t - first) / 3600);
        if (i < 0 || i >= MAX_H) continue;
        sum[i] += pr->valuedouble;
        cnt[i]++;
    }
    cJSON_Delete(d);
    for (int i = 0; i < MAX_H; i++) {
        if (!cnt[i]) continue;
        Hour *h = &j->out.h[j->out.n++];
        h->t = first + (time_t)i * 3600;
        h->spot = (float)(sum[i] / cnt[i] / 1000.0); /* DKK/MWh -> kr/kWh */
        h->kr = h->spot * 1.25f;
    }
    j->out.ok = j->out.n > 0;
    snprintf(j->out.area, sizeof j->out.area, "%s", j->area);
}
/* the tariffs valid at the local time t, summed (kr/kWh without VAT); each tariff code counts once */
static float api_tariff_at(time_t t, bool *found);
static bool api_tariffs_ok(void);
static float eds_tariff_at(time_t t);
static float tariff_at(time_t t) {
    if (tr_ok && TR) return eds_tariff_at(t);
    bool found;
    float v = api_tariff_at(t, &found);
    return found ? v : 0;
}
static float eds_tariff_at(time_t t) {
    if (!tr_ok || !TR) return 0;
    struct tm lt;
    localtime_r(&t, &lt);
    char ts[20];
    strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%S", &lt);
    const char *done[8];
    int nd = 0;
    float sum = 0;
    for (int i = 0; i < n_tr; i++) {
        Tariff *r = &TR[i];
        if (strcmp(r->from, ts) > 0 || (r->to[0] && strcmp(ts, r->to) >= 0)) continue;
        bool dup = false;
        for (int k = 0; k < nd; k++) if (!strcmp(done[k], r->code)) dup = true;
        if (dup || nd >= 8) continue;
        done[nd++] = r->code;
        sum += r->p[lt.tm_hour];
    }
    return sum;
}
static bool with_tariffs(void) { const Grid *g = grid(); return g && ((tr_ok && !strcmp(tr_key, g->gln)) || api_tariffs_ok()); }
static float fee(void) { return (float)atof(cfg_get("el_fee", "0")); }
static float price_of(float spot, time_t t) {
    return (spot + (with_tariffs() ? tariff_at(t) : 0)) * 1.25f + fee();
}
/* the shown prices again: after new spot prices or tariffs, or a changed setting */
static void el_recalc(void) {
    for (int i = 0; i < P.n; i++) P.h[i].kr = price_of(P.h[i].spot, P.h[i].t);
}

typedef struct { int gen; char gln[16], code[16], code2[16]; Tariff *out; int n; bool ok, answered; } TrJob;
static bool code_in(const char *c, const char *const *list) {
    for (; *list; list++) if (!strcmp(c, *list)) return true;
    return false;
}
static void tr_work(void *arg) {
    TrJob *j = arg;
    char filt[400];
    snprintf(filt, sizeof filt,
             "{\"GLN_Number\":[\"%s\",\"" ENERGINET_GLN "\"],\"ChargeType\":[\"D03\"],"
             "\"ChargeTypeCode\":[\"%s\"%s%s%s,\"40000\",\"41000\",\"EA-001\"]}",
             j->gln, j->code, j->code2[0] ? ",\"" : "", j->code2, j->code2[0] ? "\"" : "");
    char *ef = url_encode(filt);
    /* newest first, up to the ones that start in the next days (ValidFrom is the time column). From far back: some
       entries are valid for years (Læsø's 43100 ran from January 2025 to January 2027) */
    char *url = str_printf(EDS_BASE "/dataset/DatahubPricelist?start=2015-01-01&end=now%%2BP3D"
                           "&filter=%s&sort=ValidFrom%%20desc&limit=%d", ef, MAX_TR);
    free(ef);
    HttpBuf b;
    memset(&b, 0, sizeof b);
    cJSON *d = NULL;
    if (http_request("GET", url, NULL, NULL, &b, 20) && b.status == 200 && b.data) d = cJSON_Parse(b.data);
    http_free(&b);
    free(url);
    if (!d) return;
    j->answered = cJSON_IsArray(cJSON_GetObjectItem(d, "records"));
    j->out = xcalloc(MAX_TR, sizeof *j->out);
    char ts[20];
    time_t now = time(NULL);
    struct tm lt;
    localtime_r(&now, &lt);
    strftime(ts, sizeof ts, "%Y-%m-%dT%H:%M:%S", &lt);
    const char *miss[] = {en_codes[0], en_codes[1], en_codes[2]};
    cJSON *r;
    cJSON_ArrayForEach(r, cJSON_GetObjectItem(d, "records")) {
        const char *gln = cJSON_GetStringValue(cJSON_GetObjectItem(r, "GLN_Number")),
                   *code = cJSON_GetStringValue(cJSON_GetObjectItem(r, "ChargeTypeCode")),
                   *from = cJSON_GetStringValue(cJSON_GetObjectItem(r, "ValidFrom")),
                   *to = cJSON_GetStringValue(cJSON_GetObjectItem(r, "ValidTo"));
        if (!gln || !code || !from || j->n >= MAX_TR) continue;
        bool mine = !strcmp(gln, j->gln) && (!strcmp(code, j->code) || (j->code2[0] && !strcmp(code, j->code2)));
        bool en = !strcmp(gln, ENERGINET_GLN) && code_in(code, en_codes);
        if (!mine && !en) continue;
        cJSON *p1 = cJSON_GetObjectItem(r, "Price1");
        if (!cJSON_IsNumber(p1)) continue;
        Tariff *t = &j->out[j->n++];
        snprintf(t->code, sizeof t->code, "%s", code);
        snprintf(t->from, sizeof t->from, "%s", from);
        snprintf(t->to, sizeof t->to, "%s", to ? to : "");
        for (int h = 0; h < 24; h++) { /* one price for the whole day (P1D) when the hours are empty */
            char k[10];
            snprintf(k, sizeof k, "Price%d", h + 1);
            cJSON *ph = cJSON_GetObjectItem(r, k);
            t->p[h] = (float)(cJSON_IsNumber(ph) ? ph->valuedouble : p1->valuedouble);
        }
        if (strcmp(t->from, ts) > 0 || (t->to[0] && strcmp(ts, t->to) >= 0)) continue; /* not valid now */
        if (mine) j->ok = true;
        else for (int i = 0; i < 3; i++) if (miss[i] && !strcmp(miss[i], code)) miss[i] = NULL;
    }
    cJSON_Delete(d);
    /* the newest is first in the list, so a code's latest entry wins where two overlap. Without a price from the grid
       company itself the sum would be far too low: then it does not count, and ElprisAPI's tariffs are used */
    if (!j->answered) return;
    if (!j->ok) tlog("electricity: no valid grid tariff for %s (%s) - check the ChargeTypeCode in grids[]", j->gln, j->code);
    for (int i = 0; i < 3; i++) if (miss[i]) tlog("electricity: no valid Energinet tariff %s", miss[i]);
}
static void tr_done(void *arg) {
    TrJob *j = arg;
    if (j->gen == tr_gen) { /* (an older one: a new one may be on its way) */
        tr_fetching = false;
        snprintf(tr_key, sizeof tr_key, "%s", j->gln);
        if (j->ok) {
            free(TR);
            TR = j->out;
            j->out = NULL;
            n_tr = j->n;
            tr_ok = true;
            tr_next = app_time() + TR_REFRESH_S;
        } else {
            tr_next = app_time() + (j->answered ? 3600 : 75); /* the service limits requests per minute */
        }
        el_recalc();
    }
    free(j->out);
    free(j);
}
static void tr_tick(void) {
    const Grid *g = grid();
    if (!g || tr_fetching || (app_time() < tr_next && !strcmp(tr_key, g->gln))) return;
    TrJob *j = xcalloc(1, sizeof *j);
    j->gen = tr_gen;
    snprintf(j->gln, sizeof j->gln, "%s", g->gln);
    snprintf(j->code, sizeof j->code, "%s", g->code);
    snprintf(j->code2, sizeof j->code2, "%s", g->code2 ? g->code2 : "");
    tr_fetching = true;
    job_submit(tr_work, tr_done, j);
}
static void api_reset(void);
static void grid_changed(void) {
    api_reset();
    tr_gen++;
    tr_fetching = false;
    tr_ok = false;
    tr_key[0] = 0;
    tr_next = 0;
    el_recalc();
    tr_tick();
}

/* ---------- ElprisAPI (elprisapi.dk): reserve and cross-check ----------
   Energi Data Service stays the source. ElprisAPI (free, key in secrets/elprisapi-key, see app.mk) is asked at most
   every 6 hours: when the spot prices or the tariffs cannot be fetched from Energi Data Service its prices are used
   instead, and otherwise its tariff sum is compared with ours, and a difference of more than 1 øre is written to the
   log (it catches a ChargeTypeCode in grids[] that has gone out of date). The grid company is found by name in its
   /operators list. It does not check the zone against the grid company, so our own zone is always sent. */
#ifndef ELPRISAPI_KEY
#define ELPRISAPI_KEY ""
#endif
#ifndef API_BASE /* the test build points it at a local mock */
#define API_BASE "https://data.elprisapi.dk/api/v1"
#endif
#define API_REFRESH_S (6 * 3600)
#define API_RETRY_S (10 * 60)
typedef struct { time_t t; float spot, tariff; } ApiHour; /* kr/kWh without VAT */
static ApiHour AH[MAX_H];
static int n_ah;
static bool api_ok, api_fetching;
static char api_gln[16], api_area[4];
static char api_slug[48], api_slug_gln[16]; /* the grid company's slug at ElprisAPI ("" = not found) */
static double api_next;
static int api_gen;
static bool spot_failed; /* the last spot price fetch from Energi Data Service failed */

static bool api_tariffs_ok(void) {
    const Grid *g = grid();
    return g && api_ok && !strcmp(api_gln, g->gln) && !strcmp(api_area, area());
}
static float api_tariff_at(time_t t, bool *found) {
    *found = false;
    if (!api_tariffs_ok()) return 0;
    for (int i = 0; i < n_ah; i++)
        if (AH[i].t == t) { *found = true; return AH[i].tariff; }
    return 0;
}

/* "2026-02-21T00:00:00+01:00" (Danish local time with offset) -> UTC */
static time_t iso_offset_utc(const char *s) {
    time_t t = iso_utc(s);
    if (!t || strlen(s) < 25) return t;
    const char *o = s + 19;
    int hh, mm;
    if ((o[0] != '+' && o[0] != '-') || sscanf(o + 1, "%d:%d", &hh, &mm) != 2) return t;
    int off = (hh * 60 + mm) * 60;
    return o[0] == '+' ? t - off : t + off;
}
/* names compared without case, spaces and punctuation: "TREFOR El-net Øst" = "Trefor El-Net Øst" */
static void name_key(const char *in, char *out, size_t n) {
    size_t k = 0;
    for (; *in && k + 1 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if (c >= 0x80) out[k++] = (char)c; /* æøå as they are (UTF-8) */
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[k++] = (char)c;
        else if (c >= 'A' && c <= 'Z') out[k++] = (char)(c - 'A' + 'a');
    }
    out[k] = 0;
    /* Æ Ø Å -> æ ø å (UTF-8: C3 86/98/85 -> C3 A6/B8/A5) */
    for (size_t i = 0; i + 1 < k; i++)
        if ((unsigned char)out[i] == 0xC3 && ((unsigned char)out[i + 1] == 0x86 || (unsigned char)out[i + 1] == 0x98 || (unsigned char)out[i + 1] == 0x85))
            out[i + 1] = (char)((unsigned char)out[i + 1] + 0x20);
}

typedef struct {
    int gen;
    char area[4], gln[16], name[64], slug[48], start[16], end[16];
    bool slug_known;
    ApiHour h[MAX_H];
    int n;
    bool ok;
} ApiJob;

static cJSON *api_get(const char *url) {
    const char *hdr[] = {"X-Api-Key: " ELPRISAPI_KEY, NULL};
    HttpBuf b;
    memset(&b, 0, sizeof b);
    cJSON *d = NULL;
    if (http_request("GET", url, hdr, NULL, &b, 20) && b.status == 200 && b.data) d = cJSON_Parse(b.data);
    else tlog("electricity: ElprisAPI %s: HTTP %ld", url + strlen(API_BASE), b.status);
    http_free(&b);
    return d;
}
static void api_work(void *arg) {
    ApiJob *j = arg;
    if (j->gln[0] && !j->slug_known) { /* find the grid company's slug once */
        cJSON *d = api_get(API_BASE "/operators");
        if (!d) return;
        /* exact: its name or its company without "A/S" ("Radius" / "Radius Elnet A/S" = our "Radius Elnet").
           Otherwise the ones whose name our name starts with, checked by GLN (at most 3 requests) */
        char want[96], have[96], cand[3][48];
        int nc = 0;
        name_key(j->name, want, sizeof want);
        cJSON *o;
        cJSON_ArrayForEach(o, cJSON_GetObjectItem(d, "operators")) {
            const char *slug = cJSON_GetStringValue(cJSON_GetObjectItem(o, "slug")),
                       *name = cJSON_GetStringValue(cJSON_GetObjectItem(o, "name")),
                       *comp = cJSON_GetStringValue(cJSON_GetObjectItem(o, "company"));
            if (!slug || !name || !*slug || strlen(slug) >= sizeof j->slug ||
                strspn(slug, "abcdefghijklmnopqrstuvwxyz0123456789-") != strlen(slug)) continue;
            name_key(name, have, sizeof have);
            bool exact = !strcmp(want, have);
            if (!exact && comp) {
                char c[96];
                snprintf(c, sizeof c, "%s", comp);
                char *as = strstr(c, " A/S");
                if (as) *as = 0;
                name_key(c, have, sizeof have);
                exact = !strcmp(want, have);
                name_key(name, have, sizeof have);
            }
            if (exact) { snprintf(j->slug, sizeof j->slug, "%s", slug); break; }
            if (have[0] && !strncmp(want, have, strlen(have)) && nc < 3) snprintf(cand[nc++], sizeof cand[0], "%s", slug);
        }
        cJSON_Delete(d);
        for (int i = 0; i < nc && !j->slug[0]; i++) {
            char *url = str_printf(API_BASE "/operators/%s", cand[i]);
            cJSON *od = api_get(url);
            free(url);
            const char *gln = od ? cJSON_GetStringValue(cJSON_GetObjectItem(od, "gln_number")) : NULL;
            if (gln && !strcmp(gln, j->gln)) snprintf(j->slug, sizeof j->slug, "%s", cand[i]);
            cJSON_Delete(od);
        }
        j->slug_known = true;
        if (!j->slug[0]) tlog("electricity: ElprisAPI has no grid company called \"%s\"", j->name);
    }
    char zone[4] = {(char)(j->area[0] | 0x20), (char)(j->area[1] | 0x20), j->area[2], 0}; /* DK1 -> dk1 */
    char *url = j->slug[0] ? str_printf(API_BASE "/prices/%s/%s?start=%s&end=%s&unit=dkk", zone, j->slug, j->start, j->end)
                           : str_printf(API_BASE "/prices/%s?start=%s&end=%s&unit=dkk", zone, j->start, j->end);
    cJSON *d = api_get(url);
    free(url);
    if (!d) return;
    cJSON *r;
    cJSON_ArrayForEach(r, cJSON_GetObjectItem(d, "prices")) {
        if (j->n >= MAX_H) break;
        time_t t = iso_offset_utc(cJSON_GetStringValue(cJSON_GetObjectItem(r, "hour")));
        cJSON *sp = cJSON_GetObjectItem(r, "spot_price"), *ex = cJSON_GetObjectItem(r, "total_excl_vat");
        if (!t || !cJSON_IsNumber(sp) || !cJSON_IsNumber(ex)) continue;
        ApiHour *h = &j->h[j->n++];
        h->t = t;
        h->spot = (float)sp->valuedouble;
        h->tariff = (float)(ex->valuedouble - sp->valuedouble); /* electricity tax + system, transmission and grid tariff */
    }
    cJSON_Delete(d);
    j->ok = j->n > 0;
}
/* our tariff sum (Energi Data Service) against ElprisAPI's, hour by hour: a difference of more than 1 øre goes in the log */
static void api_crosscheck(const ApiJob *j) {
    int bad = 0;
    for (int i = 0; i < j->n; i++) {
        float ours = eds_tariff_at(j->h[i].t), d = ours - j->h[i].tariff;
        if (fabsf(d) <= 0.01f) continue;
        if (!bad++) {
            char ts[24];
            struct tm lt;
            localtime_r(&j->h[i].t, &lt);
            strftime(ts, sizeof ts, "%Y-%m-%d %H:00", &lt);
            tlog("electricity: tariffs differ from ElprisAPI (%s, %s): ours %.4f, theirs %.4f kr/kWh without VAT "
                 "- check the ChargeTypeCode in grids[]", j->name, ts, ours, j->h[i].tariff);
        }
    }
    if (bad) tlog("electricity: %d of %d hours differ from ElprisAPI", bad, j->n);
}
static void api_done(void *arg) {
    ApiJob *j = arg;
    if (j->gen == api_gen) {
        api_fetching = false;
        if (j->slug_known) {
            snprintf(api_slug, sizeof api_slug, "%s", j->slug);
            snprintf(api_slug_gln, sizeof api_slug_gln, "%s", j->gln);
        }
        if (j->ok) {
            api_next = app_time() + API_REFRESH_S;
            memcpy(AH, j->h, sizeof AH);
            n_ah = j->n;
            /* the grid tariffs only when the slug was found (otherwise the prices are without a grid company) */
            api_ok = j->slug[0] != 0;
            snprintf(api_gln, sizeof api_gln, "%s", j->slug[0] ? j->gln : "");
            snprintf(api_area, sizeof api_area, "%s", j->area);
            if (api_ok && tr_ok && !strcmp(tr_key, j->gln)) api_crosscheck(j);
            /* reserve for the spot prices: only while Energi Data Service fails and nothing (newer) is shown */
            if (spot_failed && !strcmp(j->area, area()) && (!P.ok || P.h[P.n - 1].t < j->h[j->n - 1].t)) {
                Prices c;
                memset(&c, 0, sizeof c);
                for (int i = 0; i < j->n && c.n < MAX_H; i++) {
                    if (c.n && j->h[i].t <= c.h[c.n - 1].t) continue;
                    c.h[c.n].t = j->h[i].t;
                    c.h[c.n].spot = j->h[i].spot;
                    c.n++;
                }
                c.ok = c.n > 0;
                snprintf(c.area, sizeof c.area, "%s", j->area);
                if (c.ok) {
                    P = c;
                    tlog("electricity: Energi Data Service did not answer - using ElprisAPI's spot prices");
                }
            }
            el_recalc();
        } else {
            api_next = app_time() + API_RETRY_S;
        }
    }
    free(j);
}
/* asked when there is something to check or to stand in for: a grid company is chosen (its tariffs have been fetched
   or tried), or the spot prices failed */
static void api_tick(void) {
    if (!ELPRISAPI_KEY[0] || api_fetching || app_time() < api_next) return;
    const Grid *g = grid();
    bool tr_tried = g && !strcmp(tr_key, g->gln) && !tr_fetching;
    if (!tr_tried && !spot_failed) return;
    ApiJob *j = xcalloc(1, sizeof *j);
    j->gen = api_gen;
    snprintf(j->area, sizeof j->area, "%s", area());
    if (g) {
        snprintf(j->gln, sizeof j->gln, "%s", g->gln);
        snprintf(j->name, sizeof j->name, "%s", grid_name());
        if (!strcmp(api_slug_gln, g->gln)) {
            j->slug_known = true;
            snprintf(j->slug, sizeof j->slug, "%s", api_slug);
        }
    }
    time_t now = time(NULL), tom = now + 86400;
    struct tm a, b;
    localtime_r(&now, &a);
    localtime_r(&tom, &b);
    strftime(j->start, sizeof j->start, "%Y-%m-%d", &a);
    strftime(j->end, sizeof j->end, "%Y-%m-%d", &b);
    api_fetching = true;
    job_submit(api_work, api_done, j);
}
/* a new grid company or area: what ElprisAPI said no longer applies */
static void api_reset(void) {
    api_gen++;
    api_fetching = api_ok = false;
    n_ah = 0;
    api_gln[0] = api_area[0] = 0;
    api_next = 0;
}

/* the prices are remembered, so a restart or a refused fetch still shows them: first line the area, then "time spot" */
static void cache_path(char *p, size_t n) { snprintf(p, n, "%s/electricity-prices.txt", data_dir()); }
static void prices_save(void) {
    char p[512], tmp[520];
    cache_path(p, sizeof p);
    snprintf(tmp, sizeof tmp, "%s.tmp", p);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "%s\n", P.area);
    for (int i = 0; i < P.n; i++) fprintf(f, "%lld %.5f\n", (long long)P.h[i].t, P.h[i].spot);
    if (fclose(f) == 0) rename(tmp, p);
    else remove(tmp);
}
static void prices_load(void) {
    if (P.ok) return;
    char p[512], a[8] = "";
    cache_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return;
    long long t;
    float spot;
    if (fscanf(f, "%7s", a) == 1 && !strcmp(a, area())) {
        Prices c;
        memset(&c, 0, sizeof c);
        while (c.n < MAX_H && fscanf(f, "%lld %f", &t, &spot) == 2) {
            c.h[c.n].t = (time_t)t;
            c.h[c.n].spot = spot;
            c.h[c.n].kr = spot * 1.25f;
            c.n++;
        }
        if (c.n) {
            c.ok = true;
            snprintf(c.area, sizeof c.area, "%s", a);
            P = c;
            el_recalc();
        }
    }
    fclose(f);
}
/* every 6 hours, and at 13:15 when tomorrow's prices are out */
static time_t next_refresh(time_t now) {
    struct tm t;
    localtime_r(&now, &t);
    t.tm_hour = 13;
    t.tm_min = 15;
    t.tm_sec = 0;
    t.tm_isdst = -1;
    time_t day = mktime(&t), six = now + REFRESH_S;
    if (day <= now) day += 86400;
    return day < six ? day : six;
}

static void fetch_done(void *arg) {
    Job *j = arg;
    if (j->gen == el_gen) {
        fetching = false;
        if (j->out.ok) {
            spot_failed = false;
            P = j->out;
            el_recalc();
            prices_save();
            next_fetch = next_refresh(time(NULL));
        } else {
            spot_failed = true;
            next_fetch = time(NULL) + RETRY_S;
        }
    }
    free(j);
}
static void el_fetch(void) {
    if (fetching) return;
    Job *j = xcalloc(1, sizeof *j);
    j->gen = el_gen;
    snprintf(j->area, sizeof j->area, "%s", area());
    time_t now = time(NULL), tom = now + 2 * 86400;
    struct tm a, b;
    localtime_r(&now, &a);
    localtime_r(&tom, &b);
    strftime(j->start, sizeof j->start, "%Y-%m-%d", &a);
    strftime(j->end, sizeof j->end, "%Y-%m-%d", &b);
    fetching = true;
    job_submit(fetch_work, fetch_done, j);
}
/* another price area: the old area's prices are not shown under the new name */
static void area_moved(void) {
    api_reset();
    spot_failed = false;
    el_gen++;
    fetching = false;
    memset(&P, 0, sizeof P);
    next_fetch = 0;
}
static void el_tick(void) {
    time_t now = time(NULL);
    if (now < 1600000000) return; /* the clock is not set yet */
    if (P.ok && strcmp(P.area, area())) area_moved(); /* the town in Weather is on the other side of the Great Belt now */
    if (now >= next_fetch && !fetching) el_fetch();
    else if (!fetching && !tr_fetching) {
        tr_tick(); /* not at the same moment as the spot prices (rate limit) */
        if (!tr_fetching) api_tick();
    }
}
static void switch_area(void) {
    cfg_set("el_area", !strcmp(area(), "DK1") ? "DK2" : "DK1");
    area_moved();
    el_fetch();
    app_toast("%s", area_name(area()));
}

/* ---------- reading the prices ---------- */
static int now_idx(void) {
    time_t now = time(NULL);
    for (int i = 0; i < P.n; i++)
        if (P.h[i].t <= now && now < P.h[i].t + 3600) return i;
    return -1;
}
/* the price right now: the hour's (the average of its quarters, as the electricity companies' apps show it) */
static float now_kr(int ni) { return P.h[ni].kr; }
/* the hours of the day the hour i is in (local time): [*a, *b) */
static void day_range(int i, int *a, int *b) {
    struct tm x, y;
    localtime_r(&P.h[i].t, &x);
    *a = i;
    while (*a > 0) { localtime_r(&P.h[*a - 1].t, &y); if (y.tm_yday != x.tm_yday) break; (*a)--; }
    *b = i + 1;
    while (*b < P.n) { localtime_r(&P.h[*b].t, &y); if (y.tm_yday != x.tm_yday) break; (*b)++; }
}
/* the color of a price compared with the day's: green the cheapest third, red the dearest third */
static Color price_color(int i) {
    int a, b;
    day_range(i, &a, &b);
    int below = 0;
    for (int k = a; k < b; k++) if (P.h[k].kr < P.h[i].kr) below++;
    float r = b - a > 1 ? (float)below / (float)(b - a - 1) : 0.5f;
    return r < 0.34f ? EL_GREEN : r < 0.67f ? EL_YELLOW : EL_RED;
}
/* the cheapest run of len hours from now on: the first hour's index, -1 = none */
static int cheapest_run(int len, float *avg) {
    int from = now_idx();
    if (from < 0) from = 0;
    int best = -1;
    float bs = 1e9f;
    for (int i = from; i + len <= P.n; i++) {
        float s = 0;
        for (int k = 0; k < len; k++) s += P.h[i + k].kr;
        if (s < bs) { bs = s; best = i; }
    }
    if (avg) *avg = best >= 0 ? bs / len : 0;
    return best;
}
static void fmt_kr(float kr, char *b, size_t n) { /* "1,92" (Danish) or "1.92" */
    snprintf(b, n, "%.2f", kr);
    num_text(b);
}
static void fmt_hour(time_t t, char *b, size_t n) {
    struct tm x;
    localtime_r(&t, &x);
    snprintf(b, n, "%02d", x.tm_hour);
}
static const char *day_word(time_t t) {
    time_t now = time(NULL);
    struct tm a, b;
    localtime_r(&now, &a);
    localtime_r(&t, &b);
    return a.tm_yday == b.tm_yday ? T("today") : T("tomorrow");
}

/* ---------- drawing ---------- */
/* mark = the hour with the frame; labels = the big chart: hours, a line per krone and the marked hour's price */
static void draw_chart(float x, float y, float w, float h, int from, int to, bool labels, int mark) {
    if (to <= from) return;
    float lo = 0, hi = 0.1f;
    for (int i = from; i < to; i++) { if (P.h[i].kr > hi) hi = P.h[i].kr; if (P.h[i].kr < lo) lo = P.h[i].kr; }
    float span = hi - lo, bw = w / (float)(to - from), zero = y + h * (hi / span);
    int ni = now_idx();
    if (labels) /* behind the bars */
        for (int k = (int)ceilf(lo); k <= (int)floorf(hi); k++) {
            float ky = y + h * ((hi - k) / span);
            char kb[16];
            snprintf(kb, sizeof kb, "%d kr", k);
            if (k) fill_rect(x, ky, w, 1, RGBA(255, 255, 255, 30));
            text_draw(F_REG, 20, x - 12, ky - 12, C_TEXT3, AL_RIGHT, kb);
        }
    for (int i = from; i < to; i++) {
        float v = P.h[i].kr, bx = x + (i - from) * bw, top = y + h * ((hi - fmaxf(v, 0)) / span), bot = y + h * ((hi - fminf(v, 0)) / span);
        Color c = price_color(i);
        if (i != ni && i != mark) c = color_alpha(c, i < ni ? 0.35f : 0.8f);
        fill_rrect(bx + bw * 0.12f, top, bw * 0.76f, fmaxf(bot - top, 2), fminf(bw * 0.2f, 5), c);
        if (i == mark) {
            stroke_rrect(bx + bw * 0.04f, top - 6, bw * 0.92f, fmaxf(bot - top, 2) + 12, 6, 2, C_TEXT);
            if (labels) {
                char pb[16];
                fmt_kr(v, pb, sizeof pb);
                text_draw(F_BOLD, 24, bx + bw / 2, top - 38, C_TEXT, AL_CENTER, pb);
            }
        }
        if (labels) {
            struct tm t;
            localtime_r(&P.h[i].t, &t);
            if (t.tm_hour % 3 == 0) {
                char hb[8];
                snprintf(hb, sizeof hb, "%02d", t.tm_hour);
                text_draw(F_REG, 18, bx + bw / 2, y + h + 12, C_TEXT3, AL_CENTER, hb);
            }
            if (t.tm_hour == 0 && i > from) fill_rect(bx, y - 10, 2, h + 20, RGBA(255, 255, 255, 60)); /* midnight */
        }
    }
    if (lo < 0) fill_rect(x, zero, w, 1, RGBA(255, 255, 255, 80));
}

/* the home screen when the app has focus */
static bool el_shelf(float x, float y) {
    int ni = now_idx();
    if (!P.ok || ni < 0) return false;
    char b[64], line[240];
    fmt_kr(now_kr(ni), b, sizeof b);
    Color c = price_color(ni);
    fill_circle(x + 30, y + 90, 22, c);
    text_draw(F_BOLD, 110, x + 76, y + 30, C_TEXT, AL_LEFT, b);
    float ux = x + 76 + text_width(F_BOLD, 110, b) + 22;
    text_draw(F_SEMI, 34, ux, y + 64, C_TEXT2, AL_LEFT, T("kr/kWh now"));
    float avg;
    int r = cheapest_run(3, &avg);
    if (r >= 0) {
        char a[8], e[8], k[16];
        fmt_hour(P.h[r].t, a, sizeof a);
        fmt_hour(P.h[r].t + 3 * 3600, e, sizeof e);
        fmt_kr(avg, k, sizeof k);
        snprintf(line, sizeof line, T("Cheapest 3 hours: %s %s-%s (%s kr)"), day_word(P.h[r].t), a, e, k);
        text_draw(F_REG, 28, x, y + 170, C_TEXT2, AL_LEFT, line);
    }
    int a, e;
    day_range(ni, &a, &e);
    if (e < P.n) e = P.n; /* tomorrow too, when it is there */
    draw_chart(UI_W - x - 760, y + 20, 760, 180, a, e, false, ni);
    return true;
}

/* the top bar of the home screen: the price right now, with the hour's color */
static void el_overlay(void) {
    int ni = now_idx();
    if (!P.ok || ni < 0 || !cfg_int("el_topbar", 1)) return;
    Screen *t = app_top();
    if (!t || !t->name || strcmp(t->name, "home")) return;
    char n[32], b[48];
    fmt_kr(now_kr(ni), n, sizeof n);
    snprintf(b, sizeof b, T("%s kr"), n);
    float tw = text_width(F_SEMI, 24, b), w = 20 + 16 + 12 + tw + 22, h = 58, y = 50;
    float right = UI_W - 310 - 36 - text_width(F_REG, 22, T("Move app")) - 28;
    float x = app_overlay_place ? app_overlay_place(right, w) : right - w;
    fill_rrect(x, y, w, h, h / 2, RGBA(18, 20, 28, 205));
    stroke_rrect(x, y, w, h, h / 2, 1, RGBA(255, 255, 255, 22));
    fill_circle(x + 20 + 8, y + h / 2, 8, price_color(ni));
    text_draw(F_SEMI, 24, x + 20 + 16 + 12, y + 14, C_TEXT, AL_LEFT, b);
}

/* ---------- the choices at the top (chips): area, grid company, surcharge - chosen right here, not in Settings ---------- */
typedef struct {
    int sel;       /* the chip in focus */
    bool on_chips; /* the focus: the chips at the top (↑), otherwise the chart */
    time_t sel_t;  /* the hour chosen in the chart; 0 = now (follows the clock) */
} ElView;
enum { CH_AREA, CH_GRID, CH_FEE, CH_TOP, N_CH };
static int opt_at(const char *const *o, const char *key, const char *def) {
    const char *v = cfg_get(key, def);
    for (int i = 0; o[i]; i++) if (!strcmp(o[i], v)) return i;
    return 0;
}
static void area_picked(void *ud, int idx) {
    (void)ud;
    if (idx < 0 || !strcmp(area(), idx == 0 ? "DK1" : "DK2")) return;
    switch_area();
}
static void grid_picked(void *ud, int idx) {
    (void)ud;
    if (idx < 0) return;
    cfg_set("el_grid", grid_o[idx]);
    grid_changed();
}
static void fee_picked(void *ud, int idx) {
    (void)ud;
    if (idx < 0) return;
    cfg_set("el_fee", fee_o[idx]);
    el_recalc();
}
/* translated copies of a label list for choice_open; [0] can be replaced */
static int labels_tr(const char *const *l, const char **out, int max, const char *first) {
    int n = 0;
    for (; l[n] && n < max; n++) out[n] = T(l[n]);
    if (first && n) out[0] = first;
    return n;
}
static void pick_grid(const char *title) {
    const char *it[40];
    int n = labels_tr(grid_l, it, 40, T("I don't know - show the spot price"));
    choice_open(title, it, n, opt_at(grid_o, "el_grid", ""), grid_picked, NULL);
}
static void chip_open(int c) {
    if (c == CH_TOP) {
        cfg_set_int("el_topbar", !cfg_int("el_topbar", 1));
    } else if (c == CH_AREA) {
        const char *it[] = {T("West Denmark (DK1)"), T("East Denmark (DK2)")};
        choice_open(T("Price area\nWest: Jutland and Funen. East: Zealand, the islands and Bornholm"), it, 2, !strcmp(area(), "DK1") ? 0 : 1, area_picked, NULL);
    } else if (c == CH_GRID) {
        pick_grid(T("Grid company\nThe company that owns the cables to your home - it is on your electricity bill"));
    } else {
        const char *it[20];
        int n = labels_tr(fee_l, it, 20, NULL);
        choice_open(T("Supplier's surcharge\nWhat your electricity company adds per kWh, with VAT - on your bill or in your contract"), it, n, opt_at(fee_o, "el_fee", "0"), fee_picked, NULL);
    }
}
static void el_enter(Screen *s) {
    (void)s;
    el_tick(); /* opening the app does not fetch by itself: see next_refresh */
    /* the first time: ask the one thing that cannot be guessed (the area is guessed from the Weather town) */
    if (draw_chips && !cfg_int("el_asked", 0)) {
        cfg_set_int("el_asked", 1);
        if (!grid()) pick_grid(T("Who owns the cables to your home?\nIt is on your electricity bill - it gives the full price. You can change it at the top"));
    }
}
static void el_update(Screen *s, float dt) { (void)s; (void)dt; el_tick(); }

/* the hour shown in the chart and the big number: the chosen one while it still exists, otherwise now */
static int sel_idx(const ElView *v, int ni) {
    int a, e;
    day_range(ni, &a, &e);
    if (v->sel_t) for (int i = a; i < P.n; i++) if (P.h[i].t == v->sel_t) return i;
    return ni;
}
static void el_draw(Screen *s) {
    draw_background();
    draw_topbar(NULL);
    float x0 = 120;
    text_draw(F_TITLE, 52, x0, 130, C_TEXT, AL_LEFT, T("Electricity price"));
    ElView *v = s->st;
    if (draw_chips) {
        char g[96], f[64], tb[96];
        const char *gn = grid_name();
        if (*gn) snprintf(g, sizeof g, T("Grid company: %s"), gn);
        else snprintf(g, sizeof g, "%s", T("Choose grid company"));
        snprintf(f, sizeof f, T("Surcharge: %s"), T(fee_l[opt_at(fee_o, "el_fee", "0")]));
        snprintf(tb, sizeof tb, "%s: %s", T("Price on the home screen"), cfg_int("el_topbar", 1) ? T("On") : T("Off"));
        const char *chips[N_CH] = {area_name(area()), g, f, tb};
        draw_chips(x0, 196, chips, N_CH, v->on_chips ? v->sel : -1);
    } else {
        text_draw(F_REG, 26, x0, 196, C_TEXT3, AL_LEFT, area_name(area()));
    }
    int ni = now_idx();
    if (!P.ok || ni < 0) {
        if (fetching) draw_spinner(UI_W / 2, UI_H / 2, 30, C_TEXT);
        else draw_empty(T("No prices right now"), T("The prices could not be fetched - check the network."));
        if (!draw_chips) draw_keybar(x0, UI_H - 62, NULL, NULL, T("Switch area"), NULL, NULL);
        return;
    }
    char b[64], k[16], line[400];
    /* now, or the hour chosen in the chart */
    int si = sel_idx(v, ni);
    fmt_kr(now_kr(si), b, sizeof b);
    Color c = price_color(si);
    fill_circle(x0 + 34, 380, 26, c);
    text_draw(F_BOLD, 150, x0 + 84, 298, C_TEXT, AL_LEFT, b);
    if (si == ni) snprintf(line, sizeof line, "%s", T("kr/kWh now"));
    else {
        char h1[8], h2[8];
        fmt_hour(P.h[si].t, h1, sizeof h1);
        fmt_hour(P.h[si].t + 3600, h2, sizeof h2);
        snprintf(line, sizeof line, T("kr/kWh  ·  %s %s-%s"), day_word(P.h[si].t), h1, h2);
    }
    text_draw(F_SEMI, 36, x0 + 94 + text_width(F_BOLD, 150, b), 346, C_TEXT2, AL_LEFT, line);
    /* the cheapest hours and the day's numbers, on the right */
    float rx = 1080, ry = 292;
    float avg;
    for (int len = 1; len <= 3; len += 2) {
        int r = cheapest_run(len, &avg);
        if (r < 0) continue;
        char a[8], e[8];
        fmt_hour(P.h[r].t, a, sizeof a);
        fmt_hour(P.h[r].t + len * 3600, e, sizeof e);
        fmt_kr(avg, k, sizeof k);
        snprintf(line, sizeof line, len == 1 ? T("Cheapest hour: %s %s-%s  ·  %s kr") : T("Cheapest 3 hours: %s %s-%s  ·  %s kr"),
                 day_word(P.h[r].t), a, e, k);
        text_draw(F_SEMI, 28, rx, ry, EL_GREEN, AL_LEFT, line);
        ry += 50;
    }
    int a, e;
    day_range(ni, &a, &e);
    float lo = 1e9f, hi = -1e9f, sum = 0;
    for (int i = a; i < e; i++) { lo = fminf(lo, P.h[i].kr); hi = fmaxf(hi, P.h[i].kr); sum += P.h[i].kr; }
    char l1[16], l2[16], l3[16];
    fmt_kr(lo, l1, sizeof l1);
    fmt_kr(hi, l2, sizeof l2);
    fmt_kr(sum / (e - a), l3, sizeof l3);
    snprintf(line, sizeof line, T("Today: lowest %s  ·  highest %s  ·  average %s kr"), l1, l2, l3);
    text_draw(F_REG, 26, rx, ry + 4, C_TEXT2, AL_LEFT, line);

    /* the chart: today and tomorrow when it is there */
    float cy = 598, chh = 300, cleft = 56;
    draw_panel(x0 - 30, cy - 84, UI_W - 2 * x0 + 60, chh + 154, 28, 1);
    draw_chart(x0 + cleft, cy, UI_W - 2 * x0 - cleft, chh, a, P.n, true, si);
    text_draw(F_REG, 22, x0, cy - 66, C_TEXT3, AL_LEFT, T("Use the arrows to see the price hour by hour"));
    if (e >= P.n) text_draw(F_REG, 22, UI_W - x0, cy - 66, C_TEXT3, AL_RIGHT, T("Tomorrow's prices come at about 13:00"));
    if (with_tariffs()) {
        snprintf(line, sizeof line,
                 fee() > 0 ? T("Full price with VAT: spot price, grid tariff from %s, Energinet's tariffs, electricity tax and your supplier's surcharge")
                 : draw_chips ? T("Price with VAT: spot price, grid tariff from %s, Energinet's tariffs and electricity tax - add your supplier's surcharge at the top")
                              : T("Price with VAT: spot price, grid tariff from %s, Energinet's tariffs and electricity tax - your supplier's surcharge can be added in Settings"),
                 grid_name());
        text_draw(F_REG, 22, x0, UI_H - 70, C_TEXT3, AL_LEFT, line);
    } else {
        text_draw(F_REG, 22, x0, UI_H - 70, C_TEXT3, AL_LEFT,
                  grid() ? T("Spot price with VAT - the grid tariff is being fetched")
                  : draw_chips ? T("Spot price with VAT only - choose your grid company at the top to see the full price")
                               : T("Spot price with VAT only - choose your grid company in Settings to see the full price"));
    }
    if (!draw_chips) draw_keybar(x0, UI_H - 62, NULL, NULL, T("Switch area"), NULL, NULL);
}
static bool el_input(Screen *s, const InputEvent *ev) {
    ElView *v = s->st;
    if (ev->a == A_YELLOW && !ev->repeat) { switch_area(); return true; } /* shortcut */
    int ni = now_idx();
    if (!v->on_chips && (ev->a == A_LEFT || ev->a == A_RIGHT)) { /* the chart: one hour at a time */
        if (!P.ok || ni < 0) return true;
        int a, e, si = sel_idx(v, ni) + (ev->a == A_LEFT ? -1 : 1);
        day_range(ni, &a, &e);
        if (si >= a && si < P.n) v->sel_t = si == ni ? 0 : P.h[si].t;
        return true;
    }
    if (!draw_chips) {
        if (ev->a == A_OK && !ev->repeat) { switch_area(); return true; }
        return false;
    }
    if (ev->a == A_UP) { v->on_chips = true; return true; }
    if (ev->a == A_DOWN) { v->on_chips = false; return true; }
    if (!v->on_chips) {
        if (ev->a == A_OK && !ev->repeat) { v->sel_t = 0; return true; } /* back to now */
        return false;
    }
    if (ev->a == A_OK && !ev->repeat) { chip_open(v->sel); return true; }
    if (ev->a == A_LEFT || ev->a == A_RIGHT) { buttons_nav(&v->sel, N_CH, ev); return true; }
    return false;
}
static void el_destroy(Screen *s) {
    free(s->st);
    free(s);
}
static Screen *electricity_screen(void) {
    Screen *s = calloc(1, sizeof *s);
    s->name = "electricity";
    s->st = xcalloc(1, sizeof(ElView));
    s->enter = el_enter;
    s->update = el_update;
    s->draw = el_draw;
    s->input = el_input;
    s->destroy = el_destroy;
    return s;
}

/* ---------- the app ---------- */
static void electricity_forget(void) {
    el_gen++;
    fetching = false;
    memset(&P, 0, sizeof P);
    next_fetch = 0;
    { char p[512]; cache_path(p, sizeof p); remove(p); }
    cfg_set("el_area", "");
    tr_gen++;
    tr_fetching = tr_ok = false;
    tr_key[0] = 0;
    tr_next = 0;
    free(TR);
    TR = NULL;
    n_tr = 0;
    api_reset();
    api_slug[0] = api_slug_gln[0] = 0;
    spot_failed = false;
    cfg_set("el_grid", "");
    cfg_set("el_fee", "");
    cfg_set("el_asked", "");
}
static const char *area_value(void) { return area_name(area()); }
static const char *const el_onoff_v[] = {"0", "1", NULL}, *const el_onoff_l[] = {N_("Off"), N_("On"), NULL};
static void price_preview(HomePreview *p) {
    int i = now_idx();
    if (!P.ok || i < 0) return;
    char kr[24], hour[8];
    fmt_kr(now_kr(i), kr, sizeof kr);
    snprintf(p->value, sizeof p->value, T("%s kr"), kr);
    for (int j = 1; j <= 3 && i + j < P.n; j++) {
        fmt_hour(P.h[i+j].t, hour, sizeof hour);
        fmt_kr(P.h[i+j].kr, kr, sizeof kr);
        snprintf(p->next[j-1], sizeof p->next[0], "%s:  %s", hour, kr);
    }
}
/* NotaTV after 1.0.43: the bottom right of the home screen */
#define PANEL_HOURS 24
/* the cheapest three hours in a row among those the small chart shows */
static int panel_cheapest(int from, int to, float *avg) {
    int best = -1;
    float bs = 1e9f;
    for (int i = from; i + 3 <= to; i++) {
        float s = P.h[i].kr + P.h[i + 1].kr + P.h[i + 2].kr;
        if (s < bs) { bs = s; best = i; }
    }
    *avg = bs / 3;
    return best;
}
static bool price_panel(HomePanel *p) {
    int ni = now_idx();
    if (!P.ok || ni < 0) return false;
    char kr[24], a[8], e[8];
    fmt_kr(now_kr(ni), kr, sizeof kr);
    snprintf(p->icon, sizeof p->icon, "bolt");
    snprintf(p->title, sizeof p->title, T("%s kr"), kr);
    if (cfg_int("el_topbar", 1)) snprintf(p->status, sizeof p->status, "%s", p->title);
    snprintf(p->label, sizeof p->label, "%s", T("Right now"));
    float avg;
    int r = panel_cheapest(ni, ni + PANEL_HOURS < P.n ? ni + PANEL_HOURS : P.n, &avg);
    if (r >= 0) {
        fmt_hour(P.h[r].t, a, sizeof a);
        fmt_hour(P.h[r].t + 3 * 3600, e, sizeof e);
        fmt_kr(avg, kr, sizeof kr);
        snprintf(p->aside, sizeof p->aside, T("Cheapest %s-%s  ·  %s kr"), a, e, kr);
    }
    return true;
}
/* a bar per hour from now on: now in the focus color, the cheapest three hours bright */
static void price_chart(float x, float y, float w, float h) {
    int ni = now_idx(), to = ni + PANEL_HOURS < P.n ? ni + PANEL_HOURS : P.n;
    if (!P.ok || ni < 0) return;
    float hi = 0.1f, lo = 0, avg, step = w / PANEL_HOURS, bars = h - 34;
    for (int i = ni; i < to; i++) { hi = fmaxf(hi, P.h[i].kr); lo = fminf(lo, P.h[i].kr); }
    int r = panel_cheapest(ni, to, &avg);
    float zero = y + bars * hi / (hi - lo); /* a price can be below zero */
    for (int i = ni; i < to; i++) {
        float bh = fmaxf(4, bars * fabsf(P.h[i].kr) / (hi - lo)), bx = x + (i - ni) * step;
        bool cheap = r >= 0 && i >= r && i < r + 3;
        fill_rrect(bx, P.h[i].kr < 0 ? zero : zero - bh, step * .7f, bh, 3,
                   i == ni ? HOME_FOCUS : color_alpha(HOME_TEXT, cheap ? .95f : .34f));
        if ((i - ni) % 4) continue;
        char hour[8];
        fmt_hour(P.h[i].t, hour, sizeof hour);
        text_draw(F_SANS, 26, bx, y + h - 28, color_alpha(HOME_TEXT, .8f), AL_LEFT, i == ni ? T("Now") : hour);
    }
}
static void el_init(void) {
    if (app_set_panel) app_set_panel("electricity", price_panel, price_chart);
    if (app_set_preview) app_set_preview("electricity", price_preview);
    prices_load();
    if (app_set_overlay) app_set_overlay("electricity", el_overlay);
}
static const Item el_items[] = {
    {N_("Price area"), IT_ACTION, .action = switch_area, .value = area_value,
     .help = N_("West: Jutland and Funen. East: Zealand, the islands and Bornholm")},
    {N_("Grid company"), IT_CYCLE, "el_grid", "", grid_o, grid_l, .changed = grid_changed,
     .help = N_("The company that owns the cables to your home - it is on your electricity bill. Gives the full price")},
    {N_("Supplier's surcharge"), IT_CYCLE, "el_fee", "0", fee_o, fee_l, .changed = el_recalc,
     .help = N_("What your electricity company adds per kWh, with VAT - it is on your bill or in your contract")},
    {N_("Price on the home screen"), IT_CYCLE, "el_topbar", "1", el_onoff_v, el_onoff_l,
     .help = N_("The price right now at the top of the home screen")},
};
const NotaApp nota_app = {
    NOTA_API, "electricity", "Electricity price", N_("The electricity price hour by hour, today and tomorrow"), APP_VERSION, 78, 0,
    ICON_STAR, {34, 197, 94, 255}, {15, 95, 51, 255}, {255, 255, 255, 255},
    .open = electricity_screen, .init = el_init, .tick = el_tick, .forget = electricity_forget,
    .settings = el_items, .n_settings = sizeof el_items / sizeof el_items[0],
    .draw_shelf = el_shelf,
};

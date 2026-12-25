/* Peezy: the Plex backend (blocking - called from jobs). Our own code against Plex's API:
 *   sign-in: plex.tv PIN (plex.tv/link), the account's servers from plex.tv/api/v2/resources, the first address that
 *   answers /identity (local first, then remote, then relay)
 *   rows: /hubs (the server's own home rows: Continue Watching, Recently Added in each library ...)
 *   libraries: /library/sections, items with sort/filter/paging, genres, children, search (/hubs/search)
 *   playback: direct play of the part, markers (intro/credits), the tracks chosen in Plex, timeline + scrobble */
#include "pz.h"
#include <ctype.h>
#include <math.h>
#include <time.h>
#include <unistd.h>

#define PLEX_TV "https://plex.tv"

/* ---------- HTTP ---------- */
typedef struct { char h[8][400]; const char *p[9]; } Hdrs;
static const char *const *hdrs(Hdrs *H, const char *token) {
    int n = 0;
    char dn[128];
    snprintf(H->h[n++], 400, "Accept: application/json");
    snprintf(H->h[n++], 400, "X-Plex-Product: Peezy");
    snprintf(H->h[n++], 400, "X-Plex-Version: %s", APP_VERSION);
    snprintf(H->h[n++], 400, "X-Plex-Client-Identifier: %s", pz_client_id());
    snprintf(H->h[n++], 400, "X-Plex-Platform: Linux");
    snprintf(H->h[n++], 400, "X-Plex-Device-Name: %s", pz_device_name(dn, sizeof dn));
    if (token && *token) snprintf(H->h[n++], 400, "X-Plex-Token: %s", token);
    for (int i = 0; i < n; i++) H->p[i] = H->h[i];
    H->p[n] = NULL;
    return H->p;
}

/* GET/PUT/POST to a full address; the JSON answer (NULL on failure). status may be NULL */
static cJSON *req(const char *method, const char *url, const char *token, long timeout, long *status) {
    Hdrs H;
    HttpBuf b;
    memset(&b, 0, sizeof b);
    cJSON *j = NULL;
    bool ok = http_request(method, url, hdrs(&H, token), strcmp(method, "GET") ? "" : NULL, &b, timeout);
    if (status) *status = ok ? b.status : 0;
    pz_err_note(ok ? b.status : 0);
    if (ok && b.status / 100 == 2 && b.data) j = cJSON_Parse(b.data);
    http_free(&b);
    explicit_bzero(&H, sizeof H);
    return j;
}

/* the stored address does not answer: the first of the server's other addresses that answers /identity (Plezy's
   endpoint failover: GETs only, on no answer or a 5xx, never on 4xx). The job's copy of the server takes it at once
   (the rest of the job uses it); the main thread gets it with pz_url_note and saves it. */
static bool failover(const PzServer *s) {
    if (s->kind != PZ_PLEX) return false;
    for (int i = 0; i < s->nalt; i++) {
        if (!s->alt[i][0] || !strcmp(s->alt[i], s->url)) continue;
        char *url = str_printf("%s/identity", s->alt[i]);
        long st = 0;
        int keep = pz_err; /* a failed try is not the request's error */
        cJSON_Delete(req("GET", url, s->token, 5, &st));
        pz_err = keep;
        free(url);
        if (st == 200) {
            PzServer *w = (PzServer *)s; /* the job's own copy */
            snprintf(w->url, sizeof w->url, "%s", s->alt[i]);
            pz_url_note(s, s->url);
            return true;
        }
    }
    return false;
}

/* a server path ("/library/sections") */
static cJSON *sget(const PzServer *s, const char *path, long *status) {
    long st = 0;
    int keep = pz_err;
    char *url = str_printf("%s%s", s->url, path);
    cJSON *j = req("GET", url, s->token, 20, &st);
    free(url);
    if ((st == 0 || st >= 500) && failover(s)) {
        pz_err = keep;
        url = str_printf("%s%s", s->url, path);
        j = req("GET", url, s->token, 20, &st);
        free(url);
    }
    if (status) *status = st;
    return j;
}
static bool scall(const PzServer *s, const char *method, const char *path) {
    char *url = str_printf("%s%s", s->url, path);
    long st = 0;
    cJSON_Delete(req(method, url, s->token, 15, &st));
    free(url);
    return st / 100 == 2;
}
static cJSON *mc(cJSON *j) { return cJSON_GetObjectItem(j, "MediaContainer"); }

/* ---------- images ---------- */
static char *img(const PzServer *s, const char *path, int w, int h) {
    if (!path || !*path) return NULL;
    char *e = url_encode(path);
    char *u = str_printf("%s/photo/:/transcode?width=%d&height=%d&minSize=1&upscale=1&url=%s&X-Plex-Token=%s", s->url, w, h, e, s->token);
    free(e);
    return u;
}

/* ---------- items ---------- */
static PzType type_of(const char *t) {
    if (!t) return PT_OTHER;
    if (!strcmp(t, "movie")) return PT_MOVIE;
    if (!strcmp(t, "show")) return PT_SHOW;
    if (!strcmp(t, "season")) return PT_SEASON;
    if (!strcmp(t, "episode")) return PT_EPISODE;
    if (!strcmp(t, "collection") || !strcmp(t, "playlist")) return PT_FOLDER;
    return PT_OTHER;
}

static void parse(const PzServer *s, int si, const cJSON *m, PzItem *it) {
    memset(it, 0, sizeof *it);
    it->srv = si;
    it->type = type_of(json_opt(m, "type"));
    it->id = json_dup(m, "ratingKey");
    it->title = json_dup(m, "title");
    it->summary = json_dup(m, "summary");
    it->rating = json_dup(m, "contentRating");
    it->year = (int)json_num(m, "year");
    it->dur = json_num(m, "duration") / 1000.0;
    it->pos = json_num(m, "viewOffset") / 1000.0;
    it->viewed_at = json_num(m, "lastViewedAt");
    it->added_at = json_num(m, "addedAt");
    double ar = json_num(m, "audienceRating"), rt = json_num(m, "rating");
    it->score10 = ar > 0 ? (int)lround(ar * 10) : rt > 0 ? (int)lround(rt * 10) : -1;
    it->children = (int)json_num(m, "childCount");
    int leaves = (int)json_num(m, "leafCount"), seen = (int)json_num(m, "viewedLeafCount");
    if (it->type == PT_SHOW || it->type == PT_SEASON) {
        it->unwatched = leaves - seen;
        it->played = leaves > 0 && seen >= leaves;
        if (it->type == PT_SEASON) {
            it->season = (int)json_num(m, "index");
            it->show = json_dup(m, "parentTitle");
            it->show_id = json_dup(m, "parentRatingKey");
        }
    } else it->played = json_num(m, "viewCount") > 0;
    if (it->type == PT_EPISODE) {
        it->show = json_dup(m, "grandparentTitle");
        it->show_id = json_dup(m, "grandparentRatingKey");
        it->season_id = json_dup(m, "parentRatingKey");
        it->season = (int)json_num(m, "parentIndex");
        it->episode = (int)json_num(m, "index");
    }
    /* images: posters are the show's for episodes; the 16:9 picture is the episode's still or the backdrop */
    it->playlist = json_opt(m, "type") && !strcmp(json_opt(m, "type"), "playlist");
    if (it->playlist) {
        it->children = (int)json_num(m, "leafCount");
        it->dur = json_num(m, "duration") / 1000.0;
    }
    const char *poster = it->playlist && json_opt(m, "composite") ? json_opt(m, "composite") : it->type == PT_EPISODE ? (json_opt(m, "grandparentThumb") ? json_opt(m, "grandparentThumb") : json_opt(m, "thumb"))
                       : it->type == PT_SEASON && !json_opt(m, "thumb") ? json_opt(m, "parentThumb") : json_opt(m, "thumb");
    const char *art = json_opt(m, "art") ? json_opt(m, "art") : json_opt(m, "grandparentArt");
    it->poster = img(s, poster, 400, 600);
    it->thumb = it->type == PT_EPISODE ? img(s, json_opt(m, "thumb"), 768, 432) : img(s, art, 768, 432);
    it->backdrop = img(s, art, 1920, 1080);
    /* extras (clips): their own 16:9 still; trailers are found by subtype (Plezy: "trailer", extraType 1) */
    if (json_opt(m, "type") && !strcmp(json_opt(m, "type"), "clip")) {
        const char *sub = json_opt(m, "subtype");
        it->trailer = (sub && !strcmp(sub, "trailer")) || json_num(m, "extraType") == 1;
        if (json_opt(m, "thumb")) { free(it->thumb); it->thumb = img(s, json_opt(m, "thumb"), 768, 432); }
    }
    const cJSON *im;
    cJSON_ArrayForEach(im, cJSON_GetObjectItem(m, "Image")) {
        const char *ty = json_opt(im, "type");
        if (ty && !strcmp(ty, "clearLogo")) { it->logo = img(s, json_opt(im, "url"), 900, 260); break; }
    }
    /* external ids (folding the same title on two servers) */
    char g[300] = "";
    const cJSON *gu;
    cJSON_ArrayForEach(gu, cJSON_GetObjectItem(m, "Guid")) {
        const char *id = json_opt(gu, "id");
        if (id && strlen(g) + strlen(id) + 2 < sizeof g) { strcat(g, id); strcat(g, "|"); }
    }
    if (g[0]) it->guid = str_dup(g);
    const cJSON *media = cJSON_GetArrayItem(cJSON_GetObjectItem(m, "Media"), 0);
    it->part = json_dup(cJSON_GetArrayItem(cJSON_GetObjectItem(media, "Part"), 0), "key");
}

static int parse_list(const PzServer *s, int si, const cJSON *arr, PzItem **out, int n0) {
    int n = n0;
    const cJSON *m;
    cJSON_ArrayForEach(m, arr) {
        if (!json_opt(m, "ratingKey")) continue;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        parse(s, si, m, &(*out)[n++]);
    }
    return n;
}

/* ---------- rows ---------- */
/* a /hubs answer as rows ("Continue Watching" first) */
static int hubs(const PzServer *s, int si, const char *path, PzRow **out) {
    *out = NULL;
    cJSON *j = sget(s, path, NULL);
    int n = 0;
    const cJSON *h;
    cJSON_ArrayForEach(h, cJSON_GetObjectItem(mc(j), "Hub")) {
        const char *id = json_opt(h, "hubIdentifier"), *ty = json_opt(h, "type");
        if (ty && strcmp(ty, "movie") && strcmp(ty, "show") && strcmp(ty, "episode") && strcmp(ty, "mixed") && strcmp(ty, "season")) continue;
        PzRow r = {0};
        snprintf(r.title, sizeof r.title, "%s", json_opt(h, "title") ? json_opt(h, "title") : "");
        r.cont = id && (strstr(id, "continue") || strstr(id, "ondeck") || strstr(id, "onDeck") || strstr(id, "inprogress"));
        r.n = parse_list(s, si, cJSON_GetObjectItem(h, "Metadata"), &r.it, 0);
        if (!r.n) { free(r.it); continue; }
        r.srv = si;
        r.order = r.cont ? 0 : 10 + n;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        (*out)[n++] = r;
    }
    cJSON_Delete(j);
    for (int i = 1; i < n; i++) /* continue watching first (Plezy) */
        if ((*out)[i].cont && !(*out)[0].cont) { PzRow t = (*out)[i]; memmove(*out + 1, *out, sizeof t * (size_t)i); (*out)[0] = t; break; }
    return n;
}
static int p_rows(const PzServer *s, int si, PzRow **out) { return hubs(s, si, "/hubs?count=20&includeImages=1&includeGuids=1", out); }
static int p_cont(const PzServer *s, int si, PzItem **out) {
    *out = NULL;
    cJSON *j = sget(s, "/library/onDeck?includeImages=1&includeGuids=1", NULL);
    int n = parse_list(s, si, cJSON_GetObjectItem(mc(j), "Metadata"), out, 0);
    cJSON_Delete(j);
    return n;
}
static int p_lib_rows(const PzServer *s, int si, const PzLib *lib, PzRow **out) {
    char *path = str_printf("/hubs/sections/%s?count=20&includeImages=1&includeGuids=1", lib->id);
    int n = hubs(s, si, path, out);
    free(path);
    return n;
}

/* ---------- libraries ---------- */
static int p_libraries(const PzServer *s, int si, PzLib **out) {
    *out = NULL;
    cJSON *j = sget(s, "/library/sections", NULL);
    int n = 0;
    const cJSON *d;
    cJSON_ArrayForEach(d, cJSON_GetObjectItem(mc(j), "Directory")) {
        const char *ty = json_opt(d, "type"), *key = json_opt(d, "key");
        if (!ty || !key) continue;
        PzLibKind k = !strcmp(ty, "movie") ? PL_MOVIES : !strcmp(ty, "show") ? PL_SHOWS : !strcmp(ty, "artist") ? PL_MUSIC : PL_OTHER;
        if (k == PL_OTHER) continue;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        PzLib *l = &(*out)[n++];
        memset(l, 0, sizeof *l);
        l->srv = si;
        l->kind = k;
        snprintf(l->id, sizeof l->id, "%s", key);
        snprintf(l->title, sizeof l->title, "%s", json_opt(d, "title") ? json_opt(d, "title") : key);
    }
    cJSON_Delete(j);
    return n;
}

static int p_items(const PzServer *s, int si, const PzLib *lib, const PzQuery *q, PzItem **out, int *total) {
    *out = NULL;
    *total = 0;
    static const char *sorts[PS_COUNT] = {"titleSort", "addedAt", "year", "audienceRating"};
    bool desc = q->sort == PS_TITLE ? q->desc : !q->desc; /* newest/best first unless reversed */
    char filt[200] = "";
    if (q->unwatched) strcat(filt, "&unwatched=1");
    if (q->genre[0]) {
        char *e = url_encode(q->genre);
        snprintf(filt + strlen(filt), sizeof filt - strlen(filt), "&genre=%s", e);
        free(e);
    }
    char *path = str_printf("/library/sections/%s/all?type=%d&sort=%s:%s%s&includeGuids=1"
                            "&X-Plex-Container-Start=%d&X-Plex-Container-Size=%d",
                            lib->id, lib->kind == PL_SHOWS ? 2 : 1, sorts[q->sort], desc ? "desc" : "asc", filt, q->start, q->count);
    cJSON *j = sget(s, path, NULL);
    free(path);
    int n = parse_list(s, si, cJSON_GetObjectItem(mc(j), "Metadata"), out, 0);
    *total = (int)json_num(mc(j), "totalSize");
    if (*total < q->start + n) *total = q->start + n;
    cJSON_Delete(j);
    return n;
}

static char *url_decode(const char *in) {
    char *o = xcalloc(1, strlen(in) + 1), *d = o;
    for (const char *p = in; *p; p++) {
        if (*p == '%' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2])) {
            char h[3] = {p[1], p[2], 0};
            *d++ = (char)strtol(h, NULL, 16);
            p += 2;
        } else *d++ = *p == '+' ? ' ' : *p;
    }
    return o;
}

/* a query value from a Plex key ("/library/sections/1/all?genre=11" -> "11") */
static char *qparam(const char *key, const char *name) {
    const char *q = key ? strchr(key, '?') : NULL;
    size_t nl = strlen(name);
    while (q && *q) {
        q++;
        if (!strncmp(q, name, nl) && q[nl] == '=') {
            const char *v = q + nl + 1, *e = strchr(v, '&');
            char *raw = xstrndup(v, e ? (size_t)(e - v) : strlen(v)), *d = url_decode(raw);
            free(raw);
            return d;
        }
        q = strchr(q, '&');
    }
    return NULL;
}

/* genres with a picture (/categories, Plex 1.40+), else the plain list (/genre) */
static int p_genres(const PzServer *s, int si, const PzLib *lib, PzItem **out) {
    *out = NULL;
    int n = 0;
    for (int pass = 0; pass < 2 && !n; pass++) {
        char *path = str_printf(pass ? "/library/sections/%s/genre" : "/library/sections/%s/categories", lib->id);
        cJSON *j = sget(s, path, NULL);
        free(path);
        const cJSON *d;
        cJSON_ArrayForEach(d, cJSON_GetObjectItem(mc(j), "Directory")) {
            const char *t = json_opt(d, "title"), *k = json_opt(d, "key");
            if (!t || !k) continue;
            char *val = pass ? str_dup(k) : qparam(k, "genre");
            if (!val || !*val) { free(val); continue; }
            *out = xrealloc(*out, sizeof **out * (n + 1));
            PzItem *g = &(*out)[n++];
            memset(g, 0, sizeof *g);
            g->srv = si;
            g->type = PT_OTHER;
            g->title = str_dup(t);
            g->id = val;
            const char *th = json_opt(d, "thumb");
            char *art = th ? qparam(th, "url") : NULL; /* the category picture is a transcode of the art */
            g->thumb = img(s, art ? art : th, 768, 432);
            free(art);
        }
        cJSON_Delete(j);
    }
    return n;
}

static int p_page(const PzServer *s, int si, const char *path0, int start, int count, PzItem **out, int *total) {
    *out = NULL;
    char *path = str_printf("%s%sX-Plex-Container-Start=%d&X-Plex-Container-Size=%d", path0, strchr(path0, '?') ? "&" : "?", start, count);
    cJSON *j = sget(s, path, NULL);
    free(path);
    int n = parse_list(s, si, cJSON_GetObjectItem(mc(j), "Metadata"), out, 0);
    *total = (int)json_num(mc(j), "totalSize");
    if (*total < start + n) *total = start + n;
    cJSON_Delete(j);
    return n;
}
static int p_collections(const PzServer *s, int si, const PzLib *lib, int start, int count, PzItem **out, int *total) {
    char *p = str_printf("/library/sections/%s/collections?includeGuids=1", lib->id);
    int n = p_page(s, si, p, start, count, out, total);
    free(p);
    return n;
}
/* playlists belong to the server, not the library (as in Plezy): the video ones, or the audio ones for music */
static int p_playlists(const PzServer *s, int si, const PzLib *lib, int start, int count, PzItem **out, int *total) {
    return p_page(s, si, lib->kind == PL_MUSIC ? "/playlists?playlistType=audio" : "/playlists?playlistType=video", start, count, out, total);
}

static int p_letters(const PzServer *s, const PzLib *lib, const PzQuery *q, PzLetter **out) {
    *out = NULL;
    char filt[200] = "";
    if (q->unwatched) strcat(filt, "&unwatched=1");
    if (q->genre[0]) {
        char *e = url_encode(q->genre);
        snprintf(filt + strlen(filt), sizeof filt - strlen(filt), "&genre=%s", e);
        free(e);
    }
    char *path = str_printf("/library/sections/%s/firstCharacter?type=%d%s", lib->id, lib->kind == PL_SHOWS ? 2 : 1, filt);
    cJSON *j = sget(s, path, NULL);
    free(path);
    int n = 0;
    const cJSON *d;
    cJSON_ArrayForEach(d, cJSON_GetObjectItem(mc(j), "Directory")) {
        const char *t = json_opt(d, "title") ? json_opt(d, "title") : json_opt(d, "key");
        int c = (int)json_num(d, "size");
        if (!t || c <= 0) continue;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        snprintf((*out)[n].ch, sizeof (*out)[n].ch, "%s", t);
        (*out)[n++].count = c;
    }
    cJSON_Delete(j);
    return n;
}

static int p_children(const PzServer *s, int si, const PzItem *p, PzItem **out) {
    *out = NULL;
    char *path = p->playlist ? str_printf("/playlists/%s/items?includeGuids=1", p->id)
               : p->type == PT_FOLDER ? str_printf("/library/collections/%s/children?includeGuids=1", p->id)
                                      : str_printf("/library/metadata/%s/children?includeGuids=1", p->id);
    cJSON *j = sget(s, path, NULL);
    free(path);
    int n = parse_list(s, si, cJSON_GetObjectItem(mc(j), "Metadata"), out, 0);
    cJSON_Delete(j);
    return n;
}

static bool p_full(const PzServer *s, int si, PzItem *it) {
    char *path = str_printf("/library/metadata/%s?includeGuids=1&includeMarkers=1", it->id);
    cJSON *j = sget(s, path, NULL);
    free(path);
    const cJSON *m = cJSON_GetArrayItem(cJSON_GetObjectItem(mc(j), "Metadata"), 0);
    if (!m) { cJSON_Delete(j); return false; }
    PzItem f;
    parse(s, si, m, &f);
    pz_item_free(it);
    *it = f;
    cJSON_Delete(j);
    return true;
}

static int p_search(const PzServer *s, int si, const char *q, PzItem **out) {
    *out = NULL;
    char *e = url_encode(q), *path = str_printf("/hubs/search?query=%s&limit=30&includeGuids=1", e);
    free(e);
    cJSON *j = sget(s, path, NULL);
    free(path);
    int n = 0;
    const cJSON *h;
    cJSON_ArrayForEach(h, cJSON_GetObjectItem(mc(j), "Hub")) n = parse_list(s, si, cJSON_GetObjectItem(h, "Metadata"), out, n);
    cJSON_Delete(j);
    return n;
}

static int p_cast(const PzServer *s, int si, const PzItem *it, PzItem **out) {
    *out = NULL;
    char *path = str_printf("/library/metadata/%s", it->type == PT_EPISODE && it->show_id ? it->show_id : it->id);
    cJSON *j = sget(s, path, NULL);
    free(path);
    const cJSON *m = cJSON_GetArrayItem(cJSON_GetObjectItem(mc(j), "Metadata"), 0);
    int n = 0;
    const cJSON *r;
    cJSON_ArrayForEach(r, cJSON_GetObjectItem(m, "Role")) {
        if (n >= 30) break;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        PzItem *p = &(*out)[n++];
        memset(p, 0, sizeof *p);
        p->srv = si;
        p->type = PT_PERSON;
        p->id = json_dup(r, "id");
        p->title = json_dup(r, "tag");
        p->summary = json_dup(r, "role");
        const char *th = json_opt(r, "thumb");
        if (th) p->poster = str_dup(th); /* plex.tv / metadata host - already a full address */
    }
    cJSON_Delete(j);
    return n;
}

/* ---------- playback ---------- */
/* surround when the server transcodes (as the Plex app): Plex's Chrome profile (the only platform the
   transcoder takes from us) allows AAC stereo; X-Plex-Client-Profile-Extra can widen it, but the syntax is not
   documented, so the server is asked first (/video/:/transcode/universal/decision answers what it would give without
   starting) and the first extension that gives more than 2 channels is used - remembered per server while Peezy runs.
   None: the address as without it, so nothing gets worse. */
static const char *const surround_try[] = {
    /* Dolby Digital 5.1 (the receiver takes it as passthrough, mpv decodes it otherwise) */
    "add-transcode-target-audio-codec(type=videoProfile&context=streaming&protocol=hls&audioCodec=ac3)"
    "+add-limitation(scope=videoAudioCodec&scopeName=ac3&type=upperBound&name=audio.channels&value=6)",
    "append-transcode-target-codec(type=videoProfile&context=streaming&protocol=hls&audioCodec=ac3)"
    "+add-limitation(scope=videoAudioCodec&scopeName=ac3&type=upperBound&name=audio.channels&value=6)",
    /* AAC 5.1 */
    "add-limitation(scope=videoAudioCodec&scopeName=aac&type=upperBound&name=audio.channels&value=6&onlyTranscodes=true)",
};
#define N_SURROUND ((int)(sizeof surround_try / sizeof *surround_try))
static SDL_AtomicInt surround_lock;
static struct { char id[96]; int pick; } surround_memo[PZ_MAX_SRV]; /* pick: index in surround_try, -1 = none works */
static int surround_n;

static int decision_channels(const cJSON *j) {
    const cJSON *m = cJSON_GetArrayItem(cJSON_GetObjectItem(mc((cJSON *)j), "Metadata"), 0);
    const cJSON *media = cJSON_GetArrayItem(cJSON_GetObjectItem(m, "Media"), 0);
    const cJSON *part = cJSON_GetArrayItem(cJSON_GetObjectItem(media, "Part"), 0);
    int ch = 0;
    const cJSON *st;
    cJSON_ArrayForEach(st, cJSON_GetObjectItem(part, "Stream"))
        if ((int)json_num(st, "streamType") == 2 && (int)json_num(st, "channels") > ch) ch = (int)json_num(st, "channels");
    if (!ch && media) ch = (int)json_num(media, "audioChannels");
    return ch;
}

/* "&X-Plex-Client-Profile-Extra=..." for this transcode, or "" (malloc'd); surround: the file has more than 2 channels */
static char *surround_param(const PzServer *s, const char *q, bool surround) {
    if (!surround) return str_dup(""); /* stereo: nothing to ask for, and playback starts sooner */
    int memo = -1;
    while (!SDL_CompareAndSwapAtomicInt(&surround_lock, 0, 1)) SDL_Delay(1);
    for (int i = 0; i < surround_n; i++) if (!strcmp(surround_memo[i].id, s->id)) memo = surround_memo[i].pick;
    bool known = false;
    for (int i = 0; i < surround_n; i++) known |= !strcmp(surround_memo[i].id, s->id);
    SDL_SetAtomicInt(&surround_lock, 0);
    if (known && memo < 0) return str_dup("");
    int from = known ? memo : 0, to = known ? memo + 1 : N_SURROUND, pick = -1;
    char *out = str_dup("");
    for (int v = from; v < to; v++) {
        char *e = url_encode(surround_try[v]);
        char *url = str_printf("%s/video/:/transcode/universal/decision?%s&X-Plex-Client-Profile-Extra=%s", s->url, q, e);
        int keep = pz_err;
        cJSON *j = req("GET", url, NULL, 15, NULL); /* the token is in q */
        pz_err = keep;
        explicit_bzero(url, strlen(url));
        free(url);
        int ch = j ? decision_channels(j) : 0;
        cJSON_Delete(j);
        SDL_Log("peezy: surround try %d: %d channels", v, ch);
        if (ch > 2) { pick = v; free(out); out = str_printf("&X-Plex-Client-Profile-Extra=%s", e); free(e); break; }
        free(e);
    }
    if (!known) {
        while (!SDL_CompareAndSwapAtomicInt(&surround_lock, 0, 1)) SDL_Delay(1);
        if (surround_n < PZ_MAX_SRV) { snprintf(surround_memo[surround_n].id, sizeof surround_memo[0].id, "%s", s->id); surround_memo[surround_n++].pick = pick; }
        SDL_SetAtomicInt(&surround_lock, 0);
    }
    return out;
}

/* Plex keeps the chosen tracks on the file's part (0 = leave that one as it is; sub -1 = off) */
static bool put_streams(const PzServer *s, const char *part, int audio, int sub) {
    char a[48] = "", b[48] = "";
    if (audio > 0) snprintf(a, sizeof a, "&audioStreamID=%d", audio);
    if (sub) snprintf(b, sizeof b, "&subtitleStreamID=%d", sub > 0 ? sub : 0);
    char *path = str_printf("/library/parts/%s?allParts=1%s%s", part, a, b);
    bool ok = scall(s, "PUT", path);
    free(path);
    return ok;
}

static bool p_play(const PzServer *s, const PzItem *it, const PzPlayOpt *o, PzPlay *out) {
    memset(out, 0, sizeof *out);
    const PzPick *pick = o ? o->pick : NULL;
    char *path = str_printf("/library/metadata/%s?includeMarkers=1", it->id);
    cJSON *j = sget(s, path, NULL);
    free(path);
    const cJSON *m = cJSON_GetArrayItem(cJSON_GetObjectItem(mc(j), "Metadata"), 0);
    const cJSON *media = cJSON_GetArrayItem(cJSON_GetObjectItem(m, "Media"), 0);
    const cJSON *part = cJSON_GetArrayItem(cJSON_GetObjectItem(media, "Part"), 0);
    const char *key = json_opt(part, "key");
    if (!key) { cJSON_Delete(j); return false; }
    out->width = (int)json_num(media, "width");
    /* the tracks chosen in Plex (mpv numbers the audio and the embedded subtitles from 1; files come after) */
    char **ex = xcalloc(40, sizeof *ex);
    int ne = 0, na = 0, nemb = 0, next = 0, aid = 0, sid_emb = 0, sid_ext = 0, chosen_sub = 0;
    int plex_a = 0, plex_s = 0, chosen_a = 0; /* what Plex has saved (the transcoder uses that), and what is wanted */
    int lang_a = 0, lang_s = 0, rank_a = 99, rank_s = 99; /* by NotaTV's languages (transcoding: mpv has no choice there) */
    out->hdr = 1;
    const cJSON *st;
    cJSON_ArrayForEach(st, cJSON_GetObjectItem(part, "Stream")) {
        int ty = (int)json_num(st, "streamType"), sid = (int)json_num(st, "id");
        bool sel = cJSON_IsTrue(cJSON_GetObjectItem(st, "selected"));
        if (sel && ty == 2) plex_a = sid;
        if (sel && ty == 3) plex_s = sid;
        int rk = ty == 2 || ty == 3 ? pz_lang_rank(ty == 2 ? "audio_lang" : "sub_lang", json_opt(st, "languageCode")) : -1;
        if (rk >= 0 && ty == 2 && rk < rank_a) { rank_a = rk; lang_a = sid; }
        if (rk >= 0 && ty == 3 && rk < rank_s && !cJSON_IsTrue(cJSON_GetObjectItem(st, "forced"))) { rank_s = rk; lang_s = sid; }
        /* a choice made on the detail page wins (it is also saved in Plex, but that may have failed) */
        if (pick && ty == 2 && pick->audio > 0) sel = sid == pick->audio;
        if (pick && ty == 3 && pick->sub) sel = pick->sub > 0 && sid == pick->sub;
        if (ty == 1) {
            const char *trc = json_opt(st, "colorTrc");
            if (trc && (!strcmp(trc, "smpte2084") || !strcmp(trc, "arib-std-b67"))) out->hdr = 2;
        } else if (ty == 2) {
            na++;
            if (sel) { aid = na; chosen_a = sid; }
        } else if (ty == 3) {
            if (sel) chosen_sub = sid;
            const char *k = json_opt(st, "key");
            if (!k) { nemb++; if (sel) sid_emb = nemb; }
            else {
                next++;
                if (sel) sid_ext = next;
                if (ne < 30 && !(o && o->height)) ex[ne++] = str_printf("--sub-file=%s%s?X-Plex-Token=%s", s->url, k, s->token);
            }
        }
    }
    bool force = !(o && o->lang_auto) || pick; /* "By NotaTV's languages": only a choice made here is forced */
    if (o && o->height > 0) {
        /* the server transcodes (HLS) from the start position; it burns the chosen subtitle into the picture (its
           HLS stream carries no subtitle track) */
        int h = o->height, w = h * 16 / 9, kbps = h >= 1080 ? 10000 : h >= 720 ? 4000 : 1500;
        char mp[96];
        snprintf(mp, sizeof mp, "/library/metadata/%s", it->id);
        char *ep = url_encode(mp);
        if (!force) { chosen_a = lang_a; chosen_sub = lang_s; }
        /* the transcoder takes the tracks saved on the part: they must be there before it starts */
        char pid[24];
        snprintf(pid, sizeof pid, "%d", (int)json_num(part, "id"));
        bool a_new = chosen_a > 0 && chosen_a != plex_a, s_new = chosen_sub > 0 && chosen_sub != plex_s;
        if (a_new || s_new) put_streams(s, pid, a_new ? chosen_a : 0, s_new ? chosen_sub : 0);
        bool burn = chosen_sub > 0;
        char *q = str_printf("path=%s&offset=%d&protocol=hls&mediaIndex=0&partIndex=0&directPlay=0&directStream=1&fastSeek=1"
                             "&videoResolution=%dx%d&maxVideoBitrate=%d&subtitles=%s&X-Plex-Platform=Chrome&X-Plex-Product=Peezy"
                             "&X-Plex-Client-Identifier=%s&session=peezy-%ld&X-Plex-Token=%s",
                             ep, (int)o->start, w, h, kbps, burn ? "burn" : "none", pz_client_id(), (long)time(NULL), s->token);
        free(ep);
        char *sur = surround_param(s, q, (int)json_num(media, "audioChannels") > 2);
        out->url = str_printf("%s/video/:/transcode/universal/start.m3u8?%s%s", s->url, q, sur);
        explicit_bzero(q, strlen(q));
        free(q);
        free(sur);
        out->offset = o->start;
        out->hdr = 1; /* the transcoded stream is SDR */
        out->width = 0;
    } else {
        out->url = str_printf("%s%s?X-Plex-Token=%s", s->url, key, s->token);
        if (force) {
            if (aid > 0) ex[ne++] = str_printf("--aid=%d", aid);
            int sid = sid_emb ? sid_emb : sid_ext ? nemb + sid_ext : 0;
            ex[ne++] = sid ? str_printf("--sid=%d", sid) : str_dup("--sid=no");
        }
    }
    out->extra = ex;
    const cJSON *mk;
    cJSON_ArrayForEach(mk, cJSON_GetObjectItem(m, "Marker")) {
        const char *ty = json_opt(mk, "type");
        if (!ty || out->skip.n >= (int)(sizeof out->skip.m / sizeof out->skip.m[0])) continue;
        bool credits = !strcmp(ty, "credits");
        if (!credits && strcmp(ty, "intro")) continue;
        out->skip.m[out->skip.n++] = (PlayMarker){json_num(mk, "startTimeOffset") / 1000.0, json_num(mk, "endTimeOffset") / 1000.0, credits};
    }
    out->has_skip = out->skip.n > 0;
    cJSON_Delete(j);
    return true;
}

static void p_progress(const PzServer *s, const PzItem *it, const PzSess *ps, double pos, double dur, int state) {
    static const char *names[] = {"playing", "paused", "stopped"};
    char *path = str_printf("/:/timeline?ratingKey=%s&key=%%2Flibrary%%2Fmetadata%%2F%s&state=%s&time=%d&duration=%d",
                            it->id, it->id, names[state < 0 || state > 2 ? 0 : state], (int)(pos * 1000), (int)(dur * 1000));
    scall(s, "GET", path);
    free(path);
}

static bool p_mark(const PzServer *s, const PzItem *it, bool watched) {
    char *path = str_printf("/:/%s?identifier=com.plexapp.plugins.library&key=%s", watched ? "scrobble" : "unscrobble", it->id);
    bool ok = scall(s, "GET", path);
    free(path);
    return ok;
}

/* ---------- the detail page: related, extras, tracks ---------- */
static int p_related(const PzServer *s, int si, const PzItem *it, PzRow **out) {
    char *path = str_printf("/hubs/metadata/%s/related?count=12&includeGuids=1", it->id);
    int n = hubs(s, si, path, out);
    free(path);
    return n;
}

static int p_extras(const PzServer *s, int si, const PzItem *it, PzItem **out) {
    *out = NULL;
    char *path = str_printf("/library/metadata/%s/extras", it->id);
    cJSON *j = sget(s, path, NULL);
    free(path);
    int n = parse_list(s, si, cJSON_GetObjectItem(mc(j), "Metadata"), out, 0);
    cJSON_Delete(j);
    return n;
}

static void label_of(const cJSON *st, char *out, size_t n) {
    const char *t = json_opt(st, "extendedDisplayTitle") ? json_opt(st, "extendedDisplayTitle") : json_opt(st, "displayTitle");
    const char *lang = json_opt(st, "language");
    snprintf(out, n, "%s", t ? t : lang ? lang : T("Unknown"));
}

static bool p_tracks(const PzServer *s, const PzItem *it, PzTracks *t) {
    memset(t, 0, sizeof *t);
    t->ssel = -1;
    char *path = str_printf("/library/metadata/%s", it->id);
    cJSON *j = sget(s, path, NULL);
    free(path);
    const cJSON *m = cJSON_GetArrayItem(cJSON_GetObjectItem(mc(j), "Metadata"), 0);
    const cJSON *media = cJSON_GetArrayItem(cJSON_GetObjectItem(m, "Media"), 0);
    const cJSON *part = cJSON_GetArrayItem(cJSON_GetObjectItem(media, "Part"), 0);
    if (!part) { cJSON_Delete(j); return false; }
    snprintf(t->part, sizeof t->part, "%d", (int)json_num(part, "id"));
    /* the picture: "4K • HDR" / "1080p • Dolby Vision" */
    const char *res = json_opt(media, "videoResolution");
    char rs[16] = "";
    if (res && !strcmp(res, "4k")) snprintf(rs, sizeof rs, "4K");
    else if (res && isdigit((unsigned char)res[0])) snprintf(rs, sizeof rs, "%sp", res);
    const char *hdr = NULL;
    const cJSON *st;
    cJSON_ArrayForEach(st, cJSON_GetObjectItem(part, "Stream")) {
        int ty = (int)json_num(st, "streamType");
        bool sel = cJSON_IsTrue(cJSON_GetObjectItem(st, "selected"));
        if (ty == 1) {
            const char *trc = json_opt(st, "colorTrc");
            if (cJSON_IsTrue(cJSON_GetObjectItem(st, "DOVIPresent"))) hdr = "Dolby Vision";
            else if (trc && (!strcmp(trc, "smpte2084") || !strcmp(trc, "arib-std-b67"))) hdr = "HDR";
        } else if (ty == 2 && t->na < 24) {
            t->a[t->na].id = (int)json_num(st, "id");
            label_of(st, t->a[t->na].label, sizeof t->a[0].label);
            if (sel) t->asel = t->na;
            t->na++;
        } else if (ty == 3 && t->ns < 40) {
            t->s[t->ns].id = (int)json_num(st, "id");
            label_of(st, t->s[t->ns].label, sizeof t->s[0].label);
            if (sel) t->ssel = t->ns;
            t->ns++;
        }
    }
    snprintf(t->video, sizeof t->video, "%s%s%s", rs, rs[0] && hdr ? "  •  " : "", hdr ? hdr : "");
    cJSON_Delete(j);
    return true;
}

/* Plex keeps the choice on the file's part, for every app (as the Plex app does) */
static bool p_set_tracks(const PzServer *s, const PzItem *it, const PzTracks *t) {
    (void)it;
    if (!t->part[0]) return false;
    return put_streams(s, t->part, t->na ? t->a[t->asel].id : 0, t->ssel >= 0 ? t->s[t->ssel].id : -1);
}

/* ---------- subtitles from the server's own search (as the Plex app) ---------- */
/* the keys of the subtitle files the server has for it (to find the new one) */
static int sub_keys(const PzServer *s, const PzItem *it, char ***out) {
    *out = NULL;
    char *path = str_printf("/library/metadata/%s", it->id);
    cJSON *j = sget(s, path, NULL);
    free(path);
    const cJSON *m = cJSON_GetArrayItem(cJSON_GetObjectItem(mc(j), "Metadata"), 0);
    const cJSON *part = cJSON_GetArrayItem(cJSON_GetObjectItem(cJSON_GetArrayItem(cJSON_GetObjectItem(m, "Media"), 0), "Part"), 0);
    int n = 0;
    const cJSON *st;
    cJSON_ArrayForEach(st, cJSON_GetObjectItem(part, "Stream")) {
        if ((int)json_num(st, "streamType") != 3 || !json_opt(st, "key")) continue;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        (*out)[n++] = str_dup(json_opt(st, "key"));
    }
    cJSON_Delete(j);
    return n;
}
static void keys_free(char **k, int n) {
    for (int i = 0; i < n; i++) free(k[i]);
    free(k);
}

static int p_sub_search(const PzServer *s, const PzItem *it, PzSubHit **out) {
    *out = NULL;
    char langs[2][4];
    int nl = pz_sub_langs(langs, false), n = 0;
    for (int l = 0; l < nl; l++) {
        char *path = str_printf("/library/metadata/%s/subtitles?language=%s&hearingImpaired=0&forced=0", it->id, langs[l]);
        cJSON *j = sget(s, path, NULL);
        free(path);
        const cJSON *st;
        cJSON_ArrayForEach(st, cJSON_GetObjectItem(mc(j), "Stream")) {
            const char *k = json_opt(st, "key"), *dt = json_opt(st, "displayTitle"), *t = json_opt(st, "title"), *lg = json_opt(st, "language");
            if (!k || n >= 24) continue;
            *out = xrealloc(*out, sizeof **out * (n + 1));
            PzSubHit *h = &(*out)[n++];
            snprintf(h->label, sizeof h->label, "%s%s%s", dt ? dt : lg ? lg : langs[l], t ? " · " : "", t ? t : "");
            snprintf(h->key, sizeof h->key, "%s", k);
        }
        cJSON_Delete(j);
    }
    return n;
}

static char *p_sub_fetch(const PzServer *s, const PzItem *it, const PzSubHit *hit, int idx) {
    char **before;
    int nb = sub_keys(s, it, &before);
    char *e = url_encode(hit->key), *path = str_printf("/library/metadata/%s/subtitles?key=%s", it->id, e);
    free(e);
    bool ok = scall(s, "PUT", path);
    free(path);
    char *got = NULL;
    /* the server downloads it and adds it to the file: wait for the new track (up to 15 s) */
    for (int t = 0; ok && t < 15 && !got; t++) {
        SDL_Delay(t ? 1000 : 300);
        char **now;
        int nn = sub_keys(s, it, &now);
        for (int i = 0; i < nn && !got; i++) {
            bool old = false;
            for (int k = 0; k < nb && !old; k++) old = !strcmp(now[i], before[k]);
            if (!old) got = str_dup(now[i]);
        }
        keys_free(now, nn);
    }
    keys_free(before, nb);
    if (!got) return NULL;
    char *url = str_printf("%s%s?X-Plex-Token=%s", s->url, got, s->token), *file = pz_sub_path(idx);
    free(got);
    ok = http_download(url, file, 30);
    explicit_bzero(url, strlen(url));
    free(url);
    if (!ok) { unlink(file); free(file); return NULL; }
    return file;
}

const PzBackend pz_plex_backend = {p_rows, p_cont, p_libraries, p_items, p_genres, p_children, p_full, p_search,
                                   p_play, p_progress, p_mark, p_cast, p_lib_rows, p_collections, p_playlists, p_letters,
                                   p_related, p_extras, p_tracks, p_set_tracks, p_sub_search, p_sub_fetch};

/* ---------- sign-in ---------- */
bool pz_plex_pin_new(PzPin *pin) {
    memset(pin, 0, sizeof *pin);
    cJSON *j = req("POST", PLEX_TV "/api/v2/pins?strong=false", NULL, 15, NULL);
    const char *code = json_opt(j, "code");
    pin->id = (long)json_num(j, "id");
    if (code) snprintf(pin->code, sizeof pin->code, "%s", code);
    cJSON_Delete(j);
    return pin->id > 0 && pin->code[0];
}

bool pz_plex_pin_check(PzPin *pin, char *token, size_t n) {
    char *url = str_printf(PLEX_TV "/api/v2/pins/%ld", pin->id);
    long st = 0;
    cJSON *j = req("GET", url, NULL, 10, &st);
    pin->gone = st == 404 || st == 410;
    free(url);
    const char *t = json_opt(j, "authToken");
    bool ok = t != NULL;
    if (ok) snprintf(token, n, "%s", t);
    cJSON_Delete(j);
    return ok;
}

/* the first address that answers: local, remote, relay */
static bool pick_uri(const cJSON *res, const char *token, char *out, size_t n) {
    for (int pass = 0; pass < 3; pass++) {
        const cJSON *c;
        cJSON_ArrayForEach(c, cJSON_GetObjectItem(res, "connections")) {
            bool local = cJSON_IsTrue(cJSON_GetObjectItem(c, "local")), relay = cJSON_IsTrue(cJSON_GetObjectItem(c, "relay"));
            if ((local ? 0 : relay ? 2 : 1) != pass) continue;
            const char *uri = json_opt(c, "uri");
            if (!uri) continue;
            char *url = str_printf("%s/identity", uri);
            long st = 0;
            cJSON_Delete(req("GET", url, token, local ? 3 : 6, &st));
            free(url);
            if (st == 200) { snprintf(out, n, "%s", uri); return true; }
        }
    }
    return false;
}

void pz_plex_find(const char *token, PzPlexFound *f) {
    memset(f, 0, sizeof *f);
    cJSON *u = req("GET", PLEX_TV "/api/v2/user", token, 15, NULL);
    const char *un = json_opt(u, "username") ? json_opt(u, "username") : json_opt(u, "title");
    if (un) snprintf(f->user, sizeof f->user, "%s", un);
    if (json_opt(u, "uuid")) snprintf(f->id, sizeof f->id, "%s", json_opt(u, "uuid"));
    cJSON_Delete(u);
    cJSON *arr = req("GET", PLEX_TV "/api/v2/resources?includeHttps=1&includeRelay=1", token, 20, NULL);
    if (!arr) return;
    f->ok = true;
    const cJSON *r;
    cJSON_ArrayForEach(r, arr) {
        const char *prov = json_opt(r, "provides");
        if (!prov || !strstr(prov, "server") || f->n >= PZ_MAX_SRV) continue;
        PzServer *s = &f->s[f->n];
        memset(s, 0, sizeof *s);
        s->kind = PZ_PLEX;
        s->account = -1;
        snprintf(s->id, sizeof s->id, "%s", json_opt(r, "clientIdentifier") ? json_opt(r, "clientIdentifier") : "");
        snprintf(s->name, sizeof s->name, "%s", json_opt(r, "name") ? json_opt(r, "name") : "Plex");
        snprintf(s->token, sizeof s->token, "%s", json_opt(r, "accessToken") ? json_opt(r, "accessToken") : token);
        s->owned = cJSON_IsTrue(cJSON_GetObjectItem(r, "owned"));
        s->enabled = true;
        if (!s->id[0]) continue;
        /* every address, in the order they are tried (local, remote, relay) */
        for (int pass = 0; pass < 3; pass++) {
            const cJSON *c;
            cJSON_ArrayForEach(c, cJSON_GetObjectItem(r, "connections")) {
                bool local = cJSON_IsTrue(cJSON_GetObjectItem(c, "local")), relay = cJSON_IsTrue(cJSON_GetObjectItem(c, "relay"));
                if ((local ? 0 : relay ? 2 : 1) != pass || !json_opt(c, "uri") || s->nalt >= 4) continue;
                snprintf(s->alt[s->nalt++], sizeof s->alt[0], "%s", json_opt(c, "uri"));
            }
        }
        pick_uri(r, s->token, s->url, sizeof s->url); /* no address: kept (shown as offline) */
        f->n++;
    }
    cJSON_Delete(arr);
}

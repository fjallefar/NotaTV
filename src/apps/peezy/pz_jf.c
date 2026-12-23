/* Peezy: the Jellyfin and Emby backend (blocking - called from jobs). Our own code against their API, which is
 * the same in most places. The differences: Emby's API lives under /emby and takes the login as X-Emby-Token
 * (Jellyfin: "Authorization: MediaBrowser ..., Token=..."), "Resume" is /UserItems/Resume on Jellyfin and
 * /Users/{id}/Items/Resume on Emby, and skip markers are MediaSegments (Jellyfin 10.10+) or chapter markers (Emby).
 * "Continue watching" is Resume and Next Up together, newest first (as Plezy does). */
#define _GNU_SOURCE
#include "pz.h"
#include <math.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define TICKS 10000000.0 /* 100 ns */
#define FIELDS "Fields=Overview,ProviderIds,Genres,ProductionYear,OfficialRating,CommunityRating,ChildCount,DateCreated," \
               "ImageTags,BackdropImageTags,ParentBackdropItemId,ParentLogoItemId,SeriesPrimaryImageTag,MediaSources"

static const char *base_prefix(const PzServer *s) { return s->kind == PZ_EMBY ? "/emby" : ""; }

/* ---------- HTTP ---------- */
typedef struct { char h[5][600]; const char *p[6]; } Hdrs;
static const char *const *hdrs(Hdrs *H, const PzServer *s, const char *token) {
    char dn[128];
    int n = 0;
    snprintf(H->h[n++], 600, "Accept: application/json");
    snprintf(H->h[n++], 600, "Content-Type: application/json");
    if (s->kind == PZ_EMBY) {
        snprintf(H->h[n++], 600, "X-Emby-Authorization: MediaBrowser Client=\"Peezy\", Device=\"%s\", DeviceId=\"%s\", Version=\"%s\"",
                 pz_device_name(dn, sizeof dn), pz_client_id(), APP_VERSION);
        if (token && *token) snprintf(H->h[n++], 600, "X-Emby-Token: %s", token);
    } else {
        snprintf(H->h[n++], 600, "Authorization: MediaBrowser Client=\"Peezy\", Device=\"%s\", DeviceId=\"%s\", Version=\"%s\"%s%s%s",
                 pz_device_name(dn, sizeof dn), pz_client_id(), APP_VERSION, token && *token ? ", Token=\"" : "",
                 token && *token ? token : "", token && *token ? "\"" : "");
    }
    for (int i = 0; i < n; i++) H->p[i] = H->h[i];
    H->p[n] = NULL;
    return H->p;
}

static cJSON *call(const PzServer *s, const char *method, const char *path, const char *body, long *status) {
    char *url = str_printf("%s%s%s", s->url, base_prefix(s), path);
    Hdrs H;
    HttpBuf b;
    memset(&b, 0, sizeof b);
    cJSON *j = NULL;
    bool ok = http_request(method, url, hdrs(&H, s, s->token), body ? body : (strcmp(method, "GET") ? "" : NULL), &b, 20);
    if (status) *status = ok ? b.status : 0;
    pz_err_note(ok ? b.status : 0);
    if (ok && b.status / 100 == 2 && b.data) j = cJSON_Parse(b.data);
    http_free(&b);
    explicit_bzero(&H, sizeof H);
    explicit_bzero(url, strlen(url));
    free(url);
    return j;
}
static cJSON *get(const PzServer *s, const char *path) { return call(s, "GET", path, NULL, NULL); }

static const char *str(const cJSON *o, const char *k) {
    const char *v = cJSON_GetStringValue(cJSON_GetObjectItem(o, k));
    return v && *v ? v : NULL;
}

/* "2025-03-01T20:15:00.0000000Z" -> epoch seconds */
static double iso_time(const char *t) {
    if (!t) return 0;
    struct tm tm;
    memset(&tm, 0, sizeof tm);
    if (!strptime(t, "%Y-%m-%dT%H:%M:%S", &tm)) return 0;
    return (double)timegm(&tm);
}

/* ---------- images (Jellyfin and Emby serve them without a login) ---------- */
static char *img(const PzServer *s, const char *id, const char *kind, const char *size) {
    return id ? str_printf("%s%s/Items/%s/Images/%s?%s&quality=90", s->url, base_prefix(s), id, kind, size) : NULL;
}

static PzType type_of(const char *t) {
    if (!t) return PT_OTHER;
    if (!strcmp(t, "Movie")) return PT_MOVIE;
    if (!strcmp(t, "Series")) return PT_SHOW;
    if (!strcmp(t, "Season")) return PT_SEASON;
    if (!strcmp(t, "Episode")) return PT_EPISODE;
    if (!strcmp(t, "BoxSet") || !strcmp(t, "Folder") || !strcmp(t, "CollectionFolder") || !strcmp(t, "Playlist")) return PT_FOLDER;
    return PT_OTHER;
}

static void parse(const PzServer *s, int si, const cJSON *o, PzItem *it) {
    memset(it, 0, sizeof *it);
    it->srv = si;
    it->type = type_of(str(o, "Type"));
    it->playlist = str(o, "Type") && !strcmp(str(o, "Type"), "Playlist");
    {
        const char *ty = str(o, "Type"), *ex = str(o, "ExtraType");
        it->trailer = (ty && !strcmp(ty, "Trailer")) || (ex && !strcmp(ex, "Trailer"));
    }
    it->id = json_dup(o, "Id");
    it->title = json_dup(o, "Name");
    it->summary = json_dup(o, "Overview");
    it->rating = json_dup(o, "OfficialRating");
    it->year = (int)json_num(o, "ProductionYear");
    it->dur = json_num(o, "RunTimeTicks") / TICKS;
    double cr = json_num(o, "CommunityRating");
    it->score10 = cr > 0 ? (int)lround(cr * 10) : -1;
    it->children = (int)json_num(o, "ChildCount");
    it->added_at = iso_time(str(o, "DateCreated"));
    const cJSON *ud = cJSON_GetObjectItem(o, "UserData");
    it->pos = json_num(ud, "PlaybackPositionTicks") / TICKS;
    it->played = cJSON_IsTrue(cJSON_GetObjectItem(ud, "Played"));
    it->unwatched = (int)json_num(ud, "UnplayedItemCount");
    it->viewed_at = iso_time(str(ud, "LastPlayedDate"));
    if (it->type == PT_EPISODE || it->type == PT_SEASON) {
        it->show = json_dup(o, "SeriesName");
        it->show_id = json_dup(o, "SeriesId");
        it->season_id = json_dup(o, "SeasonId");
        it->season = (int)json_num(o, it->type == PT_SEASON ? "IndexNumber" : "ParentIndexNumber");
        it->episode = it->type == PT_EPISODE ? (int)json_num(o, "IndexNumber") : 0;
    }
    const cJSON *tags = cJSON_GetObjectItem(o, "ImageTags");
    bool own_primary = cJSON_GetObjectItem(tags, "Primary") != NULL;
    const char *poster_id = it->type == PT_EPISODE && it->show_id ? it->show_id
                          : it->type == PT_SEASON && !own_primary && it->show_id ? it->show_id : it->id;
    it->poster = img(s, poster_id, "Primary", "maxHeight=600");
    const char *bd = cJSON_GetArraySize(cJSON_GetObjectItem(o, "BackdropImageTags")) > 0 ? it->id : str(o, "ParentBackdropItemId");
    if (it->type == PT_EPISODE || (it->type == PT_OTHER && own_primary)) it->thumb = img(s, it->id, "Primary", "maxWidth=768");
    else it->thumb = bd ? img(s, bd, "Backdrop", "maxWidth=768") : img(s, it->id, "Primary", "maxWidth=768");
    it->backdrop = bd ? img(s, bd, "Backdrop", "maxWidth=1920") : NULL;
    const char *lg = cJSON_GetObjectItem(tags, "Logo") ? it->id : str(o, "ParentLogoItemId");
    it->logo = img(s, lg, "Logo", "maxWidth=900");
    const cJSON *pid = cJSON_GetObjectItem(o, "ProviderIds");
    char g[200] = "";
    const char *tmdb = str(pid, "Tmdb"), *imdb = str(pid, "Imdb");
    if (tmdb) snprintf(g + strlen(g), sizeof g - strlen(g), "tmdb://%s|", tmdb);
    if (imdb) snprintf(g + strlen(g), sizeof g - strlen(g), "imdb://%s|", imdb);
    if (g[0]) it->guid = str_dup(g);
}

static int parse_list(const PzServer *s, int si, const cJSON *arr, PzItem **out, int n0) {
    int n = n0;
    const cJSON *o;
    cJSON_ArrayForEach(o, arr) {
        if (!str(o, "Id")) continue;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        parse(s, si, o, &(*out)[n++]);
    }
    return n;
}
static const cJSON *items_of(const cJSON *j) { return cJSON_IsArray(j) ? j : cJSON_GetObjectItem(j, "Items"); }

/* ---------- rows ---------- */
static int cmp_recent(const void *a, const void *b) {
    double x = ((const PzItem *)a)->viewed_at, y = ((const PzItem *)b)->viewed_at;
    return x < y ? 1 : x > y ? -1 : 0;
}

static int j_libraries(const PzServer *s, int si, PzLib **out);

/* continue watching: started items + the next episode of shows you watch */
static int j_cont(const PzServer *s, int si, PzItem **out) {
    *out = NULL;
    PzRow cont = {0};
    char *p = s->kind == PZ_EMBY ? str_printf("/Users/%s/Items/Resume?Limit=24&MediaTypes=Video&" FIELDS, s->user)
                                 : str_printf("/UserItems/Resume?userId=%s&Limit=24&MediaTypes=Video&" FIELDS, s->user);
    cJSON *j = get(s, p);
    free(p);
    cont.n = parse_list(s, si, items_of(j), &cont.it, 0);
    cJSON_Delete(j);
    p = str_printf("/Shows/NextUp?UserId=%s&Limit=24&" FIELDS, s->user);
    j = get(s, p);
    free(p);
    int before = cont.n;
    cont.n = parse_list(s, si, items_of(j), &cont.it, cont.n);
    cJSON_Delete(j);
    /* next episodes have no position of their own: they sort by when their show was last watched (series' date) */
    for (int i = before; i < cont.n; i++) if (cont.it[i].viewed_at <= 0) cont.it[i].viewed_at = 1;
    /* the same show from Resume and Next Up: keep the started one */
    for (int i = before; i < cont.n; i++)
        for (int k = 0; k < before; k++)
            if (cont.it[i].show_id && cont.it[k].show_id && !strcmp(cont.it[i].show_id, cont.it[k].show_id)) {
                pz_item_free(&cont.it[i]);
                memmove(&cont.it[i], &cont.it[i + 1], sizeof cont.it[0] * (size_t)(cont.n - i - 1));
                cont.n--;
                i--;
                break;
            }
    if (cont.n > 1) qsort(cont.it, (size_t)cont.n, sizeof cont.it[0], cmp_recent);
    *out = cont.it;
    return cont.n;
}

static int j_rows(const PzServer *s, int si, PzRow **out) {
    *out = NULL;
    int n = 0;
    PzRow cont = {0};
    cont.n = j_cont(s, si, &cont.it);
    if (cont.n) {
        snprintf(cont.title, sizeof cont.title, "%s", T("Continue Watching"));
        cont.cont = true;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        (*out)[n++] = cont;
    } else free(cont.it);
    /* recently added in each library */
    PzLib *libs = NULL;
    int nl = j_libraries(s, si, &libs);
    for (int l = 0; l < nl; l++) {
        if (libs[l].kind != PL_MOVIES && libs[l].kind != PL_SHOWS) continue;
        char *p = str_printf("/Users/%s/Items/Latest?ParentId=%s&Limit=20&" FIELDS, s->user, libs[l].id);
        cJSON *j = get(s, p);
        free(p);
        PzRow r = {0};
        r.n = parse_list(s, si, items_of(j), &r.it, 0);
        cJSON_Delete(j);
        if (!r.n) { free(r.it); continue; }
        snprintf(r.title, sizeof r.title, T("Recently Added in %s"), libs[l].title);
        r.order = 10 + n;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        (*out)[n++] = r;
    }
    free(libs);
    return n;
}

/* ---------- libraries ---------- */
static int j_libraries(const PzServer *s, int si, PzLib **out) {
    *out = NULL;
    char *p = str_printf("/Users/%s/Views", s->user);
    cJSON *j = get(s, p);
    free(p);
    int n = 0;
    const cJSON *o;
    cJSON_ArrayForEach(o, items_of(j)) {
        const char *ct = str(o, "CollectionType"), *id = str(o, "Id");
        if (!id) continue;
        PzLibKind k = !ct ? PL_OTHER : !strcmp(ct, "movies") ? PL_MOVIES : !strcmp(ct, "tvshows") ? PL_SHOWS : !strcmp(ct, "music") ? PL_MUSIC : PL_OTHER;
        if (k == PL_OTHER) continue;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        PzLib *l = &(*out)[n++];
        memset(l, 0, sizeof *l);
        l->srv = si;
        l->kind = k;
        snprintf(l->id, sizeof l->id, "%s", id);
        snprintf(l->title, sizeof l->title, "%s", str(o, "Name") ? str(o, "Name") : id);
    }
    cJSON_Delete(j);
    return n;
}

static int j_items(const PzServer *s, int si, const PzLib *lib, const PzQuery *q, PzItem **out, int *total) {
    *out = NULL;
    *total = 0;
    static const char *sorts[PS_COUNT] = {"SortName", "DateCreated,SortName", "ProductionYear,SortName", "CommunityRating,SortName"};
    bool desc = q->sort == PS_TITLE ? q->desc : !q->desc;
    char filt[200] = "";
    if (q->unwatched) strcat(filt, "&Filters=IsUnplayed");
    if (q->genre[0]) {
        char *e = url_encode(q->genre);
        snprintf(filt + strlen(filt), sizeof filt - strlen(filt), "&Genres=%s", e);
        free(e);
    }
    if (!strcmp(q->letter, "#")) strcat(filt, "&NameLessThan=A");
    else if (q->letter[0]) {
        char *e = url_encode(q->letter);
        snprintf(filt + strlen(filt), sizeof filt - strlen(filt), "&NameStartsWith=%s", e);
        free(e);
    }
    char *p = str_printf("/Users/%s/Items?ParentId=%s&Recursive=true&IncludeItemTypes=%s&SortBy=%s&SortOrder=%s%s"
                         "&StartIndex=%d&Limit=%d&" FIELDS,
                         s->user, lib->id, lib->kind == PL_SHOWS ? "Series" : "Movie", sorts[q->sort],
                         desc ? "Descending" : "Ascending", filt, q->start, q->count);
    cJSON *j = get(s, p);
    free(p);
    int n = parse_list(s, si, items_of(j), out, 0);
    *total = (int)json_num(j, "TotalRecordCount");
    if (*total < q->start + n) *total = q->start + n;
    cJSON_Delete(j);
    return n;
}

static int j_genres(const PzServer *s, int si, const PzLib *lib, PzItem **out) {
    *out = NULL;
    char *p = str_printf("/Genres?ParentId=%s&UserId=%s&SortBy=SortName&EnableImageTypes=Primary,Backdrop,Thumb&ImageTypeLimit=1", lib->id, s->user);
    cJSON *j = get(s, p);
    free(p);
    int n = 0;
    const cJSON *o;
    cJSON_ArrayForEach(o, items_of(j)) {
        const char *t = str(o, "Name"), *id = str(o, "Id");
        if (!t) continue;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        PzItem *g = &(*out)[n++];
        memset(g, 0, sizeof *g);
        g->srv = si;
        g->type = PT_OTHER;
        g->title = str_dup(t);
        g->id = str_dup(t); /* Jellyfin and Emby filter genres by name */
        const cJSON *tags = cJSON_GetObjectItem(o, "ImageTags");
        if (id && cJSON_GetObjectItem(tags, "Primary")) g->thumb = img(s, id, "Primary", "maxWidth=768");
        else if (id && cJSON_GetArraySize(cJSON_GetObjectItem(o, "BackdropImageTags")) > 0) g->thumb = img(s, id, "Backdrop", "maxWidth=768");
    }
    cJSON_Delete(j);
    return n;
}

/* the library's Recommended tab, as the Jellyfin web client's "Suggestions": continue, next up, recently added */
static int j_lib_rows(const PzServer *s, int si, const PzLib *lib, PzRow **out) {
    *out = NULL;
    int n = 0;
    for (int k = 0; k < 3; k++) {
        if (k == 1 && lib->kind != PL_SHOWS) continue;
        char *p = k == 0 ? (s->kind == PZ_EMBY ? str_printf("/Users/%s/Items/Resume?ParentId=%s&Limit=24&MediaTypes=Video&" FIELDS, s->user, lib->id)
                                               : str_printf("/UserItems/Resume?userId=%s&ParentId=%s&Limit=24&MediaTypes=Video&" FIELDS, s->user, lib->id))
                : k == 1 ? str_printf("/Shows/NextUp?UserId=%s&ParentId=%s&Limit=24&" FIELDS, s->user, lib->id)
                         : str_printf("/Users/%s/Items/Latest?ParentId=%s&Limit=24&" FIELDS, s->user, lib->id);
        cJSON *j = get(s, p);
        free(p);
        PzRow r = {0};
        r.n = parse_list(s, si, items_of(j), &r.it, 0);
        cJSON_Delete(j);
        if (!r.n) { free(r.it); continue; }
        snprintf(r.title, sizeof r.title, k == 0 ? T("Continue Watching in %s") : k == 1 ? T("Next Up in %s") : T("Recently Added in %s"), lib->title);
        r.cont = k == 0;
        r.landscape = k < 2;
        r.srv = si;
        r.order = k;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        (*out)[n++] = r;
    }
    return n;
}

static int j_page(const PzServer *s, int si, const char *types, int start, int count, PzItem **out, int *total) {
    *out = NULL;
    char *p = str_printf("/Users/%s/Items?IncludeItemTypes=%s&Recursive=true&SortBy=SortName&SortOrder=Ascending&StartIndex=%d&Limit=%d&" FIELDS,
                         s->user, types, start, count);
    cJSON *j = get(s, p);
    free(p);
    int n = parse_list(s, si, items_of(j), out, 0);
    *total = (int)json_num(j, "TotalRecordCount");
    if (*total < start + n) *total = start + n;
    cJSON_Delete(j);
    return n;
}
/* collections (BoxSets) live in one folder for the whole server, not under each library (as in Plezy) */
static int j_collections(const PzServer *s, int si, const PzLib *lib, int start, int count, PzItem **out, int *total) {
    (void)lib;
    return j_page(s, si, "BoxSet", start, count, out, total);
}
static int j_playlists(const PzServer *s, int si, const PzLib *lib, int start, int count, PzItem **out, int *total) {
    (void)lib;
    /* Emby lists everything when MediaTypes is added: only Jellyfin gets it */
    return j_page(s, si, s->kind == PZ_JELLYFIN ? (lib->kind == PL_MUSIC ? "Playlist&MediaTypes=Audio" : "Playlist&MediaTypes=Video") : "Playlist",
                  start, count, out, total);
}
static int j_letters(const PzServer *s, const PzLib *lib, const PzQuery *q, PzLetter **out) {
    (void)s; (void)lib; (void)q;
    *out = NULL;
    return -1;
}

static int j_children(const PzServer *s, int si, const PzItem *par, PzItem **out) {
    *out = NULL;
    char *p;
    if (par->type == PT_SHOW) p = str_printf("/Shows/%s/Seasons?UserId=%s&" FIELDS, par->id, s->user);
    else if (par->type == PT_SEASON) p = str_printf("/Shows/%s/Episodes?SeasonId=%s&UserId=%s&" FIELDS, par->show_id ? par->show_id : par->id, par->id, s->user);
    else if (par->playlist) p = str_printf("/Playlists/%s/Items?UserId=%s&" FIELDS, par->id, s->user);
    else p = str_printf("/Users/%s/Items?ParentId=%s&SortBy=ProductionYear,SortName&" FIELDS, s->user, par->id);
    cJSON *j = get(s, p);
    free(p);
    int n = parse_list(s, si, items_of(j), out, 0);
    cJSON_Delete(j);
    return n;
}

static bool j_full(const PzServer *s, int si, PzItem *it) {
    char *p = str_printf("/Users/%s/Items/%s", s->user, it->id);
    cJSON *j = get(s, p);
    free(p);
    if (!j || !str(j, "Id")) { cJSON_Delete(j); return false; }
    PzItem f;
    parse(s, si, j, &f);
    pz_item_free(it);
    *it = f;
    cJSON_Delete(j);
    return true;
}

static int j_search(const PzServer *s, int si, const char *q, PzItem **out) {
    *out = NULL;
    char *e = url_encode(q);
    char *p = str_printf("/Users/%s/Items?SearchTerm=%s&Recursive=true&IncludeItemTypes=Movie,Series,Episode&Limit=40&" FIELDS, s->user, e);
    free(e);
    cJSON *j = get(s, p);
    free(p);
    int n = parse_list(s, si, items_of(j), out, 0);
    cJSON_Delete(j);
    return n;
}

static int j_cast(const PzServer *s, int si, const PzItem *it, PzItem **out) {
    *out = NULL;
    char *p = str_printf("/Users/%s/Items/%s", s->user, it->type == PT_EPISODE && it->show_id ? it->show_id : it->id);
    cJSON *j = get(s, p);
    free(p);
    int n = 0;
    const cJSON *o;
    cJSON_ArrayForEach(o, cJSON_GetObjectItem(j, "People")) {
        const char *ty = str(o, "Type");
        if (n >= 30 || (ty && strcmp(ty, "Actor") && strcmp(ty, "GuestStar"))) continue;
        *out = xrealloc(*out, sizeof **out * (n + 1));
        PzItem *pp = &(*out)[n++];
        memset(pp, 0, sizeof *pp);
        pp->srv = si;
        pp->type = PT_PERSON;
        pp->id = json_dup(o, "Id");
        pp->title = json_dup(o, "Name");
        pp->summary = json_dup(o, "Role");
        if (str(o, "PrimaryImageTag")) pp->poster = img(s, pp->id, "Primary", "maxHeight=400");
    }
    cJSON_Delete(j);
    return n;
}

/* ---------- playback ---------- */
static void add_mark(PzPlay *o, double a, double b, bool credits) {
    if (b > a && o->skip.n < (int)(sizeof o->skip.m / sizeof o->skip.m[0])) o->skip.m[o->skip.n++] = (PlayMarker){a, b, credits};
}

static bool j_play(const PzServer *s, const PzItem *it, const PzPlayOpt *o, PzPlay *out) {
    memset(out, 0, sizeof *out);
    snprintf(out->sess.id, sizeof out->sess.id, "peezy-%ld-%u", (long)time(NULL), SDL_rand_bits() & 0xffff);
    out->sess.transcoded = o && o->height > 0;
    const PzPick *pick = o ? o->pick : NULL;
    bool force = !(o && o->lang_auto) || pick; /* "By NotaTV's languages": only a choice made here is forced */
    char *p = str_printf("/Users/%s/Items/%s?Fields=MediaSources,Chapters", s->user, it->id);
    cJSON *j = get(s, p);
    free(p);
    if (!j) return false;
    const cJSON *ms = cJSON_GetArrayItem(cJSON_GetObjectItem(j, "MediaSources"), 0);
    const char *msid = str(ms, "Id") ? str(ms, "Id") : it->id;
    out->url = str_printf("%s%s/Videos/%s/stream?static=true&MediaSourceId=%s&api_key=%s", s->url, base_prefix(s), it->id, msid, s->token);
    int def_a = cJSON_GetObjectItem(ms, "DefaultAudioStreamIndex") ? (int)json_num(ms, "DefaultAudioStreamIndex") : -1;
    int def_s = cJSON_GetObjectItem(ms, "DefaultSubtitleStreamIndex") ? (int)json_num(ms, "DefaultSubtitleStreamIndex") : -1;
    /* the choice made on the detail page (stream Index; sub -1 = off) */
    if (pick && pick->audio > 0) def_a = pick->audio;
    if (pick && pick->sub) def_s = pick->sub > 0 ? pick->sub : -1;
    char **ex = xcalloc(40, sizeof *ex);
    int ne = 0, na = 0, nemb = 0, next = 0, aid = 0, sid = 0;
    out->hdr = 1;
    const cJSON *st;
    if (!force && o && o->height > 0) { /* by NotaTV's languages: the transcoded stream has no tracks for the player to choose from */
        int ra = 99, rs = 99;
        def_s = -1;
        cJSON_ArrayForEach(st, cJSON_GetObjectItem(ms, "MediaStreams")) {
            const char *ty = str(st, "Type");
            bool audio = ty && !strcmp(ty, "Audio"), subt = ty && !strcmp(ty, "Subtitle");
            int rk = audio || subt ? pz_lang_rank(audio ? "audio_lang" : "sub_lang", str(st, "Language")) : -1;
            if (rk < 0) continue;
            if (audio && rk < ra) { ra = rk; def_a = (int)json_num(st, "Index"); }
            if (subt && rk < rs && !cJSON_IsTrue(cJSON_GetObjectItem(st, "IsForced"))) { rs = rk; def_s = (int)json_num(st, "Index"); }
        }
    }
    /* embedded subtitles first (mpv numbers them in the file's order), files after */
    for (int pass = 0; pass < 2; pass++)
        cJSON_ArrayForEach(st, cJSON_GetObjectItem(ms, "MediaStreams")) {
            const char *ty = str(st, "Type");
            int idx = (int)json_num(st, "Index");
            bool ext = cJSON_IsTrue(cJSON_GetObjectItem(st, "IsExternal"));
            if (!ty) continue;
            if (pass == 0 && !strcmp(ty, "Video")) {
                const char *vr = str(st, "VideoRange");
                if (vr && !strcmp(vr, "HDR")) out->hdr = 2;
                out->width = (int)json_num(st, "Width");
            } else if (pass == 0 && !strcmp(ty, "Audio") && !ext) {
                na++;
                if (idx == def_a) aid = na;
            } else if (!strcmp(ty, "Subtitle") && pass == (ext ? 1 : 0)) {
                if (!ext) { nemb++; if (idx == def_s) sid = nemb; }
                else if (ne < 30 && !(o && o->height)) {
                    next++;
                    ex[ne++] = str_printf("--sub-file=%s%s/Videos/%s/%s/Subtitles/%d/0/Stream.srt?api_key=%s", s->url, base_prefix(s), it->id, msid, idx, s->token);
                    if (idx == def_s) sid = nemb + next;
                }
            }
        }
    if (o && o->height > 0) {
        /* the server transcodes (HLS) from the start position: H.264, Dolby Digital or AAC with up to 6 channels
           (surround stays surround), the chosen audio track, the chosen subtitle burnt into the picture */
        int h = o->height, w = h * 16 / 9, kbps = h >= 1080 ? 10000000 : h >= 720 ? 4000000 : 1500000;
        free(out->url);
        char sub[64] = "";
        if (def_s >= 0) snprintf(sub, sizeof sub, "&SubtitleStreamIndex=%d&SubtitleMethod=Encode", def_s);
        char aud[40] = "";
        if (def_a >= 0) snprintf(aud, sizeof aud, "&AudioStreamIndex=%d", def_a);
        out->url = str_printf("%s%s/Videos/%s/master.m3u8?MediaSourceId=%s&DeviceId=%s&PlaySessionId=%s&api_key=%s"
                              "&VideoCodec=h264&AudioCodec=ac3,aac&MaxAudioChannels=6&TranscodingMaxAudioChannels=6"
                              "&VideoBitrate=%d&AudioBitrate=640000&MaxWidth=%d&MaxHeight=%d&StartTimeTicks=%lld&SegmentContainer=ts%s%s",
                              s->url, base_prefix(s), it->id, msid, pz_client_id(), out->sess.id, s->token,
                              kbps, w, h, (long long)(o->start * TICKS), aud, sub);
        out->offset = o->start;
        out->hdr = 1;
        out->width = 0;
    } else if (force) {
        if (aid > 0) ex[ne++] = str_printf("--aid=%d", aid);
        ex[ne++] = sid > 0 ? str_printf("--sid=%d", sid) : str_dup("--sid=no");
    }
    out->extra = ex;
    /* skip markers: Emby's chapter markers ... */
    const cJSON *ch;
    double intro_a = -1;
    cJSON_ArrayForEach(ch, cJSON_GetObjectItem(j, "Chapters")) {
        const char *mt = str(ch, "MarkerType");
        double t = json_num(ch, "StartPositionTicks") / TICKS;
        if (!mt) continue;
        if (!strcmp(mt, "IntroStart")) intro_a = t;
        else if (!strcmp(mt, "IntroEnd") && intro_a >= 0) { add_mark(out, intro_a, t, false); intro_a = -1; }
        else if (!strcmp(mt, "CreditsStart") && it->dur > t) add_mark(out, t, it->dur, true);
    }
    cJSON_Delete(j);
    /* ... or Jellyfin's media segments (10.10+) */
    if (!out->skip.n && s->kind == PZ_JELLYFIN) {
        p = str_printf("/MediaSegments/%s", it->id);
        j = get(s, p);
        free(p);
        cJSON_ArrayForEach(ch, items_of(j)) {
            const char *ty = str(ch, "Type");
            if (!ty) continue;
            bool credits = !strcmp(ty, "Outro");
            if (credits || !strcmp(ty, "Intro")) add_mark(out, json_num(ch, "StartTicks") / TICKS, json_num(ch, "EndTicks") / TICKS, credits);
        }
        cJSON_Delete(j);
    }
    out->has_skip = out->skip.n > 0;
    return true;
}

static void j_progress(const PzServer *s, const PzItem *it, const PzSess *ps, double pos, double dur, int state) {
    (void)dur;
    const char *path = state == PZ_ST_STARTED ? "/Sessions/Playing" : state == PZ_ST_STOPPED ? "/Sessions/Playing/Stopped" : "/Sessions/Playing/Progress";
    char *body = str_printf("{\"ItemId\":\"%s\",\"PositionTicks\":%lld,\"IsPaused\":%s,\"CanSeek\":true,\"PlaySessionId\":\"%s\",\"PlayMethod\":\"%s\"}",
                            it->id, (long long)(pos * TICKS), state == PZ_ST_PAUSED ? "true" : "false", ps->id,
                            ps->transcoded ? "Transcode" : "DirectPlay");
    cJSON_Delete(call(s, "POST", path, body, NULL));
    free(body);
}

static bool j_mark(const PzServer *s, const PzItem *it, bool watched) {
    char *p = str_printf("/Users/%s/PlayedItems/%s", s->user, it->id);
    long st = 0;
    cJSON_Delete(call(s, watched ? "POST" : "DELETE", p, NULL, &st));
    free(p);
    return st / 100 == 2;
}

/* ---------- the detail page: related, extras, tracks ---------- */
static int j_related(const PzServer *s, int si, const PzItem *it, PzRow **out) {
    *out = NULL;
    char *p = str_printf("/Items/%s/Similar?UserId=%s&Limit=12&" FIELDS, it->id, s->user);
    cJSON *j = get(s, p);
    free(p);
    PzRow r = {0};
    r.n = parse_list(s, si, items_of(j), &r.it, 0);
    cJSON_Delete(j);
    if (!r.n) { free(r.it); return 0; }
    snprintf(r.title, sizeof r.title, "%s", T("More Like This"));
    r.srv = si;
    *out = xmalloc(sizeof **out);
    (*out)[0] = r;
    return 1;
}

/* trailers first, then the special features (behind the scenes, deleted scenes ...) */
static int j_extras(const PzServer *s, int si, const PzItem *it, PzItem **out) {
    *out = NULL;
    int n = 0;
    for (int k = 0; k < 2; k++) {
        const char *what = k ? "SpecialFeatures" : "LocalTrailers";
        char *p = s->kind == PZ_EMBY ? str_printf("/Users/%s/Items/%s/%s?" FIELDS, s->user, it->id, what)
                                     : str_printf("/Items/%s/%s?userId=%s&" FIELDS, it->id, what, s->user);
        cJSON *j = get(s, p);
        free(p);
        int n0 = n;
        n = parse_list(s, si, items_of(j), out, n);
        for (int i = n0; i < n; i++) {
            if (!k) (*out)[i].trailer = true;
            if ((*out)[i].type != PT_MOVIE && (*out)[i].type != PT_EPISODE) (*out)[i].type = PT_OTHER;
        }
        cJSON_Delete(j);
    }
    return n;
}

static bool j_tracks(const PzServer *s, const PzItem *it, PzTracks *t) {
    memset(t, 0, sizeof *t);
    t->ssel = -1;
    char *p = str_printf("/Users/%s/Items/%s?Fields=MediaSources", s->user, it->id);
    cJSON *j = get(s, p);
    free(p);
    const cJSON *ms = cJSON_GetArrayItem(cJSON_GetObjectItem(j, "MediaSources"), 0);
    if (!ms) { cJSON_Delete(j); return false; }
    int def_a = cJSON_GetObjectItem(ms, "DefaultAudioStreamIndex") ? (int)json_num(ms, "DefaultAudioStreamIndex") : -1;
    int def_s = cJSON_GetObjectItem(ms, "DefaultSubtitleStreamIndex") ? (int)json_num(ms, "DefaultSubtitleStreamIndex") : -1;
    char rs[16] = "";
    const char *hdr = NULL;
    const cJSON *st;
    cJSON_ArrayForEach(st, cJSON_GetObjectItem(ms, "MediaStreams")) {
        const char *ty = str(st, "Type");
        if (!ty) continue;
        int idx = (int)json_num(st, "Index");
        const char *dt = str(st, "DisplayTitle") ? str(st, "DisplayTitle") : str(st, "Language") ? str(st, "Language") : T("Unknown");
        if (!strcmp(ty, "Video") && !rs[0]) {
            int w = (int)json_num(st, "Width"), h = (int)json_num(st, "Height");
            if (w >= 3200 || h >= 2000) snprintf(rs, sizeof rs, "4K");
            else if (h > 0) snprintf(rs, sizeof rs, "%dp", w >= 1900 ? 1080 : w >= 1260 ? 720 : h);
            const char *vr = str(st, "VideoRangeType"), *r = str(st, "VideoRange");
            if (vr && strstr(vr, "DOVI")) hdr = "Dolby Vision";
            else if (r && !strcmp(r, "HDR")) hdr = "HDR";
        } else if (!strcmp(ty, "Audio") && t->na < 24) {
            t->a[t->na].id = idx;
            snprintf(t->a[t->na].label, sizeof t->a[0].label, "%s", dt);
            if (idx == def_a) t->asel = t->na;
            t->na++;
        } else if (!strcmp(ty, "Subtitle") && t->ns < 40) {
            t->s[t->ns].id = idx;
            snprintf(t->s[t->ns].label, sizeof t->s[0].label, "%s", dt);
            if (idx == def_s) t->ssel = t->ns;
            t->ns++;
        }
    }
    snprintf(t->video, sizeof t->video, "%s%s%s", rs, rs[0] && hdr ? "  •  " : "", hdr ? hdr : "");
    cJSON_Delete(j);
    return true;
}

/* Jellyfin and Emby keep no choice per title: Peezy remembers it (pz_pick_set) */
static bool j_set_tracks(const PzServer *s, const PzItem *it, const PzTracks *t) {
    (void)s; (void)it; (void)t;
    return false;
}

/* ---------- subtitles from the server's own search (RemoteSearch: needs a subtitle plugin on the server and the
   user's right to manage subtitles; STATUS 130) ---------- */
static int sub_streams(const PzServer *s, const PzItem *it, int *out, int max, char *msid, size_t msn) {
    char *p = str_printf("/Users/%s/Items/%s?Fields=MediaSources", s->user, it->id);
    cJSON *j = get(s, p);
    free(p);
    const cJSON *ms = cJSON_GetArrayItem(cJSON_GetObjectItem(j, "MediaSources"), 0);
    if (msid) snprintf(msid, msn, "%s", str(ms, "Id") ? str(ms, "Id") : it->id);
    int n = 0;
    const cJSON *st;
    cJSON_ArrayForEach(st, cJSON_GetObjectItem(ms, "MediaStreams")) {
        const char *t = str(st, "Type");
        if (t && !strcmp(t, "Subtitle") && n < max) out[n++] = (int)json_num(st, "Index");
    }
    cJSON_Delete(j);
    return n;
}

static int j_sub_search(const PzServer *s, const PzItem *it, PzSubHit **out) {
    *out = NULL;
    char langs[2][4];
    int nl = pz_sub_langs(langs, true), n = 0;
    for (int l = 0; l < nl; l++) {
        char *p = str_printf("/Items/%s/RemoteSearch/Subtitles/%s?isPerfectMatch=false", it->id, langs[l]);
        cJSON *j = get(s, p);
        free(p);
        const cJSON *o;
        cJSON_ArrayForEach(o, j) {
            const char *id = str(o, "Id"), *name = str(o, "Name"), *prov = str(o, "ProviderName"), *lg = str(o, "ThreeLetterISOLanguageName");
            if (!id || n >= 24) continue;
            *out = xrealloc(*out, sizeof **out * (n + 1));
            PzSubHit *h = &(*out)[n++];
            snprintf(h->label, sizeof h->label, "%s · %s%s%s", lg ? lg : langs[l], name ? name : "?", prov ? " · " : "", prov ? prov : "");
            snprintf(h->key, sizeof h->key, "%s", id);
        }
        cJSON_Delete(j);
    }
    return n;
}

static char *j_sub_fetch(const PzServer *s, const PzItem *it, const PzSubHit *hit, int idx) {
    int before[64], nb = sub_streams(s, it, before, 64, NULL, 0);
    char *e = url_encode(hit->key), *p = str_printf("/Items/%s/RemoteSearch/Subtitles/%s", it->id, e);
    free(e);
    long st = 0;
    cJSON_Delete(call(s, "POST", p, NULL, &st));
    free(p);
    if (st / 100 != 2) return NULL;
    /* it shows up as a new subtitle track once the server has saved it (up to 15 s) */
    int got = -1;
    char msid[96] = "";
    for (int t = 0; t < 15 && got < 0; t++) {
        if (t) SDL_Delay(1000);
        int now[64], nn = sub_streams(s, it, now, 64, msid, sizeof msid);
        for (int i = 0; i < nn && got < 0; i++) {
            bool old = false;
            for (int k = 0; k < nb && !old; k++) old = now[i] == before[k];
            if (!old) got = now[i];
        }
    }
    if (got < 0) return NULL;
    char *url = str_printf("%s%s/Videos/%s/%s/Subtitles/%d/0/Stream.srt?api_key=%s", s->url, base_prefix(s), it->id, msid, got, s->token);
    char *file = pz_sub_path(idx);
    bool ok = http_download(url, file, 30);
    explicit_bzero(url, strlen(url));
    free(url);
    if (!ok) { unlink(file); free(file); return NULL; }
    return file;
}

const PzBackend pz_jf_backend = {j_rows, j_cont, j_libraries, j_items, j_genres, j_children, j_full, j_search,
                                 j_play, j_progress, j_mark, j_cast, j_lib_rows, j_collections, j_playlists, j_letters,
                                 j_related, j_extras, j_tracks, j_set_tracks, j_sub_search, j_sub_fetch};

/* ---------- sign-in ---------- */
/* local host: localhost, *.local, a private IPv4 or a single label (the Jellyfin app's rule) */
static bool local_host(const char *t) {
    const char *h = strstr(t, "://");
    h = h ? h + 3 : t;
    size_t hl = strcspn(h, ":/");
    if (hl == 9 && !strncasecmp(h, "localhost", 9)) return true;
    if (hl >= 6 && !strncasecmp(h + hl - 6, ".local", 6)) return true;
    unsigned a, b, c, d;
    int n = 0;
    if (sscanf(h, "%u.%u.%u.%u%n", &a, &b, &c, &d, &n) == 4 && (size_t)n == hl &&
        a < 256 && b < 256 && c < 256 && d < 256)
        return a == 10 || a == 127 || (a == 192 && b == 168) || (a == 172 && b >= 16 && b <= 31);
    return hl && !memchr(h, '.', hl);
}
/* any IPv4 literal (private or public): such servers rarely have TLS (the Jellyfin app's rule) */
static bool ipv4_literal(const char *t) {
    const char *h = strstr(t, "://");
    h = h ? h + 3 : t;
    size_t hl = strcspn(h, ":/");
    unsigned a, b, c, d;
    int n = 0;
    return sscanf(h, "%u.%u.%u.%u%n", &a, &b, &c, &d, &n) == 4 && (size_t)n == hl &&
           a < 256 && b < 256 && c < 256 && d < 256;
}
/* "192.168.1.10" -> "http://192.168.1.10:8096"; a domain name -> https, so a remote server on 443 is found without
   typing the scheme (the Jellyfin app's rule); no slash at the end */
static void normalize(const char *in, char *out, size_t n) {
    char t[300];
    snprintf(t, sizeof t, "%s", in);
    str_trim(t);
    size_t l = strlen(t);
    while (l && t[l - 1] == '/') t[--l] = 0;
    if (strstr(t, "://"))
        snprintf(out, n, "%s", t);
    else if (local_host(t) || ipv4_literal(t)) {
        size_t hl = strcspn(t, ":/");
        if (t[hl] == ':') snprintf(out, n, "http://%s", t);
        else snprintf(out, n, "http://%.*s:8096%s", (int)hl, t, t + hl);
    }
    else snprintf(out, n, "https://%s", t);
    l = strlen(out);
    if (l > 5 && !strcmp(out + l - 5, "/emby")) out[l - 5] = 0; /* our own prefix is added for Emby */
}
/* true when the address leads to plain http on a host that is not local (the Jellyfin app warns about it) */
bool pz_jf_plain(const char *in) {
    char u[300];
    normalize(in, u, sizeof u);
    return !strncasecmp(u, "http://", 7) && !local_host(u);
}

bool pz_jf_probe(const char *url, PzServer *out, char *err, size_t en) {
    /* url may point into *out (the login screen passes j->s.url with &j->s): copy it before
     * the memset wipes it - otherwise every address became "https://" and no server answered */
    char in[sizeof out->url];
    snprintf(in, sizeof in, "%s", url);
    memset(out, 0, sizeof *out);
    out->account = -1;
    out->enabled = true;
    normalize(in, out->url, sizeof out->url);
    /* Jellyfin says so in ProductName; Emby answers the same request under /emby */
    for (int k = 0; k < 2; k++) {
        out->kind = k == 0 ? PZ_JELLYFIN : PZ_EMBY;
        long st = 0;
        cJSON *j = call(out, "GET", "/System/Info/Public", NULL, &st);
        if (j && str(j, "Id")) {
            const char *prod = str(j, "ProductName");
            if (k == 0 && prod && !strstr(prod, "Jellyfin")) out->kind = PZ_EMBY;
            if (k == 0 && !prod) { cJSON_Delete(j); continue; } /* Emby has no ProductName: ask it under /emby */
            snprintf(out->id, sizeof out->id, "%s", str(j, "Id"));
            snprintf(out->name, sizeof out->name, "%s", str(j, "ServerName") ? str(j, "ServerName") : pz_kind_name(out->kind));
            cJSON_Delete(j);
            return true;
        }
        cJSON_Delete(j);
    }
    snprintf(err, en, "%s", T("No Jellyfin or Emby server answered at that address"));
    return false;
}

bool pz_jf_login(PzServer *s, const char *user, const char *pw, char *err, size_t en) {
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "Username", user);
    cJSON_AddStringToObject(b, "Pw", pw);
    char *body = cJSON_PrintUnformatted(b);
    cJSON_Delete(b);
    s->token[0] = 0;
    long st = 0;
    cJSON *j = call(s, "POST", "/Users/AuthenticateByName", body, &st);
    explicit_bzero(body, strlen(body));
    free(body);
    const char *tok = str(j, "AccessToken");
    const cJSON *u = cJSON_GetObjectItem(j, "User");
    if (!tok || !str(u, "Id")) {
        snprintf(err, en, "%s", st == 401 ? T("Wrong username or password") : T("Could not sign in"));
        cJSON_Delete(j);
        return false;
    }
    snprintf(s->token, sizeof s->token, "%s", tok);
    snprintf(s->user, sizeof s->user, "%s", str(u, "Id"));
    snprintf(s->uname, sizeof s->uname, "%s", str(u, "Name") ? str(u, "Name") : user);
    cJSON_Delete(j);
    return true;
}

void pz_jf_logout(const PzServer *s) {
    if (s->token[0]) cJSON_Delete(call(s, "POST", "/Sessions/Logout", NULL, NULL));
}

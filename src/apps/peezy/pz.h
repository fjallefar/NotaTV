/* Peezy - Plex, Jellyfin and Emby in one app (STATUS 134, docs/plan-peezy.md).
 * Our own code: Plezy is only the list of what the app should do.
 *
 *   pz_store.c  accounts and servers (saved in the app's data folder, 0600), sign-out
 *   pz_plex.c   Plex: PIN sign-in, servers from plex.tv, rows, libraries, details, search, playback
 *   pz_jf.c     Jellyfin and Emby (the same API, different sign-in header and paths)
 *   pz_api.c    picks the server's backend; rows and search across all servers (merged, copies folded)
 *   pz_ui.c     the main screen (home, libraries, search), pz_detail.c the detail page, pz_login.c sign-in
 *   pz_play.c   playback with NotaTV's player (progress, skip intro/credits, next episode, subtitles)
 *
 * The backends block (they run in jobs); everything they return is owned by the caller. */
#pragma once
#include "tv.h"
#include "vendor/cJSON.h"
#include "json_util.h"

#define PZ_ACCENT RGB(229, 160, 13)
#define PZ_MAX_SRV 16
#define PZ_MAX_ACC 6
#define PZ_MAX_LIBKEYS 128

typedef enum { PZ_PLEX, PZ_JELLYFIN, PZ_EMBY } PzKind;

/* a Plex account (plex.tv token); its servers are in pz_srv */
typedef struct {
    char token[200], name[96], id[48];
} PzAccount;

typedef struct {
    PzKind kind;
    char id[96];       /* Plex machine id / Jellyfin-Emby server id */
    char name[128];
    char url[300];     /* the address that answered */
    char token[300];   /* Plex: the server's access token; Jellyfin/Emby: the session token */
    char user[96];     /* Jellyfin/Emby user id */
    char uname[96];    /* the user's name (shown in Accounts) */
    char alt[4][300];  /* Plex: the server's other addresses (local, remote, relay) - tried when url stops answering */
    int nalt;
    int account;       /* Plex: index in pz_acc, else -1 */
    bool enabled;      /* shown in Peezy (servers shared with you can be switched off) */
    bool owned;
} PzServer;

typedef enum { PT_MOVIE, PT_SHOW, PT_SEASON, PT_EPISODE, PT_FOLDER, PT_OTHER, PT_PERSON } PzType;

typedef struct {
    int srv;            /* index in pz_srv */
    PzType type;
    char *id;           /* Plex ratingKey, Jellyfin/Emby Id */
    char *title;        /* episodes: the episode's own title */
    char *show, *show_id, *season_id;
    char *summary, *rating;  /* rating: content rating ("PG-13") */
    char *poster, *thumb, *backdrop, *logo; /* full image addresses (login included where the server needs it) */
    char *guid;         /* "tmdb://..|imdb://.." for folding copies on several servers */
    char *part;         /* Plex: the file's part key (playback) */
    int year, season, episode, children, unwatched;
    int score10;        /* audience/community rating x10, -1 = unknown */
    double dur, pos;    /* seconds */
    double viewed_at, added_at; /* epoch seconds, 0 = unknown */
    bool played;
    bool playlist;      /* PT_FOLDER: a playlist (else a collection or folder) */
    bool trailer;       /* an extra that is a trailer */
} PzItem;

typedef struct {
    char title[160];
    PzItem *it;
    int n;
    bool landscape;     /* 16:9 tiles (continue, episodes) */
    bool cont;          /* "Continue watching" (not used for the hero) */
    int order;          /* where it goes on the home screen */
    int srv;            /* the server it came from, -1 = several (merged) */
} PzRow;

typedef enum { PL_MOVIES, PL_SHOWS, PL_MUSIC, PL_OTHER } PzLibKind;
typedef struct {
    int srv;
    char id[64], title[128];
    PzLibKind kind;
} PzLib;

/* a library query: sort and filter (the library screen) */
typedef enum { PS_TITLE, PS_ADDED, PS_YEAR, PS_RATING, PS_COUNT } PzSort;
typedef struct {
    PzSort sort;
    bool desc, unwatched;
    char genre[64];
    char letter[8];     /* "" = all, "#" = not a letter, else "A"-"Z" (Jellyfin/Emby; Plex jumps instead) */
    int start, count;
} PzQuery;

typedef struct { char ch[8]; int count; } PzLetter;

/* the audio and subtitle tracks of a title (the detail page's track status and choice) */
typedef struct { int id; char label[120]; } PzTrack;
typedef struct {
    PzTrack a[24], s[40];
    int na, ns;
    int asel, ssel;     /* index in a[] / s[] of what Play uses; ssel -1 = subtitles off */
    char video[64];     /* "4K • HDR" */
    char part[48];      /* Plex: the part (the choice is saved there) */
} PzTracks;
/* tracks chosen on the detail page: stream ids (Plex stream id, Jellyfin/Emby Index); 0 = the server's choice,
   sub -1 = off */
typedef struct { int audio, sub; } PzPick;
/* a subtitle the server found (its own search: Plex /subtitles, Jellyfin/Emby RemoteSearch) */
typedef struct { char label[200]; char key[300]; } PzSubHit;

/* how to play it (pz_play.c asks the backend) */
typedef struct {
    const PzPick *pick;   /* tracks chosen on the detail page, or NULL */
    int height;           /* 0 = the original file (direct play), else the server transcodes to this height (1080/720/480) */
    double start;         /* transcoding: the stream starts here (seconds) */
    bool lang_auto;       /* "By NotaTV's languages": no track is forced (the player picks by the language settings) */
} PzPlayOpt;

/* the playback as Jellyfin/Emby know it: their progress reports name it (so the server keeps the transcoding going
   while it plays and stops it afterwards) */
typedef struct { char id[48]; bool transcoded; } PzSess;

/* what playback needs (pz_play.c) */
typedef struct {
    PzSess sess;
    double offset;      /* a transcoded stream starts at this position of the title (the player's 0) */
    char *url;
    char **extra;       /* mpv arguments (NULL-terminated) */
    PlaySkip skip;
    bool has_skip;
    int hdr, width;     /* PlayRequest media_hdr/media_w (0 = unknown) */
} PzPlay;

enum { PZ_ST_PLAYING, PZ_ST_PAUSED, PZ_ST_STOPPED, PZ_ST_STARTED };

typedef struct {
    /* home rows of one server: continue, next episodes, recently added per library */
    int (*rows)(const PzServer *s, int si, PzRow **out);
    int (*cont)(const PzServer *s, int si, PzItem **out); /* only what you can continue (NotaTV's home screen) */
    int (*libraries)(const PzServer *s, int si, PzLib **out);
    int (*items)(const PzServer *s, int si, const PzLib *lib, const PzQuery *q, PzItem **out, int *total);
    /* genres of a library: title = the name, id = the filter value (PzQuery.genre), thumb = a 16:9 picture or NULL */
    int (*genres)(const PzServer *s, int si, const PzLib *lib, PzItem **out);
    /* seasons of a show, episodes of a season, items of a folder/collection */
    int (*children)(const PzServer *s, int si, const PzItem *parent, PzItem **out);
    bool (*full)(const PzServer *s, int si, PzItem *it); /* refresh one item (details, position) */
    int (*search)(const PzServer *s, int si, const char *q, PzItem **out);
    bool (*play)(const PzServer *s, const PzItem *it, const PzPlayOpt *o, PzPlay *out);
    void (*progress)(const PzServer *s, const PzItem *it, const PzSess *ps, double pos, double dur, int state); /* PZ_ST_* */
    bool (*mark)(const PzServer *s, const PzItem *it, bool watched);
    int (*cast)(const PzServer *s, int si, const PzItem *it, PzItem **people); /* people as items (title=name, summary=role) */
    /* the library's Recommended tab: Plex /hubs/sections, Jellyfin/Emby continue + next up + recently added */
    int (*lib_rows)(const PzServer *s, int si, const PzLib *lib, PzRow **out);
    /* the library's collections and the server's video playlists, a page at a time */
    int (*collections)(const PzServer *s, int si, const PzLib *lib, int start, int count, PzItem **out, int *total);
    int (*playlists)(const PzServer *s, int si, const PzLib *lib, int start, int count, PzItem **out, int *total);
    /* A-Z: the first letters of this query's titles with their counts, in title order (Plex /firstCharacter: the bar
       jumps); -1 = the server has no counts (Jellyfin/Emby: the bar is a filter, PzQuery.letter) */
    int (*letters)(const PzServer *s, const PzLib *lib, const PzQuery *q, PzLetter **out);
    /* the detail page: related rows (Plex /hubs/metadata/<id>/related, Jellyfin/Emby Similar), extras (trailers,
       featurettes), the tracks Play will use, and saving a choice (Plex saves it on the part: true; Jellyfin/Emby
       cannot: false, the choice is kept by Peezy) */
    int (*related)(const PzServer *s, int si, const PzItem *it, PzRow **out);
    int (*extras)(const PzServer *s, int si, const PzItem *it, PzItem **out);
    bool (*tracks)(const PzServer *s, const PzItem *it, PzTracks *out);
    bool (*set_tracks)(const PzServer *s, const PzItem *it, const PzTracks *t);
    /* subtitle search in the player (STATUS 130): the server searches in the user's subtitle languages; fetching one
       makes the server download it, and when it shows up as a new track it is saved to a local .srt (malloc'd path) */
    int (*sub_search)(const PzServer *s, const PzItem *it, PzSubHit **out);
    char *(*sub_fetch)(const PzServer *s, const PzItem *it, const PzSubHit *hit, int idx);
} PzBackend;

/* ---------- pz_store.c ---------- */
extern PzAccount pz_acc[PZ_MAX_ACC];
extern int pz_nacc;
extern PzServer pz_srv[PZ_MAX_SRV];
extern int pz_nsrv;
extern int pz_gen;          /* counted up when accounts or servers change */
extern int pz_lib_gen;      /* counted up when libraries are hidden or moved (only the menu changes) */
extern int pz_removed;      /* counted up when a server is removed: the places in pz_srv have moved */
extern int pz_forgets;      /* counted up by "sign out of everything": a sign-in still on its way is dropped */
int pz_serial(void);        /* a new number every time: a job's answer belongs to the screen that asked */
void pz_load(void);
void pz_save(void);
int pz_server_put(const PzServer *s); /* add or update (same kind + id): index */
void pz_server_remove(int i);
void pz_account_remove(int a);        /* and its servers */
bool pz_any_server(void);
void pz_forget(void);
void pz_tell_logout(const PzServer *s, int n); /* Jellyfin/Emby: end the sessions (in the background) */
const char *pz_client_id(void);
const char *pz_device_name(char *buf, size_t n);
const char *pz_kind_name(PzKind k);
/* libraries hidden from the side menu and their order (keys "<server id>|<library id>", saved in peezy.json) */
extern char pz_hidden[PZ_MAX_LIBKEYS][160], pz_order[PZ_MAX_LIBKEYS][160];
extern int pz_nhidden, pz_norder;
void pz_lib_key(const PzLib *l, char *k, size_t n);
bool pz_lib_hidden(const PzLib *l);
void pz_lib_set_hidden(const PzLib *l, bool hide);  /* saves */
void pz_lib_sort(PzLib *libs, int n);               /* by the saved order */
void pz_lib_save_order(const PzLib *libs, int n);   /* this order from now on (saves) */

/* ---------- items ---------- */
void pz_item_free(PzItem *it);
PzItem pz_item_copy(const PzItem *it);
void pz_items_free(PzItem *it, int n);
void pz_row_free(PzRow *r);
void pz_label(const PzItem *it, char *t, size_t tn, char *s, size_t sn);
bool pz_is_video(const PzItem *it);

/* ---------- pz_api.c ---------- */
const PzBackend *pz_backend(PzKind k);
extern const PzBackend pz_plex_backend, pz_jf_backend;
/* blocking helpers for jobs: a copy of the server list is taken when the job starts */
typedef struct { PzServer s[PZ_MAX_SRV]; int n; int err[PZ_MAX_SRV]; } PzSnap; /* err: PZE_* per server after a call */
void pz_snap(PzSnap *sn);
/* home rows of every enabled server, merged: "Continue watching" across servers (newest first, copies folded) */
int pz_home(PzSnap *sn, PzRow **out);
int pz_continue(PzSnap *sn, PzItem **out); /* only "Continue watching" */
int pz_search_all(PzSnap *sn, const char *q, PzRow **out); /* one row per kind (movies, shows, episodes, people) */
int pz_libraries_all(PzSnap *sn, PzLib **out);

/* ---------- errors (pz_api.c) ----------
 * Every request notes how it went in pz_err (per thread, the worst since it was cleared): a job sets it to PZE_OK,
 * calls the backend and keeps what it says. PZE_NET: no answer, PZE_AUTH: the sign-in is no longer accepted (401/403),
 * PZE_SERVER: the server answered with an error (5xx). */
enum { PZE_OK, PZE_SERVER, PZE_NET, PZE_AUTH };
extern _Thread_local int pz_err;
void pz_err_note(long status);
bool pz_net_up(void);                   /* the box has a default route (is on a network) */
/* the error screen for err on server si: title and message (si -1 = several servers) */
void pz_err_text(int err, int si, char *title, size_t tn, char *msg, size_t mn);
/* a Plex server's working address changed during a job (another of its addresses answered): kept here and
   applied on the main thread (pz_url_apply, from the main screen's update; saves) */
void pz_url_note(const PzServer *s, const char *url);
void pz_url_apply(void);
/* "Sign in again" for a server (Plex: the account's PIN, Jellyfin/Emby: user name and password at its address) */
void pz_relogin(int si);
void pz_plex_refind(int acc); /* a Plex server answers at none of its addresses: its addresses from plex.tv again (once) */
/* the error screen (pz_ui.c): icon, title, message and two buttons (sel -1 = none focused); a button pressed:
   true = the caller tries again */
void pz_draw_error(int err, int si, int sel);
bool pz_error_button(int err, int si, int i);

/* ---------- pz_plex.c / pz_jf.c (sign-in) ---------- */
typedef struct { long id; char code[16]; bool gone; } PzPin; /* gone: it has expired (15 minutes) - a new one is needed */
bool pz_plex_pin_new(PzPin *pin);
bool pz_plex_pin_check(PzPin *pin, char *token, size_t n); /* true = linked (token set) */
typedef struct { PzServer s[PZ_MAX_SRV]; int n; bool ok; char user[96], id[48]; } PzPlexFound;
void pz_plex_find(const char *token, PzPlexFound *out);         /* blocking: plex.tv resources + a working address each */
/* Jellyfin/Emby: what is at this address (kind, name, id); false = no such server */
bool pz_jf_probe(const char *url, PzServer *out, char *err, size_t en);
bool pz_jf_login(PzServer *s, const char *user, const char *pw, char *err, size_t en);
void pz_jf_logout(const PzServer *s);
bool pz_jf_plain(const char *in); /* the address is plain http on a host that is not local (warning) */

/* ---------- pz_play.c ---------- */
extern int pz_play_gen;  /* counted up when the server knows of a playback or a watched mark (rows are fetched again) */
void pz_play_item(const PzItem *it, bool resume);
void pz_play_forget(void); /* a server was removed or all signed out: nothing about earlier playback is kept */
/* the place of a language code (2 or 3 letters) in a setting ("sub_lang", "audio_lang"): 0 = first, -1 = not there */
int pz_lang_rank(const char *key, const char *code);

/* ---------- pz_home.c: the row on NotaTV's home screen ---------- */
void pz_row_refresh(void);
int pz_row(HomeItem **items);
void pz_row_open(const HomeItem *it, int idx);
void pz_row_clear(void);
void pz_play_free(PzPlay *p);
/* the settings (Settings -> Apps -> Peezy; cfg keys pz_quality, pz_tracks) */
int pz_quality_height(const char *q); /* "Original" -> 0, "1080p" -> 1080 ... */
extern const char *const pz_qualities[]; /* the player's quality menu (NULL-terminated) */
/* tracks chosen on the detail page (kept in memory, cleared on sign-out) */
void pz_pick_set(const PzItem *it, PzPick p);
bool pz_pick_get(const PzItem *it, PzPick *p);
void pz_pick_clear(void);
/* the languages to search subtitles in (the player's subtitle setting, at most 2): 2 letters, or 3 (Jellyfin/Emby) */
int pz_sub_langs(char out[2][4], bool three);
/* a local file for a fetched subtitle: /tmp/peezy-sub-<n>.srt (removed after playback and on sign-out) */
char *pz_sub_path(int idx);
void pz_sub_cleanup(void);

/* ---------- pz_rail.c: the spotlight and one active row (Plezy's TV browse rail) ---------- */
typedef struct {
    PzRow *rows;
    int nrows;
    int row, col[64];
    float sx[64], slide;
    float x0, scale;       /* left edge of the cards; 1 = home, 0.8 = a library's Recommended tab */
    char spot_key[160], want_key[160], *spot_art;
    PzItem spot;
    bool has_spot;
    double spot_t;
    Backdrop bg;
} PzRail;
void pz_rail_init(PzRail *r, float x0, float scale);
void pz_rail_set(PzRail *r, PzRow *rows, int n);   /* takes the rows; the focus stays on the same row and title */
void pz_rail_clear(PzRail *r);
void pz_rail_update(PzRail *r, float dt);
void pz_paint_backdrop(Image *im, void *ud);         /* BackdropPaint: Peezy's scrims, also for the title pages */
void pz_rail_draw_bg(PzRail *r);                    /* the spotlight's backdrop and scrims (or the plain background) */
void pz_rail_draw(PzRail *r, bool focus);           /* the info block and the rail */
PzItem *pz_rail_focused(PzRail *r);
/* moves in the rail, OK/Play/Info on a card; false at the left edge (Left), at the top (Up) and on Back at the start */
bool pz_rail_input(PzRail *r, const InputEvent *ev);

/* ---------- pz_library.c: a library inside the main screen (Plezy's TV library with its tabs) ---------- */
typedef struct PzLibView PzLibView;
PzLibView *pz_libview_new(const PzLib *lib, float x0);
void pz_libview_free(PzLibView *v);
void pz_libview_update(PzLibView *v, float dt);
void pz_libview_draw(PzLibView *v, bool focus);
bool pz_libview_input(PzLibView *v, const InputEvent *ev); /* false: Left at the edge (side menu), Back at the top */
void pz_libview_reload(PzLibView *v);                      /* after playback or a change */
const PzLib *pz_libview_lib(const PzLibView *v);
void pz_libview_marked(const PzItem *it, bool watched);    /* the open library's card shows it at once */

/* ---------- pz_side.c: the side menu (Plezy's TV side navigation rail) ---------- */
#define PZ_SIDE_MAX 160
enum { PZ_SIDE_HOME, PZ_SIDE_SEARCH, PZ_SIDE_LIB, PZ_SIDE_SETTINGS, PZ_SIDE_LIBMENU };
typedef struct {
    bool open, libs_open, hidden_open;
    bool srv_folded[PZ_MAX_SRV];
    int sel, active, active_lib;   /* active: PZ_SIDE_HOME/SEARCH/LIB (active_lib: index in libs) */
    float t, scroll;
    PzLib *libs;                   /* every library, in the saved order */
    unsigned char *hidden;
    int nlibs;
} PzSide;
float pz_side_w(void);              /* the closed strip's width (the content starts after it) */
void pz_side_init(PzSide *m);
void pz_side_set_libs(PzSide *m, const PzLib *libs, int n); /* copies, sorts by the saved order, marks the hidden */
void pz_side_free(PzSide *m);
void pz_side_open(PzSide *m);
void pz_side_update(PzSide *m, float dt);
void pz_side_draw(PzSide *m);
/* true = used (the menu is open); act: PZ_SIDE_* chosen (-1 = none), lib: the library's index in m->libs */
bool pz_side_input(PzSide *m, const InputEvent *ev, int *act, int *lib);
Screen *pz_manage_libs_screen(void); /* Plezy's "Manage libraries": show/hide and order */

/* ---------- screens ---------- */
Screen *pz_main_screen(void);
Screen *pz_detail_screen(const PzItem *it);
Screen *pz_accounts_screen(void);
void pz_login_plex(void);
void pz_login_jf(void);
void pz_watch_menu(const PzItem *it, void (*changed)(const PzItem *it, bool watched)); /* changed: the title that was marked */
void pz_item_marked(PzItem *it, const PzItem *what, bool watched); /* it, if it is that title */
/* shared drawing */
void pz_draw_tile(const PzItem *it, float x, float y, float w, float h, bool landscape, bool focused);
/* on a show's own page the show's name is implied: an episode card says "Episode 3" / "S1 E3" */
void pz_draw_tile_ex(const PzItem *it, float x, float y, float w, float h, bool landscape, bool focused, bool show_implied);
float pz_draw_info(const PzItem *it, float x, float y, float a, int lines, bool compact);
const char *pz_server_label(int si); /* "" when there is only one server */

/* NotaTV app package "peezy" - Plex, Jellyfin and Emby in one app (STATUS 134, docs/plan-peezy.md).
 * A native NotaTV app (our own code): the layout follows Plezy's TV layout 1:1, in NotaTV's look. See pz.h. */
#include "pz.h"

static Screen *peezy_open(void) { return pz_main_screen(); }

static void peezy_init(void) {
    pz_client_id(); /* made on the main thread, read by the jobs */
    pz_load();
    pz_url_apply(); /* makes its lock now, on the main thread */
}

static void peezy_forget(void) { pz_row_clear(); pz_forget(); }

static void act_accounts(void) { app_push(pz_accounts_screen()); }
static void act_libraries(void) { app_push(pz_manage_libs_screen()); }

static const char *const q_o[] = {"Original", "1080p", "720p", "480p", NULL},
                         *const q_l[] = {N_("Original (best)"), "1080p", "720p", "480p", NULL};
static const char *const tr_o[] = {"server", "notatv", NULL}, *const tr_l[] = {N_("As on the server"), N_("By NotaTV's languages"), NULL};

static const Item peezy_settings[] = {
    {N_("Quality"), IT_CYCLE, "pz_quality", "Original", q_o, q_l,
     .help = N_("Original plays the file as it is. Choose a lower quality if the connection to the server is slow: the server then converts it (with surround sound when it can). Can also be changed while playing")},
    {N_("Audio and subtitles"), IT_CYCLE, "pz_tracks", "server", tr_o, tr_l,
     .help = N_("As on the server: the tracks chosen in Plex, Jellyfin or Emby. By NotaTV's languages: your languages under Language and subtitles. A track chosen on a title's page always wins")},
    {.label = N_("Accounts and servers"), .type = IT_ACTION, .action = act_accounts,
     .help = N_("Sign in to Plex, Jellyfin or Emby, choose which servers Peezy shows, or sign out")},
    {.label = N_("Manage libraries"), .type = IT_ACTION, .action = act_libraries,
     .help = N_("Choose which libraries the side menu shows, and in which order")},
};

const NotaApp nota_app = {
    NOTA_API, "peezy", "Peezy", N_("Plex, Jellyfin and Emby in one app"), APP_VERSION, 22, APP_DEFAULT_OFF,
    ICON_FILM, {58, 46, 120, 255}, {24, 18, 56, 255}, {255, 255, 255, 255},
    .open = peezy_open,
    .init = peezy_init,
    .forget = peezy_forget,
    .settings = peezy_settings,
    .n_settings = (int)(sizeof peezy_settings / sizeof peezy_settings[0]),
    .row_title = N_("Continue watching"),
    .row = pz_row,
    .row_refresh = pz_row_refresh,
    .row_open = pz_row_open,
};

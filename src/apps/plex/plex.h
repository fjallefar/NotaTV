/* NotaTV app package "plex" (Plex) - shared between the package's own files */
#ifndef PLEX_H
#define PLEX_H
#include "tv.h"

#define PLEX_CAST_MAX_SRV 16
typedef struct { char id[96], name[128], uri[300], token[300]; bool owned; } PlexCastSrv;
/* enabled servers known to the box, and the account token (for plex.tv). Copies: caller owns them; never log */
int plex_cast_snapshot(PlexCastSrv *out, int max, char *account_token, size_t account_n);

/* Plex cast (plexcast.c): the box long-polls its server, which relays commands from the Plex app/plex.tv.
   The controller's token is not used: the server's stored token belongs to the Plex Home profile signed in here. */
typedef struct {
    char key[320], server_id[128], container[320], address[128], protocol[16];
    int port;
    double offset;
} PlexCastMedia;
typedef struct {
    char key[320], rating_key[64], container[320], pq_id[32], pq_item[32], server_id[128], address[128], protocol[16];
    int port;
    double duration;
    bool music;
} PlexCastNow;
void plexcast_tick(void);
void plexcast_apply(void);
void plexcast_forget(void);
void plexcast_play_tick(void);
void plexcast_playing(const PlexCastNow *now, double base);
void plexcast_stopped(void);
int plexcast_take_skip(void); /* +1/-1 = the phone asked for next/previous */
bool plexcast_play_pending(void);
bool plexcast_waiting(void);
bool plexcast_defer_play(const PlexCastMedia *m, int serial);
void plexcast_play_reply(int serial, bool ok, const char *reason);
bool plexcast_req_valid(int serial);
void plex_cast_play(const PlexCastMedia *m, int serial); /* plex.c */

Screen *plex_screen(void);
const char *plex_client_id(void);
int plex_ondeck(HomeItem **items); /* returns the count (cache) */
void plex_refresh_ondeck(void);
void plex_play_key(const char *key);
void plex_forget(void);                  /* sign out: delete everything saved for the account */

#endif

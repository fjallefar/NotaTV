/* Cameras: the network side (camnet.c) - everything here blocks, so it runs in jobs (background threads).
 * - lan_http: HTTP to devices on the local network (self-signed HTTPS is accepted only for local addresses)
 * - cam_scan: finds Synology NAS'es with Surveillance Station, Reolink cameras/NVRs and other RTSP cameras
 * - probe_stream / reolink_setup / generic_setup: find the best stream the box can play (ffprobe)
 * - syno_*: Synology Surveillance Station Web API (login with 2-step codes, camera list, live path, snapshots)
 * - ha_hls_url: Home Assistant's HLS stream for a camera (WebSocket "camera/stream") - full quality instead of MJPEG */
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef struct { char *data; size_t len; long status; } LanBuf;
bool lan_http(const char *method, const char *url, const char *body, LanBuf *out, long timeout_s);
void lan_free(LanBuf *b);
bool lan_fetch_jpeg(const char *url, const char *path, long timeout_s); /* the file is only written for a JPEG (or PNG) */

/* ---------- the search ---------- */
typedef enum { FOUND_SYNO, FOUND_REOLINK, FOUND_CAMERA } FoundKind;
typedef struct {
    FoundKind kind;
    char host[64];  /* "192.168.1.20" */
    char base[96];  /* Synology/Reolink: "http://192.168.1.20:5000" (the address that answered) */
} Found;
int cam_scan(Found *out, int max);

/* ---------- streams ---------- */
typedef struct { char url[512], codec[16]; int w, h; } Stream;
typedef enum { PROBE_OK, PROBE_AUTH, PROBE_FAIL } ProbeRes;
ProbeRes probe_stream(const char *url, Stream *out);
long stream_score(const Stream *s); /* higher = better on the Pi (H.264 over 1080p is decoded in software) */

/* the result of a setup: the cameras to add (the UI adds them to cam_list) */
typedef struct { char name[96], url[512], snap[512], kind[12], info[48]; } NewCam;
enum { SETUP_OK, SETUP_AUTH, SETUP_UNREACHABLE, SETUP_NOSTREAM, SETUP_OTP, SETUP_OTP_BAD, SETUP_NOSS, SETUP_PERM };
typedef struct {
    NewCam c[16];
    int n, err;
    bool rtsp_turned_on; /* Reolink: RTSP was off in the camera, and we turned it on */
} SetupRes;
void reolink_setup(const char *host, const char *user, const char *pass, SetupRes *r);
void generic_setup(const char *host, const char *user, const char *pass, const char *name, SetupRes *r);

/* ---------- Synology Surveillance Station ---------- */
typedef struct { char base[160], user[96], pass[160], did[160]; unsigned gen; } SynoAcc; /* gen: syno_gen() when it was read */
typedef struct { char id[16], name[96]; } SynoCam;
char *syno_find_base(const char *host); /* "192.168.1.5" -> "http://192.168.1.5:5000" (whichever answers), NULL = none */
/* a first login (2-step code: otp, gives a device token in did so later logins need no code) - SETUP_* */
int syno_login(SynoAcc *a, const char *otp);
int syno_list(const SynoAcc *a, SynoCam *out, int max); /* -1 = failed */
char *syno_live_url(const SynoAcc *a, const char *id);  /* RTSP with a key valid for a while; free it */
bool syno_snapshot(const SynoAcc *a, const char *id, const char *path);
void syno_forget(void); /* also stops jobs under way from signing in again (their gen is old) */
unsigned syno_gen(void);
int syno_problem(void); /* SETUP_*: the login was refused, so nothing is asked for a while (SETUP_OK = no problem) */
void syno_retry(void);  /* the user asks: do not wait any longer */

/* ---------- Home Assistant ---------- */
char *ha_hls_url(const char *base, const char *token, const char *entity); /* NULL = no HLS (use MJPEG) */

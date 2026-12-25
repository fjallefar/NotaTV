/* NotaTV shell - screen mirroring on the TV.
 * AirPlay (iPhone/iPad/Mac): UxPlay (open source) runs as a child process and handles the AirPlay protocol and audio;
 * the video (H.264) is sent out on 127.0.0.1:7310 (tcpserversink) and shown by our mpv, so HDR, display modes
 * and switching between the UI and video are the same as for all other playback.
 * Android: Pixel phones have no Miracast, so the box accepts mirroring from our own app (android/):
 * TCP port 7400 (mDNS _notatv-mirror._tcp), authenticated and encrypted with the key from the box's QR code
 * (phone-key, XSalsa20-Poly1305 via tweetnacl), carrying MPEG-TS (H.264/AAC) which mpv plays from a pipe. */
#define _GNU_SOURCE
#include "shell.h"
#include "vendor/tweetnacl.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/prctl.h>
#include <sys/random.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define AIRPLAY_PORT 7300 /* UxPlay: TCP 7300-7302, UDP 7300-7302 (shairport-sync has 7000) */
#define VIDEO_PORT 7310   /* UxPlay -> tvshell: H.264 Annex-B */
#define ANDROID_PORT 7400

static SDL_Mutex *mu;
static bool started;
static pid_t ux_pid = -1;
static double ux_next_try;
static char ux_name[128];
static struct {
    bool airplay_start;  /* video came from UxPlay */
    int sink;            /* write end of the pipe to mpv (-1 = no player); non-blocking, see pipe_put */
    bool writing;        /* video_thread is writing to sink right now (outside the lock) */
    unsigned char *keep; /* video since the latest SPS, for a player that starts in the middle of the stream */
    size_t nkeep;
    double last_data;
} M = {.sink = -1};

/* ---------- AirPlay: UxPlay as a child process ---------- */
static void ux_stop(void) {
    proc_stop(ux_pid, NULL, 2000);
    ux_pid = -1;
}

/* The box's own 4-digit AirPlay code (made once): a phone that mirrors for the first time must enter it, so a
   neighbour on a shared Wi-Fi cannot just put their screen on the TV. Trusted phones are kept in a register. */
const char *airplay_pin(void) {
    static char pin[8];
    const char *c = cfg_get("airplay_pin", "");
    if (strlen(c) == 4) { snprintf(pin, sizeof pin, "%s", c); return pin; }
    unsigned r = 0;
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(&r, sizeof r, 1, f) != 1) r = (unsigned)SDL_GetTicks() * 2654435761u;
    if (f) fclose(f);
    snprintf(pin, sizeof pin, "%04u", r % 10000);
    cfg_set("airplay_pin", pin);
    return pin;
}

static void ux_start(void) {
    if (access("/usr/bin/uxplay", X_OK) != 0) return;
    char pin[8], reg[320];
    snprintf(pin, sizeof pin, "%s", airplay_pin());
    snprintf(reg, sizeof reg, "%s/uxplay.register", data_dir());
    int rf = open(reg, O_WRONLY | O_CREAT | O_CLOEXEC, 0600); /* UxPlay wants it to exist and be writable */
    if (rf >= 0) close(rf);
    snprintf(ux_name, sizeof ux_name, "%s", cfg_get("device_name", "NotaTV"));
    char name[160], port[16];
    snprintf(name, sizeof name, T("%s (screen)"), ux_name); /* AirPlay audio has the name without "(screen)" (shairport-sync) */
    snprintf(port, sizeof port, "%d", AIRPLAY_PORT);
    char vrtp[256];
    snprintf(vrtp, sizeof vrtp, "config-interval=-1 ! rtph264depay ! h264parse config-interval=-1 ! "
                                "video/x-h264,stream-format=byte-stream,alignment=au ! tcpserversink host=127.0.0.1 port=%d sync=false",
             VIDEO_PORT);
    pid_t pid = fork();
    if (pid == 0) {
        int dn = open("/dev/null", O_RDWR);
        dup2(dn, 0);
        int lf = open("/tmp/uxplay.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (lf >= 0) { dup2(lf, 1); dup2(lf, 2); }
        setsid();
        /* die together with tvshell: a leftover UxPlay holds port 7300/7310, so the next one cannot start */
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() == 1) _exit(0);
        execl("/usr/bin/uxplay", "uxplay", "-n", name, "-nh", "-p", port, "-s", "1920x1080@60", "-fps", "60", "-nohold",
              "-pin", pin, "-reg", reg, "-as", "alsasink device=default", "-vrtp", vrtp, (char *)NULL);
        _exit(127);
    }
    ux_pid = pid;
    SDL_Log("mirror: UxPlay startet som \"%s\"", name);
}

/* is an AirPlay client connected? (established TCP connections to UxPlay's port) */
static bool airplay_connected(void) {
    const char *files[] = {"/proc/net/tcp", "/proc/net/tcp6"};
    char want[8];
    snprintf(want, sizeof want, ":%04X", AIRPLAY_PORT);
    for (int f = 0; f < 2; f++) {
        FILE *fp = fopen(files[f], "r");
        if (!fp) continue;
        char line[512];
        while (fgets(line, sizeof line, fp)) {
            char local[128], remote[128], st[8];
            if (sscanf(line, "%*d: %127s %127s %7s", local, remote, st) != 3) continue;
            char *c = strrchr(local, ':');
            if (c && !strcmp(c, want) && !strcmp(st, "01")) { fclose(fp); return true; }
        }
        fclose(fp);
    }
    return false;
}

/* finds the latest SPS (NAL type 7) in Annex B data; -1 = none */
static long last_sps(const unsigned char *d, size_t n) {
    for (long i = (long)n - 5; i >= 0; i--)
        if (d[i] == 0 && d[i + 1] == 0 && d[i + 2] == 1 && (d[i + 3] & 0x1f) == 7) return i > 0 && d[i - 1] == 0 ? i - 1 : i;
    return -1;
}

static SDL_AtomicInt pipe_stop; /* the player has ended: give up a write that waits for room in the pipe */
/* all of d into the pipe to mpv; waits while the pipe is full. false = mpv closed it, or the player has ended */
static bool pipe_put(int fd, const unsigned char *d, size_t n) {
    while (n > 0) {
        if (SDL_GetAtomicInt(&pipe_stop)) return false;
        ssize_t w = write(fd, d, n);
        if (w > 0) { d += w; n -= (size_t)w; continue; }
        if (w < 0 && errno == EINTR) continue;
        if (w == 0 || errno != EAGAIN) return false;
        struct pollfd p = {fd, POLLOUT, 0};
        poll(&p, 1, 200);
    }
    return true;
}

/* the video saved before the player started goes to mpv from its own thread: it can be more than the pipe holds, and
   mpv only reads once player_run has started it - on the main thread that waited forever. What arrives meanwhile is
   still saved (from the latest SPS); when nothing is left, video_thread writes to the pipe itself */
static int feed_thread(void *arg) {
    int fd = (int)(intptr_t)arg;
    for (bool ok = true;;) {
        SDL_LockMutex(mu);
        size_t n = M.nkeep;
        unsigned char *keep = M.keep;
        M.keep = NULL;
        M.nkeep = 0;
        if (!n || !ok) M.sink = fd;
        SDL_UnlockMutex(mu);
        if (n && ok) ok = pipe_put(fd, keep, n);
        free(keep);
        if (!n || !ok) break;
    }
    return 0;
}

/* reads the video from UxPlay all the time; keeps it from the latest SPS, or passes it on to mpv */
static int video_thread(void *arg) {
    (void)arg;
    unsigned char buf[65536];
    for (;;) {
        int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(VIDEO_PORT)};
        inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
        if (s < 0 || connect(s, (struct sockaddr *)&a, sizeof a) < 0) {
            if (s >= 0) close(s);
            SDL_Delay(1000);
            continue;
        }
        for (;;) {
            ssize_t r = recv(s, buf, sizeof buf, 0);
            if (r <= 0) break;
            SDL_LockMutex(mu);
            M.last_data = app_time();
            int sink = M.sink;
            if (sink < 0) {
                unsigned char *nk = realloc(M.keep, M.nkeep + (size_t)r);
                if (!nk) { SDL_UnlockMutex(mu); continue; } /* out of memory: drop this piece */
                M.keep = nk;
                memcpy(M.keep + M.nkeep, buf, (size_t)r);
                M.nkeep += (size_t)r;
                long k = last_sps(M.keep, M.nkeep);
                if (k > 0) { memmove(M.keep, M.keep + k, M.nkeep - (size_t)k); M.nkeep -= (size_t)k; }
                if (M.nkeep > (16u << 20)) M.nkeep = 0; /* no SPS in 16 MB: throw it away */
                M.airplay_start = true;
            } else M.writing = true;
            SDL_UnlockMutex(mu);
            if (sink >= 0) {
                pipe_put(sink, buf, (size_t)r);
                SDL_LockMutex(mu);
                M.writing = false;
                SDL_UnlockMutex(mu);
            }
        }
        close(s);
        SDL_Delay(500);
    }
    return 0;
}

/* ---------- Android: our own app sends encrypted MPEG-TS on port 7400 ---------- */
#ifndef ANDROID_KEY_FILE
#define ANDROID_KEY_FILE "/data/notatv/phone-key"
#endif
#define A_MAX_HELLO (1024u)
#define A_MAX_FRAME (64u * 1024u)
#define A_MAX_CONNS 8
#define A_HELLO_TIMEOUT_MS 5000
#define A_HELLO_WINDOW 600
#define A_FRAME_TIMEOUT_MS 5000
#define A_IDLE_TIMEOUT_MS 15000
#define A_PIPE_SIZE (1u << 20)
#define A_MAGIC "NTM\x01"

/* the wire protocol (integers big-endian):
 *   client -> box: "NTM\1", u16 hello length, sealed hello (secretbox: 24-byte nonce, tag, ciphertext) with phone-key
 *     hello: u8 version(1), u64 time (s), 16-byte send nonce prefix, 32-byte send key, u16 width, u16 height,
 *            u8 flags (1 = sound), u8 name length, name (UTF-8)
 *   box -> client: "NTM\1", u16 payload length: 0 + sealed ok (version, 16-byte box nonce prefix, 32-byte box key),
 *                   or 1 + clear ASCII error code (the phone may have the wrong key)
 *   frames either way: u32 length, secretbox tag+ciphertext (no nonce on the wire), nonce = prefix(16) || counter(8)
 * Only frames are encrypted with the per-connection keys; the hello and ok with phone-key, which came from the TV's
 * own QR code and is also the login. The hello time must be within 10 minutes and its nonce is kept in
 * phone-seen-mirror (like cgi.sh does for the page). */
void randombytes(unsigned char *x, unsigned long long n); /* tweetnacl wants it */
void randombytes(unsigned char *x, unsigned long long n) {
    while (n) {
        ssize_t r = getrandom(x, n > 256 ? 256 : (size_t)n, 0);
        if (r <= 0) abort();
        x += r;
        n -= (unsigned long long)r;
    }
}

typedef struct AndroidSession {
    int fd;
    int pipe_r, pipe_w;
    unsigned char tx_key[32], rx_key[32];          /* box -> phone, phone -> box */
    unsigned char tx_nonce[16], rx_nonce[16];
    uint64_t tx_ctr, rx_ctr;
    SDL_Mutex *txmu;                               /* protects tx_ctr and close_sent; never held for network I/O */
    SDL_AtomicInt stop, alive, quit_sent;
    char name[64];
    int width, height;
    bool audio;
    bool close_sent;
    uint64_t id;
    int refs;                                      /* protected by amu */
} AndroidSession;

static SDL_Mutex *amu;                             /* sessions, a_cur, a_pending, a_conns, a_next_id */
static AndroidSession *a_cur, *a_pending;          /* newest authenticated session, one not started yet */
static int a_conns;
static uint64_t a_next_id;

static long long a_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static uint16_t a_be16(const unsigned char *b) { return (uint16_t)((b[0] << 8) | b[1]); }
static uint32_t a_be32(const unsigned char *b) {
    return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3];
}
static uint64_t a_be64(const unsigned char *b) {
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) v = (v << 8) | b[i];
    return v;
}
static void a_put16(unsigned char *b, uint16_t v) { b[0] = (unsigned char)(v >> 8); b[1] = (unsigned char)v; }
static void a_put32(unsigned char *b, uint32_t v) {
    b[0] = (unsigned char)(v >> 24); b[1] = (unsigned char)(v >> 16); b[2] = (unsigned char)(v >> 8); b[3] = (unsigned char)v;
}

/* tweetnacl's C API has 32 zero bytes before the message and 16 zero bytes before the box */
static bool a_secretbox_seal(const unsigned char key[32], const unsigned char nonce[24], const unsigned char *msg,
                             size_t n, unsigned char *out) {
    unsigned char *m = calloc(1, 32 + n), *c = calloc(1, 32 + n);
    if (!m || !c) { free(m); free(c); return false; }
    memcpy(m + 32, msg, n);
    int bad = crypto_secretbox(c, m, 32 + n, nonce, key);
    if (!bad) memcpy(out, c + 16, n + 16);
    memset(m, 0, 32 + n);
    free(m);
    free(c);
    return bad == 0;
}

/* box is tag+ciphertext; out gets box_len-16 bytes */
static bool a_secretbox_open(const unsigned char key[32], const unsigned char nonce[24], const unsigned char *box,
                             size_t box_len, unsigned char *out) {
    if (box_len < 16) return false;
    size_t clen = 16 + box_len;
    unsigned char *c = calloc(1, clen), *m = calloc(1, clen);
    if (!c || !m) { free(c); free(m); return false; }
    memcpy(c + 16, box, box_len);
    int bad = crypto_secretbox_open(m, c, clen, nonce, key);
    if (!bad) memcpy(out, m + 32, box_len - 16);
    memset(m, 0, clen);
    free(m);
    free(c);
    return bad == 0;
}

static void a_nonce(unsigned char out[24], const unsigned char prefix[16], uint64_t ctr) {
    memcpy(out, prefix, 16);
    for (int i = 0; i < 8; i++) out[16 + i] = (unsigned char)(ctr >> (56 - 8 * i));
}

/* recv/send with a deadline on a non-blocking socket; stop checked every 200 ms. 0 = done, -1 = failed/EOF */
static int a_read_full(int fd, void *buf, size_t n, long long deadline, SDL_AtomicInt *stop) {
    unsigned char *p = buf;
    size_t got = 0;
    while (got < n) {
        if (stop && SDL_GetAtomicInt(stop)) return -1;
        long long now = a_now_ms(), left = deadline - now;
        if (left <= 0) return -1;
        int timeout = left > 200 ? 200 : (int)left;
        struct pollfd pfd = {fd, POLLIN, 0};
        int pr = poll(&pfd, 1, timeout);
        if (pr < 0) { if (errno == EINTR) continue; return -1; }
        if (pr == 0) continue;
        ssize_t r = recv(fd, p + got, n - got, 0);
        if (r == 0) return -1;
        if (r < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            return -1;
        }
        got += (size_t)r;
    }
    return 0;
}

static bool a_write_full(int fd, const void *buf, size_t n, long long deadline) {
    const unsigned char *p = buf;
    size_t sent = 0;
    while (sent < n) {
        long long now = a_now_ms(), left = deadline - now;
        if (left <= 0) return false;
        int timeout = left > 200 ? 200 : (int)left;
        struct pollfd pfd = {fd, POLLOUT, 0};
        int pr = poll(&pfd, 1, timeout);
        if (pr < 0) { if (errno == EINTR) continue; return false; }
        if (pr == 0) continue;
        ssize_t w = send(fd, p + sent, n - sent, MSG_NOSIGNAL);
        if (w > 0) { sent += (size_t)w; continue; }
        if (w < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        return false;
    }
    return true;
}

static void a_send_err(int fd, const char *code) {
    unsigned char buf[4 + 2 + 1 + 64];
    size_t cl = strlen(code);
    if (cl > 64) cl = 64;
    memcpy(buf, A_MAGIC, 4);
    a_put16(buf + 4, (uint16_t)(1 + cl));
    buf[6] = 1;
    memcpy(buf + 7, code, cl);
    a_write_full(fd, buf, 7 + cl, a_now_ms() + 2000);
}

static bool a_read_key(unsigned char key[32]) {
    int fd = open(ANDROID_KEY_FILE, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    unsigned char k[32];
    size_t got = 0;
    while (got < sizeof k) {
        ssize_t r = read(fd, k + got, sizeof k - got);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) break;
        got += (size_t)r;
    }
    unsigned char extra;
    bool ok = got == sizeof k && read(fd, &extra, 1) <= 0;
    close(fd);
    if (ok) memcpy(key, k, sizeof k);
    memset(k, 0, sizeof k);
    return ok;
}

/* one hello nonce only once, within the last 500 (phone-seen-mirror, next to the page's phone-seen) */
static int a_seen_add(const unsigned char nonce[24]) { /* 0 = new, 1 = seen, -1 = error */
    char hex[49];
    for (int i = 0; i < 24; i++) snprintf(hex + 2 * i, 3, "%02x", nonce[i]);
    const char *d = getenv("TVSHELL_PHONE_DIR");
    if (!d || !*d) d = "/run/notatv";
    char path[512];
    snprintf(path, sizeof path, "%s/phone-seen-mirror", d);
    int fd = open(path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return -1;
    if (flock(fd, LOCK_EX) != 0) { close(fd); return -1; }
    char *buf = malloc(64 * 1024 + 1), *out = malloc(64 * 1024);
    if (!buf || !out) { free(buf); free(out); flock(fd, LOCK_UN); close(fd); return -1; }
    lseek(fd, 0, SEEK_SET);
    ssize_t n = 0, r;
    while (n < 64 * 1024 && (r = read(fd, buf + n, (size_t)(64 * 1024 - n))) > 0) n += r;
    buf[n > 0 ? n : 0] = 0;
    char *lines[500];
    int nl = 0;
    bool dup = false;
    char *sv = NULL;
    for (char *l = strtok_r(buf, "\r\n", &sv); l; l = strtok_r(NULL, "\r\n", &sv)) {
        if (strlen(l) != 48) continue;
        if (!strcmp(l, hex)) dup = true;
        if (nl >= 499) { memmove(lines, lines + 1, sizeof(lines[0]) * 498); lines[498] = l; }
        else lines[nl++] = l;
    }
    int rc = 0;
    if (dup) rc = 1;
    else {
        size_t o = 0;
        for (int i = 0; i < nl; i++) { size_t l = strlen(lines[i]); if (o + l + 2 > 64 * 1024) break; memcpy(out + o, lines[i], l); o += l; out[o++] = '\n'; }
        if (o + 50 <= 64 * 1024) { memcpy(out + o, hex, 48); o += 48; out[o++] = '\n'; }
        lseek(fd, 0, SEEK_SET);
        bool ok = ftruncate(fd, 0) == 0 && (o == 0 || write(fd, out, o) == (ssize_t)o);
        if (!ok) rc = -1;
    }
    free(buf);
    free(out);
    flock(fd, LOCK_UN);
    close(fd);
    return rc;
}

static bool a_pipe_put(AndroidSession *s, const unsigned char *d, size_t n) {
    while (n > 0) {
        if (SDL_GetAtomicInt(&s->stop)) return false;
        ssize_t w = write(s->pipe_w, d, n);
        if (w > 0) { d += w; n -= (size_t)w; continue; }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            struct pollfd p = {s->pipe_w, POLLOUT, 0};
            poll(&p, 1, 200);
            continue;
        }
        return false;
    }
    return true;
}

/* the control frame (box -> phone): 1 + reason. Builds it under txmu; the caller sends it without any lock held */
static unsigned char *a_build_close(AndroidSession *s, const char *reason, size_t *len_out) {
    unsigned char *frame = NULL;
    SDL_LockMutex(s->txmu);
    if (!s->close_sent) {
        s->close_sent = true;
        size_t rl = strlen(reason);
        if (rl > 64) rl = 64;
        unsigned char plain[65];
        plain[0] = 1;
        memcpy(plain + 1, reason, rl);
        size_t plen = 1 + rl;
        unsigned char nonce[24], key[32], prefix[16];
        memcpy(key, s->tx_key, 32);
        memcpy(prefix, s->tx_nonce, 16);
        a_nonce(nonce, prefix, s->tx_ctr++);
        size_t flen = 4 + plen + 16;
        frame = malloc(flen);
        if (frame) {
            a_put32(frame, (uint32_t)(plen + 16));
            if (!a_secretbox_seal(key, nonce, plain, plen, frame + 4)) { free(frame); frame = NULL; }
            else *len_out = flen;
        }
    }
    SDL_UnlockMutex(s->txmu);
    return frame;
}

static void a_session_end(AndroidSession *s, const char *reason) {
    if (!s) return;
    SDL_SetAtomicInt(&s->stop, 1);
    size_t flen = 0;
    unsigned char *frame = a_build_close(s, reason, &flen);
    int fd = s->fd;
    if (frame && fd >= 0) {
        a_write_full(fd, frame, flen, a_now_ms() + 150); /* best effort: the phone also sees the close */
        free(frame);
    }
    if (fd >= 0) shutdown(fd, SHUT_RDWR);
}

static void a_unref(AndroidSession *s) {
    if (!s) return;
    bool gone = false;
    SDL_LockMutex(amu);
    if (--s->refs <= 0) gone = true;
    SDL_UnlockMutex(amu);
    if (!gone) return;
    if (s->fd >= 0) close(s->fd);
    if (s->pipe_w >= 0) close(s->pipe_w);
    if (s->pipe_r >= 0) close(s->pipe_r);
    if (s->txmu) SDL_DestroyMutex(s->txmu);
    memset(s, 0, sizeof *s);
    free(s);
}

static void a_activate(AndroidSession *s) {
    AndroidSession *old;
    SDL_LockMutex(amu);
    old = a_cur;
    if (old) old->refs++;
    s->refs++; /* a_cur */
    a_cur = s;
    a_pending = s;
    SDL_UnlockMutex(amu);
    if (old) {
        a_session_end(old, "replaced"); /* the newest phone replaces the one before it */
        a_unref(old); /* the temporary reference */
        a_unref(old); /* the reference a_cur held */
    }
}

/* the receiver: customer frames -> secretbox open -> MPEG-TS -> non-blocking pipe to mpv */
static void a_receive(AndroidSession *s) {
    unsigned char hdr[4];
    while (!SDL_GetAtomicInt(&s->stop)) {
        if (a_read_full(s->fd, hdr, 4, a_now_ms() + A_IDLE_TIMEOUT_MS, &s->stop) != 0) break;
        uint32_t len = a_be32(hdr);
        if (len < 16 || len > A_MAX_FRAME) {
            SDL_Log("mirror: Android-frame med ugyldig længde %u", len);
            break;
        }
        unsigned char *box = malloc(len);
        if (!box) break;
        if (a_read_full(s->fd, box, len, a_now_ms() + A_FRAME_TIMEOUT_MS, &s->stop) != 0) {
            free(box); /* half a frame, or the phone went away */
            break;
        }
        size_t plen = len - 16;
        unsigned char *plain = malloc(plen ? plen : 1);
        unsigned char nonce[24];
        a_nonce(nonce, s->rx_nonce, s->rx_ctr);
        bool ok = plain && a_secretbox_open(s->rx_key, nonce, box, len, plain);
        memset(nonce, 0, sizeof nonce);
        free(box);
        if (!ok) { free(plain); SDL_Log("mirror: Android-frame kunne ikke åbnes"); break; }
        s->rx_ctr++;
        bool put = a_pipe_put(s, plain, plen);
        free(plain);
        if (!put) {
            SDL_Log("mirror: Android-spejling: mpv lukkede røret");
            a_session_end(s, "closed");
            break;
        }
    }
}

/* called by the connection thread when the receiver ends */
static void a_cleanup(AndroidSession *s) {
    SDL_SetAtomicInt(&s->stop, 1);
    SDL_SetAtomicInt(&s->alive, 0);
    if (s->pipe_w >= 0) { close(s->pipe_w); s->pipe_w = -1; }
    bool drop_cur = false;
    SDL_LockMutex(amu);
    if (a_cur == s) { a_cur = NULL; drop_cur = true; }
    if (a_pending == s) a_pending = NULL;
    if (s->pipe_r >= 0) { close(s->pipe_r); s->pipe_r = -1; }
    SDL_UnlockMutex(amu);
    if (drop_cur) a_unref(s); /* a_cur's reference */
    a_unref(s);               /* this thread's reference */
}

/* handshake; returns an authenticated session (fd owned) or NULL (fd still owned by the caller) */
static AndroidSession *a_handshake(int fd) {
    long long deadline = a_now_ms() + A_HELLO_TIMEOUT_MS;
    unsigned char magic[4];
    if (a_read_full(fd, magic, 4, deadline, NULL) != 0) return NULL;
    if (memcmp(magic, A_MAGIC, 4)) { a_send_err(fd, "bad-version"); return NULL; }
    if (!cfg_int("android_mirror", 1)) { a_send_err(fd, "disabled"); return NULL; }
    unsigned char lb[2];
    if (a_read_full(fd, lb, 2, deadline, NULL) != 0) return NULL;
    uint16_t hlen = a_be16(lb);
    if (hlen > A_MAX_HELLO) { a_send_err(fd, "too-big"); return NULL; }
    if (hlen < 32 + 8 + 40) { a_send_err(fd, "bad-hello"); return NULL; }
    unsigned char *wire = malloc(hlen);
    if (!wire) return NULL;
    if (a_read_full(fd, wire, hlen, deadline, NULL) != 0) { free(wire); return NULL; }
    unsigned char key[32];
    if (!a_read_key(key)) { a_send_err(fd, "no-key"); free(wire); return NULL; }
    size_t plen = hlen - 40;
    unsigned char *plain = malloc(plen ? plen : 1);
    bool opened = plain && a_secretbox_open(key, wire, wire + 24, hlen - 24, plain);
    if (!opened) {
        memset(key, 0, sizeof key);
        a_send_err(fd, "bad-key");
        free(plain); free(wire);
        return NULL;
    }
    /* parse before touching the replay list: garbage must not fill it */
    if (plen < 63 || plain[0] != 1) { memset(key, 0, sizeof key); a_send_err(fd, "bad-hello"); free(plain); free(wire); return NULL; }
    uint64_t ts = a_be64(plain + 1);
    unsigned char rx_nonce[16], rx_key[32];
    memcpy(rx_nonce, plain + 9, 16);
    memcpy(rx_key, plain + 25, 32);
    uint16_t w = a_be16(plain + 57), h = a_be16(plain + 59);
    unsigned char flags = plain[61], nl = plain[62];
    if (nl > 63 || plen != 63u + nl || w < 16 || w > 7680 || h < 16 || h > 4320) {
        memset(key, 0, sizeof key); a_send_err(fd, "bad-hello"); free(plain); free(wire); return NULL;
    }
    int seen = a_seen_add(wire);
    if (seen == 1) { memset(key, 0, sizeof key); a_send_err(fd, "replay"); free(plain); free(wire); return NULL; }
    if (seen < 0) { memset(key, 0, sizeof key); a_send_err(fd, "error"); free(plain); free(wire); return NULL; }
    time_t now = time(NULL);
    uint64_t nowu = (uint64_t)now;
    if ((ts > nowu ? ts - nowu : nowu - ts) > A_HELLO_WINDOW) {
        memset(key, 0, sizeof key); a_send_err(fd, "clock"); free(plain); free(wire); return NULL;
    }
    AndroidSession *s = calloc(1, sizeof *s);
    if (!s) { memset(key, 0, sizeof key); free(plain); free(wire); return NULL; }
    s->fd = fd;
    s->pipe_r = s->pipe_w = -1;
    s->txmu = SDL_CreateMutex();
    if (!s->txmu) { free(s); memset(key, 0, sizeof key); free(plain); free(wire); return NULL; }
    s->refs = 1; /* the connection thread */
    SDL_SetAtomicInt(&s->alive, 1);
    memcpy(s->rx_key, rx_key, 32);
    memcpy(s->rx_nonce, rx_nonce, 16);
    randombytes(s->tx_key, 32);
    randombytes(s->tx_nonce, 16);
    s->width = w; s->height = h;
    s->audio = (flags & 1) != 0;
    for (unsigned i = 0; i < nl; i++) {
        unsigned char c = plain[63 + i];
        s->name[i] = (c >= 0x20 && c != 0x7f) ? (char)c : ' ';
    }
    s->name[nl] = 0;
    memset(rx_key, 0, sizeof rx_key);
    memset(plain, 0, plen);
    free(plain);
    int p[2];
    if (pipe(p) < 0) { memset(key, 0, sizeof key); free(wire); s->fd = -1; a_unref(s); a_send_err(fd, "error"); return NULL; }
    /* the write end stays here (non-blocking); the read end goes to mpv through the player */
    fcntl(p[1], F_SETFD, FD_CLOEXEC);
    fcntl(p[1], F_SETFL, O_NONBLOCK);
    fcntl(p[1], F_SETPIPE_SZ, A_PIPE_SIZE);
    s->pipe_r = p[0];
    s->pipe_w = p[1];
    /* sealed ok with a random nonce: 1(tag type byte 0) + nonce(24) + box(16+49) */
    unsigned char okplain[49], nonce[24], box[49 + 16];
    okplain[0] = 1;
    memcpy(okplain + 1, s->tx_nonce, 16);
    memcpy(okplain + 17, s->tx_key, 32);
    randombytes(nonce, 24);
    bool sealed = a_secretbox_seal(key, nonce, okplain, sizeof okplain, box);
    memset(key, 0, sizeof key);
    if (!sealed) { free(wire); s->fd = -1; a_unref(s); a_send_err(fd, "error"); return NULL; }
    unsigned char resp[4 + 2 + 1 + 24 + sizeof box];
    memcpy(resp, A_MAGIC, 4);
    a_put16(resp + 4, (uint16_t)(1 + 24 + sizeof box));
    resp[6] = 0;
    memcpy(resp + 7, nonce, 24);
    memcpy(resp + 7 + 24, box, sizeof box);
    if (!a_write_full(fd, resp, sizeof resp, a_now_ms() + A_HELLO_TIMEOUT_MS)) {
        free(wire);
        s->fd = -1;
        a_unref(s);
        return NULL;
    }
    memset(wire, 0, hlen);
    free(wire);
    SDL_LockMutex(amu);
    s->id = ++a_next_id;
    SDL_UnlockMutex(amu);
    a_activate(s);
    SDL_Log("mirror: Android-spejling fra \"%s\" (%ux%u%s)", s->name, w, h, s->audio ? ", lyd" : "");
    return s;
}

static int android_conn_thread(void *arg) {
    int fd = (int)(intptr_t)arg;
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    AndroidSession *s = a_handshake(fd);
    if (!s) close(fd);
    else {
        a_receive(s);
        a_cleanup(s);
    }
    SDL_LockMutex(amu);
    a_conns--;
    SDL_UnlockMutex(amu);
    return 0;
}

static int android_thread(void *arg) {
    (void)arg;
    int s = socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0), off = 0, one = 1; /* not inherited by mpv/UxPlay */
    setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof off);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in6 a = {.sin6_family = AF_INET6, .sin6_port = htons(ANDROID_PORT), .sin6_addr = in6addr_any};
    if (s < 0 || bind(s, (struct sockaddr *)&a, sizeof a) < 0 || listen(s, 4) < 0) {
        SDL_Log("mirror: kan ikke lytte på port %d", ANDROID_PORT);
        if (s >= 0) close(s);
        return 0;
    }
    for (;;) {
        int fd = accept4(s, NULL, NULL, SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno != EINTR && errno != ECONNABORTED) SDL_Delay(100);
            continue;
        }
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        if (!cfg_int("android_mirror", 1)) { /* read on every connection: no restart needed */
            a_send_err(fd, "disabled");
            close(fd);
            continue;
        }
        SDL_LockMutex(amu);
        bool room = a_conns < A_MAX_CONNS;
        if (room) a_conns++;
        SDL_UnlockMutex(amu);
        if (!room) { a_send_err(fd, "busy"); close(fd); continue; }
        SDL_Thread *t = SDL_CreateThread(android_conn_thread, "mirror-android-conn", (void *)(intptr_t)fd);
        if (!t) {
            SDL_LockMutex(amu); a_conns--; SDL_UnlockMutex(amu);
            close(fd);
            SDL_Delay(50);
        } else SDL_DetachThread(t);
    }
    return 0;
}

/* ---------- playback (main thread) ---------- */
static bool stop_airplay;
static bool ap_blocked; /* Back during mirroring: wait for the phone to disconnect */
static bool mirror_playing; /* this mirror is what plays now (not a new stream to switch to) */
static double since_disconnect;

static void airplay_tick(void *ud) {
    (void)ud;
    /* end when the phone has disconnected (no TCP connection for 2 s). /proc/net/tcp* is read twice a second,
       not in every frame */
    static double next_check;
    if (app_time() < next_check && !stop_airplay) return;
    next_check = app_time() + 0.5;
    if (airplay_connected()) since_disconnect = 0;
    else if (since_disconnect == 0) since_disconnect = app_time();
    else if (app_time() - since_disconnect > 2) stop_airplay = true;
    if (stop_airplay) player_cmd((const char *[]){"quit", NULL});
}

static const char *const LIVE_ARGS[] = {
    "--profile=low-latency", "--untimed", "--cache=no", "--demuxer-lavf-o-add=fflags=+nobuffer",
    "--demuxer-lavf-analyzeduration=0.2", "--demuxer-lavf-probesize=65536", "--keep-open=no", NULL, NULL, NULL};

static void play_airplay(void) {
    int p[2];
    if (pipe(p) < 0) return;
    fcntl(p[1], F_SETFD, FD_CLOEXEC); /* only the read end goes to mpv */
    fcntl(p[1], F_SETPIPE_SZ, 1 << 20);
    fcntl(p[1], F_SETFL, O_NONBLOCK); /* the write end only: mpv reads as usual */
    SDL_SetAtomicInt(&pipe_stop, 0);
    SDL_LockMutex(mu);
    size_t n = M.nkeep;
    M.airplay_start = false;
    SDL_UnlockMutex(mu);
    /* saved video (from the latest SPS) first, so the picture comes right away */
    SDL_Thread *feed = SDL_CreateThread(feed_thread, "mirror-feed", (void *)(intptr_t)p[1]);
    if (!feed) { /* without it: only what comes from now on */
        SDL_LockMutex(mu);
        M.nkeep = 0;
        M.sink = p[1];
        SDL_UnlockMutex(mu);
    }
    char url[32];
    snprintf(url, sizeof url, "fd://%d", p[0]);
    const char *extra[12];
    int k = 0;
    for (; LIVE_ARGS[k]; k++) extra[k] = LIVE_ARGS[k];
    extra[k++] = "--demuxer-lavf-format=h264";
    extra[k++] = "--no-audio"; /* UxPlay plays the audio itself */
    extra[k] = NULL;
    PlayRequest rq = {0};
    rq.url = url;
    rq.title = T("Screen mirroring");
    rq.subtitle = "AirPlay";
    rq.is_live = false;
    rq.extra = extra;
    rq.tick = airplay_tick;
    stop_airplay = false;
    since_disconnect = 0;
    SDL_Log("mirror: AirPlay-spejling starter (%zu byte gemt)", n);
    mirror_playing = true;
    player_run(&rq);
    mirror_playing = false;
    /* nobody may write to the pipe any more when it is closed (its number is used again for something else) */
    SDL_SetAtomicInt(&pipe_stop, 1);
    if (feed) SDL_WaitThread(feed, NULL);
    for (bool busy = true; busy;) {
        SDL_LockMutex(mu);
        M.sink = -1;
        M.airplay_start = false;
        M.nkeep = 0;
        busy = M.writing;
        SDL_UnlockMutex(mu);
        if (busy) SDL_Delay(2);
    }
    close(p[0]);
    close(p[1]);
    /* closed with Back while the phone still mirrors: no new start until the phone has disconnected (otherwise
       the next video packet would start it again right away) */
    if (airplay_connected()) ap_blocked = true;
}

/* UxPlay logs "PAIR-PIN-START" when a phone asks for the code: show it on the TV (in the player while something plays) */
static void pin_watch(bool playing) {
    static double next;
    static long off;
    if (app_time() < next) return;
    next = app_time() + 1;
    FILE *f = fopen("/tmp/uxplay.log", "r");
    if (!f) { off = 0; return; }
    fseek(f, 0, SEEK_END);
    long end = ftell(f);
    if (end < off) off = 0; /* a new UxPlay (new log) */
    if (end > off) {
        fseek(f, off, SEEK_SET);
        char line[512];
        bool asked = false;
        while (fgets(line, sizeof line, f)) if (strstr(line, "PAIR-PIN-START")) asked = true;
        off = end;
        if (asked) {
            char t[160];
            snprintf(t, sizeof t, T("Enter %s on your iPhone, iPad or Mac. It is only asked the first time."), airplay_pin());
            if (playing) player_osd(t, 8000);
            else confirm_open(T("AirPlay code"), t, "OK", "", NULL, NULL);
        }
    }
    fclose(f);
}

/* during playback: /proc is read at most twice a second, also when another player runs */
static bool airplay_connected_cached(void) {
    static double next;
    static bool on;
    double now = app_time();
    if (now >= next) { next = now + 0.5; on = airplay_connected(); }
    return on;
}

/* another player is playing: a fresh AirPlay stream takes over, and the code question reaches the TV too */
static bool mirror_waiting(void) {
    pin_watch(true);
    if (!mu || mirror_playing) return false;
    bool conn = airplay_connected_cached();
    if (ap_blocked) {
        if (!conn) { /* the phone left while something else played */
            ap_blocked = false;
            SDL_LockMutex(mu);
            M.airplay_start = false;
            M.nkeep = 0;
            SDL_UnlockMutex(mu);
        }
        return false;
    }
    if (!conn) return false;
    SDL_LockMutex(mu);
    bool ap = M.airplay_start && app_time() - M.last_data < 2;
    SDL_UnlockMutex(mu);
    return ap;
}

/* mpv options for Android mirroring. --untimed is for video without sound (as AirPlay, where UxPlay plays the
   sound itself): with audio it breaks A/V sync; then --profile=low-latency's audio clock (video-sync=audio) paces
   the video and late frames are dropped instead of delaying, so the delay does not grow (cache=no). */
static int android_extra_args(bool audio, const char **extra, int max) {
    int k = 0;
    for (int i = 0; LIVE_ARGS[i] && k < max - 4; i++) {
        if (audio && !strcmp(LIVE_ARGS[i], "--untimed")) continue;
        extra[k++] = LIVE_ARGS[i];
    }
    extra[k++] = "--demuxer-lavf-format=mpegts";
    if (audio) {
        extra[k++] = "--video-sync=audio";
        extra[k++] = "--framedrop=vo";
    } else extra[k++] = "--no-audio";
    extra[k] = NULL;
    return k;
}

static void android_tick(void *ud) {
    AndroidSession *s = ud;
    if (SDL_GetAtomicInt(&s->stop) || !SDL_GetAtomicInt(&s->alive)) {
        if (!SDL_GetAtomicInt(&s->quit_sent)) {
            SDL_SetAtomicInt(&s->quit_sent, 1);
            player_cmd((const char *[]){"quit", NULL});
        }
        return;
    }
    static double next_cfg;
    double now = app_time();
    if (now < next_cfg) return;
    next_cfg = now + 0.5;
    if (!cfg_int("android_mirror", 1)) {
        a_session_end(s, "disabled");
        if (!SDL_GetAtomicInt(&s->quit_sent)) {
            SDL_SetAtomicInt(&s->quit_sent, 1);
            player_cmd((const char *[]){"quit", NULL});
        }
    }
}

static void play_android_session(AndroidSession *s, int rfd) {
    char url[32];
    snprintf(url, sizeof url, "fd://%d", rfd);
    const char *extra[16];
    android_extra_args(s->audio, extra, 16);
    PlayRequest rq = {0};
    rq.url = url;
    rq.title = T("Screen mirroring");
    rq.subtitle = s->name[0] ? s->name : "Android";
    rq.extra = extra;
    rq.tick = android_tick;
    rq.ud = s;
    SDL_Log("mirror: Android-spejling starter%s", s->name[0] ? s->name : "");
    player_run(&rq);
    close(rfd);
    /* Back on the TV, or another player took over: tell the phone why */
    if (SDL_GetAtomicInt(&s->alive)) a_session_end(s, "closed");
    a_unref(s); /* the player's reference (taken in android_take_pending) */
}

/* a newer authenticated phone is waiting: leave what plays so mirror_tick can start it */
static bool android_waiting(void) {
    if (!amu) return false;
    SDL_LockMutex(amu);
    AndroidSession *s = a_pending;
    bool on = s && SDL_GetAtomicInt(&s->alive) && !SDL_GetAtomicInt(&s->stop);
    SDL_UnlockMutex(amu);
    return on;
}

/* takes the pending session and its pipe read end; NULL = nothing new */
static AndroidSession *android_take_pending(int *rfd) {
    AndroidSession *s;
    *rfd = -1;
    SDL_LockMutex(amu);
    s = a_pending;
    a_pending = NULL;
    if (s && SDL_GetAtomicInt(&s->alive) && !SDL_GetAtomicInt(&s->stop) && s->pipe_r >= 0) {
        s->refs++; /* the player's reference */
        *rfd = s->pipe_r;
        s->pipe_r = -1;
    } else s = NULL;
    SDL_UnlockMutex(amu);
    return s;
}

static bool android_started;
static void android_start(void) {
    if (android_started) return;
    android_started = true;
    amu = SDL_CreateMutex();
    if (!amu) return;
    if (cast_set_waiting) cast_set_waiting("mirror-android", android_waiting);
    SDL_Thread *t = SDL_CreateThread(android_thread, "mirror-android", NULL);
    if (t) SDL_DetachThread(t);
    else SDL_Log("mirror: kunne ikke starte Android-modtageren");
}

void mirror_apply(void) {
    bool want = cfg_int("airplay_mirror", 1);
    if (!want || strcmp(ux_name, cfg_get("device_name", "NotaTV"))) ux_stop(); /* turned off or a new name */
    ux_next_try = 0;
}

void mirror_tick(void) {
    if (!started) {
        started = true;
        mu = SDL_CreateMutex();
        signal(SIGPIPE, SIG_IGN);
        SDL_Thread *t;
        if ((t = SDL_CreateThread(video_thread, "mirror-video", NULL))) SDL_DetachThread(t);
        android_start(); /* the listener is always up and reads the setting on each connection */
        if (cast_set_waiting) cast_set_waiting("mirror", mirror_waiting);
    }
    /* UxPlay runs all the time (announces itself on the network); restart it if it dies */
    if (ux_pid > 0 && waitpid(ux_pid, NULL, WNOHANG) == ux_pid) { SDL_Log("mirror: UxPlay stoppede"); ux_pid = -1; }
    if (ux_pid < 0 && cfg_int("airplay_mirror", 1) && app_time() > ux_next_try) {
        ux_next_try = app_time() + 15;
        ux_start();
    }
    if (ux_pid > 0) pin_watch(false);
    SDL_LockMutex(mu);
    if (ap_blocked) { /* drop the video until the phone disconnects */
        M.airplay_start = false;
        M.nkeep = 0;
    }
    bool ap = M.airplay_start && app_time() - M.last_data < 2;
    SDL_UnlockMutex(mu);
    static double blk_check;
    if (ap_blocked && app_time() > blk_check) { blk_check = app_time() + 1; if (!airplay_connected()) ap_blocked = false; }
    int arfd = -1;
    AndroidSession *as = android_take_pending(&arfd);
    if (as) play_android_session(as, arfd);
    else if (ap && airplay_connected()) play_airplay();
}

/* NotaTV shell - the film you left with Home: where it was, its last frame, and how its app plays it again.
   Only in memory and /tmp: it is gone when something else is opened or played, when the account is signed out, and
   when the box restarts (the app's own "continue watching" is what lasts). */
#include "shell.h"
#include "vendor/stb_image.h"
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static Again now;

const Again *again_get(void) { return now.fn ? &now : NULL; }

void again_forget(const char *app) {
    if (!now.fn || (app && strcmp(app, now.app))) return;
    if (now.still) unlink(now.still);
    free(now.title);
    free(now.subtitle);
    free(now.still);
    memset(&now, 0, sizeof now);
}

void again_set(const char *app, PlayAgain fn, double pos, double dur, const char *title, const char *subtitle, const char *still) {
    again_forget(NULL);
    snprintf(now.app, sizeof now.app, "%s", app);
    now.fn = fn;
    now.pos = pos;
    now.dur = dur;
    now.title = str_dup(title);
    now.subtitle = str_dup(subtitle);
    now.still = str_dup(still);
}

void again_play(void) {
    if (!now.fn) return;
    PlayAgain fn = now.fn;
    double pos = now.pos;
    stats_app_enter(now.app);
    again_forget(NULL); /* playing makes a new one if Home is pressed again */
    fn(pos);
}

/* a new name every time: pictures are cached by name */
void again_still_path(char *out, size_t n) {
    static int k;
    snprintf(out, n, "/tmp/notatv-still-%d.jpg", ++k);
}

/* A frame decoded to a file by mpv's image output has the film's own colours. HDR (PQ, BT.2020) is brought to SDR here,
   the same way as on a TV without HDR: 100 nits is white, brighter is rolled off. */
bool again_still_convert(const char *src, const char *dst, bool hdr) {
    int w, h, n;
    if (!stbi_info(src, &w, &h, &n) || w < 16 || h < 16 || (long)w * h > 4096L * 2304) return false;
    unsigned char *px = stbi_load(src, &w, &h, &n, 3);
    if (!px) return false;
    if (hdr) {
        float lin[256];
        uint8_t enc[1025];
        for (int i = 0; i < 256; i++) {
            float p = powf(i / 255.0f, 1 / 78.84375f), a = p - 0.8359375f;
            lin[i] = powf((a > 0 ? a : 0) / (18.8515625f - 18.6875f * p), 1 / 0.1593017578125f) * 100; /* 1 = 100 nits */
        }
        for (int i = 0; i <= 1024; i++) {
            float v = i / 1024.0f;
            enc[i] = (uint8_t)(255 * (v <= .0031308f ? 12.92f * v : 1.055f * powf(v, 1 / 2.4f) - .055f) + .5f);
        }
        for (long i = 0; i < (long)w * h; i++) {
            unsigned char *c = px + i * 3;
            float r = lin[c[0]], g = lin[c[1]], b = lin[c[2]];
            float o[3] = {1.6605f * r - .5876f * g - .0728f * b, -.1246f * r + 1.1329f * g - .0083f * b, -.0182f * r - .1006f * g + 1.1187f * b};
            for (int k = 0; k < 3; k++) {
                float v = o[k] < 0 ? 0 : o[k];
                v = v * (1 + v / 16) / (1 + v); /* rolls off towards white */
                c[k] = enc[(int)(fminf(1, v * 1.25f) * 1024)];
            }
        }
    }
    SDL_Surface *s = SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_RGB24, px, w * 3);
    unlink(dst);
    int fd = open(dst, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600); /* ours, not a link someone else put there */
    bool ok = fd >= 0 && s && SDL_SaveBMP(s, dst);
    if (fd >= 0) close(fd);
    SDL_DestroySurface(s);
    stbi_image_free(px);
    if (!ok) unlink(dst);
    return ok;
}

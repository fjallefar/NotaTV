/* NotaTV shell - video in the UI (libmpv): a camera's popup window, a preview.
 *
 * The UI keeps the display; mpv (as a library) decodes and draws each new picture into a texture, which the UI draws
 * like any other (fitted into a box, round corners). No handing the display over, so no black between the menus and
 * the video. Full screen films and Live TV still go to mpv the program (player.c) - it is faster there.
 *
 * GL: mpv draws in a GL context of its own that shares textures with SDL's renderer, so SDL's cached GL state is never
 * touched. Everything runs on the main thread: the context is switched to mpv's for a new picture and back.
 * In HDR mode (the UI drawn in PQ/BT.2020) mpv draws in PQ too, so the video matches the menus around it. */
#include "shell.h"
#include <GLES2/gl2.h>
#include <mpv/client.h>
#include <mpv/render_gl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct VView {
    mpv_handle *mpv;
    mpv_render_context *rc;
    SDL_Texture *tex;
    GLuint fbo;
    int tw, th;           /* the texture (output pixels) */
    int vw, vh;           /* the video as shown (aspect included); 0 = not known yet */
    SDL_AtomicInt dirty;  /* mpv has a new picture (set from mpv's threads) */
    SDL_AtomicInt stage;  /* mpv's start in the background: 0 running, 1 done, 2 given up (vview_close meanwhile) */
    char *url, **opts;    /* (for the start; freed after) */
    bool hdr;             /* the menus were in HDR at the start */
    bool loaded;          /* the address is opened (after the render context) */
    bool playing;         /* the first picture came (MPV_EVENT_PLAYBACK_RESTART) */
    bool drawn;           /* a picture of the video is in the texture */
    bool fresh;           /* a new texture: draw the current picture into it now */
    int state;            /* 0 starting, 1 pictures, -1 ended or failed */
    double t0;            /* opened (for the log) */
    struct VView *next;
};
static VView *views;
/* one GL context for all videos (made once: making one costs time), sharing textures with SDL's renderer */
static SDL_GLContext g_ctx;

/* GL through SDL's loader: the same code for GLES (the Pi) and desktop GL (the PC) */
static struct {
    bool ok;
    void (*GenFramebuffers)(GLsizei, GLuint *);
    void (*DeleteFramebuffers)(GLsizei, const GLuint *);
    void (*BindFramebuffer)(GLenum, GLuint);
    void (*FramebufferTexture2D)(GLenum, GLenum, GLenum, GLuint, GLint);
    GLenum (*CheckFramebufferStatus)(GLenum);
    void (*Finish)(void);
} gl;
static bool gl_load(void) {
    if (gl.ok) return true;
    gl.GenFramebuffers = (void *)SDL_GL_GetProcAddress("glGenFramebuffers");
    gl.DeleteFramebuffers = (void *)SDL_GL_GetProcAddress("glDeleteFramebuffers");
    gl.BindFramebuffer = (void *)SDL_GL_GetProcAddress("glBindFramebuffer");
    gl.FramebufferTexture2D = (void *)SDL_GL_GetProcAddress("glFramebufferTexture2D");
    gl.CheckFramebufferStatus = (void *)SDL_GL_GetProcAddress("glCheckFramebufferStatus");
    gl.Finish = (void *)SDL_GL_GetProcAddress("glFinish");
    gl.ok = gl.GenFramebuffers && gl.DeleteFramebuffers && gl.BindFramebuffer && gl.FramebufferTexture2D &&
            gl.CheckFramebufferStatus && gl.Finish;
    return gl.ok;
}
static void *get_proc(void *ctx, const char *name) { return (void *)SDL_GL_GetProcAddress(name); }
static void on_update(void *ud) { SDL_SetAtomicInt(&((VView *)ud)->dirty, 1); }

/* switch to mpv's context and back (SDL's queued drawing goes out first: it belongs to SDL's context) */
static SDL_GLContext ctx_enter(void) {
    SDL_Renderer *ren = gfx_renderer();
    SDL_FlushRenderer(ren);
    SDL_GLContext prev = SDL_GL_GetCurrentContext();
    SDL_GL_MakeCurrent(SDL_GetRenderWindow(ren), g_ctx);
    return prev;
}
static void ctx_leave(SDL_GLContext prev) { SDL_GL_MakeCurrent(SDL_GetRenderWindow(gfx_renderer()), prev); }

/* the shared context, once */
static bool ctx_up(void) {
    if (g_ctx) return true;
    SDL_Renderer *ren = gfx_renderer();
    SDL_Window *win = ren ? SDL_GetRenderWindow(ren) : NULL;
    if (!win) return false;
    SDL_FlushRenderer(ren);
    SDL_GLContext prev = SDL_GL_GetCurrentContext();
    if (!prev) { SDL_Log("vview: SDL's renderer has no GL context"); return false; }
    double t0 = app_time();
    /* the same kind of context as the renderer's (sharing needs it): GLES 2 on the Pi, desktop GL on the PC */
    const char *rn = SDL_GetRendererName(ren);
    bool es = rn && !strcmp(rn, "opengles2");
    SDL_GL_ResetAttributes();
    if (es) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    }
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 1);
    g_ctx = SDL_GL_CreateContext(win); /* (current now) */
    SDL_GL_SetAttribute(SDL_GL_SHARE_WITH_CURRENT_CONTEXT, 0);
    bool ok = g_ctx && gl_load();
    SDL_GL_MakeCurrent(win, prev);
    if (!g_ctx) { SDL_Log("vview: no GL context for mpv: %s", SDL_GetError()); return false; }
    if (!ok) { SDL_Log("vview: GL functions missing"); SDL_GL_DestroyContext(g_ctx); g_ctx = NULL; return false; }
    SDL_Log("vview: GL context in %.0f ms", (app_time() - t0) * 1000);
    return true;
}

/* mpv's render context for this video (main thread: GL) */
static bool gl_up(VView *v) {
    if (v->rc) return true;
    if (!ctx_up()) return false;
    double t0 = app_time();
    mpv_opengl_init_params gp = {.get_proc_address = get_proc};
    mpv_render_param params[] = {
        {MPV_RENDER_PARAM_API_TYPE, (void *)MPV_RENDER_API_TYPE_OPENGL},
        {MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &gp},
        {MPV_RENDER_PARAM_INVALID, NULL},
    };
    SDL_GLContext prev = ctx_enter();
    int r = mpv_render_context_create(&v->rc, v->mpv, params);
    ctx_leave(prev);
    if (r < 0) { SDL_Log("vview: mpv's render context failed: %s", mpv_error_string(r)); v->rc = NULL; return false; }
    mpv_render_context_set_update_callback(v->rc, on_update, v);
    SDL_Log("vview: render context in %.0f ms", (app_time() - t0) * 1000);
    return true;
}

static void tex_free(VView *v) {
    if (v->fbo && g_ctx) {
        SDL_GLContext prev = ctx_enter();
        gl.DeleteFramebuffers(1, &v->fbo);
        ctx_leave(prev);
    }
    v->fbo = 0;
    if (v->tex) SDL_DestroyTexture(v->tex);
    v->tex = NULL;
    v->tw = v->th = 0;
    v->drawn = false;
}

/* the texture mpv draws into: the video's shape, as big as it is shown (never bigger than the video) */
static bool tex_fit(VView *v, float w, float h) {
    if (v->vw <= 0 || v->vh <= 0) return false;
    float s = gfx_scale() > 0 ? gfx_scale() : 1;
    float k = fminf(w * s / v->vw, h * s / v->vh);
    if (k > 1) k = 1;
    int tw = (int)lroundf(v->vw * k), th = (int)lroundf(v->vh * k);
    if (tw < 16 || th < 16) return false;
    /* the texture stays while the box is not much bigger (a growing box: a few new ones, not one per frame), nor
       much smaller (drawn smaller it is just scaled down) */
    bool same_shape = v->tex && abs(v->tw * v->vh - v->th * v->vw) <= v->vw + v->vh + v->tw + v->th; /* the stream can change from 16:9 to 4:3 */
    if (same_shape && tw <= v->tw * 5 / 4 && th <= v->th * 5 / 4 && tw * 2 >= v->tw && th * 2 >= v->th) return true;
    tex_free(v);
    SDL_Renderer *ren = gfx_renderer();
    v->tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, tw, th);
    if (!v->tex) { SDL_Log("vview: texture %dx%d: %s", tw, th, SDL_GetError()); return false; }
    SDL_SetTextureBlendMode(v->tex, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(v->tex, SDL_SCALEMODE_LINEAR);
    SDL_PropertiesID p = SDL_GetTextureProperties(v->tex);
    GLuint id = (GLuint)SDL_GetNumberProperty(p, SDL_PROP_TEXTURE_OPENGLES2_TEXTURE_NUMBER, 0);
    GLenum target = (GLenum)SDL_GetNumberProperty(p, SDL_PROP_TEXTURE_OPENGLES2_TEXTURE_TARGET_NUMBER, GL_TEXTURE_2D);
    if (!id) {
        id = (GLuint)SDL_GetNumberProperty(p, SDL_PROP_TEXTURE_OPENGL_TEXTURE_NUMBER, 0);
        target = (GLenum)SDL_GetNumberProperty(p, SDL_PROP_TEXTURE_OPENGL_TEXTURE_TARGET_NUMBER, GL_TEXTURE_2D);
    }
    if (!id) { SDL_Log("vview: the texture has no GL texture"); tex_free(v); return false; }
    SDL_GLContext prev = ctx_enter();
    gl.GenFramebuffers(1, &v->fbo);
    gl.BindFramebuffer(GL_FRAMEBUFFER, v->fbo);
    gl.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, target, id, 0);
    GLenum st = gl.CheckFramebufferStatus(GL_FRAMEBUFFER);
    gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    ctx_leave(prev);
    if (st != GL_FRAMEBUFFER_COMPLETE) { SDL_Log("vview: framebuffer not complete (0x%x)", st); tex_free(v); return false; }
    v->tw = tw;
    v->th = th;
    v->fresh = true; /* draw the current picture into the new texture */
    return true;
}

static void gl_down(VView *v) {
    tex_free(v);
    if (v->rc && g_ctx) {
        SDL_GLContext prev = ctx_enter();
        mpv_render_context_free(v->rc);
        ctx_leave(prev);
    }
    v->rc = NULL;
}

static void poll_events(VView *v) {
    if (!v->mpv || !v->loaded) return;
    for (;;) {
        mpv_event *e = mpv_wait_event(v->mpv, 0);
        if (e->event_id == MPV_EVENT_NONE) break;
        if (e->event_id == MPV_EVENT_PLAYBACK_RESTART) {
            if (!v->playing) SDL_Log("vview: first picture after %.0f ms", (app_time() - v->t0) * 1000);
            v->playing = true;
            if (v->state == 0) v->state = 1;
        } else if (e->event_id == MPV_EVENT_VIDEO_RECONFIG) {
            int64_t w = 0, h = 0;
            mpv_get_property(v->mpv, "dwidth", MPV_FORMAT_INT64, &w);
            mpv_get_property(v->mpv, "dheight", MPV_FORMAT_INT64, &h);
            if (w > 0 && h > 0) { v->vw = (int)w; v->vh = (int)h; }
        } else if (e->event_id == MPV_EVENT_END_FILE) {
            mpv_event_end_file *ef = e->data;
            if (ef && ef->reason == MPV_END_FILE_REASON_ERROR) SDL_Log("vview: the video stopped: %s", mpv_error_string(ef->error));
            else SDL_Log("vview: the video ended");
            v->state = -1;
        } else if (e->event_id == MPV_EVENT_SHUTDOWN) {
            v->state = -1;
        }
    }
}

static void free_start(VView *v) {
    if (v->url) { explicit_bzero(v->url, strlen(v->url)); free(v->url); }
    for (int i = 0; v->opts && v->opts[i]; i++) free(v->opts[i]);
    free(v->opts);
    v->url = NULL;
    v->opts = NULL;
}

/* mpv's start (setting it up costs tens of ms - not on the main thread, where it showed as a hitch when a menu
   opened). Given up meanwhile (stage 2): this thread cleans up. */
static int start_thread(void *arg) {
    VView *v = arg;
    double t0 = app_time();
    mpv_handle *m = mpv_create();
    if (m) {
        mpv_set_option_string(m, "config", "no");
        mpv_set_option_string(m, "terminal", "no");
        mpv_set_option_string(m, "vo", "libmpv");
        mpv_set_option_string(m, "audio", "no");          /* a picture in the menus: no sound */
        mpv_set_option_string(m, "input-default-bindings", "no");
        mpv_set_option_string(m, "osd-level", "0");
        mpv_set_option_string(m, "hwdec", "auto-safe");
        mpv_set_option_string(m, "keep-open", "no");
        mpv_set_option_string(m, "ytdl", "no");
        /* compiled shaders are kept: only the very first video compiles them (a stall of the menus on the Pi) */
        char *cdir = str_printf("%s/cache", data_dir()), *cache = str_printf("%s/mpv-shaders", cdir);
        mkdir(cdir, 0700);
        mkdir(cache, 0700);
        free(cdir);
        mpv_set_option_string(m, "gpu-shader-cache", "yes");
        mpv_set_option_string(m, "gpu-shader-cache-dir", cache);
        free(cache);
        if (v->hdr) { /* the menus are drawn in PQ/BT.2020 (203 nits white): the video the same way */
            mpv_set_option_string(m, "target-trc", "pq");
            mpv_set_option_string(m, "target-prim", "bt.2020");
        }
        for (int i = 0; v->opts && v->opts[i]; i++) {
            char *o = v->opts[i], *eq = strchr(o, '=');
            const char *name = o[0] == '-' && o[1] == '-' ? o + 2 : o;
            if (eq) *eq = 0;
            if (mpv_set_option_string(m, name, eq ? eq + 1 : "yes") < 0) SDL_Log("vview: unknown mpv option %s", name);
            if (eq) *eq = '=';
        }
        if (mpv_initialize(m) < 0) { SDL_Log("vview: mpv did not start"); mpv_terminate_destroy(m); m = NULL; }
    }
    v->mpv = m;
    if (m) SDL_Log("vview: mpv started in %.0f ms (in the background)", (app_time() - t0) * 1000);
    int expected = 0;
    if (!SDL_CompareAndSwapAtomicInt(&v->stage, expected, 1)) { /* given up meanwhile */
        if (m) mpv_terminate_destroy(m);
        free_start(v);
        free(v);
    }
    return 0;
}

/* main thread: once mpv is up, the render context, then the address */
static void start_finish(VView *v) {
    if (v->loaded || v->state < 0 || SDL_GetAtomicInt(&v->stage) != 1) return;
    if (!v->mpv) { v->state = -1; free_start(v); return; }
    /* the render context before the video starts (mpv's video output needs it) */
    if (!gl_up(v)) { v->state = -1; free_start(v); return; }
    const char *cmd[] = {"loadfile", v->url, NULL};
    if (mpv_command(v->mpv, cmd) < 0) { SDL_Log("vview: mpv would not open the address"); v->state = -1; }
    v->loaded = true;
    free_start(v);
}

VView *vview_open(const char *url, const char *const *opts) {
    if (!url || !*url) return NULL;
    VView *v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->url = str_dup(url);
    int n = 0;
    while (opts && opts[n]) n++;
    v->opts = calloc((size_t)n + 1, sizeof *v->opts);
    for (int i = 0; v->opts && i < n; i++) v->opts[i] = str_dup(opts[i]);
    v->hdr = gfx_get_hdr();
    v->t0 = app_time();
    SDL_Thread *t = SDL_CreateThread(start_thread, "vview-start", v);
    if (!t) { free_start(v); free(v); return NULL; }
    SDL_DetachThread(t);
    v->next = views;
    views = v;
    return v;
}

int vview_state(VView *v) {
    if (!v) return -1;
    start_finish(v);
    poll_events(v);
    return v->state;
}

bool vview_draw(VView *v, float x, float y, float w, float h, float r, float alpha) {
    if (!v) return false;
    start_finish(v);
    poll_events(v);
    if (v->state < 0 || !v->loaded) return false;
    app_request_redraw(); /* a video: full frame rate */
    if (!tex_fit(v, w, h)) return false;
    if (SDL_GetAtomicInt(&v->dirty) || v->fresh) {
        double t0 = app_time();
        SDL_GLContext prev = ctx_enter(); /* mpv wants its own context for every mpv_render_* call */
        SDL_SetAtomicInt(&v->dirty, 0);
        bool upd = (mpv_render_context_update(v->rc) & MPV_RENDER_UPDATE_FRAME) != 0;
        if (!upd && !v->fresh) { ctx_leave(prev); goto draw; }
        v->fresh = false;
        mpv_opengl_fbo fbo = {.fbo = (int)v->fbo, .w = v->tw, .h = v->th};
        int flip = 0, block = 0;
        mpv_render_param params[] = {
            {MPV_RENDER_PARAM_OPENGL_FBO, &fbo},
            {MPV_RENDER_PARAM_FLIP_Y, &flip},
            {MPV_RENDER_PARAM_BLOCK_FOR_TARGET_TIME, &block},
            {MPV_RENDER_PARAM_INVALID, NULL},
        };
        mpv_render_context_render(v->rc, params);
        /* SDL's context samples the texture right after: the picture must be finished in it */
        gl.Finish();
        ctx_leave(prev);
        gfx_changed(); /* same texture, new picture */
        if (v->playing && !v->drawn) SDL_Log("vview: first picture drawn in %.0f ms", (app_time() - t0) * 1000);
        if (v->playing) v->drawn = true;
    }
draw:
    if (!v->drawn) return false;
    /* fitted into the box, centred */
    float k = fminf(w / v->tw, h / v->th), dw = v->tw * k, dh = v->th * k;
    gfx_tex_rrect(v->tex, x + (w - dw) / 2, y + (h - dh) / 2, dw, dh, r, alpha);
    return true;
}

/* mpv's last steps (closing the network stream) can take a moment: not on the main thread */
static int destroy_thread(void *m) { mpv_terminate_destroy(m); return 0; }

void vview_close(VView *v) {
    if (!v) return;
    for (VView **p = &views; *p; p = &(*p)->next)
        if (*p == v) { *p = v->next; break; }
    int expected = 0;
    if (SDL_CompareAndSwapAtomicInt(&v->stage, expected, 2)) return; /* still starting: its thread cleans up */
    gl_down(v);
    if (v->mpv) {
        SDL_Thread *t = SDL_CreateThread(destroy_thread, "vview-end", v->mpv);
        if (t) SDL_DetachThread(t);
        else mpv_terminate_destroy(v->mpv);
    }
    free_start(v);
    free(v);
}

/* the display goes away (playback in mpv the program, a new display mode): the GL side goes with it, and the
   videos end - their app sees state -1 and closes them */
void vview_gfx_lost(void) {
    for (VView *v = views; v; v = v->next) {
        gl_down(v);
        v->state = -1;
    }
    if (g_ctx) SDL_GL_DestroyContext(g_ctx);
    g_ctx = NULL;
}

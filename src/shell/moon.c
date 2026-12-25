/* NotaTV shell - game streaming: starts tvmoon (its own process, like mpv) and gives up the display meanwhile.
 * A crash in tvmoon does not take the user interface with it; tvshell takes the display back when it ends. */
#define _GNU_SOURCE /* pipe2 */
#include "shell.h"
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

/* SIGTERM first; tvmoon up to 1.0.10 ignores it while waiting for a PIN, so SIGKILL after 2 s */
static void moon_kill(pid_t pid) {
    kill(pid, SIGTERM);
    for (int i = 0; i < 40; i++) {
        if (waitpid(pid, NULL, WNOHANG) == pid) return;
        SDL_Delay(50);
    }
    kill(pid, SIGKILL);
    waitpid(pid, NULL, 0);
}

/* run tvmoon with the display; argv[0] is ignored. Each line from tvmoon's stdout is given to on_line.
   Returns tvmoon's exit code (-1 on error), or 0 if the user cancelled the connection. */
int moon_run(char *const *argv, void (*on_line)(const char *line, void *ud), void *ud) {
    int pfd[2];
    if (pipe2(pfd, O_CLOEXEC) != 0) return -1;
    audio_bg_take();
    run_cmd("%s/music pause >/dev/null 2>&1", helper_path());
    bool video_off = app_video_suspend();
    pid_t pid = fork();
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM); /* tvshell died: stop the stream, so the display becomes free */
        int dn = open("/dev/null", O_RDONLY);
        dup2(dn, 0);
        dup2(pfd[1], 1);
        int lf = open("/tmp/tvmoon.log", O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (lf >= 0) dup2(lf, 2);
        setsid();
        execv("/usr/bin/tvmoon", argv);
        _exit(127);
    }
    close(pfd[1]);
    int status = -1;
    bool cancelled = false, timed_out = false;
    if (pid > 0) {
        SDL_Log("moon: tvmoon startet (pid %d)", pid);
        char buf[1024];
        size_t len = 0;
        bool connected = false;
        Uint64 t0 = SDL_GetTicks();
        for (;;) {
            /* tvmoon reads controllers/keyboard/remote itself; we just empty our own queue */
            struct pollfd p[40];
            int fds[38];
            int nf = input_fds(fds, 38);
            for (int i = 0; i < nf; i++) p[i] = (struct pollfd){fds[i], POLLIN, 0};
            p[nf] = (struct pollfd){pfd[0], POLLIN, 0};
            poll(p, (nfds_t)nf + 1, 200);
            /* while connecting, keep the UI events flowing so Back/Home can cancel */
            if (!connected) {
                SDL_Event e;
                while (SDL_PollEvent(&e)) input_handle_sdl(&e);
            }
            input_poll();
            InputEvent ev;
            while (input_next(&ev))
                if (!connected && (ev.a == A_BACK || ev.a == A_HOME)) cancelled = true;
            if (sleep_timer_due()) cancelled = true;
            if (cancelled) {
                SDL_Log("moon: forbindelsen afbrudt");
                moon_kill(pid);
                break;
            }
            if (p[nf].revents & (POLLIN | POLLHUP)) {
                ssize_t r = read(pfd[0], buf + len, sizeof buf - 1 - len);
                if (r > 0) {
                    len += (size_t)r;
                    buf[len] = 0;
                    char *nl;
                    while ((nl = strchr(buf, '\n'))) {
                        *nl = 0;
                        SDL_Log("moon: %s", buf);
                        if (!strcmp(buf, "status\tstreaming")) connected = true;
                        if (on_line) on_line(buf, ud);
                        len -= (size_t)(nl + 1 - buf);
                        memmove(buf, nl + 1, len + 1);
                    }
                    if (len >= sizeof buf - 1) len = 0;
                }
            }
            if (!connected && SDL_GetTicks() - t0 >= 30000) {
                SDL_Log("moon: tvmoon svarede ikke");
                timed_out = true;
                moon_kill(pid);
                break;
            }
            if (waitpid(pid, &status, WNOHANG) == pid) break;
        }
        SDL_Log("moon: tvmoon sluttede (%d)", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    }
    close(pfd[0]);
    if (video_off) app_video_resume();
    InputEvent ev;
    while (input_next(&ev)) {}
    input_touch(); /* the controller/keyboard went to tvmoon: the game counts as activity (automatic sleep) */
    run_cmd("%s/music resume >/dev/null 2>&1", helper_path());
    if (timed_out) app_toast(T("Could not connect to the PC"));
    if (cancelled || timed_out) return 0;
    return pid > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/* debugging via the inbox (_moon): "stream 192.168.1.20 1234 -r 1920x1080" or "videotest /data/test/x.mp4" */
void moon_inbox(const char *args) {
    char copy[512];
    snprintf(copy, sizeof copy, "%s", args);
    char *argv[24] = {"tvmoon"};
    int n = 1;
    char *sv_s;
    for (char *s = strtok_r(copy, " ", &sv_s); s && n < 23; s = strtok_r(NULL, " ", &sv_s)) argv[n++] = s;
    argv[n] = NULL;
    if (n < 2) return;
    moon_run(argv, NULL, NULL);
}

/* any program that needs the display (the app "retro": RetroArch). It reads controllers/keyboard itself; the remote's
   Home key (or Back held 2 s) stops it with SIGTERM, so it can save first. stderr goes to log (may be NULL).
   Returns its exit status, -1 if it could not start. */
int app_run_fullscreen(const char *path, char *const *argv, const char *log) {
    audio_bg_take();
    run_cmd("%s/music pause >/dev/null 2>&1", helper_path());
    bool video_off = app_video_suspend();
    pid_t pid = fork();
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        int dn = open("/dev/null", O_RDWR);
        dup2(dn, 0);
        dup2(dn, 1);
        int lf = log ? open(log, O_WRONLY | O_CREAT | O_TRUNC, 0600) : dn;
        if (lf >= 0) dup2(lf, 2);
        setsid();
        execv(path, argv);
        _exit(127);
    }
    int status = -1;
    if (pid > 0) {
        SDL_Log("fullscreen: %s startet (pid %d)", path, pid);
        double back_down = -1;
        for (;;) {
            struct pollfd p[38];
            int fds[38];
            int nf = input_fds(fds, 38);
            for (int i = 0; i < nf; i++) p[i] = (struct pollfd){fds[i], POLLIN, 0};
            poll(p, (nfds_t)nf, 200);
            SDL_Event e;
            while (SDL_PollEvent(&e)) input_handle_sdl(&e);
            input_poll();
            InputEvent ev;
            bool stop = false;
            while (input_next(&ev)) {
                if (ev.a == A_HOME) stop = true;
                else if (ev.a == A_BACK) {
                    if (!ev.repeat || back_down < 0) back_down = app_time();
                    else if (app_time() - back_down > 2) stop = true;
                }
            }
            if (sleep_timer_due()) stop = true;
            if (stop) {
                SDL_Log("fullscreen: stoppet med fjernbetjeningen");
                moon_kill(pid);
                status = 0;
                break;
            }
            if (waitpid(pid, &status, WNOHANG) == pid) break;
        }
        SDL_Log("fullscreen: sluttede (%d)", WIFEXITED(status) ? WEXITSTATUS(status) : -1);
    }
    if (video_off) app_video_resume();
    InputEvent ev;
    while (input_next(&ev)) {}
    input_touch();
    run_cmd("%s/music resume >/dev/null 2>&1", helper_path());
    return pid > 0 && WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

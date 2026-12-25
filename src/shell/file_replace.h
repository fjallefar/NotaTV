/* A file written so that only a complete one replaces the old: a full disk or a power cut never leaves half a file or an
 * empty one. Only for the box itself to read (0600, as all of tvshell's files: it runs with umask 077).
 * Header-only (static inline): an app using it needs no new symbol from tvshell.
 *   file_replace(path, text);        a whole text at once
 *   ReplaceFile r; FILE *f = replace_open(&r, path); if (f) { fprintf(f, ...); replace_done(&r); } */
#ifndef NOTA_FILE_REPLACE_H
#define NOTA_FILE_REPLACE_H
#include "tv.h"
#include <fcntl.h>
#include <sys/stat.h>

typedef struct { FILE *f; char *path, *tmp; } ReplaceFile;

static inline FILE *replace_open(ReplaceFile *r, const char *path) {
    size_t n = strlen(path) + 5;
    r->path = xstrdup(path);
    r->tmp = xmalloc(n);
    snprintf(r->tmp, n, "%s.tmp", path);
    int fd = open(r->tmp, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd >= 0) fchmod(fd, 0600); /* one left from earlier keeps its rights otherwise */
    r->f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (r->f) return r->f;
    if (fd >= 0) close(fd);
    SDL_Log("could not write %s", path);
    free(r->path);
    free(r->tmp);
    return NULL;
}
/* after replace_open gave a file: false = something could not be written, and the old file is still there */
static inline bool replace_done(ReplaceFile *r) {
    bool ok = !ferror(r->f);
    ok = fclose(r->f) == 0 && ok;
    ok = ok && rename(r->tmp, r->path) == 0;
    if (!ok) { unlink(r->tmp); SDL_Log("could not save %s", r->path); }
    free(r->path);
    free(r->tmp);
    return ok;
}
static inline bool file_replace(const char *path, const char *text) {
    ReplaceFile r;
    FILE *f = text ? replace_open(&r, path) : NULL;
    if (!f) return false;
    fputs(text, f);
    return replace_done(&r);
}
#endif

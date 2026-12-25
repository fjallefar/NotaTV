/* A server address as people type it on the TV. Built into each app that includes it. */
#ifndef NOTA_ADDRESS_H
#define NOTA_ADDRESS_H
#include "tv.h"
#include <strings.h>

/* the host of "http://host:port/path" or "host:port"; *len: how long it is */
static const char *address_host(const char *t, size_t *len) {
    const char *h = strstr(t, "://");
    h = h ? h + 3 : t;
    *len = strcspn(h, ":/");
    return h;
}
static bool address_ipv4(const char *t, unsigned ip[4]) {
    size_t hl;
    const char *h = address_host(t, &hl);
    int n = 0;
    return sscanf(h, "%3u.%3u.%3u.%3u%n", &ip[0], &ip[1], &ip[2], &ip[3], &n) == 4 && (size_t)n == hl &&
           ip[0] < 256 && ip[1] < 256 && ip[2] < 256 && ip[3] < 256;
}
/* on the home network: a private address, a name without dots, or *.local */
static bool address_local(const char *t) {
    size_t hl;
    const char *h = address_host(t, &hl);
    unsigned ip[4];
    if (hl == 9 && !strncasecmp(h, "localhost", 9)) return true;
    if (hl >= 6 && !strncasecmp(h + hl - 6, ".local", 6)) return true;
    if (address_ipv4(t, ip))
        return ip[0] == 10 || ip[0] == 127 || (ip[0] == 192 && ip[1] == 168) || (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31);
    return hl && !memchr(h, '.', hl);
}
/* plain http to something that is not on the home network: worth a warning */
static bool address_exposed(const char *url) { return !strncasecmp(url, "http://", 7) && !address_local(url); }

/* What was typed as a whole address (free it): no slash at the end, and without a scheme a local host or an IPv4 address
   gets http (and port, if none was typed and port > 0), other names https - so a server on the internet is found too */
static char *address_typed(const char *text, int port) {
    char *t = str_dup(text), *u;
    unsigned ip[4];
    str_trim(t);
    size_t n = strlen(t), hl = strcspn(t, ":/");
    while (n && t[n - 1] == '/') t[--n] = 0;
    if (strstr(t, "://")) return t;
    if (!address_local(t) && !address_ipv4(t, ip)) u = str_printf("https://%s", t);
    else if (port > 0 && t[hl] != ':') u = str_printf("http://%.*s:%d%s", (int)hl, t, port, t + hl);
    else u = str_printf("http://%s", t);
    free(t);
    return u;
}
#endif

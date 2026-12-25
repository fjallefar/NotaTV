/* The home network: our own subnets, and which addresses have a TCP port open. Used by tvshell, tvmoon and the apps that
 * look for a server. Header-only (static inline, libc only): an app using it needs no new symbol from tvshell.
 * Nothing is sent, and nothing leaves the local network: a port is only connected to and closed again. */
#ifndef NOTA_LAN_SCAN_H
#define NOTA_LAN_SCAN_H
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define LAN_MAX_HOSTS 1024
typedef struct { uint32_t addr, mask; } LanNet; /* IPv4, network byte order (as every address here) */

/* the networks the box is on (not the loopback, and not what Docker makes on a development PC) */
static inline int lan_nets(LanNet *out, int max) {
    struct ifaddrs *ifa, *i;
    int n = 0;
    if (getenv("TVSHELL_NOSCAN")) return 0; /* headless tests on a development PC: never touch the real network */
    if (getifaddrs(&ifa) < 0) return 0;
    for (i = ifa; i && n < max; i = i->ifa_next) {
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET || !i->ifa_netmask) continue;
        if ((i->ifa_flags & IFF_LOOPBACK) || !(i->ifa_flags & IFF_UP)) continue;
        if (!strncmp(i->ifa_name, "docker", 6) || !strncmp(i->ifa_name, "veth", 4) || !strncmp(i->ifa_name, "br-", 3)) continue;
        out[n].addr = ((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr;
        out[n].mask = ((struct sockaddr_in *)i->ifa_netmask)->sin_addr.s_addr;
        n++;
    }
    freeifaddrs(ifa);
    return n;
}

/* the addresses on those networks, each one once (a network bigger than /22: only our own /24). own: ours too */
static inline int lan_hosts(const LanNet *nets, int nn, bool own, uint32_t *out, int max) {
    int n = 0;
    for (int i = 0; i < nn; i++) {
        uint32_t mask = ntohl(nets[i].mask);
        if (mask < 0xFFFFFC00u) mask = 0xFFFFFF00u;
        uint32_t net = ntohl(nets[i].addr) & mask, last = net | ~mask;
        for (uint32_t a = net + 1; a < last && n < max; a++) {
            uint32_t ip = htonl(a);
            bool skip = !own && ip == nets[i].addr;
            for (int k = 0; i && k < n && !skip; k++) skip = out[k] == ip;
            if (!skip) out[n++] = ip;
        }
    }
    return n;
}

static inline int lan_ms_left(const struct timespec *t0, int ms) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return ms - (int)((t.tv_sec - t0->tv_sec) * 1000 + (t.tv_nsec - t0->tv_nsec) / 1000000);
}
/* which ports answer: open[host * np + port] = 1 (the caller zeroes it). Connects without waiting, 384 at a time and at
   most 0.9 s for each of those. Blocks: from a job */
static inline void lan_probe(const uint32_t *hosts, int nh, const int *ports, int np, unsigned char *open) {
    enum { BATCH = 384, WAIT_MS = 900 };
    for (int start = 0, total = nh * np; start < total; start += BATCH) {
        int cnt = total - start < BATCH ? total - start : BATCH, pending = 0;
        struct pollfd pf[BATCH];
        for (int k = 0; k < cnt; k++) {
            int idx = start + k;
            pf[k] = (struct pollfd){-1, POLLOUT, 0};
            int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
            if (fd < 0) continue;
            struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons((uint16_t)ports[idx % np]), .sin_addr.s_addr = hosts[idx / np]};
            int r = connect(fd, (struct sockaddr *)&a, sizeof a);
            if (r < 0 && errno == EINPROGRESS) { pf[k].fd = fd; pending++; continue; }
            if (r == 0) open[idx] = 1;
            close(fd);
        }
        struct timespec t0;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        while (pending > 0) {
            int left = lan_ms_left(&t0, WAIT_MS);
            if (left <= 0 || poll(pf, (nfds_t)cnt, left) <= 0) break;
            for (int k = 0; k < cnt; k++) {
                if (pf[k].fd < 0 || !pf[k].revents) continue;
                int err = 0;
                socklen_t el = sizeof err;
                getsockopt(pf[k].fd, SOL_SOCKET, SO_ERROR, &err, &el);
                if (!err && (pf[k].revents & POLLOUT)) open[start + k] = 1;
                close(pf[k].fd);
                pf[k].fd = -1;
                pending--;
            }
        }
        for (int k = 0; k < cnt; k++) if (pf[k].fd >= 0) close(pf[k].fd);
    }
}

/* the addresses on our networks where one port is open */
static inline int lan_scan(const LanNet *nets, int nn, int port, bool own, uint32_t *out, int max) {
    uint32_t hosts[LAN_MAX_HOSTS];
    unsigned char open[LAN_MAX_HOSTS] = {0};
    int nh = lan_hosts(nets, nn, own, hosts, LAN_MAX_HOSTS), n = 0;
    lan_probe(hosts, nh, &port, 1, open);
    for (int i = 0; i < nh && n < max; i++) if (open[i]) out[n++] = hosts[i];
    return n;
}
#endif

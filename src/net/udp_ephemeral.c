#define _GNU_SOURCE
#include "udp_ephemeral.h"

#include <errno.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

/* Connected datagram socket. The kernel picks the source port.
   This socket is never bound and never listened on. */
int pf_udp_connect(const struct sockaddr *dst, socklen_t dstlen) {
    int fd, family;
    if (!dst || dstlen < (socklen_t)sizeof(sa_family_t)) return -1;
    family = dst->sa_family;
    if (family != AF_INET && family != AF_INET6) return -1;
    fd = socket(family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    if (connect(fd, dst, dstlen) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

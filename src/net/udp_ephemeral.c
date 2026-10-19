#define _GNU_SOURCE
#include "udp_ephemeral.h"

#include "clock.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

/* Ephemeral source port, then connect. This socket is never listened on. */
int pf_udp_connect(const struct sockaddr *dst, socklen_t dstlen) {
    int fd, family, i;
    if (!dst || dstlen < (socklen_t)sizeof(sa_family_t)) return -1;
    family = dst->sa_family;
    fd = socket(family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    for (i = 0; i < 8; i++) {
        uint16_t r = 0;
        uint16_t port;
        if (pf_random(&r, sizeof r) != 0) {
            close(fd);
            return -1;
        }
        port = (uint16_t)(1024u + (r % (65535u - 1024u)));
        if (family == AF_INET) {
            struct sockaddr_in in;
            memset(&in, 0, sizeof in);
            in.sin_family = AF_INET;
            in.sin_port = htons(port);
            if (bind(fd, (struct sockaddr *)&in, sizeof in) == 0) break;
        } else if (family == AF_INET6) {
            struct sockaddr_in6 in6;
            memset(&in6, 0, sizeof in6);
            in6.sin6_family = AF_INET6;
            in6.sin6_port = htons(port);
            if (bind(fd, (struct sockaddr *)&in6, sizeof in6) == 0) break;
        } else {
            close(fd);
            return -1;
        }
        if (errno != EADDRINUSE) {
            close(fd);
            return -1;
        }
    }
    if (i == 8) {
        close(fd);
        return -1;
    }
    if (connect(fd, dst, dstlen) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

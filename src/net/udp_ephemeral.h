#ifndef PF_UDP_EPHEMERAL_H
#define PF_UDP_EPHEMERAL_H

#include <sys/socket.h>

/* Connected datagram socket. The kernel picks the source port.
   Production sources do not call bind or listen. */
int pf_udp_connect(const struct sockaddr *dst, socklen_t dstlen);

#endif

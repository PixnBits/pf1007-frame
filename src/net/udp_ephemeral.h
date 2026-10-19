#ifndef PF_UDP_EPHEMERAL_H
#define PF_UDP_EPHEMERAL_H

#include <sys/socket.h>

/* Bind a getrandom ephemeral source port, then connect. Not a listener.
   The socket-grep test allows that call only in udp_ephemeral.c. */
int pf_udp_connect(const struct sockaddr *dst, socklen_t dstlen);

#endif

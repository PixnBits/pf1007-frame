#ifndef PF_NET_NETUP_H
#define PF_NET_NETUP_H

#include <stddef.h>

/* 1 and writes four octets. Strict dotted decimal: four fields, 0-255,
   no leading zero, nothing else. 0.0.0.0 is a literal and is accepted here.
   The caller rejects it when a gateway must not be zero. */
int pf_net_ipv4_literal(const char *s, unsigned char out[4]);

/* First default route in a /proc/net/route-shaped file.
   Destination 00000000, flags include 0x2, gateway not 00000000.
   At most 64 lines and a regular file larger than 8 KiB is refused.
   0 and a dotted quad in out, or -1. */
int pf_route_gateway(const char *path, char *out, size_t n);

/* 1 when the resolv file has a nameserver token or the route file has a
   default gateway. Production reads /etc/resolv.conf and /proc/net/route.
   The test build reads only the hook paths. NULL hooks are down, and the
   host files are not opened. */
int pf_net_link_up(void);

/* Production gateway, or the test hook. 0 and a dotted quad, or -1. */
int pf_net_gateway(char *out, size_t n);

/* Production is /etc/resolv.conf. The test build returns the hook, which
   may be NULL. A NULL hook does not open the host file. */
const char *pf_net_resolv_path(void);

#ifdef PF_TEST
/* NULL clears that side. The pointers must stay valid until the next call. */
void pf_net_test_paths(const char *resolv_path, const char *route_path);
#endif

#endif

#ifndef PF_WIFI_SAVED_H
#define PF_WIFI_SAVED_H

#include <stddef.h>

/* 1 when secrets/wifi.conf has a block for this SSID. */
int pf_wifi_conf_has_ssid(const char *ssid);
/* 0 and a C string when the first block's ssid_hex decodes. -1 when none does. */
int pf_wifi_conf_first_ssid(char *out, size_t n);

#endif

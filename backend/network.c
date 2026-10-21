#include "network.h"

static int g_up;
static int g_ntp_block;
static int g_sntp_denied;

void pf_network_up(void) { g_up++; }

int pf_network_up_count(void) { return g_up; }

void pf_sntp_block(int on) {
    g_ntp_block = on ? 1 : 0;
    if (!on) g_sntp_denied = 0;
}

void pf_sntp_clear_denied(void) { g_sntp_denied = 0; }

int pf_sntp_denied(void) { return g_sntp_denied; }

int pf_sntp_gate(void) {
    if (g_ntp_block) {
        g_sntp_denied = 1;
        return 0;
    }
    return 1;
}

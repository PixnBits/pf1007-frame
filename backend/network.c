#include "network.h"

static int g_up;

void pf_network_up(void) { g_up++; }

int pf_network_up_count(void) { return g_up; }

int pf_sntp_gate(void) { return 1; }

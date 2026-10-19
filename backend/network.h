#ifndef PF_NETWORK_H
#define PF_NETWORK_H

/* Fetcher wake. PR #2's loop does not call this; a later fetcher may.
   No socket. Item 2 calls it once an address and DNS are up. */
void pf_network_up(void);
int pf_network_up_count(void);

/* 1 when the clock step may finish. The SNTP helper is not in this tree,
   so the gate stays open and 04s follows DNS. */
int pf_sntp_gate(void);

#endif

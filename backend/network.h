#ifndef PF_NETWORK_H
#define PF_NETWORK_H

/* Fetcher wake. PR #2's loop does not call this; a later fetcher may.
   No socket. Item 2 calls it once an address and DNS are up. */
void pf_network_up(void);
int pf_network_up_count(void);

/* 1 when the clock step may finish. The SNTP helper is not in this tree.
   The gate stays open unless a test calls pf_sntp_block. It does not set
   the clock: a failed set would reject every real join. */
int pf_sntp_gate(void);
/* Test-only. The frame never calls this, so a shipped join is unchanged. */
void pf_sntp_block(int on);
void pf_sntp_clear_denied(void);
/* 1 after a blocked gate refused the current join. */
int pf_sntp_denied(void);

#endif

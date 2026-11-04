#ifndef PF_INSTALLER_QR_H
#define PF_INSTALLER_QR_H

#include <stddef.h>

#define PF_QR_MAX 57 /* version 10 is 57x57 */

typedef struct {
    int version;
    int size;
    unsigned char mod[PF_QR_MAX * PF_QR_MAX];
} PfQr;

/* Byte-mode QR, ECC-M, versions 1-10. Returns 0 on success. */
int pf_qr_encode(PfQr *out, const unsigned char *msg, size_t n);

#endif

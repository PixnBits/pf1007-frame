#include "qr.h"
#include <stdio.h>
#include <string.h>

static int finder_ok(const PfQr *q, int x, int y)
{
    return q->mod[y * PF_QR_MAX + x]
        && q->mod[(y + 6) * PF_QR_MAX + x]
        && q->mod[y * PF_QR_MAX + x + 6];
}

int main(void)
{
    PfQr q;
    const char *url =
        "https://github.com/PixnBits/pf1007-frame/issues/new?template=install-failure.yml";
    unsigned char junk[300];
    memset(junk, 0xA5, sizeof(junk));
    if (pf_qr_encode(&q, (const unsigned char *)url, strlen(url)) != 0) {
        fprintf(stderr, "encode url failed\n");
        return 1;
    }
    if (q.size < 21 || q.size > 57 || (q.size % 4) != 1) {
        fprintf(stderr, "bad size %d\n", q.size);
        return 1;
    }
    if (!finder_ok(&q, 0, 0) || !finder_ok(&q, q.size - 7, 0)
        || !finder_ok(&q, 0, q.size - 7)) {
        fprintf(stderr, "finder missing\n");
        return 1;
    }
    if (pf_qr_encode(&q, junk, sizeof(junk)) == 0) {
        fprintf(stderr, "oversize accepted\n");
        return 1;
    }
    if (pf_qr_encode(&q, NULL, 4) == 0) {
        fprintf(stderr, "null accepted\n");
        return 1;
    }
    return 0;
}

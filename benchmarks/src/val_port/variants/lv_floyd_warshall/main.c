/* main.c -- ROI driver for LLVM test-suite Polybench/floyd-warshall (val_port).
 * Pristine floyd-warshall.c + polybench.h unmodified (MINI dataset via port.mk); the
 * array dump goes into the checksum. */
#include "port.h"
#define EXPECTED 0xc2b4eea044b7dc21ULL
int main(void)
{
    static char *argv[] = { "floyd-warshall", 0 };
    int rc;
    vp_io_reset();
    ROI_BEGIN();
    rc = vp_main(1, argv);
    ROI_END();
    printf("lv_floyd_warshall: checksum = 0x%016lx rc=%d\n", (unsigned long)vp_hash, rc);
    return vp_hash == EXPECTED ? 0 : 1;
}

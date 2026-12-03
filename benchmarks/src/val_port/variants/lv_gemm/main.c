/* main.c -- ROI driver for LLVM test-suite Polybench/gemm (val_port).
 * Pristine gemm.c + polybench.h unmodified (SMALL dataset via port.mk); the
 * array dump goes into the checksum. */
#include "port.h"
#define EXPECTED 0xbe89ff34491fcf6fULL
int main(void)
{
    static char *argv[] = { "gemm", 0 };
    int rc;
    vp_io_reset();
    ROI_BEGIN();
    rc = vp_main(1, argv);
    ROI_END();
    printf("lv_gemm: checksum = 0x%016lx rc=%d\n", (unsigned long)vp_hash, rc);
    return vp_hash == EXPECTED ? 0 : 1;
}

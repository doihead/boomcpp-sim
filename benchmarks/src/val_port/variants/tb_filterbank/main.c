/* main.c -- ROI driver for TACLeBench kernel/filterbank (val_port; see ../../README.md).
 * Pristine filterbank.c unmodified (its main() is renamed vp_main and unused).
 * TACLe convention: REPEAT x { filterbank_init(); filterbank_main(); } inside
 * the ROI (no pre-ROI warm-up).  filterbank_return() is TACLe's own pass/fail
 * (0 = (int)y[0] == 9408).  The output vector y[256] is a local of
 * filterbank_main() and filterbank_return_value is file-static, so the only
 * externally observable output is that return value: the golden checksum is
 * FNV-1a over it (plus vp_hash's initial state), computed after ROI_END. */
#include "port.h"
extern void filterbank_init(void);
extern void filterbank_main(void);
extern int filterbank_return(void);
#define REPEAT   1                  /* native run ~3.1 M is in the 1-25M window */
#define EXPECTED 0x2d2470ce757f002cULL
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { filterbank_init(); filterbank_main(); }
    ROI_END();
    r = filterbank_return();
    vp_hash ^= (uint32_t)r; vp_hash *= 1099511628211ULL;
    printf("tb_filterbank: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

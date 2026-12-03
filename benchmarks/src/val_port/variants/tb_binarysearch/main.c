/* main.c -- ROI driver for TACLeBench kernel/binarysearch (val_port MICRO half; see ../../README.md).
 * Pristine binarysearch.c unmodified (its main() is renamed vp_main and unused).
 * TACLe convention: REPEAT x { binarysearch_init(); binarysearch_main(); } inside the ROI (no
 * pre-ROI warm-up).  binarysearch_return() is TACLe's own pass/fail, read after ROI_END.
 * REPEAT 500: ~0.4 K instructions per init+main (15-entry table, one search) -> ~200 K.  _return() is the search result (-1 = not found, as the pristine main expects).
 * Golden checksum = FNV-1a over the program's output state (+ vp_hash's initial
 * state), computed after ROI_END. */
#include "port.h"
extern void binarysearch_init();
extern void binarysearch_main(void);
extern int binarysearch_return();

#define REPEAT   500
#define EXPECTED 0x6b1d723e79fe466eULL   /* from `make size-tb_binarysearch` */
static void h32(uint32_t u) { vp_hash ^= u; vp_hash *= 1099511628211ULL; }
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { binarysearch_init(); binarysearch_main(); }
    ROI_END();
    r = binarysearch_return();
    h32((uint32_t)r);
    printf("tb_binarysearch: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

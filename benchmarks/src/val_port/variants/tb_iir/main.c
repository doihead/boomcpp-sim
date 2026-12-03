/* main.c -- ROI driver for TACLeBench kernel/iir (val_port MICRO half; see ../../README.md).
 * Pristine iir.c unmodified (its main() is renamed vp_main and unused).
 * TACLe convention: REPEAT x { iir_init(); iir_main(); } inside the ROI (no
 * pre-ROI warm-up).  iir_return() is TACLe's own pass/fail, read after ROI_END.
 * REPEAT 200: ~1 K instructions per init+main (4 biquad sections, float) -> ~190 K.  _return() is (int) of the summed filter state; the checksum covers the state words' float bits.
 * Golden checksum = FNV-1a over the program's output state (+ vp_hash's initial
 * state), computed after ROI_END. */
#include "port.h"
extern void iir_init();
extern void iir_main(void);
extern int iir_return();
extern volatile float iir_wi[8];
#define REPEAT   200
#define EXPECTED 0x0641268fe1a2016fULL   /* from `make size-tb_iir` */
static void h32(uint32_t u) { vp_hash ^= u; vp_hash *= 1099511628211ULL; }
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { iir_init(); iir_main(); }
    ROI_END();
    r = iir_return();
    h32((uint32_t)r); for (k = 0; k < 8; k++) { union { float f; uint32_t u; } cv; cv.f = iir_wi[k]; h32(cv.u); }
    printf("tb_iir: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

/* main.c -- ROI driver for TACLeBench kernel/lms (val_port MICRO half; see ../../README.md).
 * Pristine lms.c unmodified (its main() is renamed vp_main and unused).
 * TACLe convention: REPEAT x { lms_init(); lms_main(); } inside the ROI (no
 * pre-ROI warm-up).  lms_return() is TACLe's own pass/fail, read after ROI_END.
 * REPEAT 1: native init+main is ~150 K instructions (adaptive FIR over 201 samples; log/sin/sqrt from the pinned libm).  _return() is (int)(1e6 * (sum(lms_output) + 4.705719)); the checksum covers lms_output's float bits.
 * Golden checksum = FNV-1a over the program's output state (+ vp_hash's initial
 * state), computed after ROI_END. */
#include "port.h"
extern void lms_init();
extern void lms_main(void);
extern int lms_return();
extern float lms_output[202];   /* N + 1, N = 201 */
#define REPEAT   1
#define EXPECTED 0x46a2d96974957f19ULL   /* from `make size-tb_lms` */
static void h32(uint32_t u) { vp_hash ^= u; vp_hash *= 1099511628211ULL; }
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { lms_init(); lms_main(); }
    ROI_END();
    r = lms_return();
    h32((uint32_t)r); for (k = 0; k < 201; k++) { union { float f; uint32_t u; } cv; cv.f = lms_output[k]; h32(cv.u); }
    printf("tb_lms: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

/* main.c -- ROI driver for TACLeBench kernel/recursion (val_port MICRO half; see ../../README.md).
 * Pristine recursion.c unmodified (its main() is renamed vp_main and unused).
 * TACLe convention: REPEAT x { recursion_init(); recursion_main(); } inside the ROI (no
 * pre-ROI warm-up).  recursion_return() is TACLe's own pass/fail, read after ROI_END.
 * REPEAT 200: ~0.9 K instructions per init+main (recursive fib(10)) -> ~190 K.  _return() is 0 when recursion_result == 89.
 * Golden checksum = FNV-1a over the program's output state (+ vp_hash's initial
 * state), computed after ROI_END. */
#include "port.h"
extern void recursion_init();
extern void recursion_main(void);
extern int recursion_return();
extern int recursion_result;
#define REPEAT   200
#define EXPECTED 0x08322f07b4ead8b2ULL   /* from `make size-tb_recursion` */
static void h32(uint32_t u) { vp_hash ^= u; vp_hash *= 1099511628211ULL; }
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { recursion_init(); recursion_main(); }
    ROI_END();
    r = recursion_return();
    h32((uint32_t)r); h32((uint32_t)recursion_result);
    printf("tb_recursion: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

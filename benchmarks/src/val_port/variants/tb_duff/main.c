/* main.c -- ROI driver for TACLeBench test/duff (val_port MICRO half; see ../../README.md).
 * Pristine duff.c unmodified (its main() is renamed vp_main and unused).
 * TACLe convention: REPEAT x { duff_init(); duff_main(); } inside the ROI (no
 * pre-ROI warm-up).  duff_return() is TACLe's own pass/fail, read after ROI_END.
 * REPEAT 150: ~1.4 K instructions per init+main (Duff's-device copy of 100 bytes + init) -> ~210 K.  _return() checks duff_target[28]; the checksum covers the whole target array.
 * Golden checksum = FNV-1a over the program's output state (+ vp_hash's initial
 * state), computed after ROI_END. */
#include "port.h"
extern void duff_init();
extern void duff_main(void);
extern int duff_return();
extern char duff_target[100];
#define REPEAT   150
#define EXPECTED 0xf4f4ee662a90ea34ULL   /* from `make size-tb_duff` */
static void h32(uint32_t u) { vp_hash ^= u; vp_hash *= 1099511628211ULL; }
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { duff_init(); duff_main(); }
    ROI_END();
    r = duff_return();
    h32((uint32_t)r); for (k = 0; k < 100; k++) h32((uint8_t)duff_target[k]);
    printf("tb_duff: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

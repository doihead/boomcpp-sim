/* main.c -- ROI driver for TACLeBench sequential/petrinet (val_port MICRO half; see ../../README.md).
 * Pristine petrinet.c unmodified (its main() is renamed vp_main and unused).
 * TACLe convention: REPEAT x { petrinet_init(); petrinet_main(); } inside the ROI (no
 * pre-ROI warm-up).  petrinet_return() is TACLe's own pass/fail, read after ROI_END.
 * REPEAT 250: ~0.8 K instructions per init+main (two passes over the transition if-chains) -> ~190 K.  _return() sums the three place-marking arrays (0 expected).
 * Golden checksum = FNV-1a over the program's output state (+ vp_hash's initial
 * state), computed after ROI_END. */
#include "port.h"
extern void petrinet_init();
extern void petrinet_main(void);
extern int petrinet_return();
extern volatile long petrinet_P1_marking_member_0[3]; extern volatile long petrinet_P2_marking_member_0[5]; extern volatile long petrinet_P3_marking_member_0[6];
#define REPEAT   250
#define EXPECTED 0x2eb09ce4c4320587ULL   /* from `make size-tb_petrinet` */
static void h32(uint32_t u) { vp_hash ^= u; vp_hash *= 1099511628211ULL; }
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { petrinet_init(); petrinet_main(); }
    ROI_END();
    r = petrinet_return();
    h32((uint32_t)r); for (k = 0; k < 3; k++) h32((uint32_t)petrinet_P1_marking_member_0[k]); for (k = 0; k < 5; k++) h32((uint32_t)petrinet_P2_marking_member_0[k]); for (k = 0; k < 6; k++) h32((uint32_t)petrinet_P3_marking_member_0[k]);
    printf("tb_petrinet: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

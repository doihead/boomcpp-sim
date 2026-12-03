/* main.c -- ROI driver for TACLeBench kernel/prime (val_port MICRO half; see ../../README.md).
 * Pristine prime.c unmodified (its main() is renamed vp_main and unused).
 * TACLe convention: REPEAT x { prime_init(); prime_main(); } inside the ROI (no
 * pre-ROI warm-up).  prime_return() is TACLe's own pass/fail, read after ROI_END.
 * REPEAT 1500: ~0.15 K instructions per init+main (trial division of two pseudo-random values) -> ~220 K.  _return() is prime_result (0 = the pristine expectation).
 * Golden checksum = FNV-1a over the program's output state (+ vp_hash's initial
 * state), computed after ROI_END. */
#include "port.h"
extern void prime_init();
extern void prime_main(void);
extern int prime_return();

#define REPEAT   1500
#define EXPECTED 0xaf63bd4c8601b7dfULL   /* from `make size-tb_prime` */
static void h32(uint32_t u) { vp_hash ^= u; vp_hash *= 1099511628211ULL; }
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { prime_init(); prime_main(); }
    ROI_END();
    r = prime_return();
    h32((uint32_t)r);
    printf("tb_prime: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

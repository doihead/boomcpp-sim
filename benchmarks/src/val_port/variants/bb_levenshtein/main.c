/* main.c -- ROI driver for BEEBS levenshtein (val_port MICRO half; see ../../README.md).
 * Pristine liblevenshtein.c and BEEBS support.h unmodified.  BEEBS convention (its
 * support/main.c): REPEAT x { initialise_benchmark(); result = benchmark(); }
 * inside the ROI, then verify_benchmark(result) after ROI_END.
 * REPEAT 4: ~48 K instructions per benchmark() (25 edit distances over 5 short strings) -> ~190 K.  verify_benchmark() expects 122.
 * Golden checksum = FNV-1a over what the program printed (shim) + the result,
 * computed after ROI_END. */
#include "port.h"
extern int initialise_benchmark(void);
extern int benchmark(void);
extern int verify_benchmark(int);
#define REPEAT   4
#define EXPECTED 0xaf63f74c86021a6dULL   /* from `make size-bb_levenshtein` */
static void h32(uint32_t u) { vp_hash ^= u; vp_hash *= 1099511628211ULL; }
int main(void)
{
    int k, v;
    volatile int result = 0;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { initialise_benchmark(); result = benchmark(); }
    ROI_END();
    v = verify_benchmark(result);
    h32((uint32_t)result);
    printf("bb_levenshtein: checksum = 0x%016lx result=%d verify=%d\n", (unsigned long)vp_hash, result, v);
    return vp_hash == EXPECTED ? 0 : 1;
}

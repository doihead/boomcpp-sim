/* main.c -- ROI driver for BEEBS whetstone (val_port MICRO half; see ../../README.md).
 * Pristine libwhetstone.c and BEEBS support.h unmodified.  BEEBS convention (its
 * support/main.c): REPEAT x { initialise_benchmark(); result = benchmark(); }
 * inside the ROI, then verify_benchmark(result) after ROI_END.
 * REPEAT 7: ~29 K instructions per benchmark() (one Whetstone pass, LOOP=1) -> ~200 K.
 * PRINTOUT stays off (the shim's %e formatting would be ~2/3 of the ROI).  BEEBS has no
 * verification for this program (verify_benchmark() returns -1) and benchmark() returns 0,
 * so the checksum covers the global state a pass leaves behind: E1[1..4] (double bits),
 * T, T1, T2 and the module-3/6 indices J, K, L.
 * Golden checksum = FNV-1a over what the program printed (shim) + the result,
 * computed after ROI_END. */
#include "port.h"
extern int initialise_benchmark(void);
extern int benchmark(void);
extern int verify_benchmark(int);
extern double T, T1, T2, E1[5];
extern int J, K, L;
#define REPEAT   7
#define EXPECTED 0xd9a12bb2f424aa43ULL   /* from `make size-bb_whetstone` */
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
    { union { double d; uint64_t u; } cv; int i;
      for (i = 1; i <= 4; i++) { cv.d = E1[i]; h32((uint32_t)cv.u); h32((uint32_t)(cv.u >> 32)); }
      cv.d = T; h32((uint32_t)cv.u); h32((uint32_t)(cv.u >> 32));
      cv.d = T1; h32((uint32_t)cv.u); h32((uint32_t)(cv.u >> 32));
      cv.d = T2; h32((uint32_t)cv.u); h32((uint32_t)(cv.u >> 32)); }
    h32((uint32_t)J); h32((uint32_t)K); h32((uint32_t)L);
    printf("bb_whetstone: checksum = 0x%016lx result=%d verify=%d\n", (unsigned long)vp_hash, result, v);
    return vp_hash == EXPECTED ? 0 : 1;
}

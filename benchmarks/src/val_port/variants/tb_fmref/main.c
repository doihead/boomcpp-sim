/* main.c -- ROI driver for TACLeBench sequential/fmref (val_port; see ../../README.md).
 * Pristine fmref.c, wcclibm.c/.h, math_private.h unmodified (its main() is
 * renamed vp_main and unused).  TACLe convention: REPEAT x { fmref_init();
 * fmref_main(); } inside the ROI (no pre-ROI warm-up).  fmref_return() is
 * TACLe's (dummy, always-0) return; the golden checksum is FNV-1a over the bit
 * patterns of the final pipeline stage's output buffer fmref_fb4 (the
 * equalizer output: buff[], rpos, rlen), computed after ROI_END. */
#include "port.h"
#define IN_BUFFER_LEN 200          /* fmref.c: sizeof FloatBuffer.buff */
typedef struct FloatBuffer { float buff[IN_BUFFER_LEN]; int rpos, rlen; } FloatBuffer;
extern void fmref_init(void);
extern void fmref_main(void);
extern int fmref_return(void);
extern FloatBuffer fmref_fb4;
#define REPEAT   1                  /* sized via fmref_numiters (fmref.c), see its header */
#define EXPECTED 0x0cce17575a2a4cb9ULL
static void h32(uint32_t u) { vp_hash ^= u; vp_hash *= 1099511628211ULL; }
int main(void)
{
    int k, r;
    union { float f; uint32_t u; } w;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { fmref_init(); fmref_main(); }
    ROI_END();
    r = fmref_return();
    for (k = 0; k < IN_BUFFER_LEN; k++) { w.f = fmref_fb4.buff[k]; h32(w.u); }
    h32((uint32_t)fmref_fb4.rpos); h32((uint32_t)fmref_fb4.rlen);
    printf("tb_fmref: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

/* main.c -- ROI driver for TACLeBench sequential/audiobeam (val_port; see ../../README.md).
 * Pristine audiobeam*.c/.h unmodified (its main() is renamed vp_main and
 * unused).  TACLe convention: REPEAT x { audiobeam_init(); audiobeam_main(); }
 * inside the ROI (no pre-ROI warm-up).  audiobeam_return() is TACLe's own
 * pass/fail (0 = audiobeam_checksum == -1).  The beamforming result arrays live
 * in the program's private bump heap (local pointers only); the program's
 * output is the global int audiobeam_checksum (= beamform_results[0][0]*1000),
 * which is what audiobeam_return() inspects: the golden checksum is FNV-1a over
 * it, computed after ROI_END. */
#include "port.h"
extern void audiobeam_init(void);
extern void audiobeam_main(void);
extern int audiobeam_return(void);
extern int audiobeam_checksum;
#define REPEAT   3                  /* native run ~0.47 M: repeat to reach the 1 M floor */
#define EXPECTED 0x6b1d723e79fe466eULL
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { audiobeam_init(); audiobeam_main(); }
    ROI_END();
    r = audiobeam_return();
    vp_hash ^= (uint32_t)audiobeam_checksum; vp_hash *= 1099511628211ULL;
    printf("tb_audiobeam: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

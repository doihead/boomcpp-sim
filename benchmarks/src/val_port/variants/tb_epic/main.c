/* main.c -- ROI driver for TACLeBench sequential/epic (val_port; see ../../README.md).
 * Pristine epic.c/epic.h unmodified (its main() is renamed vp_main and unused).
 * TACLe convention: REPEAT x { epic_init(); epic_main(); } inside the ROI --
 * exactly the pristine main()'s work (init is NOT idempotent: running it as a
 * pre-ROI warm-up breaks the self-check).  epic_return() is TACLe's own
 * pass/fail (0 = matches its reference); the golden checksum is FNV-1a over
 * the output image, computed after ROI_END. */
#include "port.h"
extern void epic_init(void);
extern void epic_main(void);
extern int epic_return(void);
extern float epic_image[];          /* the program's output image (epic.c) */
#define EPIC_IMAGE_WORDS (64 * 64)  /* X_SIZE * Y_SIZE */
#define REPEAT   1                  /* native run is in the 1-25M window */
#define EXPECTED 0xe356c488f4dda232ULL
int main(void)
{
    int k, r;
    union { float f; uint32_t u; } w;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { epic_init(); epic_main(); }
    ROI_END();
    r = epic_return();
    for (k = 0; k < EPIC_IMAGE_WORDS; k++) { w.f = epic_image[k]; vp_hash ^= w.u; vp_hash *= 1099511628211ULL; }
    printf("tb_epic: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

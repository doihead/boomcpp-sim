/* main.c -- ROI driver for TACLeBench app/lift (val_port; see ../../README.md).
 * Pristine lift.c/liftlib*.c/.h unmodified (its main() is renamed vp_main and
 * unused).  TACLe convention: REPEAT x { lift_init(); lift_main(); } inside the
 * ROI (no pre-ROI warm-up).  lift_return() is TACLe's own pass/fail (0 = its
 * lift_checksum matches 4005888); the golden checksum is FNV-1a over the
 * program's output state -- lift_checksum and the controller's output arrays
 * lift_ctrl_io_out/_analog/_led -- computed after ROI_END. */
#include "port.h"
extern void lift_init(void);
extern void lift_main(void);
extern int lift_return(void);
extern int lift_checksum;
extern int lift_ctrl_io_out[4];
extern int lift_ctrl_io_analog[4];
extern int lift_ctrl_io_led[16];
#define REPEAT   3                  /* ~0.44 M per run -> 1.3 M.  lift_dbgCnt is never reset: the self-check
                                       holds only for REPEAT <= 5 by phase coincidence; 3 keeps a margin. */
#define EXPECTED 0x1903180a707422d4ULL
static void h32(uint32_t u) { vp_hash ^= u; vp_hash *= 1099511628211ULL; }
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { lift_init(); lift_main(); }
    ROI_END();
    r = lift_return();
    h32((uint32_t)lift_checksum);
    for (k = 0; k < 4; k++)  h32((uint32_t)lift_ctrl_io_out[k]);
    for (k = 0; k < 4; k++)  h32((uint32_t)lift_ctrl_io_analog[k]);
    for (k = 0; k < 16; k++) h32((uint32_t)lift_ctrl_io_led[k]);
    printf("tb_lift: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

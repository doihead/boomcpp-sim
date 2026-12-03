/* main.c -- ROI driver for TACLeBench app/powerwindow (val_port; see ../../README.md).
 * Pristine powerwindow*.c, wcclib.c/.h and powerwindow_HeaderFiles/ unmodified
 * (its main() is renamed vp_main and unused).  TACLe convention:
 * REPEAT x { powerwindow_init(); powerwindow_main(); } inside the ROI (no
 * pre-ROI warm-up).  powerwindow_return() is TACLe's (always-0) return; the
 * golden checksum is FNV-1a over the four models' root outport structs
 * (powerwindow_PW_Control_{DRV,PSG_Front,PSG_BackL,PSG_BackR}_Y, all
 * boolean_T fields), computed after ROI_END. */
#include "port.h"
#include "powerwindow_HeaderFiles/powerwindow_PW_Control_DRV.h"
#include "powerwindow_HeaderFiles/powerwindow_PW_Control_PSG_Front.h"
#include "powerwindow_HeaderFiles/powerwindow_PW_Control_PSG_BackL.h"
#include "powerwindow_HeaderFiles/powerwindow_PW_Control_PSG_BackR.h"
extern void powerwindow_init(void);
extern void powerwindow_main(void);
extern int powerwindow_return(void);
#define REPEAT   3                  /* native run ~1.0 M: repeat to sit safely above the floor */
#define EXPECTED 0xca80fde8a282c20dULL
static void hbytes(const void *p, unsigned n)
{
    const unsigned char *b = (const unsigned char *)p;
    unsigned i;
    for (i = 0; i < n; i++) { vp_hash ^= b[i]; vp_hash *= 1099511628211ULL; }
}
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { powerwindow_init(); powerwindow_main(); }
    ROI_END();
    r = powerwindow_return();
    hbytes(&powerwindow_PW_Control_DRV_Y, sizeof powerwindow_PW_Control_DRV_Y);
    hbytes(&powerwindow_PW_Control_PSG_Front_Y, sizeof powerwindow_PW_Control_PSG_Front_Y);
    hbytes(&powerwindow_PW_Control_PSG_BackL_Y, sizeof powerwindow_PW_Control_PSG_BackL_Y);
    hbytes(&powerwindow_PW_Control_PSG_BackR_Y, sizeof powerwindow_PW_Control_PSG_BackR_Y);
    printf("tb_powerwindow: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

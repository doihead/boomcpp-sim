/* main.c -- ROI driver for LLVM test-suite Stanford/Towers (Towers.c: repeat count edited 100 -> 5) (val_port).
 * The program's main() is vp_main(argc, argv); its stdio/rand calls go to the
 * pinned shim and the driver prints the output checksum after ROI_END. */
#include "port.h"
#define EXPECTED 0xbff148cd7b1f80f0ULL
int main(void)
{
    static char *argv[] = { "Towers", 0 };
    int rc;
    vp_io_reset();
    ROI_BEGIN();
    rc = vp_main(1, argv);
    ROI_END();
    printf("lv_towers: checksum = 0x%016lx rc=%d\n", (unsigned long)vp_hash, rc);
    return vp_hash == EXPECTED ? 0 : 1;
}

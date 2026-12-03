/* main.c -- ROI driver for LLVM test-suite Misc/salsa20 (count edited in the copy: 537919488 -> 60000) (val_port).
 * The program's main() is vp_main(argc, argv); its stdio/PRNG calls go to
 * the pinned shim and the driver prints the output checksum after ROI_END. */
#include "port.h"

#define EXPECTED 0x809762adce0dccdfULL
int main(void)
{
    static char *argv[] = { "salsa20", 0 };
    int rc;
    vp_io_reset();
    ROI_BEGIN();
    rc = vp_main(1, argv);
    ROI_END();
    printf("lv_salsa20: checksum = 0x%016lx rc=%d\n", (unsigned long)vp_hash, rc);
    return vp_hash == EXPECTED ? 0 : 1;
}

/* main.c -- ROI driver for LLVM test-suite McGill/exptree (val_port MICRO half).
 * Pristine exptree.c unmodified; its main() is vp_main().  It reads its problem
 * from stdin with getchar(): the shim's getchar() returns EOF, so the program
 * takes its built-in default (13 32 14 -> 1412) exactly as the upstream test
 * does with an empty input.  REPEAT 14: ~15 K instructions per run (calloc'd
 * work lists, recursive combination search, printed solution) -> ~210 K; each
 * run re-allocates its lists like the pristine (small leak, as upstream).
 * Output goes through the shim into the checksum, printed after ROI_END. */
#include "port.h"
#define REPEAT   14
#define EXPECTED 0x3b0252b705179c9cULL   /* from `make size-lv_exptree` */
int main(void)
{
    static char *argv[] = { "exptree", 0 };
    int k, rc = 0;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) rc |= vp_main(1, argv);
    ROI_END();
    printf("lv_exptree: checksum = 0x%016lx rc=%d\n", (unsigned long)vp_hash, rc);
    return vp_hash == EXPECTED ? 0 : 1;
}

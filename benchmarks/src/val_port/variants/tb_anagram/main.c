/* main.c -- ROI driver for TACLeBench sequential/anagram (val_port; see ../../README.md).
 * Pristine anagram*.c/.h unmodified (its main() is renamed vp_main and unused).
 * Adapted copy: the bump allocator rounds to 8 bytes (see its header).
 * TACLe convention: REPEAT x { anagram_init(); anagram_main(); } inside the ROI
 * (no pre-ROI warm-up).  anagram_return() is TACLe's own pass/fail (0 = the
 * last solution written to its static anagram_buffer is "duke yip arm").
 * Every anagram global (the solution buffer included) is file-static and the
 * program prints nothing, so the only externally observable output is that
 * return value: the golden checksum is FNV-1a over it (plus vp_hash's initial
 * state), computed after ROI_END.
 * NOTE: anagram_malloc() is a bump allocator over a 21000-byte static heap
 * that anagram_init() does not reset, so REPEAT must stay 1. */
#include "port.h"
extern void anagram_init(void);
extern void anagram_main(void);
extern int anagram_return(void);
#define REPEAT   1                  /* native run ~1.16 M (and the bump heap is not reset) */
#define EXPECTED 0x11943d111128de7bULL
int main(void)
{
    int k, r;
    vp_io_reset();
    ROI_BEGIN();
    for (k = 0; k < REPEAT; k++) { anagram_init(); anagram_main(); }
    ROI_END();
    r = anagram_return();
    vp_hash ^= (uint32_t)r; vp_hash *= 1099511628211ULL;
    printf("tb_anagram: checksum = 0x%016lx tacle_ret=%d\n", (unsigned long)vp_hash, r);
    return vp_hash == EXPECTED ? 0 : 1;
}

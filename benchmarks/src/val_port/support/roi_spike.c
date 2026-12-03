/* spike ROI markers (sizing image only; not a pinned target).  Mirrors the
 * Verilator marker's report line so `make size` can grep instret. */
#include <stdio.h>
#include <stdint.h>
static inline uint64_t rd_instret(void) { uint64_t x; __asm__ volatile("rdinstret %0" : "=r"(x)); return x; }
static inline uint64_t rd_cycle(void)   { uint64_t x; __asm__ volatile("rdcycle %0"   : "=r"(x)); return x; }
static uint64_t i0, c0;
__attribute__((noinline)) void roi_begin(void) { c0 = rd_cycle(); i0 = rd_instret(); }
__attribute__((noinline)) void roi_end(void)
{
    uint64_t i1 = rd_instret(), c1 = rd_cycle();
    printf("ROI stats:\n\tcycles=%lu\n\tinstret=%lu\n", (unsigned long)(c1 - c0), (unsigned long)(i1 - i0));
    fflush(stdout);
}

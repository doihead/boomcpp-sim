#ifndef BAREMETAL_COMPARE_COMMON_H_
#define BAREMETAL_COMPARE_COMMON_H_

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>


#define EN_MASK 0xFFFFFFFF
#define EVT(n) 1UL << (n + 8)

#define EX_EVT 0x0UL
#define UOP_EVT 0x1UL
#define MEM_EVT 0x2UL

static inline uint64_t roi_rdcycle(void)
{
    uint64_t x;
    __asm__ volatile("rdcycle %0" : "=r"(x));
    return x;
}

static inline uint64_t roi_rdinstret(void)
{
    uint64_t x;
    __asm__ volatile("rdinstret %0" : "=r"(x));
    return x;
}

/* ROI markers are OUT-OF-LINE and per target (roi_gem5.c / roi_verilator.c).
 * main() therefore compiles to identical bytes for both targets, which -- with
 * the pinned link layout (link_gem5.ld / htif.ld) -- puts every instruction
 * and data item the ROI touches at the same address in both images.  Do not
 * put target-specific code back into these macros. */
void roi_begin(void);
void roi_end(void);
#define ROI_BEGIN() roi_begin()
#define ROI_END()   roi_end()

#endif

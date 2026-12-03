/* Verilator (BOOM/HTIF) ROI markers (out of line; see common.h).  Bodies are
 * the former ROI_BEGIN/ROI_END macros: enable HPM counters, snapshot the BOOM
 * TMA perf-counter MMIO device at ROI_BEGIN, dump (live - snapshot) at ROI_END
 * before the printf so the counter window matches the cycle window.
 *
 * This is the version the programs in benchmarks/bin/ were built with.  (A later
 * revision of this runtime also reads the L1 TMA counters over MMIO in roi_end()
 * and prints them through HTIF; it does not change ROI cycles, but it adds tens of
 * thousands of cycles after the ROI, so whole-program cycle counts would no longer
 * match the published ones.) */
#include <stdint.h>
#include <stdio.h>
#include "riscv.h"
#include "riscv_encoding.h"

#define EN_MASK 0xFFFFFFFF
#define EVT(n) 1UL << (n + 8)
#define EX_EVT 0x0UL
#define UOP_EVT 0x1UL
#define MEM_EVT 0x2UL

/* BOOM TMA perf-counter MMIO device (BoomPerfCounterDevice, tile 0), see
 * WithBoomTMACounters: 0x10030000 + tileId*0x1000.  ctl bit0=snapshot,
 * bit1=release, bit2=dump (live - snapshot) to the sim console. */
#define TMA_MMIO_BASE    0x10030000UL
#define TMA_CTL_OFFSET   0x000
#define TMA_CTL_SNAPSHOT 0x1UL
#define TMA_CTL_RELEASE  0x2UL
#define TMA_CTL_DUMP     0x4UL
static inline uint64_t roi_rdcycle(void) { uint64_t x; __asm__ volatile("rdcycle %0" : "=r"(x)); return x; }
static inline uint64_t roi_rdinstret(void) { uint64_t x; __asm__ volatile("rdinstret %0" : "=r"(x)); return x; }
static inline void tma_write_ctl(uint64_t value)
{
    *(volatile uint64_t *)(TMA_MMIO_BASE + TMA_CTL_OFFSET) = value;
}
static uint64_t roi_cycle_start, roi_inst_start, roi_mispredict_start, roi_dcache_miss_start;

__attribute__((noinline)) void roi_begin(void)
{
    WRITE_CSR(mcounteren, EN_MASK);
    WRITE_CSR(scounteren, EN_MASK);
    WRITE_CSR(mhpmevent3, UOP_EVT | EVT(1)); /* "Branch Mispredict" */
    WRITE_CSR(mhpmevent4, MEM_EVT | EVT(1)); /* "Dcache miss" */
    roi_mispredict_start = READ_CSR(hpmcounter3);
    roi_dcache_miss_start = READ_CSR(hpmcounter4);
    tma_write_ctl(TMA_CTL_SNAPSHOT);
    roi_cycle_start = roi_rdcycle();
    roi_inst_start = roi_rdinstret();
}

__attribute__((noinline)) void roi_end(void)
{
    uint64_t roi_cycle_end = roi_rdcycle();
    uint64_t roi_inst_end = roi_rdinstret();
    uint64_t roi_mispredict_end = READ_CSR(hpmcounter3);
    uint64_t roi_dcache_miss_end = READ_CSR(hpmcounter4);
    tma_write_ctl(TMA_CTL_DUMP);            /* hardware printf of (live - snapshot) to the sim console */
    tma_write_ctl(TMA_CTL_RELEASE);
    printf("ROI stats:\n\tcycles=%lu\n\tinstret=%lu\n\tmispredicts=%lu\n\tdcache_misses=%lu\n",
           (unsigned long)(roi_cycle_end - roi_cycle_start),
           (unsigned long)(roi_inst_end - roi_inst_start),
           (unsigned long)(roi_mispredict_end - roi_mispredict_start),
           (unsigned long)(roi_dcache_miss_end - roi_dcache_miss_start));
    fflush(stdout);
}

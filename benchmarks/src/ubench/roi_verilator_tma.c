/* boomcpp: the variant of roi_verilator.c with the software TMA dump in roi_end().  The 22 TACLeBench / LLVM
 * test-suite / BEEBS ports in benchmarks/bin/ were built with it (val_port/Makefile uses this file); every other
 * suite was built with roi_verilator.c. */
/* Verilator (BOOM/HTIF) ROI markers (out of line; see common.h).  Bodies are
 * the former ROI_BEGIN/ROI_END macros: enable HPM counters, snapshot the BOOM
 * TMA perf-counter MMIO device at ROI_BEGIN, dump (live - snapshot) at ROI_END
 * before the printf so the counter window matches the cycle window.
 *
 * 2026-09-17: roi_end() also READS the L1 TMA counters (snapshot and live)
 * over MMIO and prints the deltas itself, in the same block format the
 * device's Chisel printf uses, through HTIF stdout (the .log).  The
 * hardware printf goes to the simulator's stderr, which is gated by
 * +verbose and silently stops partway through long multi-threaded runs, so
 * the block was missing from long goldens.  Everything here happens after
 * the rdcycle that closes the ROI window, so ROI cycles/instret are
 * unaffected (verified: identical counts with and without it). */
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
/* L1 counter registers (64-bit), in the order the device's dump prints them */
#define TMA_L1_FIRST_OFFSET 0x008    /* cycles, instret, retiring, bad_speculation,
                                        frontend_bound, backend_bound,
                                        fetch_latency, fetch_bandwidth */
#define TMA_L1_NUM          8
#define TMA_READ_SELECT_OFFSET 0x380 /* W: 1 = read snapshot, 3 = read live, 0 = default */
/* Every constant this feature adds lives in section .roi_tma, which htif.ld
 * places inside roi_begin's pinned 512-byte slot (after its ~200 B of code): the runtime region
 * (0x80000000.., crt/libgloss/newlib data) stays byte-identical to images
 * built before this feature, so their RTL goldens remain valid (RTL cycles
 * depend on pre-ROI state; a 272-byte .rodata growth moved tb_h264_dec 2%). */
#define ROI_TMA_RO __attribute__((section(".roi_tma"), aligned(8)))
static const char tma_name_cycles[] ROI_TMA_RO = "cycles";
static const char tma_name_instret[] ROI_TMA_RO = "instret";
static const char tma_name_retiring[] ROI_TMA_RO = "retiring";
static const char tma_name_badspec[] ROI_TMA_RO = "bad_speculation";
static const char tma_name_frontend[] ROI_TMA_RO = "frontend_bound";
static const char tma_name_backend[] ROI_TMA_RO = "backend_bound";
static const char tma_name_fetchlat[] ROI_TMA_RO = "fetch_latency";
static const char tma_name_fetchbw[] ROI_TMA_RO = "fetch_bandwidth";
static const char *const tma_l1_names[TMA_L1_NUM] ROI_TMA_RO = {
    tma_name_cycles, tma_name_instret, tma_name_retiring, tma_name_badspec,
    tma_name_frontend, tma_name_backend, tma_name_fetchlat, tma_name_fetchbw };
static const char tma_fmt_header[] ROI_TMA_RO = "===== TMA PERFORMANCE COUNTERS =====\n";
static const char tma_fmt_line[]   ROI_TMA_RO = "%26s = %20lu\n";
static const char tma_fmt_footer[] ROI_TMA_RO = "====================================\n";

static inline uint64_t roi_rdcycle(void) { uint64_t x; __asm__ volatile("rdcycle %0" : "=r"(x)); return x; }
static inline uint64_t roi_rdinstret(void) { uint64_t x; __asm__ volatile("rdinstret %0" : "=r"(x)); return x; }
static inline void tma_write_ctl(uint64_t value)
{
    *(volatile uint64_t *)(TMA_MMIO_BASE + TMA_CTL_OFFSET) = value;
}
static inline void tma_write_select(uint64_t select)
{
    *(volatile uint64_t *)(TMA_MMIO_BASE + TMA_READ_SELECT_OFFSET) = select;
}
static inline void tma_read_l1(uint64_t select, uint64_t out[TMA_L1_NUM])
{
    int i;
    tma_write_select(select);
    for (i = 0; i < TMA_L1_NUM; i++)
        out[i] = *(volatile uint64_t *)(TMA_MMIO_BASE + TMA_L1_FIRST_OFFSET + 8 * i);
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
    uint64_t tma_snap[TMA_L1_NUM], tma_live[TMA_L1_NUM];
    uint64_t roi_mispredict_end, roi_dcache_miss_end;
    int i;
    tma_read_l1(3, tma_live);               /* live values, sampled right after the window closes */
    tma_read_l1(1, tma_snap);               /* snapshot taken at ROI_BEGIN */
    tma_write_select(0);                    /* restore the default read select */
    roi_mispredict_end = READ_CSR(hpmcounter3);
    roi_dcache_miss_end = READ_CSR(hpmcounter4);
    tma_write_ctl(TMA_CTL_DUMP);            /* hardware printf (stderr), kept for the .out */
    tma_write_ctl(TMA_CTL_RELEASE);
    printf("ROI stats:\n\tcycles=%lu\n\tinstret=%lu\n\tmispredicts=%lu\n\tdcache_misses=%lu\n",
           (unsigned long)(roi_cycle_end - roi_cycle_start),
           (unsigned long)(roi_inst_end - roi_inst_start),
           (unsigned long)(roi_mispredict_end - roi_mispredict_start),
           (unsigned long)(roi_dcache_miss_end - roi_dcache_miss_start));
    /* Software copy of the device's dump block (live - snapshot), same format
     * as the Chisel printf so tma_metrics.parse_rtl_tma_block reads either. */
    printf(tma_fmt_header);
    for (i = 0; i < TMA_L1_NUM; i++)
        printf(tma_fmt_line, tma_l1_names[i], (unsigned long)(tma_live[i] - tma_snap[i]));
    printf(tma_fmt_footer);
    fflush(stdout);
}

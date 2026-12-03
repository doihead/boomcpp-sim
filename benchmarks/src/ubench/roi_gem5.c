/* gem5 ROI markers (out of line; see common.h).  The linker scripts place
 * roi_begin and roi_end in fixed 512-byte slots so they sit at the same
 * addresses in the gem5 and Verilator images even though their bodies differ. */
#include <gem5/m5ops.h>

__attribute__((noinline)) void roi_begin(void)
{
    m5_work_begin(0, 0);
}

/* 2026-09-15: no m5_exit here any more.  gem5 runs on past the ROI so the
 * driver's post-ROI checksum/self-check line reaches the gem5 terminal
 * (system.terminal) and can be compared with the Verilator golden; the run
 * ends in _exit() (syscalls_nosemi.c -> m5_exit(code)).  ROI stats are
 * unaffected: the config dumps+resets at workend (first stats block). */
__attribute__((noinline)) void roi_end(void)
{
    m5_work_end(0, 0);
}

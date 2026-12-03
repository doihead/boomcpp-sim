/* port.h -- included by every val_port main.c (ROI driver).  Gives the
 * ROI markers (ubench common.h on the RISC-V targets, no-ops on HOST=1) and
 * the pinned stdio shim's checksum state.  Drivers keep the REAL printf:
 * port_io.h's macros are only injected (-include) into the program sources. */
#ifndef VP_PORT_H
#define VP_PORT_H
#include <stdio.h>
#include <stdint.h>
#ifdef VP_RISCV
#include "common.h"        /* ROI_BEGIN/ROI_END: roi_begin()/roi_end() */
#else
#define ROI_BEGIN() do {} while (0)
#define ROI_END()   do {} while (0)
#endif
extern uint64_t vp_hash;   /* FNV-1a 64 over everything the program "printed" */
void vp_io_reset(void);
/* the pristine program's main(), renamed by -Dmain=vp_main */
extern int vp_main();
#endif

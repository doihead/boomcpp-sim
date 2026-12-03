#pragma once
// Configuration constants for the FpPipeline model (BOOM v3 FpPipeline).
// Everything configuration-dependent in model.hh derives from this block.
namespace fpp {
// ---- BOOM parameters ----
constexpr int fpIssueWidth      = 2;    // issue.fp.width   (= number of FPUExeUnits)
constexpr int fpIssueEntries    = 32;   // issue.fp.entries
constexpr int fpDispatchWidth   = 4;    // issue.fp.dispatchWidth
constexpr int memWidth          = 2;    // issue.mem.width  (= number of ll_wports)
constexpr int numFpPhysRegs     = 128;  // numFpPhysRegisters
constexpr int maxBrCount        = 20;   // maxBrCount (br_mask width)
constexpr int dfmaLatency       = 4;    // FPU pipeline depth (FPUExeUnit / FPUUnit)
// ---- derived as in the Chisel ----
constexpr int numLlPorts        = memWidth;
constexpr int numWakeupPorts    = fpIssueWidth + numLlPorts;
constexpr int f2iQueueEntries   = dfmaLatency + 10;   // FPUExeUnit queue
constexpr int fpSdqEntries      = 3;                  // FPUExeUnit fp_sdq
constexpr int fdivUnit          = 0;                  // hasFdiv = usingFDivSqrt && (w==0)
constexpr int fpiuUnit          = 0;                  // hasFpiu = (w==0)
static_assert((numFpPhysRegs & (numFpPhysRegs - 1)) == 0, "phys reg count must be a power of 2");
constexpr unsigned pregMask     = numFpPhysRegs - 1;
// FU codes (FUConstants)
constexpr unsigned FU_FPU = 64, FU_FDV = 128, FU_F2I = 512;
constexpr unsigned fuTypesMask = 0x3FF;
}

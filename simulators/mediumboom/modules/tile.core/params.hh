// BoomCore configuration constants (one place; gen/vgen.py reads the `constexpr int name = value;` lines too).
// Instance: MediumBoomV3 (WithNMediumBooms).  A conversion to another configuration edits this block and
// re-runs gen/vgen_sched.py (which re-derives the glue, lane tables and widths from rtl/verilog/BoomCore.sv).
#pragma once
#include <cstdint>
namespace boomcore_params {
constexpr int decodeWidth = 2;          // coreWidth: decode/rename/dispatch/commit lanes
constexpr int maxBrCount = 12;          // branch tags (BranchMaskGenerationLogic)
constexpr int numIssueQueues = 3;       // issueParams order: mem, int, fp (BasicDispatcher)
constexpr int nPMPs = 8;
constexpr int nPerfCounters = 16;
// derived
constexpr uint64_t brMaskFull = (maxBrCount >= 64) ? ~0ULL : ((1ULL << maxBrCount) - 1);
// iq_type of each dispatcher queue (IQT_MEM=2, IQT_INT=1, IQT_FP=4), in issueParams order
constexpr uint64_t dispatchIqType[numIssueQueues] = {2, 1, 4};
}

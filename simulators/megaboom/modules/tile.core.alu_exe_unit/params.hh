#pragma once
// Configuration constants for ALUExeUnit (MediumBoomV3 "mega" instance ALUExeUnit_2).
// Named after the Chisel parameters they come from; everything else is derived.
#include <cstdint>
namespace aluexe_params {
// BoomCoreParams / frontend
constexpr unsigned fetchWidth     = 8;
constexpr unsigned frontendBanks  = 2;   // nBanks
constexpr unsigned coreInstBytes  = 2;   // RVC
constexpr unsigned numRobEntries  = 128;
constexpr unsigned maxBrCount     = 20;
constexpr unsigned intToFpLatency = 2;
constexpr unsigned imulLatency    = 3;
// ALUExeUnit constructor arguments for this instance
constexpr bool hasMul = false;

// ---- derived (as in the Chisel) ----
constexpr unsigned log2Ceil(unsigned x) { unsigned r = 0; while ((1u << r) < x) ++r; return r; }
constexpr unsigned fetchBytes      = fetchWidth * coreInstBytes;
constexpr unsigned bankBytes       = fetchBytes / frontendBanks;
constexpr unsigned robAddrSz       = log2Ceil(numRobEntries);
constexpr unsigned numBypassStages = hasMul ? 3 : 1;           // execution-unit.scala numBypassStages
constexpr unsigned queueEntries    = intToFpLatency + 10;       // BranchKillableQueue entries
constexpr unsigned queuePtrBits    = log2Ceil(queueEntries);
}  // namespace aluexe_params

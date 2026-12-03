#pragma once
#include <cstdint>
// Configuration of the int IssueUnitCollapsing instance (all config constants live here).
namespace iq2 {
constexpr int numIssueSlots  = 40;   // issueParams(int).numEntries
constexpr int dispatchWidth  = 4;    // issueParams(int).dispatchWidth
constexpr int issueWidth     = 4;    // issueParams(int).issueWidth
constexpr int numWakeupPorts = 10;   // int wakeup ports seen by the int IQ
constexpr int memWidth       = 2;    // issueParams(mem).issueWidth -> spec_ld_wakeup lanes
constexpr int maxBrCount     = 20;   // br_mask width
constexpr int maxShift       = dispatchWidth;
// io_fu_types(w) inputs that the parent ties to a constant and firtool folded away (port absent):
// lane 1 = ALU|CSR unit (FU_ALU=1, FU_CSR=32 -> {fu_code[5], fu_code[0]} in the Verilog).
constexpr bool     fuTypeIsConst[issueWidth] = {false, true, false, false};
constexpr uint64_t fuTypeConst[issueWidth]   = {0, 0x21, 0, 0};
}
// Port lane enumerations (port names are static); counts are checked against the constants above.
#define IQ2_DIS_LANES(X) X(0) X(1) X(2) X(3)
#define IQ2_ISS_LANES(X) X(0) X(1) X(2) X(3)
#define IQ2_FU_LANES(X)  X(0) X(2) X(3)
#define IQ2_WAKEUP_LANES(X) X(0) X(1) X(2) X(3) X(4) X(5) X(6) X(7) X(8) X(9)
#define IQ2_SPEC_LANES(X) X(0) X(1)

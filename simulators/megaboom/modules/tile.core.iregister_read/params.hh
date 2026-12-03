// Configuration of this RegisterRead instance (BOOM integer register read; mega config).
// Everything lane/port-count related in model.hh and gendec.py is derived from these constants.
#pragma once
namespace rr_params {
// --- BOOM parameters (named after the Chisel parameters they come from) ---
constexpr int memIssueWidth       = 2;    // issueParams(IQT_MEM).issueWidth  (memWidth)
constexpr int intIssueWidth       = 4;    // issueParams(IQT_INT).issueWidth
constexpr int numIntPhysRegisters = 128;
constexpr int maxBrCount          = 20;
constexpr bool usingFPU           = true;
constexpr int imulLatency         = 3;    // PipelinedMulUnit latency = numBypassStages of an ALU+Mul unit

// --- derived exactly as execution-units.scala builds the integer exe units ---
// lanes 0..memIssueWidth-1: mem units (hasAlu=false, hasMem=true);
// then intIssueWidth ALU units, unit w has jmp=is_nth(0) csr=is_nth(1) mul=is_nth(2) div=is_nth(3) ifpu=is_nth(4).
constexpr int numLanes     = memIssueWidth + intIssueWidth;   // = num read ports / 2 = exe_reqs count
constexpr int numReadPorts = 2 * numLanes;
enum Unit : unsigned { U_JMP = 1, U_MEM = 2, U_MULD = 4, U_CSR = 8, U_IFPU = 16 };  // ALU always present (AluRRdDecode)
constexpr unsigned lane_units(int l) {
  if (l < memIssueWidth) return U_MEM;
  const int w = l - memIssueWidth;
  auto nth = [&](int n) { return w == n % intIssueWidth; };
  return (nth(0) ? U_JMP : 0) | (nth(1) ? U_CSR : 0) | ((nth(2) || nth(3)) ? U_MULD : 0) | ((nth(4) && usingFPU) ? U_IFPU : 0);
}
constexpr bool lane_has_mul(int l) { return l >= memIssueWidth && (l - memIssueWidth) == 2 % intIssueWidth; }
// bypass ports: sum of numBypassStages of the ALU units (ALU+Mul: imulLatency, ALU: 1)
constexpr int num_bypass_ports() {
  int n = 0;
  for (int l = memIssueWidth; l < numLanes; l++) n += lane_has_mul(l) ? imulLatency : 1;
  return n;
}
constexpr int numBypassPorts = num_bypass_ports();
}

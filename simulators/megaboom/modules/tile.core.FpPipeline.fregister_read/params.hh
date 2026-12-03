#pragma once
// Configuration constants for RegisterRead (FP pipeline instance), mega config.
// Everything lane/width related in model.hh derives from this block.
namespace rr_params {
constexpr int issueWidth = 2;          // issue.fp.width: lanes of io_iss_uops / io_exe_reqs
constexpr int numReadPortsPerLane = 3; // FP uops read rs1, rs2, rs3
constexpr int maxBrCount = 20;         // width of br_mask
constexpr int numRegisterReadPorts = issueWidth * numReadPortsPerLane;
}
// Expands F(lane) for every lane 0..issueWidth-1 (port names are flat, so lanes are
// enumerated once here to build member-pointer tables; keep in sync with issueWidth).
#define RR_FOR_LANES(F) F(0) F(1)
// Expands F(port) for every register-file read port 0..numRegisterReadPorts-1.
#define RR_FOR_RPORTS(F) F(0) F(1) F(2) F(3) F(4) F(5)
#define RR_COUNT1(x) +1
static_assert(0 RR_FOR_LANES(RR_COUNT1) == rr_params::issueWidth, "RR_FOR_LANES must list issueWidth lanes");
static_assert(0 RR_FOR_RPORTS(RR_COUNT1) == rr_params::numRegisterReadPorts, "RR_FOR_RPORTS must list all read ports");
#undef RR_COUNT1

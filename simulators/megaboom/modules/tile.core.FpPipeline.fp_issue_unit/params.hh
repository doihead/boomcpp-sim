#pragma once
#include <cstdint>

// Configuration constants for IssueUnitCollapsing (fp issue queue), named after
// the Chisel parameters they come from. A conversion to another configuration
// should only need edits here (plus the port-struct lane names, if lanes change).
namespace iuc_params {
constexpr int numIssueSlots = 32;     // issueParams(fp).numEntries
constexpr int issueWidth = 2;         // issueParams(fp).issueWidth
constexpr int dispatchWidth = 4;      // issueParams(fp).dispatchWidth (= coreWidth / decodeWidth)
constexpr int numWakeupPorts = 4;     // FpPipeline wakeup ports into the fp issue unit
constexpr int maxBrCount = 20;        // br_mask width
// io.fu_types(w): lane 0 is an input port; lanes the elaborator constant-folded
// (the FDiv/FSqrt unit advertises FU_FDV) carry their constant here.
constexpr uint64_t FU_FDV = 1u << 6;
constexpr uint64_t fuTypesConst[issueWidth] = {0, FU_FDV};
constexpr bool fuTypesIsPort[issueWidth] = {true, false};
}  // namespace iuc_params

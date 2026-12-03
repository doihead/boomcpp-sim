#pragma once
#include <cstdint>

// Configuration constants for IssueUnitCollapsing (fp issue queue), named after
// the Chisel parameters they come from. A conversion to another configuration
// should only need edits here (lane strides are derived from the port struct layout).
namespace iuc_params {
constexpr int numIssueSlots = 16;     // issueParams(fp).numEntries
constexpr int issueWidth = 1;         // issueParams(fp).issueWidth
constexpr int dispatchWidth = 2;      // issueParams(fp).dispatchWidth (= coreWidth / decodeWidth)
constexpr int numWakeupPorts = 2;     // FpPipeline wakeup ports into the fp issue unit
constexpr int maxBrCount = 12;        // br_mask width
// io.fu_types(w): lane 0 is an input port; lanes the elaborator constant-folded
// (the FDiv/FSqrt unit advertises FU_FDV) carry their constant here.
constexpr uint64_t FU_FDV = 1u << 6;
constexpr uint64_t fuTypesConst[issueWidth] = {0};
constexpr bool fuTypesIsPort[issueWidth] = {true};
}  // namespace iuc_params

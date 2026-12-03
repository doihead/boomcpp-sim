#pragma once
// Configuration constants of the Rob instance (MegaBoomV3). Everything else in model.hh derives from these.
namespace rob_params {
constexpr int coreWidth     = 4;    // decodeWidth
constexpr int numRobEntries = 128;
constexpr int maxBrCount    = 20;   // br_mask width
constexpr int icBlockBytes  = 64;   // AlignPCToBoundary for the dispatch-exception badvaddr
}  // namespace rob_params

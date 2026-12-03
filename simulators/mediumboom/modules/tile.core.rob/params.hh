#pragma once
// Configuration constants of the Rob instance (MediumBoomV3). Everything else in model.hh derives from these.
namespace rob_params {
constexpr int coreWidth     = 2;    // decodeWidth
constexpr int numRobEntries = 64;
constexpr int maxBrCount    = 12;   // br_mask width
constexpr int icBlockBytes  = 64;   // AlignPCToBoundary for the dispatch-exception badvaddr
}  // namespace rob_params

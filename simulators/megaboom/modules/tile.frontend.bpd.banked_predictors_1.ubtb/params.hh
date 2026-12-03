#pragma once
// Configuration constants (BOOM / FAMicroBTB parameters). Edit here for another config.
namespace ubtb_params {
constexpr int log2c(int x) { int r = 0; while ((1 << r) < x) r++; return r; }
constexpr int fetchWidth        = 8;   // BoomCoreParams.fetchWidth
constexpr int nBanks            = 2;   // frontendBanks
constexpr int vaddrBitsExtended = 40;
constexpr int nWays             = 16;  // BoomFAMicroBTBParams.nWays
constexpr int offsetSz          = 13;  // BoomFAMicroBTBParams.offsetSz
}

#pragma once
// Configuration constants (MegaBoomV3).  Everything else in model.hh derives from these.
#include <cstdint>
namespace cbpb {
constexpr int log2c(uint64_t v) { return v <= 1 ? 0 : 1 + log2c((v + 1) / 2); }
constexpr int vaddrBits     = 40;
constexpr int fetchWidth    = 8;
constexpr int frontendBanks = 2;     // nBanks
constexpr int fetchBytes    = 16;    // icache.fetchBytes
constexpr int bankWidth     = fetchWidth / frontendBanks;
constexpr int fetchIdxShift = log2c(fetchBytes);          // fetchIdx(addr) = addr >> log2Ceil(fetchBytes)
constexpr int fetchIdxBits  = vaddrBits - fetchIdxShift;
// sub-predictor geometry (TAGE-L config-mixins)
constexpr int ubtbNWays     = 16;
constexpr int bimNSets      = 2048;
constexpr int btbNSets      = 128;
constexpr int btbNWays      = 2;
constexpr int btbTagBits    = fetchIdxBits - log2c(btbNSets);
constexpr int loopNSets     = 16;
}

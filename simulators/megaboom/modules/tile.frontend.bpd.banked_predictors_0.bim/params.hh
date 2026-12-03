#pragma once
#include <cstdint>
// Configuration constants (MediumBoomV3 "mega" instance). Edit here to retarget.
namespace bim_params {
constexpr int fetchWidth = 8;          // BoomCoreParams.fetchWidth
constexpr int nBanks = 2;              // frontendBanks
constexpr int coreInstBytes = 2;       // RVC enabled
constexpr int bimNSets = 2048;         // BIMParams.nSets
constexpr int bimNWrBypassEntries = 2; // BIMParams.nWrBypassEntries

constexpr int log2c(int x) { int r = 0; while ((1 << r) < x) r++; return r; }
constexpr int bankWidth = fetchWidth / nBanks;
constexpr int fetchBytes = fetchWidth * coreInstBytes;
constexpr int fetchIdxShift = log2c(fetchBytes);  // fetchIdx(addr) = addr >> log2Ceil(fetchBytes)
constexpr int idxBits = log2c(bimNSets);
constexpr uint32_t idxMask = bimNSets - 1;
static_assert(bankWidth * 2 <= 8, "row packed in uint8_t");
static_assert(bimNWrBypassEntries == 2, "wrbypass enq ptr modelled as 1 bit");
}

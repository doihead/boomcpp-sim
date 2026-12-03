#pragma once
#include <cstdint>
// Configuration constants (medium_v2). Edit this block for another configuration.
namespace loopbank_params {
constexpr int fetchWidth    = 4;
constexpr int nBanks        = 1;   // frontendBanks
constexpr int fetchBytes    = 8;   // icache.fetchBytes
constexpr int vaddrBits     = 40;
// LoopBranchPredictorBank Chisel params
constexpr int nSets         = 16;
constexpr int tagSz         = 10;
constexpr int nConfBits     = 3;
constexpr int nCtrBits      = 10;
constexpr int nAgeBits      = 3;

constexpr int log2c(int x) { int r = 0; while ((1 << r) < x) r++; return r; }
constexpr int bankWidth     = fetchWidth / nBanks;           // columns
constexpr int idxShift      = log2c(fetchBytes);             // fetchIdx(pc) = pc >> log2(fetchBytes)
constexpr int idxBits       = vaddrBits - idxShift;
constexpr int setBits       = log2c(nSets);
constexpr uint64_t idxMask  = (1ull << idxBits) - 1;
constexpr uint32_t setMask  = nSets - 1;
constexpr uint32_t tagMask  = (1u << tagSz) - 1;
constexpr uint32_t ctrMask  = (1u << nCtrBits) - 1;
constexpr uint8_t  confMax  = (1u << nConfBits) - 1;
constexpr uint8_t  ageMax   = (1u << nAgeBits) - 1;
static_assert(bankWidth * nCtrBits <= 64, "meta assumed to fit in one word");
}

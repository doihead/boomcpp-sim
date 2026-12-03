#pragma once
// Configuration constants for the BranchPredictor model (BOOM v3, MegaBoomV3).
// Everything else in model.hh is derived from these, the way the Chisel derives it.
namespace bpd_params {
constexpr int log2c(int x) { return x <= 1 ? 0 : 1 + log2c((x + 1) / 2); }

constexpr int fetchWidth = 8;        // instructions (16-bit parcels) per fetch packet
constexpr int nBanks = 2;            // frontendBanks
constexpr int coreInstBytes = 2;     // RVC
constexpr int vaddrBits = 40;
constexpr int icacheBlockBytes = 64;  // cacheParams.blockBytes

constexpr int bankWidth = fetchWidth / nBanks;          // lanes per predictor bank
constexpr int bankBytes = bankWidth * coreInstBytes;    // bytes covered by one bank
constexpr int fetchBytes = fetchWidth * coreInstBytes;
constexpr int fetchIdxShift = log2c(fetchBytes);        // fetchIdx(addr) = addr >> log2(fetchBytes)
constexpr int bankOffBits = log2c(bankBytes);           // bankAlign
constexpr int numChunks = icacheBlockBytes / bankBytes;  // banks per icache block
constexpr int idxBits = vaddrBits - fetchIdxShift;      // width of s1_idx / update idx

// FAMicroBTB
constexpr int ubtbWays = 16;
constexpr int ubtbOffsetSz = 13;
// BIM
constexpr int bimSets = 2048;
// BTB
constexpr int btbSets = 128;
constexpr int btbWays = 2;
constexpr int btbOffsetSz = 13;
constexpr int btbTagBits = idxBits - log2c(btbSets);
// TAGE: {nRows, histLen, tagSz}
constexpr int tageNTables = 6;
constexpr int tageCfg[tageNTables][3] = {{128, 2, 7}, {128, 4, 7}, {256, 8, 8}, {256, 16, 8}, {128, 32, 9}, {128, 64, 9}};
constexpr int tageMaxRows = 256;
constexpr int tageUBitPeriodLog = 11;
// TAGE meta field widths
constexpr int tageProvBits = log2c(tageNTables);
// Loop
constexpr int loopSets = 16;
constexpr int loopTagBits = 10;
constexpr int loopCntBits = 10;

}  // namespace bpd_params

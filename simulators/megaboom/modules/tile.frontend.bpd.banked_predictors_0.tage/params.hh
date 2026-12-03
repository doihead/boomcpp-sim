#pragma once
// All configuration constants for TageBranchPredictorBank (MediumBoomV3 "mega" instance).
namespace tagebank {
// BOOM core params
constexpr unsigned fetchWidth = 8;
constexpr unsigned coreInstBytes = 2;      // RVC
constexpr unsigned nBanks = 2;             // frontendBanks
constexpr unsigned globalHistoryLength = 64;
// BoomTageParams
constexpr unsigned tageNTables = 6;
constexpr unsigned tableInfo[tageNTables][3] = {  // nSets, histLen, tagSz
    {128, 2, 7}, {128, 4, 7}, {256, 8, 8}, {256, 16, 8}, {128, 32, 9}, {128, 64, 9}};
constexpr unsigned uBitPeriod = 2048;
constexpr unsigned nWrBypassEntries = 2;
// derived
constexpr unsigned clog2(unsigned x) { return x <= 1 ? 0 : 1 + clog2((x + 1) / 2); }
constexpr unsigned fetchBytes = fetchWidth * coreInstBytes;
constexpr unsigned fetchIdxShift = clog2(fetchBytes);  // fetchIdx(addr) = addr >> log2(fetchBytes)
constexpr unsigned bankWidth = fetchWidth / nBanks;
constexpr unsigned logUBitPeriod = clog2(uBitPeriod);
constexpr unsigned tableIdxBits = clog2(tageNTables);
}  // namespace tagebank

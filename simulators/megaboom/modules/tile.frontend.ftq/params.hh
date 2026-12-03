#pragma once
// Configuration constants for FetchTargetQueue (MediumBoomV3 "mega" configuration).
// Everything else in model.hh is derived from these, the way the Chisel does.
#include <cstdint>
namespace ftq_params {
constexpr unsigned fetchWidth = 8;          // fetchWidth
constexpr unsigned coreWidth = 4;           // decodeWidth (io.debug_ftq_idx lanes)
constexpr unsigned nBanks = 2;              // frontendBanks
constexpr unsigned ftqEntries = 40;         // ftqEntries
constexpr unsigned nRasEntries = 32;        // nRasEntries
constexpr unsigned fetchBytes = 16;         // icache.fetchBytes
constexpr unsigned cacheBlockBytes = 64;    // icache block size
constexpr unsigned vaddrBitsExtended = 40;  // vaddrBitsExtended

constexpr unsigned log2c(unsigned x) { unsigned r = 0; while ((1u << r) < x) ++r; return r; }
constexpr unsigned bankWidth = fetchWidth / nBanks;
constexpr unsigned bankBytes = fetchBytes / nBanks;
constexpr unsigned ftqIdxBits = log2c(ftqEntries);
constexpr unsigned ftqIdxMask = (1u << ftqIdxBits) - 1;
constexpr unsigned memDepth = 1u << ftqIdxBits;  // addressable range of a log2 index
constexpr unsigned rasIdxMask = nRasEntries - 1;
constexpr unsigned fetchMask = (1u << fetchWidth) - 1;
constexpr unsigned bankMask = (1u << bankWidth) - 1;
constexpr unsigned cfiIdxMask = fetchWidth - 1;
constexpr uint64_t pcMask = (1ull << vaddrBitsExtended) - 1;
}  // namespace ftq_params

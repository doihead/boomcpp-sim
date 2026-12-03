#pragma once
// Configuration constants for FetchTargetQueue (medium_v2 configuration).
// Everything else in model.hh is derived from these, the way the Chisel does.
#include <cstdint>
namespace ftq_params {
constexpr unsigned fetchWidth = 4;          // fetchWidth
constexpr unsigned coreWidth = 2;           // decodeWidth (io.debug_ftq_idx lanes)
constexpr unsigned nBanks = 1;              // frontendBanks
constexpr unsigned ftqEntries = 32;         // ftqEntries
constexpr unsigned nRasEntries = 32;        // nRasEntries
constexpr unsigned fetchBytes = 8;         // icache.fetchBytes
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
// Port lane lists (must have coreWidth / nBanks entries; checked by static_asserts in model.hh).
#define FTQ_CORE_LANES(X) X(0) X(1)
#define FTQ_BANK_LANES(X) X(0)

#pragma once
// Configuration constants for DecodeUnit (MediumBoomV3 "mega"), named after the Chisel parameters.
#include <cstdint>
namespace decode_params {
constexpr unsigned log2Up(unsigned n) { return n <= 1 ? 1 : 32 - __builtin_clz(n - 1); }
constexpr unsigned ftqEntries = 40;
constexpr unsigned ftqIdxBits = log2Up(ftqEntries);   // log2Ceil(ftqSz)
constexpr uint64_t ftqIdxMask = (1ull << ftqIdxBits) - 1;
}  // namespace decode_params

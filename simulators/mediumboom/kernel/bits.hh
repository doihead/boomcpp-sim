// Bit-packed record helpers.  Records are little-endian bit streams: bit i of
// the record is bit (i % 8) of byte (i / 8).  Fields are LSB-first.
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <array>

namespace boomcpp {

inline uint64_t get_bits(const uint8_t* rec, size_t off, unsigned width) {
    // width <= 64
    uint64_t v = 0;
    size_t byte = off >> 3; unsigned shift = off & 7;
    // read up to 9 bytes
    unsigned need = (shift + width + 7) >> 3;
    uint64_t lo = 0; uint8_t hi = 0;
    unsigned n = need > 8 ? 8 : need;
    std::memcpy(&lo, rec + byte, n);
    if (need > 8) hi = rec[byte + 8];
    v = lo >> shift;
    if (shift && need > 8) v |= (uint64_t)hi << (64 - shift);
    if (width < 64) v &= ((uint64_t)1 << width) - 1;
    return v;
}

inline void set_bits(uint8_t* rec, size_t off, unsigned width, uint64_t v) {
    // width <= 64; bits beyond width are ignored
    if (width < 64) v &= ((uint64_t)1 << width) - 1;
    for (unsigned i = 0; i < width;) {
        size_t byte = (off + i) >> 3; unsigned shift = (off + i) & 7;
        unsigned take = 8 - shift; if (take > width - i) take = width - i;
        uint8_t mask = (uint8_t)(((1u << take) - 1) << shift);
        rec[byte] = (uint8_t)((rec[byte] & ~mask) | ((uint8_t)((v >> i) << shift) & mask));
        i += take;
    }
}

// Wide fields (> 64 bits) are std::array<uint64_t, N>, word 0 = LSBs.
template <size_t N>
inline void get_wide(const uint8_t* rec, size_t off, unsigned width, std::array<uint64_t, N>& out) {
    for (size_t w = 0; w < N; ++w) {
        unsigned take = width - 64 * w > 64 ? 64 : width - 64 * w;
        out[w] = take ? get_bits(rec, off + 64 * w, take) : 0;
    }
}
template <size_t N>
inline void set_wide(uint8_t* rec, size_t off, unsigned width, const std::array<uint64_t, N>& in) {
    for (size_t w = 0; w < N; ++w) {
        unsigned take = width - 64 * w > 64 ? 64 : width - 64 * w;
        if (take) set_bits(rec, off + 64 * w, take, in[w]);
    }
}

struct PortDesc { const char* name; uint32_t offset; uint32_t width; bool is_input; };

} // namespace boomcpp

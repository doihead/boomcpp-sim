// Fixed-size block copy between two port structs (generated glue: modules/tile.core/gen/vgen_sched.py block moves,
// modules/tile/gen/split_wiring.py feeds).  N is a compile-time multiple of 8 and the two blocks never overlap, so the
// copy is emitted inline as straight-line 512-bit loads/stores instead of a call into libc's memcpy, whose size dispatch
// and call overhead dominate for the 24..700-byte moves the glue does ~170 times a cycle.  Exact: a byte-for-byte copy,
// same as std::memcpy.  Without AVX-512 it is std::memcpy.
// The tail (N % 64 bytes) is a masked 512-bit load/store pair (BOOMCPP_COPY_TAIL 0, the default); the alternatives (1: plain
// 64-bit words, 2: 256/128-bit pieces then a word) measured the same within noise on tb_filterbank (iteration 36), so the
// masked form is kept; the macro stays so that the choice can be re-measured without editing the generated glue.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#if defined(__AVX512F__) && defined(__AVX512BW__)
#include <immintrin.h>
#endif
#ifndef BOOMCPP_COPY_TAIL
#define BOOMCPP_COPY_TAIL 0
#endif
namespace boomcpp {
template <size_t N> static inline void copy_words(void* dst, const void* src) {
    static_assert(N % 8 == 0, "block moves are whole 64-bit words");
#if defined(__AVX512F__) && defined(__AVX512BW__)
    char* d = static_cast<char*>(dst); const char* s = static_cast<const char*>(src);
    size_t i = 0;
    for (; i + 64 <= N; i += 64) _mm512_storeu_si512(reinterpret_cast<void*>(d + i), _mm512_loadu_si512(reinterpret_cast<const void*>(s + i)));
    if constexpr (N % 64 != 0) {
#if BOOMCPP_COPY_TAIL == 0
        constexpr __mmask8 m = static_cast<__mmask8>((1u << ((N % 64) / 8)) - 1);
        _mm512_mask_storeu_epi64(reinterpret_cast<void*>(d + i), m, _mm512_maskz_loadu_epi64(m, reinterpret_cast<const void*>(s + i)));
#elif BOOMCPP_COPY_TAIL == 1
        for (size_t k = 0; k < (N % 64) / 8; ++k) { uint64_t w; std::memcpy(&w, s + i + 8 * k, 8); std::memcpy(d + i + 8 * k, &w, 8); }
#else
        if constexpr ((N % 64) >= 32) { _mm256_storeu_si256(reinterpret_cast<__m256i*>(d + i), _mm256_loadu_si256(reinterpret_cast<const __m256i*>(s + i))); i += 32; }
        if constexpr ((N % 32) >= 16) { _mm_storeu_si128(reinterpret_cast<__m128i*>(d + i), _mm_loadu_si128(reinterpret_cast<const __m128i*>(s + i))); i += 16; }
        if constexpr ((N % 16) >= 8) { uint64_t w; std::memcpy(&w, s + i, 8); std::memcpy(d + i, &w, 8); }
#endif
    }
#else
    std::memcpy(dst, src, N);
#endif
}
// Equality of two N-byte blocks (N a compile-time multiple of 8), inline like copy_words: used by the runner for its
// harness <-> SoC input compare instead of a libc memcmp call.  Exact: byte-for-byte equality.
template <size_t N> static inline bool equal_words(const void* a, const void* b) {
    static_assert(N % 8 == 0, "whole 64-bit words");
#if defined(__AVX512F__) && defined(__AVX512BW__)
    const char* x = static_cast<const char*>(a); const char* y = static_cast<const char*>(b);
    size_t i = 0; __mmask8 ne = 0;
    for (; i + 64 <= N; i += 64) ne |= _mm512_cmpneq_epi64_mask(_mm512_loadu_si512(reinterpret_cast<const void*>(x + i)), _mm512_loadu_si512(reinterpret_cast<const void*>(y + i)));
    if constexpr (N % 64 != 0) {
        constexpr __mmask8 m = static_cast<__mmask8>((1u << ((N % 64) / 8)) - 1);
        ne |= _mm512_mask_cmpneq_epi64_mask(m, _mm512_maskz_loadu_epi64(m, reinterpret_cast<const void*>(x + i)), _mm512_maskz_loadu_epi64(m, reinterpret_cast<const void*>(y + i)));
    }
    return ne == 0;
#else
    return std::memcmp(a, b, N) == 0;
#endif
}
// Runtime-length variants (iteration 67): the same inline 512-bit loads/stores for copies, compares and clears whose
// length is only fixed at init (register-read lane runs, the L2's state image, the BPD's pipeline snapshots) or is a
// compile-time constant gcc still turned into a libc call (struct copies / memcmp of 300-4,500 bytes).  Whole 64-byte
// chunks, then one byte-masked chunk for the tail, so any n works.  Exact: byte-for-byte, as std::memcpy / memcmp / memset.
static inline void copy_bytes(void* dst, const void* src, size_t n) {
#if defined(__AVX512F__) && defined(__AVX512BW__)
    char* d = static_cast<char*>(dst); const char* s = static_cast<const char*>(src);
    size_t i = 0;
    for (; i + 64 <= n; i += 64) _mm512_storeu_si512(reinterpret_cast<void*>(d + i), _mm512_loadu_si512(reinterpret_cast<const void*>(s + i)));
    if (i < n) { const __mmask64 m = (~0ull) >> (64 - (n - i)); _mm512_mask_storeu_epi8(reinterpret_cast<void*>(d + i), m, _mm512_maskz_loadu_epi8(m, reinterpret_cast<const void*>(s + i))); }
#else
    std::memcpy(dst, src, n);
#endif
}
static inline bool equal_bytes(const void* a, const void* b, size_t n) {
#if defined(__AVX512F__) && defined(__AVX512BW__)
    const char* x = static_cast<const char*>(a); const char* y = static_cast<const char*>(b);
    size_t i = 0; __mmask64 ne = 0;
    for (; i + 64 <= n; i += 64) ne |= _mm512_cmpneq_epi8_mask(_mm512_loadu_si512(reinterpret_cast<const void*>(x + i)), _mm512_loadu_si512(reinterpret_cast<const void*>(y + i)));
    if (i < n) { const __mmask64 m = (~0ull) >> (64 - (n - i)); ne |= _mm512_mask_cmpneq_epi8_mask(m, _mm512_maskz_loadu_epi8(m, reinterpret_cast<const void*>(x + i)), _mm512_maskz_loadu_epi8(m, reinterpret_cast<const void*>(y + i))); }
    return ne == 0;
#else
    return std::memcmp(a, b, n) == 0;
#endif
}
template <size_t N> static inline void zero_words(void* dst) {
    static_assert(N % 8 == 0, "whole 64-bit words");
#if defined(__AVX512F__) && defined(__AVX512BW__)
    char* d = static_cast<char*>(dst); size_t i = 0; const __m512i z = _mm512_setzero_si512();
    for (; i + 64 <= N; i += 64) _mm512_storeu_si512(reinterpret_cast<void*>(d + i), z);
    if constexpr (N % 64 != 0) { constexpr __mmask8 m = static_cast<__mmask8>((1u << ((N % 64) / 8)) - 1); _mm512_mask_storeu_epi64(reinterpret_cast<void*>(d + i), m, z); }
#else
    std::memset(dst, 0, N);
#endif
}
} // namespace boomcpp

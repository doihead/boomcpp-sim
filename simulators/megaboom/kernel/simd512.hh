// simd512.hh -- the few 512-bit vector operations the module models use, with a portable scalar fallback.
//
// On an AVX-512 host (-march=native on Zen 4 / Sapphire Rapids: F, BW, VBMI available) every function below is a
// zero-cost forwarding wrapper around the matching intrinsic, so the generated code is unchanged.  Elsewhere the same
// names are implemented in plain C++ on 64-byte structs, so the simulator still BUILDS and is bit-exact (the lockstep
// check exercises both paths), only slower.  Models must use these wrappers, never <immintrin.h> names directly, unless
// they guard them with #if BC_HAVE_AVX512 and provide an #else path (2026-10-11, portability requirement).
#pragma once
#include <cstdint>
#include <cstring>
#include <immintrin.h>

#if defined(__AVX512F__) && defined(__AVX512BW__) && defined(__AVX512VBMI__)
#define BC_HAVE_AVX512 1
#else
#define BC_HAVE_AVX512 0
#endif

namespace bc {

#if BC_HAVE_AVX512
using v512 = __m512i; using v256 = __m256i; using v128 = __m128i;
using mask64 = __mmask64; using mask16 = __mmask16;
static inline v512 load512(const void* p) { return _mm512_load_si512(p); }
static inline void store512(void* p, v512 v) { _mm512_store_si512(p, v); }
static inline v512 setzero512() { return _mm512_setzero_si512(); }
static inline v512 set1_epi8(char x) { return _mm512_set1_epi8(x); }
static inline v512 set1_epi32(int x) { return _mm512_set1_epi32(x); }
static inline v512 and512(v512 a, v512 b) { return _mm512_and_si512(a, b); }
static inline mask64 cmpeq_epi8_mask(v512 a, v512 b) { return _mm512_cmpeq_epi8_mask(a, b); }
static inline mask16 test_epi32_mask(v512 a, v512 b) { return _mm512_test_epi32_mask(a, b); }
static inline v512 mask_add_epi8(v512 src, mask64 k, v512 a, v512 b) { return _mm512_mask_add_epi8(src, k, a, b); }
static inline v512 permutexvar_epi8(v512 idx, v512 a) { return _mm512_permutexvar_epi8(idx, a); }
static inline v512 permutex2var_epi16(v512 a, v512 idx, v512 b) { return _mm512_permutex2var_epi16(a, idx, b); }
static inline v512 permutex2var_epi32(v512 a, v512 idx, v512 b) { return _mm512_permutex2var_epi32(a, idx, b); }
static inline v512 cvtepu8_epi16(v256 a) { return _mm512_cvtepu8_epi16(a); }
static inline v512 cvtepu8_epi32(v128 a) { return _mm512_cvtepu8_epi32(a); }
static inline v256 cast512_256(v512 a) { return _mm512_castsi512_si256(a); }
static inline v128 cast512_128(v512 a) { return _mm512_castsi512_si128(a); }
static inline v256 extract_hi256(v512 a) { return _mm512_extracti64x4_epi64(a, 1); }
template <int I> static inline v128 extract128(v512 a) { return _mm512_extracti32x4_epi32(a, I); }
static inline v512 mask_blend_epi32(mask16 k, v512 a, v512 b) { return _mm512_mask_blend_epi32(k, a, b); }
// iota 63..0 per byte (the _mm512_set_epi8(63, 62, ..., 0) constant)
static inline v512 iota_epi8() {
  return _mm512_set_epi8(63,62,61,60,59,58,57,56,55,54,53,52,51,50,49,48,47,46,45,44,43,42,41,40,39,38,37,36,35,34,33,32,
                         31,30,29,28,27,26,25,24,23,22,21,20,19,18,17,16,15,14,13,12,11,10,9,8,7,6,5,4,3,2,1,0);
}
#else
struct alignas(64) v512 { uint8_t b[64]; };
struct alignas(32) v256 { uint8_t b[32]; };
struct alignas(16) v128 { uint8_t b[16]; };
using mask64 = uint64_t; using mask16 = uint16_t;
static inline v512 load512(const void* p) { v512 v; std::memcpy(v.b, p, 64); return v; }
static inline void store512(void* p, v512 v) { std::memcpy(p, v.b, 64); }
static inline v512 setzero512() { v512 v; std::memset(v.b, 0, 64); return v; }
static inline v512 set1_epi8(char x) { v512 v; std::memset(v.b, (uint8_t)x, 64); return v; }
static inline v512 set1_epi32(int x) { v512 v; for (int i = 0; i < 16; i++) std::memcpy(v.b + 4 * i, &x, 4); return v; }
static inline v512 and512(v512 a, v512 b) { for (int i = 0; i < 64; i++) a.b[i] &= b.b[i]; return a; }
static inline mask64 cmpeq_epi8_mask(v512 a, v512 b) { mask64 m = 0; for (int i = 0; i < 64; i++) m |= (uint64_t)(a.b[i] == b.b[i]) << i; return m; }
static inline uint32_t u32_at(const v512& v, int i) { uint32_t x; std::memcpy(&x, v.b + 4 * i, 4); return x; }
static inline void u32_set(v512& v, int i, uint32_t x) { std::memcpy(v.b + 4 * i, &x, 4); }
static inline uint16_t u16_at(const v512& v, int i) { uint16_t x; std::memcpy(&x, v.b + 2 * i, 2); return x; }
static inline void u16_set(v512& v, int i, uint16_t x) { std::memcpy(v.b + 2 * i, &x, 2); }
static inline mask16 test_epi32_mask(v512 a, v512 b) { mask16 m = 0; for (int i = 0; i < 16; i++) m |= (uint16_t)((u32_at(a, i) & u32_at(b, i)) != 0) << i; return m; }
static inline v512 mask_add_epi8(v512 src, mask64 k, v512 a, v512 b) { for (int i = 0; i < 64; i++) if (k >> i & 1) src.b[i] = (uint8_t)(a.b[i] + b.b[i]); return src; }
static inline v512 permutexvar_epi8(v512 idx, v512 a) { v512 r; for (int i = 0; i < 64; i++) r.b[i] = a.b[idx.b[i] & 63]; return r; }
static inline v512 permutex2var_epi16(v512 a, v512 idx, v512 b) {
  v512 r; for (int i = 0; i < 32; i++) { uint16_t s = u16_at(idx, i); u16_set(r, i, (s & 32) ? u16_at(b, s & 31) : u16_at(a, s & 31)); } return r;
}
static inline v512 permutex2var_epi32(v512 a, v512 idx, v512 b) {
  v512 r; for (int i = 0; i < 16; i++) { uint32_t s = u32_at(idx, i); u32_set(r, i, (s & 16) ? u32_at(b, s & 15) : u32_at(a, s & 15)); } return r;
}
static inline v512 cvtepu8_epi16(v256 a) { v512 r; for (int i = 0; i < 32; i++) u16_set(r, i, a.b[i]); return r; }
static inline v512 cvtepu8_epi32(v128 a) { v512 r; for (int i = 0; i < 16; i++) u32_set(r, i, a.b[i]); return r; }
static inline v256 cast512_256(v512 a) { v256 r; std::memcpy(r.b, a.b, 32); return r; }
static inline v128 cast512_128(v512 a) { v128 r; std::memcpy(r.b, a.b, 16); return r; }
static inline v256 extract_hi256(v512 a) { v256 r; std::memcpy(r.b, a.b + 32, 32); return r; }
template <int I> static inline v128 extract128(v512 a) { v128 r; std::memcpy(r.b, a.b + 16 * I, 16); return r; }
static inline v512 mask_blend_epi32(mask16 k, v512 a, v512 b) { for (int i = 0; i < 16; i++) if (k >> i & 1) u32_set(a, i, u32_at(b, i)); return a; }
static inline v512 iota_epi8() { v512 v; for (int i = 0; i < 64; i++) v.b[i] = (uint8_t)i; return v; }
#endif

}  // namespace bc

// runtime helpers for the generated glue (glue_gen.hh)
#pragma once
#include <array>
#include <cstdint>
#include "kernel/copy.hh"
typedef unsigned __int128 u128;
static inline uint64_t bitsel(uint64_t v, uint64_t i) { return i < 64 ? (v >> i) & 1 : 0; }
static inline uint64_t bitsel(u128 v, uint64_t i) { return i < 128 ? (uint64_t)(v >> i) & 1 : 0; }
static inline uint64_t parity(uint64_t v) { return __builtin_parityll(v); }
static inline uint64_t parity(u128 v) { return __builtin_parityll((uint64_t)v) ^ __builtin_parityll((uint64_t)(v >> 64)); }
static inline uint64_t shl(uint64_t a, uint64_t s) { return s < 64 ? a << s : 0; }
static inline u128 shl(u128 a, uint64_t s) { return s < 128 ? a << s : 0; }
static inline uint64_t shr(uint64_t a, uint64_t s) { return s < 64 ? a >> s : 0; }
static inline u128 shr(u128 a, uint64_t s) { return s < 128 ? a >> s : 0; }
static inline u128 get_arr(const std::array<uint64_t, 2>& a) { return ((u128)a[1] << 64) | a[0]; }
static inline void set_arr(std::array<uint64_t, 2>& a, u128 v) { a[0] = (uint64_t)v; a[1] = (uint64_t)(v >> 64); }
// compare-on-write helpers for the write-tracked kid-input change detection (vgen_sched.py / NodeBase::evaluate_tracked):
// each stores the new value and returns true iff it differed from the value held before (a kid's input field is
// written exactly once per glue pass, so the OR of these flags over the writes between two slots of a kid is
// exactly "its inputs differ from those of the previous slot").
static inline bool wr(uint64_t& d, uint64_t v) { const bool c = d != v; d = v; return c; }
static inline bool set_arr_chg(std::array<uint64_t, 2>& a, u128 v) {
  const uint64_t lo = (uint64_t)v, hi = (uint64_t)(v >> 64); const bool c = (a[0] != lo) | (a[1] != hi); a[0] = lo; a[1] = hi; return c; }
// block move of n bytes (n a multiple of 8, a compile-time constant at every call site) between two distinct port structs
static inline bool move_chg(void* dst, const void* src, size_t n) {
  uint64_t* d = static_cast<uint64_t*>(dst); const uint64_t* s = static_cast<const uint64_t*>(src); bool c = false;
  for (size_t i = 0; i < n / 8; ++i) { c |= d[i] != s[i]; d[i] = s[i]; }
  return c; }

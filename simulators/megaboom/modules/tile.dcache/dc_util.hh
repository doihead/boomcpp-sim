#pragma once
#include <cstdint>
namespace dcu {
typedef uint64_t u64;
static inline bool isAMO(u64 c) { return c == 4 || (c >= 8 && c <= 0xF); }
static inline bool isRead(u64 c) { return c == 0 || c == 0x10 || c == 6 || c == 7 || isAMO(c); }
static inline bool isWrite(u64 c) { return c == 1 || c == 0x11 || c == 7 || isAMO(c); }
static inline bool isPrefetch(u64 c) { return c == 2 || c == 3; }
static inline bool isWriteIntent(u64 c) { return isWrite(c) || c == 3 || c == 6; }
static inline u64 categorize(u64 c) { return ((u64)isWrite(c) << 1) | (u64)isWriteIntent(c); }
// returns hit, sets val (next state or grow param)
static inline bool growStarter(u64 cmd, u64 st, u64 &val) {
  u64 k = (categorize(cmd) << 2) | st;
  switch (k) {
    case 3: val = 3; return true;
    case 2: val = 2; return true;
    case 1: val = 1; return true;
    case 7: val = 3; return true;
    case 6: val = 2; return true;
    case 15: val = 3; return true;
    case 14: val = 3; return true;
    case 0: val = 0; return false;
    case 5: val = 2; return false;
    case 4: val = 1; return false;
    case 13: val = 2; return false;
    case 12: val = 1; return false;
    default: val = 0; return false;
  }
}
static inline u64 onGrant(u64 cmd, u64 param) {
  u64 k = (categorize(cmd) << 2) | param;
  switch (k) {
    case 1: return 1;
    case 0: return 2;
    case 4: return 2;
    case 12: return 3;
    default: return 0;
  }
}
// shrinkHelper: param cap (toT 0, toB 1, toN 2); returns dirty; sets rparam, next
static inline bool shrink(u64 param, u64 st, u64 &rparam, u64 &next) {
  u64 k = (param << 2) | st;
  switch (k) {
    case 3: rparam = 3; next = 2; return true;
    case 2: rparam = 3; next = 2; return false;
    case 1: rparam = 4; next = 1; return false;
    case 0: rparam = 5; next = 0; return false;
    case 7: rparam = 0; next = 1; return true;
    case 6: rparam = 0; next = 1; return false;
    case 5: rparam = 4; next = 1; return false;
    case 4: rparam = 5; next = 0; return false;
    case 11: rparam = 1; next = 0; return true;
    case 10: rparam = 1; next = 0; return false;
    case 9: rparam = 2; next = 0; return false;
    case 8: rparam = 5; next = 0; return false;
    default: rparam = 0; next = 0; return false;
  }
}
// rocket LoadGen.genData: shifts by addr bits even when misaligned for the size
static inline u64 loadgen(u64 size, bool sgn, u64 addr, u64 dat, bool zero) {
  if (__builtin_expect(zero || (addr & ((1ull << size) - 1)) == 0, 1)) {
    u64 w32 = (addr & 4) ? (dat >> 32) : (dat & 0xFFFFFFFFull);
    u64 w16 = (addr & 2) ? (w32 >> 16) & 0xFFFF : w32 & 0xFFFF;
    u64 w8 = zero ? 0 : ((addr & 1) ? (w16 >> 8) & 0xFF : w16 & 0xFF);
    if (size == 0 || zero) return (sgn && (w8 & 0x80)) ? (w8 | ~0xFFull) : w8;
    if (size == 1) return (sgn && (w16 & 0x8000)) ? (w16 | ~0xFFFFull) : w16;
    if (size == 2) return (sgn && (w32 & 0x80000000ull)) ? (w32 | ~0xFFFFFFFFull) : w32;
    return dat;
  }
  u64 res = dat;
  for (int i = 2; i >= 0; i--) {
    int pos = 8 << i;
    u64 lm = (1ull << pos) - 1;
    u64 shifted = ((addr >> i) & 1) ? (res >> pos) & lm : res & lm;
    bool doZero = i == 0 && zero;
    u64 zeroed = doZero ? 0 : shifted;
    u64 upper;
    if (size == (u64)i || doZero) upper = (sgn && ((zeroed >> (pos - 1)) & 1)) ? ~0ull << pos : 0;
    else upper = res & (~0ull << pos);
    res = upper | zeroed;
  }
  return res;
}
static inline u64 storemask(u64 size, u64 addr) {
  u64 a0 = addr & 1, a1 = (addr >> 1) & 1, a2 = (addr >> 2) & 1;
  u64 m1 = ((a0 | (size != 0)) << 1) | (a0 ^ 1);
  u64 m2 = (((a1 ? m1 : 0) | ((size >> 1) & 1 ? 3 : 0)) << 2) | (a1 ? 0 : m1);
  u64 m3 = (((a2 ? m2 : 0) | (size == 3 ? 0xF : 0)) << 4) | (a2 ? 0 : m2);
  return m3;
}
static inline u64 tlmask(u64 addr, u64 size) {
  if (size >= 3) return 0xFF;
  u64 n = 1ull << size;
  u64 off = (addr & 7) & ~(n - 1);
  return (((1ull << n) - 1) << off) & 0xFF;
}
static inline u64 amoalu(u64 mask, u64 cmd, u64 lhs, u64 rhs) {
  bool max = cmd == 0xD || cmd == 0xF, min = cmd == 0xC || cmd == 0xE;
  bool add = cmd == 8;
  bool land = cmd == 0xA || cmd == 0xB, lxor = cmd == 9 || cmd == 0xA;
  u64 am = ~(((mask >> 3) & 1) ? 0ull : (1ull << 31));
  u64 adder = (lhs & am) + (rhs & am);
  bool sgned = (cmd & 2) == 0;  // M_XA_MIN ^ M_XA_MINU = 2; MIN&2 = 0
  bool cl = ((mask >> 4) & 1) ? (lhs >> 63) & 1 : (lhs >> 31) & 1;
  bool cr = ((mask >> 4) & 1) ? (rhs >> 63) & 1 : (rhs >> 31) & 1;
  bool lt_lo = (lhs & 0xFFFFFFFFull) < (rhs & 0xFFFFFFFFull);
  bool lt_hi = (lhs >> 32) < (rhs >> 32);
  bool eq_hi = (lhs >> 32) == (rhs >> 32);
  bool lt = (((mask >> 4) & 1) && ((mask >> 3) & 1)) ? (lt_hi || (eq_hi && lt_lo)) : (((mask >> 4) & 1) ? lt_hi : lt_lo);
  bool less = (cl == cr) ? lt : (sgned ? cl : cr);
  u64 minmax = (less ? min : max) ? lhs : rhs;
  u64 logic = (land ? (lhs & rhs) : 0) | (lxor ? (lhs ^ rhs) : 0);
  u64 out = add ? adder : ((land || lxor) ? logic : minmax);
  u64 wm = 0;
  for (int i = 0; i < 8; i++) if ((mask >> i) & 1) wm |= 0xFFull << (8 * i);
  return (wm & out) | (~wm & lhs);
}
}
namespace dcu {
// TileLink mask for an access of 2^size bytes inside a beat of `bytes` bytes
static inline u64 tlmaskN(u64 addr, u64 size, int bytes) {
  if ((1ull << size) >= (u64)bytes) return (bytes >= 64) ? ~0ull : ((1ull << bytes) - 1);
  u64 n = 1ull << size;
  u64 off = (addr & (bytes - 1)) & ~(n - 1);
  return ((1ull << n) - 1) << off;
}
}

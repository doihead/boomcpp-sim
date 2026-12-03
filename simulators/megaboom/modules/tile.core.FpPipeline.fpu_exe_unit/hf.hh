// Bit-level helpers mirroring hardfloat / rocket FPU recoded-format logic.
#pragma once
#include <cstdint>
#include <cstring>
#include <cmath>

namespace hf {
typedef unsigned __int128 u128;
static inline u128 mask(int w) { return w >= 128 ? ~(u128)0 : (((u128)1 << w) - 1); }
static inline uint64_t bits(u128 x, int hi, int lo) { return (uint64_t)((x >> lo) & mask(hi - lo + 1)); }
static inline unsigned bit(u128 x, int b) { return (unsigned)((x >> b) & 1); }

struct FT { int exp, sig; int rw() const { return exp + sig + 1; } };
static constexpr FT S{8, 24}, D{11, 53};

static inline u128 qNaN(FT t) { return ((u128)7 << (t.exp + t.sig - 3)) | ((u128)1 << (t.sig - 2)); }
static inline bool isNaN(u128 x, FT t) { return bits(x, t.exp + t.sig - 1, t.exp + t.sig - 3) == 7; }
static inline bool isSNaN(u128 x, FT t) { return isNaN(x, t) && !bit(x, t.sig - 2); }
static inline bool isBox(u128 x, FT t) { return bits(x, t.sig + t.exp, t.sig + t.exp - 4) == 0x1f; }

// FType.unsafeConvert
static inline u128 unsafeConvert(u128 x, FT from, FT to) {
  if (from.exp == to.exp) return x & mask(from.rw());
  uint64_t sign = bit(x, from.sig + from.exp);
  u128 fractIn = x & mask(from.sig - 1);
  uint64_t expIn = bits(x, from.sig + from.exp - 1, from.sig - 1);
  u128 fractOut = (fractIn << to.sig) >> from.sig;
  fractOut &= mask(to.sig - 1);
  uint64_t expCode = (expIn >> (from.exp - 2)) & 7;
  uint64_t commonCase = (expIn + (1ull << to.exp)) - (1ull << from.exp);
  uint64_t expOut;
  if (expCode == 0 || expCode >= 6) expOut = (expCode << (to.exp - 2)) | (commonCase & ((1ull << (to.exp - 2)) - 1));
  else expOut = commonCase & ((1ull << (to.exp + 1)) - 1);
  return ((u128)sign << (to.exp + to.sig)) | ((u128)expOut << (to.sig - 1)) | fractOut;
}

// rocket unbox with tag (0=S,1=D) and optional exact type (-1 none, 0 S, 1 D); maxType D
static inline u128 unbox(u128 x, int tag, int exact) {
  x &= mask(65);
  // helper(x, D): prev = helper(unswizzled, S) with isbox
  u128 unsw = ((u128)bit(x, 31) << 32) | ((u128)bit(x, 52) << 31) | (x & mask(31));
  bool okS = isBox(x, D);
  if (exact < 0) {
    if (tag == 1) return x;
    return okS ? unsafeConvert(unsw, S, D) : qNaN(D);
  }
  if (exact == 1) return x;
  return unsw | (okS ? 0 : qNaN(S));
}

// rocket box(x, D, y, S)
static inline u128 boxS(u128 y) {
  u128 x = mask(65);
  u128 sw = ((u128)bits(x, 64, 61) << 61) | ((u128)1 << 60) | ((u128)bits(x, 59, 53) << 53) |
            ((u128)bit(y, 31) << 52) | ((u128)bits(x, 51, 32) << 32) | ((u128)bit(y, 32) << 31) | (y & mask(31));
  return sw;
}
static inline u128 box(u128 x, bool isD) { return isD ? (x & mask(65)) : boxS(x & mask(33)); }

static inline u128 sanitizeNaN_D(u128 x) {
  if (isNaN(x, D)) return x & ~(((u128)1 << 52) | ((u128)1 << 60));
  return x;
}

struct Raw { bool isNaN, isInf, isZero, sign; int64_t sExp; u128 sig; };
static inline Raw rawFromRec(u128 x, FT t) {
  Raw r;
  uint64_t e = bits(x, t.exp + t.sig - 1, t.sig - 1);
  r.isZero = (e >> (t.exp - 2)) == 0;
  bool sp = (e >> (t.exp - 1)) == 3;
  r.isNaN = sp && ((e >> (t.exp - 2)) & 1);
  r.isInf = sp && !((e >> (t.exp - 2)) & 1);
  r.sign = bit(x, t.exp + t.sig);
  r.sExp = (int64_t)e;
  r.sig = ((u128)(!r.isZero) << (t.sig - 1)) | (x & mask(t.sig - 1));
  return r;
}

// FType.ieee
static inline u128 ieee(u128 x, FT t) {
  Raw r = rawFromRec(x, t);
  int64_t minNormExp = (1 << (t.exp - 1)) + 2;
  bool sub = r.sExp < minNormExp;
  int lg = 0; while ((1 << lg) < t.sig) lg++;
  uint64_t shift = ((uint64_t)(minNormExp - 1) - (uint64_t)r.sExp) & ((1ull << lg) - 1);
  u128 denorm = ((r.sig >> 1) >> shift) & mask(t.sig - 1);
  uint64_t expOut = sub ? 0 : (uint64_t)(r.sExp - ((1 << (t.exp - 1)) + 1));
  expOut &= (1ull << t.exp) - 1;
  if (r.isNaN || r.isInf) expOut = (1ull << t.exp) - 1;
  u128 fract = sub ? denorm : (r.isInf ? 0 : (r.sig & mask(t.sig - 1)));
  return ((u128)r.sign << (t.exp + t.sig - 1)) | ((u128)expOut << (t.sig - 1)) | fract;
}

// rocket ieee(x) for maxType D (NaN-boxed singles unrecoded in the low half)
static inline u128 ieeeBox(u128 x) {
  u128 un = ieee(x, D);
  u128 prevRec = ((u128)bit(x, 31) << 32) | ((u128)bit(x, 52) << 31) | (x & mask(31));
  u128 prevUn = ieee(prevRec, S) & mask(32);
  return ((un >> 32) << 32) | (isNaN(x, D) ? prevUn : (un & mask(32)));
}

// recFNFromFN (canonical recoding of an IEEE value)
static inline u128 recFromIeee(u128 in, FT t) {
  uint64_t sign = bit(in, t.exp + t.sig - 1);
  uint64_t expIn = bits(in, t.exp + t.sig - 2, t.sig - 1);
  u128 fractIn = in & mask(t.sig - 1);
  bool zE = expIn == 0, zF = fractIn == 0;
  int normDist = 0;
  { int w = t.sig - 1; int n = 0; for (int b = w - 1; b >= 0; b--) { if (bit(fractIn, b)) break; n++; } normDist = n > w - 1 ? w - 1 : n; }
  u128 subFract = ((fractIn << normDist) & mask(t.sig - 2)) << 1;
  uint64_t adj = (zE ? ((uint64_t)normDist ^ ((1ull << (t.exp + 1)) - 1)) : expIn) + ((1ull << (t.exp - 1)) | (zE ? 2 : 1));
  adj &= (1ull << (t.exp + 1)) - 1;
  bool isZero = zE && zF;
  bool sp = (adj >> (t.exp - 1)) == 3;
  bool nan = sp && !zF;
  uint64_t top = isZero ? 0 : (adj >> (t.exp - 2));
  top |= nan ? 1 : 0;
  uint64_t e = (top << (t.exp - 2)) | (adj & ((1ull << (t.exp - 2)) - 1));
  u128 sig = zE ? subFract : fractIn;
  return ((u128)sign << (t.exp + t.sig)) | ((u128)e << (t.sig - 1)) | (sig & mask(t.sig - 1));
}

// Generic RoundAnyRawFNToRecFN.  Input: raw with sig of width (inSigWidth+1)... we use a
// normalized representation: sig has its leading 1 at bit position `sigTop`, plus a sticky in bit 0.
// Here 'adjustedSig' is provided directly at width outSig+3 (bits outSig+2..0), as hardfloat computes.
struct RoundOut { u128 out; unsigned flags; };
static inline RoundOut roundRaw(FT o, bool invalidExc, bool infiniteExc, bool isNaN_, bool isInf_, bool isZero_,
                                bool sign, int64_t sAdjustedExp, u128 adjustedSig, unsigned rm, bool tininessAfter) {
  int E = o.exp, Sg = o.sig;
  bool rne = rm == 0, rminMag = rm == 1, rmin = rm == 2, rmax = rm == 3, rmm = rm == 4, rodd = rm == 6;
  bool roundMagUp = (rmin && sign) || (rmax && !sign);
  bool doShiftSigDown1 = bit(adjustedSig, Sg + 2);
  int64_t outMinNormExp = (1 << (E - 1)) + 2;
  int64_t outMinNonzeroExp = outMinNormExp - Sg + 1;
  // lowMask(sAdjustedExp(E,0), outMinNormExp - Sg - 1, outMinNormExp)
  uint64_t idx = (uint64_t)sAdjustedExp & ((1ull << (E + 1)) - 1);
  int64_t topBound = outMinNormExp - Sg - 1, botBound = outMinNormExp; // lowMask(in, topBound, bottomBound) with top < bottom
  // lowMask with topBound < bottomBound produces reversed mask: width = bottomBound - topBound = Sg+1
  // bit i (0..Sg) set iff idx < bottomBound - i ... hardfloat: lowMask(in, topBound, bottomBound) where topBound<bottomBound
  // yields Reverse(lowMask(in, bottom, top)), i.e. output bit j = (in < bottomBound - j) for in in [top,bottom).
  // Equivalent: number of ones from MSB side... compute directly:
  u128 lm = 0;
  {
    int width = (int)(botBound - topBound);
    // Direct semantics: number of low bits masked (excluding the 2 guard bits) = clamp(outMinNormExp - idx, 0, width)
    int64_t n = (int64_t)outMinNormExp - (int64_t)idx;
    if ((int64_t)idx >= topBound && (int64_t)idx < botBound) {
      if (n < 0) n = 0; if (n > width) n = width;
      lm = mask((int)n);
    } else if ((int64_t)idx < topBound) lm = mask(width);
    else lm = 0;
  }
  u128 roundMask = ((lm | (u128)doShiftSigDown1) << 2) | 3;
  u128 shiftedRoundMask = roundMask >> 1;
  u128 roundPosMask = ~shiftedRoundMask & roundMask;
  bool roundPosBit = (adjustedSig & roundPosMask) != 0;
  bool anyRoundExtra = (adjustedSig & shiftedRoundMask) != 0;
  bool anyRound = roundPosBit || anyRoundExtra;
  bool roundIncr = ((rne || rmm) && roundPosBit) || (roundMagUp && anyRound);
  u128 roundedSig;
  if (roundIncr) {
    roundedSig = (((adjustedSig | roundMask) >> 2) + 1) & ~((rne && roundPosBit && !anyRoundExtra) ? (roundMask >> 1) : 0);
  } else {
    roundedSig = ((adjustedSig & ~roundMask) >> 2) | ((rodd && anyRound) ? (roundPosMask >> 1) : 0);
  }
  roundedSig &= mask(Sg + 2);
  int64_t sRoundedExp = sAdjustedExp + (int64_t)(roundedSig >> Sg);
  uint64_t common_expOut = (uint64_t)sRoundedExp & ((1ull << (E + 1)) - 1);
  u128 common_fractOut = doShiftSigDown1 ? ((roundedSig >> 1) & mask(Sg - 1)) : (roundedSig & mask(Sg - 1));
  bool common_overflow = (sRoundedExp >> (E - 1)) >= 3;
  bool common_totalUnderflow = sRoundedExp < outMinNonzeroExp;
  bool ub_roundPosBit = doShiftSigDown1 ? bit(adjustedSig, 2) : bit(adjustedSig, 1);
  bool ub_anyRound = (doShiftSigDown1 && bit(adjustedSig, 2)) || (adjustedSig & 3);
  bool ub_roundIncr = ((rne || rmm) && ub_roundPosBit) || (roundMagUp && ub_anyRound);
  bool roundCarry = doShiftSigDown1 ? bit(roundedSig, Sg + 1) : bit(roundedSig, Sg);
  bool common_underflow = common_totalUnderflow ||
      (anyRound && ((sAdjustedExp >> E) <= 0) && (doShiftSigDown1 ? bit(roundMask, 3) : bit(roundMask, 2)) &&
       !(tininessAfter && !(doShiftSigDown1 ? bit(roundMask, 4) : bit(roundMask, 3)) && roundCarry && roundPosBit && ub_roundIncr));
  bool common_inexact = common_totalUnderflow || anyRound;

  bool isNaNOut = invalidExc || isNaN_;
  bool notNaN_isSpecialInfOut = infiniteExc || isInf_;
  bool commonCase = !isNaNOut && !notNaN_isSpecialInfOut && !isZero_;
  bool overflow = commonCase && common_overflow;
  bool underflow = commonCase && common_underflow;
  bool inexact = overflow || (commonCase && common_inexact);
  bool overflow_roundMagUp = rne || rmm || roundMagUp;
  bool pegMin = commonCase && common_totalUnderflow && (roundMagUp || rodd);
  bool pegMax = overflow && !overflow_roundMagUp;
  bool notNaN_isInfOut = notNaN_isSpecialInfOut || (overflow && overflow_roundMagUp);
  bool signOut = isNaNOut ? false : sign;
  uint64_t EM = (1ull << (E + 1)) - 1;
  uint64_t outMaxFiniteExp = (3ull << (E - 1)) - 1;  // 0b10111..1
  uint64_t outInfExp = 6ull << (E - 2), outNaNExp = 7ull << (E - 2);
  uint64_t expOut = common_expOut;
  if (isZero_ || common_totalUnderflow) expOut &= ~(7ull << (E - 2));
  if (pegMin) expOut &= ~(~(uint64_t)outMinNonzeroExp & EM);
  if (pegMax) expOut &= ~(1ull << (E - 1));
  if (notNaN_isInfOut) expOut &= ~(1ull << (E - 2));
  if (pegMin) expOut |= (uint64_t)outMinNonzeroExp;
  if (pegMax) expOut |= outMaxFiniteExp;
  if (notNaN_isInfOut) expOut |= outInfExp;
  if (isNaNOut) expOut |= outNaNExp;
  expOut &= EM;
  u128 fractOut = (isNaNOut || isZero_ || common_totalUnderflow) ? (isNaNOut ? ((u128)1 << (Sg - 2)) : 0) : common_fractOut;
  if (pegMax) fractOut |= mask(Sg - 1);
  RoundOut r;
  r.out = ((u128)signOut << (E + Sg)) | ((u128)expOut << (Sg - 1)) | fractOut;
  r.flags = (invalidExc << 4) | (infiniteExc << 3) | (overflow << 2) | (underflow << 1) | (unsigned)inexact;
  return r;
}

// RecFNToRecFN D->S (narrowing)
static inline RoundOut recDtoS(u128 in, unsigned rm, bool tininessAfter) {
  Raw r = rawFromRec(in, D);
  // sAdjustedExp = in.sExp + (1<<outExp) - (1<<inExp)
  int64_t sAdj = r.sExp + (1 << 8) - (1 << 11);
  // adjustedSig: in.sig width 54 (sigW+1) -> outSig+3 = 27 bits: sig(53, 53-24-1=28) ## sig(27,0).orR
  u128 sig = r.sig; // bit 52 = leading
  u128 adj = ((sig >> 28) << 1) | ((sig & mask(28)) != 0 ? 1 : 0);
  bool invalid = isSNaN(in, D);
  return roundRaw(S, invalid, false, r.isNaN, r.isInf, r.isZero, r.sign, sAdj, adj, rm, tininessAfter);
}

// RecFNToRecFN S->D (widening): exact
static inline RoundOut recStoD(u128 in) {
  Raw r = rawFromRec(in, S);
  int64_t sAdj = r.sExp + (1 << 11) - (1 << 8);
  // widening: hardfloat RecFNToRecFN uses rawIn directly: out = sign ## exp ## fract with NaN canonicalised
  RoundOut o;
  bool invalid = isSNaN(in, S);
  uint64_t e = (uint64_t)sAdj & 0xfff;
  if (r.isZero) e &= ~(7ull << 9);
  if (r.isInf) e = (e & ~(7ull << 9)) | (6ull << 9);
  u128 fract = (r.sig & mask(23)) << 29;
  bool sign = r.sign;
  if (r.isNaN) { e |= 7ull << 9; fract = (u128)1 << 51; sign = false; } // canonical
  o.out = ((u128)sign << 64) | ((u128)e << 52) | fract;
  o.flags = invalid ? 0x10 : 0;
  return o;
}

// RecFNToIN
struct IntOut { uint64_t out; unsigned flags; };
static inline IntOut recToIN(u128 in, unsigned rm, bool signedOut, int intWidth) {
  Raw r = rawFromRec(in, D);
  const int expW = 11, sigW = 53;
  bool rne = rm == 0, rmin = rm == 2, rmax = rm == 3, rmm = rm == 4, rodd = rm == 6;
  bool magGeOne = (r.sExp >> expW) & 1;
  uint64_t posExp = (uint64_t)r.sExp & ((1ull << expW) - 1);
  bool magJustBelowOne = !magGeOne && posExp == ((1ull << expW) - 1);
  int lgI = 0; while ((1 << lgI) < intWidth) lgI++;
  int shb = (expW - 2) < (lgI - 1) ? (expW - 2) : (lgI - 1);
  uint64_t sh = magGeOne ? (posExp & ((1ull << (shb + 1)) - 1)) : 0;
  u128 base = ((u128)magGeOne << (sigW - 1)) | (r.sig & mask(sigW - 1));
  u128 shiftedSig = base << sh;  // width sigW + (1<<(shb+1)) - 1 ; fits in 128
  u128 alignedSig = ((shiftedSig >> (sigW - 2)) << 1) | ((shiftedSig & mask(sigW - 2)) != 0 ? 1 : 0);
  uint64_t unroundedInt = (uint64_t)((alignedSig >> 2) & mask(intWidth));
  bool common_inexact = magGeOne ? ((alignedSig & 3) != 0) : !r.isZero;
  bool rIne = (magGeOne && (((alignedSig >> 1) & 3) == 3 || (alignedSig & 3) == 3)) || (magJustBelowOne && (alignedSig & 3) != 0);
  bool rImm = (magGeOne && bit(alignedSig, 1)) || magJustBelowOne;
  bool roundIncr = (rne && rIne) || (rmm && rImm) || ((rmin || rodd) && (r.sign && common_inexact)) || (rmax && (!r.sign && common_inexact));
  uint64_t im = intWidth == 64 ? ~0ull : ((1ull << intWidth) - 1);
  uint64_t compl_ = r.sign ? (~unroundedInt & im) : unroundedInt;
  uint64_t roundedInt = ((roundIncr ^ r.sign) ? (compl_ + 1) : compl_) & im;
  if (rodd && common_inexact) roundedInt |= 1;
  bool atEdge = posExp == (uint64_t)(intWidth - 1);
  bool roundCarryBut2 = ((unroundedInt & ((1ull << (intWidth - 2)) - 1)) == ((1ull << (intWidth - 2)) - 1)) && roundIncr;
  bool ovf;
  if (magGeOne) {
    if (posExp >= (uint64_t)intWidth) ovf = true;
    else if (signedOut) {
      if (r.sign) ovf = atEdge && (((unroundedInt & ((1ull << (intWidth - 1)) - 1)) != 0) || roundIncr);
      else ovf = atEdge || ((posExp == (uint64_t)(intWidth - 2)) && roundCarryBut2);
    } else ovf = r.sign || (atEdge && ((unroundedInt >> (intWidth - 2)) & 1) && roundCarryBut2);
  } else ovf = !signedOut && r.sign && roundIncr;
  bool invalidExc = r.isNaN || r.isInf;
  bool overflow = !invalidExc && ovf;
  bool inexact = !invalidExc && !ovf && common_inexact;
  bool excSign = !r.isNaN && r.sign;
  uint64_t excOut = ((signedOut == excSign) ? (1ull << (intWidth - 1)) : 0) | (!excSign ? ((1ull << (intWidth - 1)) - 1) : 0);
  IntOut o;
  o.out = (invalidExc || ovf) ? excOut : roundedInt;
  o.flags = (invalidExc << 2) | (overflow << 1) | (unsigned)inexact;
  return o;
}

} // namespace hf

namespace hf {
// FType.classify (10-bit)
static inline uint64_t classify(u128 x, FT t) {
  bool sign = bit(x, t.sig + t.exp);
  unsigned code = (unsigned)bits(x, t.exp + t.sig - 1, t.exp + t.sig - 3);
  unsigned codeHi = code >> 1;
  bool isSpecial = codeHi == 3;
  bool isHighSub = bits(x, t.exp + t.sig - 3, t.sig - 1) < 2;
  bool isSub = code == 1 || (codeHi == 1 && isHighSub);
  bool isNormal = (codeHi == 1 && !isHighSub) || codeHi == 2;
  bool isZero = code == 0;
  bool isInf = isSpecial && !(code & 1);
  bool nan = code == 7;
  bool sn = nan && !bit(x, t.sig - 2), qn = nan && bit(x, t.sig - 2);
  return ((uint64_t)qn << 9) | ((uint64_t)sn << 8) | ((uint64_t)(isInf && !sign) << 7) | ((uint64_t)(isNormal && !sign) << 6) |
         ((uint64_t)(isSub && !sign) << 5) | ((uint64_t)(isZero && !sign) << 4) | ((uint64_t)(isZero && sign) << 3) |
         ((uint64_t)(isSub && sign) << 2) | ((uint64_t)(isNormal && sign) << 1) | (uint64_t)(isInf && sign);
}
// CompareRecFN (D)
struct Cmp { bool lt, eq; unsigned flags; };
static inline Cmp compare(u128 a, u128 b, bool signaling) {
  Raw A = rawFromRec(a, D), B = rawFromRec(b, D);
  bool ordered = !A.isNaN && !B.isNaN;
  bool bothInfs = A.isInf && B.isInf, bothZeros = A.isZero && B.isZero;
  bool eqExps = A.sExp == B.sExp;
  bool ltMags = (A.sExp < B.sExp) || (eqExps && A.sig < B.sig);
  bool eqMags = eqExps && A.sig == B.sig;
  bool olt = !bothZeros && ((A.sign && !B.sign) || (!bothInfs && ((A.sign && !ltMags && !eqMags) || (!B.sign && ltMags))));
  bool oeq = bothZeros || ((A.sign == B.sign) && (bothInfs || eqMags));
  bool invalid = isSNaN(a, D) || isSNaN(b, D) || (signaling && !ordered);
  return Cmp{ordered && olt, ordered && oeq, invalid ? 0x10u : 0u};
}
static inline u128 isqrt128(u128 n) {
  if (n == 0) return 0;
  u128 r = (u128)sqrtl((long double)n);
  while (r * r > n) r--;
  while ((r + 1) * (r + 1) <= n) r++;
  return r;
}
// DivSqrtRecF64 result (value-exact; special-case encodings approximate)
static inline RoundOut divSqrt(u128 a, u128 b, bool sqrtOp, unsigned rm) {
  Raw A = rawFromRec(a, D), B = rawFromRec(b, D);
  bool invalid, infinite = false, isNaN_, isInf_, isZero_, sign;
  if (sqrtOp) {
    bool nsInv = !A.isNaN && !A.isZero && A.sign;
    invalid = isSNaN(a, D) || nsInv;
    isNaN_ = A.isNaN || nsInv; isInf_ = A.isInf; isZero_ = A.isZero; sign = A.sign;
  } else {
    bool nsInv = (A.isZero && B.isZero) || (A.isInf && B.isInf);
    invalid = isSNaN(a, D) || isSNaN(b, D) || nsInv;
    infinite = !A.isNaN && !A.isInf && B.isZero && !invalid;
    isNaN_ = A.isNaN || B.isNaN || nsInv; isInf_ = A.isInf || B.isZero; isZero_ = A.isZero || B.isInf; sign = A.sign ^ B.sign;
  }
  if (isNaN_ || isInf_ || isZero_) {
    return roundRaw(D, invalid, infinite, isNaN_, isInf_ && !isNaN_, isZero_ && !isNaN_ && !isInf_, sign, 0, 0, rm, false);
  }
  int64_t sExp; u128 adj;
  if (!sqrtOp) {
    u128 sa = A.sig, sb = B.sig;
    sExp = A.sExp - B.sExp + 2048;
    if (sa < sb) { sa <<= 1; sExp -= 1; }
    u128 n = sa << 54; u128 q = n / sb, rem = n % sb;
    adj = q | (rem != 0 ? 1 : 0);
  } else {
    int64_t e = A.sExp - 2048; u128 m = A.sig;
    if (e & 1) { m <<= 1; e -= 1; }
    u128 n = m << 56; u128 r = isqrt128(n);
    adj = r | (r * r != n ? 1 : 0);
    sExp = e / 2 + 2048;
  }
  return roundRaw(D, false, false, false, false, false, sign, sExp, adj, rm, false);
}
} // namespace hf

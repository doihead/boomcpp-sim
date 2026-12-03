// Bit-exact port of hardfloat MulAddRecFNToRaw_preMul/postMul + RoundRawFNToRecFN.
#pragma once
#include "hf.hh"

namespace hf {
struct W {
  uint64_t w[4] = {0, 0, 0, 0};
  W() {}
  W(u128 x) { w[0] = (uint64_t)x; w[1] = (uint64_t)(x >> 64); }
  static W ones(int n) { W r; for (int i = 0; i < 4; i++) { int b = n - 64 * i; r.w[i] = b >= 64 ? ~0ull : b <= 0 ? 0 : ((1ull << b) - 1); } return r; }
  W operator&(const W& o) const { W r; for (int i = 0; i < 4; i++) r.w[i] = w[i] & o.w[i]; return r; }
  W operator|(const W& o) const { W r; for (int i = 0; i < 4; i++) r.w[i] = w[i] | o.w[i]; return r; }
  W notw(int n) const { W r; for (int i = 0; i < 4; i++) r.w[i] = ~w[i]; return r & ones(n); }
  W shl(int n) const { W r; if (n >= 256) return r; int q = n / 64, s = n % 64;
    for (int i = 3; i >= 0; i--) { uint64_t v = 0; int j = i - q; if (j >= 0) { v = w[j] << s; if (s && j - 1 >= 0) v |= w[j - 1] >> (64 - s); } r.w[i] = v; } return r; }
  W shr(int n) const { W r; if (n >= 256) return r; int q = n / 64, s = n % 64;
    for (int i = 0; i < 4; i++) { uint64_t v = 0; int j = i + q; if (j < 4) { v = w[j] >> s; if (s && j + 1 < 4) v |= w[j + 1] << (64 - s); } r.w[i] = v; } return r; }
  W add(const W& o) const { W r; unsigned __int128 c = 0; for (int i = 0; i < 4; i++) { c += (unsigned __int128)w[i] + o.w[i]; r.w[i] = (uint64_t)c; c >>= 64; } return r; }
  bool bit(int i) const { return (w[i / 64] >> (i % 64)) & 1; }
  W ext(int hi, int lo) const { return shr(lo) & ones(hi - lo + 1); }
  bool orR() const { return w[0] | w[1] | w[2] | w[3]; }
  u128 lo128() const { return (u128)w[0] | ((u128)w[1] << 64); }
};
static inline W orReduceBy(const W& x, int width, int k) {
  W r; int n = (width + k - 1) / k;
  for (int i = 0; i < n; i++) { int hi = i * k + k - 1; if (hi > width - 1) hi = width - 1; if (x.ext(hi, i * k).orR()) r.w[i / 64] |= 1ull << (i % 64); }
  return r;
}
static inline int clz(const W& x, int width) { for (int i = width - 1; i >= 0; i--) if (x.bit(i)) return width - 1 - i; return width - 1; }
// lowMask(in, top, bottom) as in hardfloat
static inline W lowMaskW(uint64_t in, int top, int bottom) {
  W r;
  if (top > bottom) { int n = (int)in - bottom; int wdt = top - bottom; if (n < 0) n = 0; if (n > wdt) n = wdt; r = W::ones(n); }
  else { int wdt = bottom - top; int n = bottom - (int)in; if (n < 0) n = 0; if (n > wdt) n = wdt; r = W::ones(n); }
  return r;
}
static inline int log2Ceil(int x) { int l = 0; while ((1 << l) < x) l++; return l; }
static inline int64_t sext(int64_t v, int w) { uint64_t m = (1ull << w) - 1; uint64_t u = (uint64_t)v & m; if (u >> (w - 1)) return (int64_t)(u | ~m); return (int64_t)u; }

static inline RoundOut mulAdd(u128 a, u128 b, u128 c, unsigned op, unsigned rm, FT t) {
  const int E = t.exp, Sg = t.sig, SS = Sg * 3 + 3;
  Raw A = rawFromRec(a, t), B = rawFromRec(b, t), C = rawFromRec(c, t);
  bool signProd = A.sign ^ B.sign ^ ((op >> 1) & 1);
  int64_t sExpAlignedProd = A.sExp + B.sExp + (-(1ll << E) + Sg + 3);
  bool doSub = signProd ^ C.sign ^ (op & 1);
  int64_t sNat = sExpAlignedProd - C.sExp;
  uint64_t posNat = (uint64_t)sNat & ((1ull << (E + 2)) - 1);
  bool isMinCAlign = A.isZero || B.isZero || sNat < 0;
  bool CIsDominant = !C.isZero && (isMinCAlign || posNat <= (uint64_t)Sg);
  uint64_t CAlignDist = isMinCAlign ? 0 : (posNat < (uint64_t)(SS - 1) ? (posNat & ((1ull << log2Ceil(SS)) - 1)) : (uint64_t)(SS - 1));
  // mainAlignedSigC: (doSub ? ~C.sig : C.sig) ## Fill(SS - Sg + 2, doSub), width SS+3, arithmetic >> CAlignDist
  W csig(C.sig);
  W top = doSub ? csig.notw(Sg + 1) : csig;
  int fillW = SS - Sg + 2, totW = SS + 3;
  W main = top.shl(fillW) | (doSub ? W::ones(fillW) : W());
  main = main.shr((int)CAlignDist);
  if (doSub) main = main | W::ones(totW).notw(totW - (int)CAlignDist).ext(totW - 1, 0) ; // sign fill
  // simpler explicit sign fill
  if (doSub) { for (int i = totW - (int)CAlignDist; i < totW; i++) if (i >= 0) main.w[i / 64] |= 1ull << (i % 64); }
  main = main & W::ones(totW);
  int sh4 = (SS - Sg - 1) & 3;
  W r4 = orReduceBy(csig.shl(sh4), Sg + 1 + sh4, 4);
  W lm = lowMaskW(CAlignDist >> 2, (SS - 1) >> 2, (SS - Sg - 1) >> 2);
  bool reduced4CExtra = (r4 & lm).orR();
  bool low3and = main.ext(2, 0).lo128() == 7, low3or = main.ext(2, 0).orR();
  W alignedSigC = main.shr(3).shl(1) | W(doSub ? (u128)(low3and && !reduced4CExtra) : (u128)(low3or || reduced4CExtra));
  u128 mulAddC = alignedSigC.ext(2 * Sg, 1).lo128();
  u128 mA = A.sig & mask(Sg), mB = B.sig & mask(Sg);
  u128 mulAddResult = mA * mB + mulAddC;  // width 2Sg+1 (fits: 107 bits)
  bool isSigNaNAny = isSNaN(a, t) || isSNaN(b, t) || isSNaN(c, t);
  int64_t sExpSum = CIsDominant ? C.sExp : sExpAlignedProd - Sg;
  sExpSum = sext(sExpSum, E + 2);
  uint64_t CDom_CAlignDist = CAlignDist & ((1ull << log2Ceil(Sg + 1)) - 1);
  W highAlignedSigC = alignedSigC.ext(SS - 1, 2 * Sg + 1);
  bool bit0AlignedSigC = alignedSigC.bit(0);

  // ---- postMul
  bool rmin = rm == 2;
  bool opSignC = signProd ^ doSub;
  W hi = ((mulAddResult >> (2 * Sg)) & 1) ? highAlignedSigC.add(W(1)) & W::ones(Sg + 2) : highAlignedSigC;
  W sigSum = hi.shl(2 * Sg + 1) | W(mulAddResult & mask(2 * Sg)).shl(1) | W((u128)bit0AlignedSigC);
  int64_t CDom_sExp = sext(sExpSum - (doSub ? 1 : 0), E + 2);
  W CDom_absSigSum = doSub ? sigSum.ext(SS - 1, Sg + 1).notw(2 * Sg + 2)
                           : (highAlignedSigC.ext(Sg + 1, Sg).shl(2 * Sg - 1) | sigSum.ext(SS - 3, Sg + 2));
  bool CDom_absSigSumExtra = doSub ? sigSum.ext(Sg, 1).notw(Sg).orR() : sigSum.ext(Sg + 1, 1).orR();
  W CDom_mainSig = CDom_absSigSum.shl((int)CDom_CAlignDist).ext(2 * Sg + 1, Sg - 3);
  int sh4b = (~Sg) & 3;
  W cr4 = orReduceBy(CDom_absSigSum.ext(Sg - 1, 0).shl(sh4b), Sg + sh4b, 4);
  bool CDom_reduced4SigExtra = (cr4 & lowMaskW(CDom_CAlignDist >> 2, 0, Sg >> 2)).orR();
  W CDom_sig = CDom_mainSig.shr(3).shl(1) | W((u128)(CDom_mainSig.ext(2, 0).orR() || CDom_reduced4SigExtra || CDom_absSigSumExtra));

  bool notCDom_signSigSum = sigSum.bit(2 * Sg + 3);
  int NW = 2 * Sg + 3;
  W notCDom_absSigSum = notCDom_signSigSum ? sigSum.ext(2 * Sg + 2, 0).notw(NW)
                                           : (sigSum.ext(2 * Sg + 2, 0).add(W((u128)doSub)) & W::ones(NW));
  int R2W = (NW + 1) / 2;
  W red2 = orReduceBy(notCDom_absSigSum, NW, 2);
  int normDistReduced2 = clz(red2, R2W);
  int nearNormDist = normDistReduced2 << 1;
  int64_t notCDom_sExp = sext(sExpSum - nearNormDist, E + 2);
  W notCDom_mainSig = notCDom_absSigSum.shl(nearNormDist).ext(2 * Sg + 3, Sg - 1);
  int shb = (Sg >> 1) & 1;
  W nr = orReduceBy(red2.ext(Sg >> 1, 0).shl(shb), (Sg >> 1) + 1 + shb, 2);
  bool notCDom_reduced4SigExtra = (nr & lowMaskW((uint64_t)(normDistReduced2 >> 1), 0, (Sg + 2) >> 2)).orR();
  W notCDom_sig = notCDom_mainSig.shr(3).shl(1) | W((u128)(notCDom_mainSig.ext(2, 0).orR() || notCDom_reduced4SigExtra));
  bool completeCancel = notCDom_sig.ext(Sg + 2, Sg + 1).lo128() == 0;
  bool notCDom_sign = completeCancel ? rmin : (signProd ^ notCDom_signSigSum);

  bool infProd = A.isInf || B.isInf;
  bool isInfOut = infProd || C.isInf;
  bool addZeros = (A.isZero || B.isZero) && C.isZero;
  bool invalid = isSigNaNAny || (A.isInf && B.isZero) || (A.isZero && B.isInf) ||
                 (!(A.isNaN || B.isNaN) && infProd && C.isInf && doSub);
  bool oNaN = A.isNaN || B.isNaN || C.isNaN;
  bool oZero = addZeros || (!CIsDominant && completeCancel);
  bool oSign = (infProd && signProd) || (C.isInf && opSignC) || (addZeros && !rmin && signProd && opSignC) ||
               (addZeros && rmin && (signProd || opSignC)) ||
               (!isInfOut && !addZeros && (CIsDominant ? opSignC : notCDom_sign));
  int64_t oExp = CIsDominant ? CDom_sExp : notCDom_sExp;
  u128 oSig = (CIsDominant ? CDom_sig : notCDom_sig).lo128();
  return roundRaw(t, invalid, false, oNaN, isInfOut, oZero, oSign, oExp, oSig, rm, true);
}
} // namespace hf

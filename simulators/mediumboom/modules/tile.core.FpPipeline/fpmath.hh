// Bit-exact soft-float helpers mirroring hardfloat (recoded format) and the
// rocket-chip FPU NaN-boxing helpers used by BOOM's FpPipeline.
#pragma once
#include <cstdint>

namespace fpm {
using u128 = unsigned __int128;

struct Fmt { int expW, sigW; };
static constexpr Fmt FS{8, 24};
static constexpr Fmt FD{11, 53};

enum { FL_NV = 16, FL_DZ = 8, FL_OF = 4, FL_UF = 2, FL_NX = 1 };

static inline u128 mask128(int n) { return n >= 128 ? ~(u128)0 : (((u128)1 << n) - 1); }
static inline uint64_t bits(u128 x, int hi, int lo) { return (uint64_t)((x >> lo) & mask128(hi - lo + 1)); }
static inline int bitlen(u128 x) {
    uint64_t hi = (uint64_t)(x >> 64), lo = (uint64_t)x;
    if (hi) return 128 - __builtin_clzll(hi);
    if (lo) return 64 - __builtin_clzll(lo);
    return 0;
}

// ---- raw float view of a recoded number ----
struct Raw {
    bool sign, isNaN, isInf, isZero, isSNaN;
    int sExp;          // recoded exponent field (expW+1 bits)
    uint64_t sig;      // with hidden bit, sigW bits
    int e;             // value = sig * 2^e
};
static inline Raw rawRec(u128 x, Fmt f) {
    Raw r;
    r.sign = (x >> (f.expW + f.sigW)) & 1;
    int ex = (int)bits(x, f.expW + f.sigW - 1, f.sigW - 1);
    uint64_t fract = bits(x, f.sigW - 2, 0);
    r.isZero = (ex >> (f.expW - 2)) == 0;
    bool special = (ex >> (f.expW - 1)) == 3;
    r.isNaN = special && ((ex >> (f.expW - 2)) & 1);
    r.isInf = special && !((ex >> (f.expW - 2)) & 1);
    r.isSNaN = r.isNaN && !((fract >> (f.sigW - 2)) & 1);
    r.sExp = ex;
    r.sig = r.isZero ? 0 : (((uint64_t)1 << (f.sigW - 1)) | fract);
    r.e = ex - (1 << f.expW) - (f.sigW - 1);
    return r;
}
static inline u128 recNaN(Fmt f) {   // canonical NaN, sign 0
    return ((u128)7 << (f.expW + f.sigW - 3)) | ((u128)1 << (f.sigW - 2));
}
static inline u128 recInf(Fmt f, bool s) {
    return ((u128)s << (f.expW + f.sigW)) | ((u128)6 << (f.expW + f.sigW - 3));
}
static inline u128 recZero(Fmt f, bool s) { return (u128)s << (f.expW + f.sigW); }
// finite nonzero value m*2^E-normalised: m has sigW bits (top set), E = unbiased exponent of top bit
static inline u128 recPack(Fmt f, bool s, int E, uint64_t m) {
    u128 sExp = (u128)(E + (1 << f.expW));
    return ((u128)s << (f.expW + f.sigW)) | (sExp << (f.sigW - 1)) | (m & ((((uint64_t)1) << (f.sigW - 1)) - 1));
}

// round (sign, mag*2^e) to format f with rounding mode rm; mag != 0
static inline u128 roundPack(Fmt f, bool sign, u128 mag, int e, int rm, int& flags, bool tinyBefore = false) {
    int n = bitlen(mag);
    int E = e + n - 1;
    const int emin = 2 - (1 << (f.expW - 1));
    const int emax = (1 << (f.expW - 1)) - 1;
    auto roundAt = [&](int p, u128& q, bool& inexact) {
        int shift = p - e;
        if (shift <= 0) { q = mag << (-shift); inexact = false; return; }
        u128 qq; bool half, sticky;
        if (shift > 128) { qq = 0; half = false; sticky = mag != 0; }
        else if (shift == 128) { qq = 0; half = (mag >> 127) & 1; sticky = (mag & mask128(127)) != 0; }
        else {
            qq = mag >> shift;
            half = (mag >> (shift - 1)) & 1;
            sticky = (mag & mask128(shift - 1)) != 0;
        }
        inexact = half || sticky;
        bool up = false;
        switch (rm) {
            case 0: up = half && (sticky || (qq & 1)); break;
            case 1: up = false; break;
            case 2: up = inexact && sign; break;
            case 3: up = inexact && !sign; break;
            case 4: up = half; break;
            case 6: if (inexact) qq |= 1; break;
            default: up = false; break;
        }
        q = qq + (up ? 1 : 0);
    };
    u128 qU; bool inexU;
    int pU = E - (f.sigW - 1);
    roundAt(pU, qU, inexU);
    int EU = E + ((qU >> f.sigW) ? 1 : 0);
    bool tiny = tinyBefore ? (E < emin) : (EU < emin);
    u128 q; bool inexact; int Eres;
    if (E >= emin) {
        q = qU; inexact = inexU; Eres = EU;
        if (q >> f.sigW) q >>= 1;
    } else {
        int p = emin - (f.sigW - 1);
        roundAt(p, q, inexact);
        if (q == 0) {
            flags |= FL_UF | FL_NX;
            return recZero(f, sign);
        }
        int nb = bitlen(q);
        Eres = p + nb - 1;
        q <<= (f.sigW - nb);
    }
    if (inexact) { flags |= FL_NX; if (tiny) flags |= FL_UF; }
    if (Eres > emax) {
        flags |= FL_OF | FL_NX;
        bool toInf;
        switch (rm) {
            case 0: case 4: toInf = true; break;
            case 2: toInf = sign; break;
            case 3: toInf = !sign; break;
            default: toInf = false; break;
        }
        if (toInf) return recInf(f, sign);
        return recPack(f, sign, emax, (((uint64_t)1) << f.sigW) - 1);
    }
    return recPack(f, sign, Eres, (uint64_t)q);
}

// hardfloat MulAddRecFN: op bit1 negates product, bit0 negates c
static inline u128 mulAdd(Fmt f, u128 a, u128 b, u128 c, int op, int rm, int& flags) {
    Raw ra = rawRec(a, f), rb = rawRec(b, f), rc = rawRec(c, f);
    bool sP = ra.sign ^ rb.sign ^ ((op >> 1) & 1);
    bool sC = rc.sign ^ (op & 1);
    bool invalid = ra.isSNaN || rb.isSNaN || rc.isSNaN ||
                   (ra.isInf && rb.isZero) || (ra.isZero && rb.isInf) ||
                   (!ra.isNaN && !rb.isNaN && (ra.isInf || rb.isInf) && rc.isInf && (sP != sC));
    if (invalid) flags |= FL_NV;
    if (ra.isNaN || rb.isNaN || rc.isNaN || invalid) return recNaN(f);
    if (ra.isInf || rb.isInf) return recInf(f, sP);
    if (rc.isInf) return recInf(f, sC);
    bool zP = ra.isZero || rb.isZero;
    if (zP) {
        if (rc.isZero) return recZero(f, (sP == sC) ? sP : (rm == 2));
        return roundPack(f, sC, rc.sig, rc.e, rm, flags);
    }
    u128 P = (u128)ra.sig * rb.sig;
    int eP = ra.e + rb.e;
    if (rc.isZero) return roundPack(f, sP, P, eP, rm, flags);
    u128 C = rc.sig; int eC = rc.e;
    int topP = eP + bitlen(P), topC = eC + bitlen(C);
    int maxtop = topP > topC ? topP : topC;
    int mine = eP < eC ? eP : eC;
    int base = (mine > maxtop - 124 ? mine : maxtop - 124) - 1;
    auto align = [&](u128 v, int ev) -> u128 {
        if (ev >= base) return v << (ev - base);
        int s = base + 1 - ev;
        u128 v1; bool st;
        if (s >= 128) { v1 = 0; st = v != 0; }
        else { v1 = v >> s; st = (v & mask128(s)) != 0; }
        return (v1 << 1) | (st ? 1 : 0);
    };
    u128 X = align(P, eP), Y = align(C, eC);
    bool s; u128 m;
    if (sP == sC) { s = sP; m = X + Y; }
    else if (X >= Y) { s = sP; m = X - Y; }
    else { s = sC; m = Y - X; }
    if (m == 0) return recZero(f, rm == 2);
    return roundPack(f, s, m, base, rm, flags);
}

// RecFNToRecFN (general; narrowing rounds, widening exact)
static inline u128 recToRec(Fmt fi, Fmt fo, u128 x, int rm, int& flags, bool tinyBefore = false) {
    Raw r = rawRec(x, fi);
    if (r.isNaN) { if (r.isSNaN) flags |= FL_NV; return recNaN(fo); }
    if (r.isInf) return recInf(fo, r.sign);
    if (r.isZero) return recZero(fo, r.sign);
    return roundPack(fo, r.sign, r.sig, r.e, rm, flags, tinyBefore);
}
static inline u128 isqrt128(u128 x, bool& exact) {
    u128 res = 0, bit = (u128)1 << 126;
    while (bit > x) bit >>= 2;
    while (bit != 0) {
        if (x >= res + bit) { x -= res + bit; res = (res >> 1) + bit; }
        else res >>= 1;
        bit >>= 2;
    }
    exact = x == 0;
    return res;
}
// hardfloat DivSqrtRecF64 value semantics (D format); tininess before rounding
static inline u128 divSqrtD(bool sqrtOp, u128 a, u128 b, int rm, int& flags) {
    Raw ra = rawRec(a, FD), rb = rawRec(b, FD);
    if (sqrtOp) {
        bool inv = ra.isSNaN || (!ra.isNaN && !ra.isZero && ra.sign);
        if (inv) flags |= FL_NV;
        if (ra.isNaN || inv) return recNaN(FD);
        if (ra.isInf) return recInf(FD, ra.sign);
        if (ra.isZero) return recZero(FD, ra.sign);
        u128 m = ra.sig; int e = ra.e;
        if (e & 1) { m <<= 1; e -= 1; }
        int k = 120 - bitlen(m); if (k & 1) k--;
        m <<= k; e -= k;
        bool exact; u128 r = isqrt128(m, exact);
        u128 mag = (r << 1) | (exact ? 0 : 1);
        return roundPack(FD, false, mag, e / 2 - 1, rm, flags, true);
    }
    bool sign = ra.sign ^ rb.sign;
    bool inv = ra.isSNaN || rb.isSNaN || (ra.isZero && rb.isZero) || (ra.isInf && rb.isInf);
    if (inv) flags |= FL_NV;
    if (ra.isNaN || rb.isNaN || inv) return recNaN(FD);
    if (ra.isInf) return recInf(FD, sign);
    if (rb.isZero) { flags |= FL_DZ; return recInf(FD, sign); }
    if (ra.isZero || rb.isInf) return recZero(FD, sign);
    u128 n = (u128)ra.sig << 72;
    u128 q = n / rb.sig, rem = n % rb.sig;
    u128 mag = (q << 1) | (rem ? 1 : 0);
    return roundPack(FD, sign, mag, ra.e - rb.e - 73, rm, flags, true);
}

// ---- recoding helpers (hardfloat recFNFromFN / fNFromRecFN) ----
static inline u128 recFromFN(Fmt f, uint64_t in) {
    int expW = f.expW, sigW = f.sigW;
    bool sign = (in >> (expW + sigW - 1)) & 1;
    uint64_t expIn = (in >> (sigW - 1)) & ((1ull << expW) - 1);
    uint64_t fractIn = in & ((1ull << (sigW - 1)) - 1);
    bool isZeroExpIn = expIn == 0, isZeroFractIn = fractIn == 0;
    int normDist = 0;
    uint64_t subnormFract = 0;
    if (isZeroExpIn && !isZeroFractIn) {
        int bl = 64 - __builtin_clzll(fractIn);   // position+1 of top bit
        normDist = (sigW - 1) - bl;
        subnormFract = (fractIn << (normDist + 1)) & ((1ull << (sigW - 1)) - 1);
    } else if (isZeroExpIn) {
        normDist = sigW - 1;  // countLeadingZeros of all-zero; masked away below
    }
    uint64_t emask = (1ull << (expW + 1)) - 1;
    uint64_t adjustedExp = ((isZeroExpIn ? ((uint64_t)normDist ^ emask) : expIn) +
                            ((1ull << (expW - 1)) | (isZeroExpIn ? 2 : 1))) & emask;
    bool isZero = isZeroExpIn && isZeroFractIn;
    bool isSpecial = ((adjustedExp >> (expW - 1)) & 3) == 3;
    bool isNaN = isSpecial && !isZeroFractIn;
    uint64_t top3 = isZero ? 0 : (adjustedExp >> (expW - 2)) & 7;
    top3 |= isNaN ? 1 : 0;
    uint64_t sigOut = isZeroExpIn ? subnormFract : fractIn;
    u128 r = (u128)sign << (expW + sigW);
    r |= (u128)top3 << (expW + sigW - 3);
    r |= (u128)(adjustedExp & ((1ull << (expW - 2)) - 1)) << (sigW - 1);
    r |= sigOut;
    return r;
}
static inline uint64_t fnFromRec(Fmt f, u128 in) {
    int expW = f.expW, sigW = f.sigW;
    bool sign = (in >> (expW + sigW)) & 1;
    uint64_t ex = bits(in, expW + sigW - 1, sigW - 1);
    uint64_t fract = bits(in, sigW - 2, 0);
    bool isZero = (ex >> (expW - 2)) == 0;
    bool isSpecial = (ex >> (expW - 1)) == 3;
    bool isNaN = isSpecial && ((ex >> (expW - 2)) & 1);
    bool isInf = isSpecial && !((ex >> (expW - 2)) & 1);
    uint64_t minNormExp = (1ull << (expW - 1)) + 2;
    bool isSubnormal = ex < minNormExp;
    int lg = 0; while ((1 << lg) < sigW - 1) lg++;   // log2Up(sigW-1)
    uint64_t dsd = (1 - (ex & ((1ull << lg) - 1))) & ((1ull << lg) - 1);
    uint64_t sigFull = ((isZero ? 0ull : 1ull) << (sigW - 1)) | fract;   // {0,!isZero,fract} >> 1 ... below
    uint64_t sh1 = sigFull >> 1;
    uint64_t denormFract = (dsd >= 64 ? 0 : (sh1 >> dsd)) & ((1ull << (sigW - 1)) - 1);
    uint64_t expOut = isSubnormal ? 0 : ((ex & ((1ull << expW) - 1)) - ((1ull << (expW - 1)) + 1)) & ((1ull << expW) - 1);
    if (isNaN || isInf) expOut = (1ull << expW) - 1;
    uint64_t fractOut = isSubnormal ? denormFract : (isInf ? 0 : fract);
    return ((uint64_t)sign << (expW + sigW - 1)) | (expOut << (sigW - 1)) | fractOut;
}

// ---- rocket HasFPUParameters helpers, floatTypes = {S, D}, 65-bit max ----
static inline bool isNaN_D(u128 x) { return bits(x, 63, 61) == 7; }
static inline bool isNaN_S(u128 x) { return bits(x, 31, 29) == 7; }
static inline u128 qNaN_D() { return ((u128)7 << 61) | ((u128)1 << 51); }
static inline u128 qNaN_S() { return ((u128)7 << 29) | ((u128)1 << 22); }

// FType.unsafeConvert
static inline u128 unsafeS2D(u128 x) {
    uint64_t sign = bits(x, 32, 32), fractIn = bits(x, 22, 0), expIn = bits(x, 31, 23);
    uint64_t fractOut = fractIn << 29;
    uint64_t expCode = (expIn >> 6) & 7;
    uint64_t cc = (expIn + 2048 - 256) & 0xFFF;
    uint64_t expOut = (expCode == 0 || expCode >= 6) ? ((expCode << 9) | (cc & 0x1FF)) : cc;
    return ((u128)sign << 64) | ((u128)expOut << 52) | fractOut;
}
static inline u128 unsafeD2S(u128 x) {
    uint64_t sign = bits(x, 64, 64), fractIn = bits(x, 51, 0), expIn = bits(x, 63, 52);
    uint64_t fractOut = fractIn >> 29;
    uint64_t expCode = (expIn >> 9) & 7;
    uint64_t cc = (expIn + 256 - 2048) & 0xFFF;
    uint64_t expOut = (expCode == 0 || expCode >= 6) ? ((expCode << 6) | (cc & 0x3F)) : (cc & 0x1FF);
    return ((u128)sign << 32) | ((u128)expOut << 23) | fractOut;
}
static inline u128 unswizzle(u128 x) {   // Cat(x(31), x(52), x(30,0))
    return ((u128)bits(x, 31, 31) << 32) | ((u128)bits(x, 52, 52) << 31) | bits(x, 30, 0);
}
static inline bool isBoxD(u128 x) { return bits(x, 64, 60) == 0x1F; }
// unbox(x, tag, exactType)
static inline u128 unboxNone(u128 x, int tag) {          // exactType None -> D format
    if (tag == 1) return x;
    return isBoxD(x) ? unsafeS2D(unswizzle(x)) : qNaN_D();
}
static inline u128 unboxS(u128 x) {                      // exactType S
    return unswizzle(x) | (isBoxD(x) ? 0 : qNaN_S());
}
// box(x, S): wrap a 33-bit S recoded value into the 65-bit NaN box
static inline u128 boxS(u128 y) {
    u128 r = ((u128)0xF << 61) | ((u128)1 << 60) | ((u128)0x7F << 53);
    r |= (u128)bits(y, 31, 31) << 52;
    r |= (u128)0xFFFFF << 32;
    r |= (u128)bits(y, 32, 32) << 31;
    r |= bits(y, 30, 0);
    return r;
}
static inline u128 box(u128 x, bool dbl) { return dbl ? (x & mask128(65)) : boxS(x); }
// recode(x, tag): tag 0 = single (NaN-box upper bits), 1 = double
static inline u128 recode(uint64_t x, bool dbl) {
    if (!dbl) x |= 0xFFFFFFFF00000000ull;
    u128 d = recFromFN(FD, x);
    u128 s = recFromFN(FS, x & 0xFFFFFFFFull);
    if (!isNaN_D(d)) return d;
    // box(d, D, s, S) swizzle
    u128 r = (u128)bits(d, 64, 61) << 61;
    r |= (u128)(bits(d, 51, 32) == 0xFFFFF ? 1 : 0) << 60;
    r |= (u128)bits(d, 59, 53) << 53;
    r |= (u128)bits(s, 31, 31) << 52;
    r |= (u128)bits(d, 51, 32) << 32;
    r |= (u128)bits(s, 32, 32) << 31;
    r |= bits(s, 30, 0);
    return r;
}
// ieee(x) with NaN-box handling (maxType D)
static inline uint64_t ieee(u128 x) {
    uint64_t unrec = fnFromRec(FD, x);
    if (!isNaN_D(x)) return unrec;
    uint64_t prev = fnFromRec(FS, unswizzle(x));
    return (unrec & 0xFFFFFFFF00000000ull) | (prev & 0xFFFFFFFFull);
}
// FType.classify
static inline uint64_t classify(u128 x, Fmt f) {
    int exp = f.expW, sig = f.sigW;
    bool sign = bits(x, sig + exp, sig + exp);
    uint64_t code = bits(x, exp + sig - 1, exp + sig - 3);
    uint64_t codeHi = code >> 1;
    bool isSpecial = codeHi == 3;
    bool isHighSubnormalIn = bits(x, exp + sig - 3, sig - 1) < 2;
    bool isSubnormal = code == 1 || (codeHi == 1 && isHighSubnormalIn);
    bool isNormal = (codeHi == 1 && !isHighSubnormalIn) || codeHi == 2;
    bool isZero = code == 0;
    bool isInf = isSpecial && !(code & 1);
    bool isNaN = code == 7;
    bool isSNaN = isNaN && !bits(x, sig - 2, sig - 2);
    bool isQNaN = isNaN && bits(x, sig - 2, sig - 2);
    return ((uint64_t)isQNaN << 9) | ((uint64_t)isSNaN << 8) | ((uint64_t)(isInf && !sign) << 7) |
           ((uint64_t)(isNormal && !sign) << 6) | ((uint64_t)(isSubnormal && !sign) << 5) |
           ((uint64_t)(isZero && !sign) << 4) | ((uint64_t)(isZero && sign) << 3) |
           ((uint64_t)(isSubnormal && sign) << 2) | ((uint64_t)(isNormal && sign) << 1) | (uint64_t)(isInf && sign);
}
// hardfloat CompareRecFN on D format
struct Cmp { bool lt, eq; int flags; };
static inline Cmp compareD(u128 a, u128 b, bool signaling) {
    Raw ra = rawRec(a, FD), rb = rawRec(b, FD);
    Cmp c{false, false, 0};
    bool ordered = !ra.isNaN && !rb.isNaN;
    bool invalid = ra.isSNaN || rb.isSNaN || (signaling && !ordered);
    if (invalid) c.flags = FL_NV;
    if (!ordered) return c;
    if (ra.isZero && rb.isZero) { c.eq = true; return c; }
    // magnitude compare: inf > finite
    auto magCmp = [](const Raw& x, const Raw& y) -> int {
        if (x.isZero) return y.isZero ? 0 : -1;
        if (y.isZero) return 1;
        if (x.isInf) return y.isInf ? 0 : 1;
        if (y.isInf) return -1;
        if (x.sExp != y.sExp) return x.sExp < y.sExp ? -1 : 1;
        if (x.sig != y.sig) return x.sig < y.sig ? -1 : 1;
        return 0;
    };
    // signed compare
    int res;
    bool sa = ra.isZero ? false : ra.sign, sb = rb.isZero ? false : rb.sign;
    if (sa != sb) res = sa ? -1 : 1;
    else { int m = magCmp(ra, rb); res = sa ? -m : m; }
    c.lt = res < 0; c.eq = res == 0;
    return c;
}
// hardfloat RecFNToIN (D input), returns value and intExceptionFlags {invalid, overflow, inexact}
static inline uint64_t recToIN(u128 x, int rm, bool signedOut, int width, int& iflags) {
    Raw r = rawRec(x, FD);
    iflags = 0;
    bool excSign = !r.isNaN && r.sign;
    uint64_t wmask = width == 64 ? ~0ull : ((1ull << width) - 1);
    uint64_t excOut = ((signedOut == excSign) ? (1ull << (width - 1)) : 0) | (!excSign ? ((1ull << (width - 1)) - 1) : 0);
    if (r.isNaN || r.isInf) { iflags = 4; return excOut & wmask; }
    if (r.isZero) return 0;
    // integer magnitude = round(sig * 2^e)
    u128 q; bool inexact = false;
    if (r.e >= 0) {
        if (r.e > 70) { iflags = 2; return excOut & wmask; }
        q = (u128)r.sig << r.e;
    } else {
        int s = -r.e;
        u128 mag = r.sig;
        u128 qq; bool half, sticky;
        if (s > 64) { qq = 0; half = false; sticky = true; }
        else { qq = mag >> s; half = (mag >> (s - 1)) & 1; sticky = (mag & mask128(s - 1)) != 0; }
        inexact = half || sticky;
        bool up = false;
        switch (rm) {
            case 0: up = half && (sticky || (qq & 1)); break;
            case 2: up = inexact && r.sign; break;
            case 3: up = inexact && !r.sign; break;
            case 4: up = half; break;
            case 6: if (inexact) qq |= 1; break;
            default: break;
        }
        q = qq + (up ? 1 : 0);
    }
    bool overflow;
    if (signedOut) {
        u128 lim = r.sign ? ((u128)1 << (width - 1)) : (((u128)1 << (width - 1)) - 1);
        overflow = q > lim;
    } else {
        overflow = r.sign ? (q != 0) : (q > (u128)wmask);
    }
    if (overflow) { iflags = 2; return excOut & wmask; }
    if (inexact) iflags = 1;
    uint64_t v = (uint64_t)q;
    if (r.sign) v = (uint64_t)(-(int64_t)v);
    return v & wmask;
}
} // namespace fpm

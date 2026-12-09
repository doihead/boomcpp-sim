// Shared helpers for the BoomFrontend model.
#pragma once
#include <cstdint>
#include <cstring>
#include <cstddef>
#include "params.hh"

namespace fe {
typedef uint64_t u64;
typedef uint32_t u32;
static inline u64 msk(int w) { return w >= 64 ? ~0ull : ((1ull << w) - 1); }
static inline u64 bit(u64 v, int i) { return (v >> i) & 1; }
static inline u64 bits(u64 v, int hi, int lo) { return (v >> lo) & msk(hi - lo + 1); }
static inline u64 sext(u64 v, int w) { return (u64)(((int64_t)(v << (64 - w))) >> (64 - w)); }
static const u64 M40 = (1ull << cfg::vaddrBitsExtended) - 1;   // vaddrBitsExtended mask
static const u64 GHM = cfg::globalHistoryLength >= 64 ? ~0ull : (1ull << (cfg::globalHistoryLength & 63)) - 1;   // old_history width

// 120-bit value (bpd meta)
struct U128 {
    u64 lo = 0, hi = 0;
    bool operator==(const U128& o) const { return lo == o.lo && hi == o.hi; }
    U128 shr(int s) const {
        U128 r;
        if (s == 0) return *this;
        if (s >= 64) { r.lo = hi >> (s - 64); r.hi = 0; }
        else { r.lo = (lo >> s) | (hi << (64 - s)); r.hi = hi >> s; }
        return r;
    }
    u64 slice(int lo_bit, int w) const { return shr(lo_bit).lo & msk(w); }
};

// Synchronous-read memory read port: the address is registered on the read
// posedge, data is read combinationally from the array afterwards.
// SRAM_HOLD = true: address register only updates when enabled and the output
// always shows mem[addr]; false: output is 0 when the read was not enabled.
#ifndef FE_SRAM_HOLD
#define FE_SRAM_HOLD 1
#endif
struct RdPort {
    u32 en_d = 0;      // bool (u32: the port is part of a padding-free snapshot region, see fe_bpd.hh BPD::latch)
    u32 addr_d = 0;
    bool on() const { return FE_SRAM_HOLD || en_d; }
    void read(bool en, u32 addr) {
#if FE_SRAM_HOLD
        if (en) addr_d = addr;
        en_d = true;
#else
        en_d = en;
        addr_d = addr;
#endif
    }
};

// Chisel MaxPeriodFibonacciLFSR (seed 1)
template <int W, int T0, int T1, int T2 = 0, int T3 = 0>
struct LFSR {
    u32 s = 0;
    void reset() { s = 1; }
    void step() {
        u32 nb = ((s >> (T0 - 1)) ^ (s >> (T1 - 1))) & 1;
        if (T2) nb ^= (s >> (T2 - 1)) & 1;
        if (T3) nb ^= (s >> (T3 - 1)) & 1;
        s = ((s << 1) | nb) & (u32)msk(W);
    }
};

// GlobalHistory
struct GHist {
    u64 old = 0;
    bool cs = false, nsnt = false, nst = false;   // current_saw_not_taken, new_saw_not_taken, new_saw_taken
    u32 ras = 0;
};
// ===: old_history, new_saw_* compared (current_saw not compared)
static inline bool ghist_eq(const GHist& a, const GHist& b) {
    return a.old == b.old && a.nsnt == b.nsnt && a.nst == b.nst;
}
static inline bool is_last_bank(u64 a) { return NBANKS == 2 && bits(a, LG_BLOCK - 1, LG_BANK) == (u64)(numChunks - 1); }
static inline u32 bank_of(u64 a) { return NBANKS == 2 ? (u32)bit(a, LG_BANK) : 0; }
static inline u64 bank_align(u64 a) { return a & ~(u64)(bankBytes - 1); }
// GlobalHistory.histories(bank)
static inline u64 ghist_hist(const GHist& g, int bank) {
    if (NBANKS == 1 || bank == 0) return g.old;
    return g.nst ? (g.old << 1) | 1 : g.nsnt ? g.old << 1 : g.old;
}
static inline u32 ras_wrap_inc(u32 x) { return x == (u32)(RAS_N - 1) ? 0 : (x + 1) & (u32)msk(clog2(RAS_N)); }
static inline u32 ras_wrap_dec(u32 x) { return x == 0 ? (u32)(RAS_N - 1) : (x - 1) & (u32)msk(clog2(RAS_N)); }
// GlobalHistory.update
static inline GHist ghist_update(const GHist& g, u32 branches, bool cfi_taken, bool cfi_is_br, u32 cfi_idx,
                                 bool cfi_valid, u64 addr, bool is_call, bool is_ret) {
    const u32 FM = (u32)msk(FW);
    u32 ci = cfi_idx & (FW - 1);
    u32 oh = 1u << ci;
    u32 masklower = (oh << 1) - 1;   // MaskLower(oh)
    u32 ntb = branches & (cfi_valid ? (masklower & ~((cfi_is_br && cfi_taken) ? oh : 0u)) : FM) & FM;
    GHist r;
    r.cs = false;
    if (NBANKS == 1) {
        bool saw_nt = ntb != 0 || g.cs;
        if (cfi_is_br && cfi_taken && cfi_valid) r.old = (g.old << 1) | 1;
        else if (saw_nt) r.old = g.old << 1;
        else r.old = g.old;
        r.nsnt = false; r.nst = false;
    } else {
        u64 base = ghist_hist(g, 1);
        bool in_b0 = cfi_valid && cfi_taken && ci < (u32)BW;
        bool ignore_b1 = in_b0 || is_last_bank(addr);
        bool first_nt = (ntb & (u32)msk(BW)) != 0 || g.cs;
        if (ignore_b1) {
            r.old = base;
            r.nsnt = first_nt;
            r.nst = cfi_is_br && in_b0;
        } else {
            r.old = (cfi_is_br && in_b0) ? (base << 1) | 1 : first_nt ? base << 1 : base;
            r.nsnt = (ntb >> BW) != 0;
            r.nst = cfi_valid && cfi_taken && cfi_is_br && !in_b0;
        }
    }
    r.old &= GHM;
    r.ras = (cfi_valid && is_call) ? ras_wrap_inc(g.ras) : (cfi_valid && is_ret) ? ras_wrap_dec(g.ras) : g.ras;
    return r;
}
// fetchMask / nextFetch
static inline u32 fetch_mask(u64 pc) {
    const u32 FM = (u32)msk(FW);
    if (NBANKS == 1) return (FM << bits(pc, FW_LG, 1)) & FM;
    u32 shamt = (u32)bits(pc, FW_LG - 1, 1);
    u32 end_mask = is_last_bank(pc) ? (u32)msk(FW / 2) : FM;
    return (FM << shamt) & end_mask & FM;
}
static inline u64 next_fetch(u64 pc) {
    if (NBANKS == 1) return (bank_align(pc) + bankBytes) & M40;
    return (bank_align(pc) + (is_last_bank(pc) ? bankBytes : fetchBytes)) & M40;
}
static inline u32 bank_mask(u64 pc) { return NBANKS == 1 ? 1u : is_last_bank(pc) ? 1u : 3u; }

} // namespace fe

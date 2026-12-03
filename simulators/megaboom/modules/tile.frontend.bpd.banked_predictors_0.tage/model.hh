#pragma once
#include "kernel/module.hh"
#include "TageBranchPredictorBank_ports.hh"
#include <cstddef>
#include <cstring>
#include <vector>
#include "params.hh"
// TageBranchPredictorBank with tageNTables TageTables + the (identical) alloc LFSRs absorbed.
namespace tagebank {
static inline uint64_t mk(unsigned w) { return w >= 64 ? ~0ull : ((1ull << w) - 1); }
constexpr unsigned BW = bankWidth;
static_assert(BW <= 8, "way masks are uint8_t");

struct Table {
  unsigned nRows = 0, logN = 0, tagSz = 0, histLen = 0;
  // memories: entry = valid<<(tagSz+3) | tag<<3 | ctr
  std::vector<uint32_t> tbl;     // nRows*BW
  std::vector<uint8_t> hi, lo;   // nRows, BW-bit way masks
  // registers
  uint8_t doing_reset, wb_enq;
  uint32_t reset_idx, clear_u_ctr, raddr, s2_tag;
  uint8_t f3_valid[BW], f3_ctr[BW], f3_u[BW];
  uint32_t wb_tags[nWrBypassEntries], wb_idxs[nWrBypassEntries];
  uint8_t wb[nWrBypassEntries][BW];
  // update input registers (in parent)
  uint8_t u_mask[BW], u_taken[BW], u_alloc[BW], u_old[BW], u_umask[BW], u_u[BW];
  uint64_t u_pc, u_hist;

  void setup(unsigned n, unsigned h, unsigned t) {
    nRows = n; histLen = h; tagSz = t; logN = clog2(n);
    tbl.assign(n * BW, 0); hi.assign(n, 0); lo.assign(n, 0);
    doing_reset = wb_enq = 0; reset_idx = clear_u_ctr = raddr = s2_tag = 0;
    memset(f3_valid, 0, BW); memset(f3_ctr, 0, BW); memset(f3_u, 0, BW);
    memset(wb_tags, 0, sizeof wb_tags); memset(wb_idxs, 0, sizeof wb_idxs); memset(wb, 0, sizeof wb);
    memset(u_mask, 0, BW); memset(u_taken, 0, BW); memset(u_alloc, 0, BW); memset(u_old, 0, BW);
    memset(u_umask, 0, BW); memset(u_u, 0, BW); u_pc = u_hist = 0;
  }
  uint64_t fold(uint64_t hist, unsigned l) const {
    uint64_t h = hist & mk(histLen), r = 0;
    for (unsigned i = 0; i < histLen; i += l) r ^= (h >> i) & mk(l);
    return r;
  }
  void hash(uint64_t pc, uint64_t hist, uint32_t &idx, uint32_t &tag) const {
    uint64_t u = pc >> fetchIdxShift;
    idx = (uint32_t)((u ^ fold(hist, logN)) & mk(logN));
    tag = (uint32_t)(((u >> logN) ^ fold(hist, tagSz)) & mk(tagSz));
  }
  static uint8_t inc_ctr(uint8_t c, bool t) { return !t ? (c == 0 ? 0 : c - 1) : (c == 7 ? 7 : c + 1); }

  void latch(bool reset, bool f1v, uint64_t f1pc, uint64_t ghist) {
    // s2 -> f3
    for (unsigned w = 0; w < BW; w++) {
      uint32_t e = tbl[raddr * BW + w];
      bool v = (e >> (tagSz + 3)) & 1;
      uint32_t tg = (e >> 3) & mk(tagSz);
      f3_valid[w] = v && tg == s2_tag && !doing_reset;
      f3_ctr[w] = e & 7;
      f3_u[w] = (((hi[raddr] >> w) & 1) << 1) | ((lo[raddr] >> w) & 1);
    }
    uint32_t s1_idx, s1_tag;
    hash(f1pc, ghist, s1_idx, s1_tag);
    s2_tag = s1_tag;
    if (f1v) raddr = s1_idx;
    // writes
    unsigned cb = logUBitPeriod + logN;
    bool doing_clear_u = (clear_u_ctr & mk(logUBitPeriod)) == 0;
    bool clr_hi = doing_clear_u && ((clear_u_ctr >> cb) & 1);
    bool clr_lo = doing_clear_u && !((clear_u_ctr >> cb) & 1);
    uint32_t clear_idx = (clear_u_ctr >> logUBitPeriod) & mk(logN);
    bool any_mask = false, any_u = false;
    for (unsigned w = 0; w < BW; w++) { any_mask |= u_mask[w]; any_u |= u_umask[w]; }
    if (doing_reset || any_mask || any_u || doing_clear_u) {
      uint32_t uidx, utag;
      hash(u_pc, u_hist, uidx, utag);
      bool wb_hit = false;
      unsigned hidx = 0;
      for (unsigned i = 0; i < nWrBypassEntries; i++)
        if (!doing_reset && wb_tags[i] == utag && wb_idxs[i] == uidx) { wb_hit = true; hidx = i; break; }
      uint8_t nctr[BW];
      for (unsigned w = 0; w < BW; w++)
        nctr[w] = u_alloc[w] ? (u_taken[w] ? 4 : 3)
                             : (wb_hit ? inc_ctr(wb[hidx][w], u_taken[w]) : inc_ctr(u_old[w], u_taken[w]));
      if (doing_reset) {
        for (unsigned w = 0; w < BW; w++) tbl[reset_idx * BW + w] = 0;
        hi[reset_idx] = 0; lo[reset_idx] = 0;
      } else {
        for (unsigned w = 0; w < BW; w++)
          if (u_mask[w]) tbl[uidx * BW + w] = (1u << (tagSz + 3)) | (utag << 3) | nctr[w];
        if (clr_hi) hi[clear_idx] = 0;
        else for (unsigned w = 0; w < BW; w++) if (u_umask[w]) hi[uidx] = (hi[uidx] & ~(1 << w)) | (((u_u[w] >> 1) & 1) << w);
        if (clr_lo) lo[clear_idx] = 0;
        else for (unsigned w = 0; w < BW; w++) if (u_umask[w]) lo[uidx] = (lo[uidx] & ~(1 << w)) | ((u_u[w] & 1) << w);
      }
      if (any_mask) {
        if (wb_hit) memcpy(wb[hidx], nctr, BW);
        else {
          memcpy(wb[wb_enq], nctr, BW); wb_tags[wb_enq] = utag; wb_idxs[wb_enq] = uidx;
          wb_enq = (wb_enq + 1) % nWrBypassEntries;
        }
      }
    }
    // control regs
    uint8_t ndr = doing_reset;
    if (reset_idx == nRows - 1) ndr = 0;
    uint32_t nri = (reset_idx + doing_reset) & mk(logN);
    uint32_t ncu = doing_reset ? 1 : ((clear_u_ctr + 1) & mk(cb + 1));
    if (reset) { ndr = 1; nri = 0; ncu = 0; wb_enq = 0; }
    doing_reset = ndr; reset_idx = nri; clear_u_ctr = ncu;
  }
};

// Bit layout of TageMeta.asUInt (allocate is the LSB field; Chisel Bundle fields MSB-first).
constexpr unsigned kAllocW = 1 + tableIdxBits;
constexpr unsigned kOffAlloc = 0;
constexpr unsigned kOffCtr = kOffAlloc + kAllocW * BW;
constexpr unsigned kOffU = kOffCtr + 3 * BW;
constexpr unsigned kOffAlt = kOffU + 2 * BW;
constexpr unsigned kOffProv = kOffAlt + BW;
constexpr unsigned kMetaBits = kOffProv + kAllocW * BW;

struct Meta {
  uint64_t w[2] = {0, 0};
  void set(unsigned b, unsigned n, uint64_t v) {
    w[b >> 6] |= v << (b & 63);
    if ((b & 63) + n > 64) w[(b >> 6) + 1] |= v >> (64 - (b & 63));
  }
  unsigned get(unsigned b, unsigned n) const {
    uint64_t v = w[b >> 6] >> (b & 63);
    if ((b & 63) + n > 64) v |= w[(b >> 6) + 1] << (64 - (b & 63));
    return (unsigned)(v & mk(n));
  }
};
static_assert(kMetaBits <= 128, "meta wider than 2 words");
}  // namespace tagebank

struct TageBranchPredictorBankModel : boomcpp::Module<TageBranchPredictorBankPorts> {
  using P = TageBranchPredictorBankPorts;
  static constexpr unsigned BW = tagebank::BW, NT = tagebank::tageNTables;
  // resp lanes are laid out contiguously: [f1,f2,f3][lane][taken,is_br,is_jal,pc_valid,pc_bits]
  static constexpr unsigned kRespFields = 5, kStages = 3;
  static_assert(offsetof(decltype(P::in), io_resp_in_0_f3_3_predicted_pc_bits) -
                        offsetof(decltype(P::in), io_resp_in_0_f1_0_taken) ==
                    (kStages * BW * kRespFields - 1) * sizeof(uint64_t),
                "unexpected input resp layout");
  static_assert(offsetof(decltype(P::out), io_resp_f3_3_predicted_pc_bits) -
                        offsetof(decltype(P::out), io_resp_f1_0_taken) ==
                    (kStages * BW * kRespFields - 1) * sizeof(uint64_t),
                "unexpected output resp layout");

  tagebank::Table T[NT];
  // s1_update regs
  uint64_t s1_valid, s1_mispred, s1_repair, s1_btbm, s1_pc, s1_br_mask, s1_cfi_v, s1_cfi_idx, s1_cfi_taken,
      s1_cfi_mis, s1_ghist;
  tagebank::Meta s1_meta;
  uint64_t f1v, f1pc;
  uint8_t lfsr;

  void init() override {
    for (unsigned t = 0; t < NT; t++)
      T[t].setup(tagebank::tableInfo[t][0], tagebank::tableInfo[t][1], tagebank::tableInfo[t][2]);
    s1_valid = s1_mispred = s1_repair = s1_btbm = s1_pc = s1_br_mask = s1_cfi_v = s1_cfi_idx = s1_cfi_taken =
        s1_cfi_mis = s1_ghist = 0;
    s1_meta = {};
    f1v = f1pc = 0; lfsr = 0;
  }

  // PriorityEncoder over the alloc-candidate vector, padded to 2^tableIdxBits (default: all ones).
  static unsigned penc(unsigned x) { return x ? __builtin_ctz(x) : (1u << tagebank::tableIdxBits) - 1; }

  void evaluate() override {
    auto &i = ports.in; auto &o = ports.out;
    const uint64_t *rin = &i.io_resp_in_0_f1_0_taken;
    uint64_t *rout = &o.io_resp_f1_0_taken;
    memcpy(rout, rin, kStages * BW * kRespFields * sizeof(uint64_t));
    const uint64_t *f3in = rin + 2 * BW * kRespFields;
    uint64_t *f3out = rout + 2 * BW * kRespFields;
    using namespace tagebank;
    Meta meta;
    for (unsigned w = 0; w < BW; w++) {
      unsigned altpred = f3in[w * kRespFields] & 1, final_alt = altpred, taken = altpred, provided = 0, provider = 0;
      for (unsigned t = 0; t < NT; t++) {
        unsigned hit = T[t].f3_valid[w], ctr = T[t].f3_ctr[w];
        if (hit) { taken = (ctr == 3 || ctr == 4) ? altpred : (ctr >> 2); final_alt = altpred; }
        provided |= hit;
        if (hit) { provider = t; altpred = ctr >> 2; }
      }
      f3out[w * kRespFields] = taken;
      unsigned slots = 0;
      for (unsigned t = 0; t < NT; t++) if (!T[t].f3_valid[w] && T[t].f3_u[w] == 0) slots |= 1u << t;
      if (provided) slots &= ~((2u << provider) - 1);
      unsigned first = penc(slots), masked = penc(slots & lfsr);
      unsigned alloc = ((slots >> masked) & 1) ? masked : first;
      meta.set(kOffAlloc + kAllocW * w, kAllocW, ((slots != 0) << tableIdxBits) | alloc);
      meta.set(kOffCtr + 3 * w, 3, T[provider].f3_ctr[w]);
      meta.set(kOffU + 2 * w, 2, T[provider].f3_u[w]);
      meta.set(kOffAlt + w, 1, final_alt != taken);
      meta.set(kOffProv + kAllocW * w, kAllocW, (provided << tableIdxBits) | provider);
    }
    o.io_f3_meta[0] = meta.w[0]; o.io_f3_meta[1] = meta.w[1];
  }

  void latch() override {
    using namespace tagebank;
    auto &i = ports.in;
    // s1 update -> table update regs
    const Meta &m = s1_meta;
    bool commit = s1_valid && !s1_mispred && !s1_repair && s1_btbm == 0;
    uint8_t mask[NT][BW] = {}, umask[NT][BW] = {}, alloc[NT][BW] = {}, uu[NT][BW];
    uint8_t taken[BW], old[BW];
    for (unsigned w = 0; w < BW; w++) {
      taken[w] = s1_cfi_v && s1_cfi_idx == w && s1_cfi_taken;
      old[w] = m.get(kOffCtr + 3 * w, 3);
      unsigned pu = m.get(kOffU + 2 * w, 2);
      bool mis = s1_cfi_idx == w && s1_cfi_mis;
      unsigned nu = !m.get(kOffAlt + w, 1) ? pu : (mis ? (pu == 0 ? 0 : pu - 1) : (pu == 3 ? 3 : pu + 1));
      for (unsigned t = 0; t < NT; t++) uu[t][w] = nu;
      unsigned prov = m.get(kOffProv + kAllocW * w, kAllocW);
      if (((s1_br_mask >> w) & 1) && commit && (prov >> tableIdxBits)) {
        unsigned p = prov & mk(tableIdxBits);
        if (p < NT) { mask[p][w] = 1; umask[p][w] = 1; }
      }
    }
    if (commit && s1_cfi_mis && s1_cfi_v) {
      unsigned idx = s1_cfi_idx & mk(clog2(BW));
      unsigned al = m.get(kOffAlloc + kAllocW * idx, kAllocW);
      unsigned prov = m.get(kOffProv + kAllocW * idx, kAllocW);
      if (al >> tableIdxBits) {
        unsigned a = al & mk(tableIdxBits);
        if (a < NT) { mask[a][idx] = 1; alloc[a][idx] = 1; umask[a][idx] = 1; uu[a][idx] = 0; }
      } else if (prov >> tableIdxBits) {
        unsigned p = prov & mk(tableIdxBits);
        for (unsigned t = p + 1; t < NT; t++) { umask[t][idx] = 1; uu[t][idx] = 0; }
      }
    }
    for (unsigned t = 0; t < NT; t++) {
      T[t].latch(i.reset & 1, f1v & 1, f1pc, i.io_f1_ghist);
      auto &X = T[t];
      for (unsigned w = 0; w < BW; w++) {
        X.u_mask[w] = mask[t][w]; X.u_taken[w] = taken[w]; X.u_alloc[w] = alloc[t][w];
        X.u_old[w] = old[w]; X.u_umask[w] = umask[t][w]; X.u_u[w] = uu[t][w];
      }
      X.u_pc = s1_pc; X.u_hist = s1_ghist;
    }
    s1_valid = i.io_update_valid; s1_mispred = i.io_update_bits_is_mispredict_update;
    s1_repair = i.io_update_bits_is_repair_update; s1_btbm = i.io_update_bits_btb_mispredicts;
    s1_pc = i.io_update_bits_pc; s1_br_mask = i.io_update_bits_br_mask; s1_cfi_v = i.io_update_bits_cfi_idx_valid;
    s1_cfi_idx = i.io_update_bits_cfi_idx_bits; s1_cfi_taken = i.io_update_bits_cfi_taken;
    s1_cfi_mis = i.io_update_bits_cfi_mispredicted; s1_ghist = i.io_update_bits_ghist;
    s1_meta.w[0] = i.io_update_bits_meta[0]; s1_meta.w[1] = i.io_update_bits_meta[1];
    f1v = i.io_f0_valid; f1pc = i.io_f0_pc;
    // 6-bit Fibonacci LFSR (taps 5,4) shared by all lanes' alloc choice
    if (i.reset & 1) lfsr = 1;
    else lfsr = (uint8_t)((((lfsr >> 5) ^ (lfsr >> 4)) & 1) | ((lfsr << 1) & 0x3f));
  }
};

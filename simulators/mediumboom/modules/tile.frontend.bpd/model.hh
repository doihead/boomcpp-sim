#pragma once
// BOOM v3 BranchPredictor (TAGE-L): wrapper over params::nBanks ComposedBranchPredictorBanks
// (loop, tage, btb, ubtb, bim) each modelled in one Bank struct.
// SRAMs (SyncReadMem) are modelled as: on clk, if (en) raddr <= addr; rdata = ram[raddr]
// (combinational from current array contents, i.e. write-first across cycles).
#include <cstddef>
#include <cstring>
#include <utility>
#if defined(__AVX512F__)
#include <immintrin.h>
#endif
#include "kernel/module.hh"
#include "BranchPredictor_ports.hh"
#include "params.hh"

namespace bpd_detail {
using namespace bpd_params;
typedef unsigned __int128 u128;
constexpr int W = bankWidth;
constexpr int ubWayBits = log2c(ubtbWays);
constexpr int btbIdxBits = log2c(btbSets);
constexpr int bimIdxBits = log2c(bimSets);
constexpr int loopIdxBits = log2c(loopSets);
// ComposedBranchPredictorBank meta layout (LSB first): bim, ubtb, btb, tage, loop
constexpr int bimMetaBits = 2 * W;
constexpr int ubMetaBits = W + ubWayBits;
constexpr int btbMetaBits = log2c(btbWays);
constexpr int tA = 0, tCtr = 4 * W, tU = 7 * W, tAlt = 9 * W, tProv = 10 * W, tageMetaBits = 14 * W;
constexpr int bimMetaOff = 0, ubMetaOff = bimMetaOff + bimMetaBits, btbMetaOff = ubMetaOff + ubMetaBits,
              tageMetaOff = btbMetaOff + btbMetaBits, loopMetaOff = tageMetaOff + tageMetaBits;
static_assert(tageMetaBits <= 64, "tage meta kept in a uint64_t");
static_assert(loopMetaOff + loopCntBits * W <= 120, "bank meta fits the 120-bit port");

// bit offset (mod ubWayBits) of uBTB tag meta(way)(w) in Cat(meta.asUInt, s1_idx)
constexpr int ubTagRot(int way, int w) { return (idxBits * (1 + way * bankWidth + w)) % log2c(ubtbWays); }
static_assert((log2c(ubtbWays) & (log2c(ubtbWays) - 1)) == 0, "fold uses power-of-two chunk width");
static inline uint64_t M(int b) { return b >= 64 ? ~0ull : ((1ull << b) - 1); }
static inline int64_t sext(uint64_t v, int b) { return (int64_t)(v << (64 - b)) >> (64 - b); }
static inline uint8_t bimWrite(uint8_t v, bool t) {
  if (v == 3 && t) return 3;
  if (v == 0 && !t) return 0;
  return t ? (v + 1) & 3 : (v - 1) & 3;
}
static inline int pe8(uint32_t x) {  // PriorityEncoder over 8 bits (default 7)
  for (int i = 0; i < 7; i++) if ((x >> i) & 1) return i;
  return 7;
}
// bit k set iff tags[k] == key, k < ubtbWays
static inline uint32_t ub_hitmask(const uint64_t* tags, uint64_t key) {
#if defined(__AVX512F__)
  static_assert(ubtbWays == 16, "two 8-lane compares");
  __m512i kv = _mm512_set1_epi64((long long)key);
  uint32_t lo = _mm512_cmpeq_epi64_mask(_mm512_loadu_si512(tags), kv);
  uint32_t hi = _mm512_cmpeq_epi64_mask(_mm512_loadu_si512(tags + 8), kv);
  return lo | (hi << 8);
#else
  uint32_t oh = 0;
  for (int k = 0; k < ubtbWays; k++) oh |= (uint32_t)(tags[k] == key) << k;
  return oh;
#endif
}
struct Upd {
  bool valid, mispred, repair;
  uint8_t btb_mis, br_mask;
  bool cfi_v;
  uint8_t cfi_idx;
  bool cfi_taken, cfi_mispred, cfi_is_br, cfi_is_jal;
  uint64_t pc, ghist, target, idx;
  u128 meta;
  bool commit() const { return !(mispred || repair || btb_mis != 0); }
};
struct Pred { bool taken, is_br, is_jal, pv; uint64_t pbits; };

struct TageTable {
  int nRows, logRows, histLen, tagSz;
  // state
  bool doing_reset; uint32_t reset_idx; uint32_t clear_u_ctr;
  uint16_t table[tageMaxRows][W];
  uint8_t hi_us[tageMaxRows], lo_us[tageMaxRows];
  uint32_t raddr;
  uint32_t s2_tag;
  uint64_t f3_row; uint8_t f3_hi, f3_lo;   // f3 regs: the read row (W x 16 bits) and its u bits
  uint8_t f3_ctr(int w) const { return (f3_row >> (16 * w)) & 7; }
  uint8_t f3_u(int w) const { return (((f3_hi >> w) & 1) << 1) | ((f3_lo >> w) & 1); }
  uint32_t wb_tags[2], wb_idxs[2]; uint8_t wb[2][W]; uint8_t wb_enq;
  // update inputs (registered in bank)
  // per-lane bitmasks (bit w = lane w); when u_mask|u_umask == 0 the other u_* fields are unused
  uint8_t u_mask, u_taken, u_alloc, u_umask; uint8_t u_oldctr[W], u_u[W];
  uint64_t u_pc, u_hist;

  void cfg(int n, int h, int t) { nRows = n; logRows = log2c(n); histLen = h; tagSz = t; }
  void clear() {
    int n = nRows, lr = logRows, h = histLen, t = tagSz;
    std::memset(this, 0, sizeof(*this));
    nRows = n; logRows = lr; histLen = h; tagSz = t;
  }
  template <int HL, int L>
  static inline uint64_t fold(uint64_t hist) {
    uint64_t h = hist & M(HL), r = 0;
    constexpr int n = (HL + L - 1) / L;
    for (int i = 0; i < n; i++) r ^= (h >> (i * L)) & M(L);
    return r;
  }
  template <int I>
  static inline void hash(uint64_t uidx, uint64_t hist, uint32_t& idx, uint32_t& tag) {
    constexpr int LR = log2c(tageCfg[I][0]), HL = tageCfg[I][1], TS = tageCfg[I][2];
    idx = (uint32_t)((uidx ^ fold<HL, LR>(hist)) & M(LR));
    tag = (uint32_t)(((uidx >> LR) ^ fold<HL, TS>(hist)) & M(TS));
  }
  static uint8_t inc_ctr(uint8_t c, bool t) {
    if (!t) return c == 0 ? 0 : c - 1;
    return c == 7 ? 7 : c + 1;
  }
  // latch: s1 inputs (valid, pc, ghist)
  template <int I>
  void latch(bool reset, bool s1_valid, uint64_t s1_pc, uint64_t f1_ghist, uint64_t& f3_hits, uint64_t& f3_uz) {
    constexpr int nRows = tageCfg[I][0], logRows = log2c(nRows), tagSz = tageCfg[I][2];
    uint32_t s1_idx, s1_tag;
    hash<I>(s1_pc >> fetchIdxShift, f1_ghist, s1_idx, s1_tag);
    // s2 -> f3 regs (read data from current array)
    {
      static_assert(W == 4 && sizeof(table[0]) == 8, "SWAR tag compare assumes 4 x 16-bit entries per row");
      constexpr uint64_t L = 0x0001000100010001ull;
      uint64_t row; std::memcpy(&row, table[raddr], 8);
      uint64_t pat = L * ((1ull << (tagSz + 3)) | ((uint64_t)s2_tag << 3));
      uint64_t d = (row ^ pat) & (L * (M(tagSz + 1) << 3));   // lane == 0 iff valid && tag match
      uint64_t nz = ((d + L * 0x7fff) | d) >> 15 & L;          // bit 16w: lane w differs
      uint32_t h4 = (uint32_t)((((nz ^ L) * (1 + (1ull << 15) + (1ull << 30) + (1ull << 45))) >> 45) & 0xF);
      if (doing_reset) h4 = 0;
      f3_row = row; f3_hi = hi_us[raddr]; f3_lo = lo_us[raddr];
      uint32_t uz4 = ~(h4 | f3_hi | f3_lo) & 0xF;
      // spread bit w to bit 8w; bit i of byte w = table i
      f3_hits |= (((uint64_t)h4 * 0x204081ull) & 0x01010101ull) << I;
      f3_uz |= (((uint64_t)uz4 * 0x204081ull) & 0x01010101ull) << I;
    }
    s2_tag = s1_tag;
    // update
    const int P = tageUBitPeriodLog;
    constexpr int cbits = P + logRows + 1;
    bool doing_clear_u = (clear_u_ctr & M(P)) == 0;
    bool topbit = (clear_u_ctr >> (P + logRows)) & 1;
    bool clr_hi = doing_clear_u && topbit, clr_lo = doing_clear_u && !topbit;
    uint32_t clear_u_idx = (clear_u_ctr >> P) & M(logRows);
    uint8_t n_enq = wb_enq;
    if ((u_mask | u_umask) == 0) {
      // no update this cycle: only reset / u-bit clearing touch the arrays
      if (doing_reset) {
        for (int w = 0; w < W; w++) table[reset_idx][w] = 0;
        hi_us[reset_idx] = 0; lo_us[reset_idx] = 0;
      } else {
        if (clr_hi) hi_us[clear_u_idx] = 0;
        if (clr_lo) lo_us[clear_u_idx] = 0;
      }
    } else {
    uint32_t uidx, utag;
    hash<I>(u_pc >> fetchIdxShift, u_hist, uidx, utag);
    bool h0 = !doing_reset && wb_tags[0] == utag && wb_idxs[0] == uidx;
    bool h1 = !doing_reset && wb_tags[1] == utag && wb_idxs[1] == uidx;
    bool hit = h0 || h1; int hidx = h0 ? 0 : 1;
    uint8_t wctr[W];
    for (int w = 0; w < W; w++) {
      bool tk = (u_taken >> w) & 1;
      if ((u_alloc >> w) & 1) wctr[w] = tk ? 4 : 3;
      else wctr[w] = inc_ctr(hit ? wb[hidx][w] : u_oldctr[w], tk);
    }
    if (doing_reset) {
      for (int w = 0; w < W; w++) table[reset_idx][w] = 0;
    } else {
      for (int w = 0; w < W; w++)
        if ((u_mask >> w) & 1) table[uidx][w] = (uint16_t)((1u << (tagSz + 3)) | (utag << 3) | wctr[w]);
    }
    {
      uint32_t a = doing_reset ? reset_idx : clr_hi ? clear_u_idx : uidx;
      if (doing_reset || clr_hi) hi_us[a] = 0;
      else for (int w = 0; w < W; w++) if ((u_umask >> w) & 1) hi_us[a] = (hi_us[a] & ~(1 << w)) | (((u_u[w] >> 1) & 1) << w);
    }
    {
      uint32_t a = doing_reset ? reset_idx : clr_lo ? clear_u_idx : uidx;
      if (doing_reset || clr_lo) lo_us[a] = 0;
      else for (int w = 0; w < W; w++) if ((u_umask >> w) & 1) lo_us[a] = (lo_us[a] & ~(1 << w)) | ((u_u[w] & 1) << w);
    }
    if (u_mask) {
      if (hit) { for (int w = 0; w < W; w++) wb[hidx][w] = wctr[w]; }
      else {
        for (int w = 0; w < W; w++) wb[wb_enq][w] = wctr[w];
        wb_tags[wb_enq] = utag; wb_idxs[wb_enq] = uidx; n_enq = wb_enq ^ 1;
      }
    }
    }
    // read port
    if (s1_valid) raddr = s1_idx;
    // control regs
    uint32_t n_cu = doing_reset ? 1 : (clear_u_ctr + 1) & (uint32_t)M(cbits);
    uint32_t n_ri = (reset_idx + (doing_reset ? 1 : 0)) & (uint32_t)M(logRows);
    bool n_dr = doing_reset;
    if (reset_idx == (uint32_t)(nRows - 1)) n_dr = false;
    if (reset) { n_dr = true; n_ri = 0; n_cu = 0; n_enq = 0; }
    doing_reset = n_dr; reset_idx = n_ri; clear_u_ctr = n_cu; wb_enq = n_enq;
  }
};

struct LoopEntry { uint16_t tag; uint8_t conf, age; uint16_t p_cnt, s_cnt; };
struct LoopCol {
  bool doing_reset; uint8_t reset_idx;
  LoopEntry entries[loopSets];
  LoopEntry f3_entry; uint16_t f3_tag; uint64_t f3_idx;
  bool f4_fire; LoopEntry f4_entry; uint16_t f4_tag, f4_scnt; uint64_t f4_idx;
};

// Inputs of one ComposedBranchPredictorBank in a cycle (f1_ghist is held as bank state).
struct BankIn {
  bool reset, f0_valid, f3_fire;
  uint64_t f0_pc;   // bank-aligned
  uint8_t f0_mask;
};

// One ComposedBranchPredictorBank.
struct Bank {
  // ---------------- state ----------------
  uint64_t ghist_f1;
  bool s1_valid, s2_valid, s3_valid;
  uint64_t s1_idx, s2_idx, s3_idx;
  uint8_t s1_mask, s2_mask, s3_mask;
  uint64_t s1_pc;
  Upd s1u;

  // uBTB
  struct UMeta { bool is_br; uint64_t tag; uint8_t ctr; };
  UMeta ub_meta[ubtbWays][W];   // .tag unused: tags live in ub_tag
  uint64_t ub_tag[W][ubtbWays];  // per-lane contiguous tags for the hit compare
  // XOR of (tag & M(idxBits)) grouped by the tag's bit offset mod ubWayBits in Cat(tags, s1_idx),
  // for the uBTB replacement-way fold
  uint64_t ub_tagxor[ubWayBits];
  uint16_t ub_off[ubtbWays][W];
  Pred ub_f2[W], ub_f3[W];
  uint8_t ub_m2, ub_m3;

  // BIM
  bool bim_dr; uint32_t bim_ri;
  uint8_t bim_data[bimSets];
  uint32_t bim_raddr;
  uint8_t bim_s2_rdata;
  uint32_t bim_wb_idxs[2]; uint8_t bim_wb[2]; uint8_t bim_wb_enq;
  bool bim_f3_taken[W]; uint8_t bim_meta_r;

  // BTB
  bool btb_dr; uint32_t btb_ri;
  uint32_t btb_meta[btbWays][btbSets][W];   // {is_br, tag}
  uint16_t btb_data[btbWays][btbSets][W];   // {offset, extended}
  uint64_t ebtb[btbSets];
  uint32_t btb_raddr;
  bool btb_hits_r1[W], btb_rv_r1[W], btb_isbr_r1[W], btb_isjal_r1[W]; uint64_t btb_rb_r1[W];
  bool btb_hits_r2[W], btb_isjal_r2[W];
  bool btb_f3_pv[W], btb_f3_isbr[W], btb_f3_isjal[W]; uint64_t btb_f3_pb[W];
  uint8_t btb_m2, btb_m3;

  // TAGE
  TageTable tt[tageNTables];
  uint64_t tage_f3_hits, tage_f3_uz;   // bit 8w+i: table i lane w f3 hit / (!hit && u == 0)
  uint8_t lfsr;

  // Loop
  LoopCol lc[W];
  bool loop_brv_r[W];

  // ---------------- evaluate results / temporaries ----------------
  Pred e_f1[W], e_f2[W], e_f3[W];
  u128 e_meta;
  uint8_t e_ub_s1meta;
  bool e_btb_hits[W], e_btb_rv[W], e_btb_isbr[W], e_btb_isjal[W]; uint64_t e_btb_rb[W];
  uint8_t e_btb_ww;
  bool e_bim_s2resp[W];
  bool e_btbf3_taken[W];
  uint64_t e_tage_meta;
  bool e_tage_taken[W];
  uint16_t e_loop_scnt[W];
  bool e_loop_upd_mis[W], e_loop_upd_rep[W];

  void init() {
    std::memset(this, 0, sizeof(*this));
    for (int i = 0; i < tageNTables; i++) { tt[i].cfg(tageCfg[i][0], tageCfg[i][1], tageCfg[i][2]); tt[i].clear(); }
    for (int w = 0; w < W; w++) tage_f3_uz |= M(tageNTables) << (8 * w);  // all f3 regs zero: no hit, u == 0
  }

  void evaluate() {
    // ---------- uBTB (f1) ----------
    {
      bool anyhit = false; uint32_t hitor = 0; uint8_t hitsbits = 0;
      for (int w = 0; w < W; w++) {
        uint32_t oh = ub_hitmask(ub_tag[w], s1_idx);
        bool hit = oh != 0;
        uint32_t ohl = oh & (uint32_t)M(ubtbWays - 1);
        int hw = ohl ? __builtin_ctz(ohl) : ubtbWays - 1;
        const UMeta& em = ub_meta[hw][w];
        Pred p;
        p.pv = s1_valid && hit;
        p.pbits = (s1_pc + (uint64_t)(w * coreInstBytes) + (uint64_t)sext(ub_off[hw][w], ubtbOffsetSz)) & M(vaddrBits);
        p.is_br = p.pv && em.is_br;
        p.is_jal = p.pv && !em.is_br;
        p.taken = !em.is_br || ((em.ctr >> 1) & 1);
        e_f1[w] = p;
        if (hit) { anyhit = true; hitsbits |= 1 << w; }
        hitor |= oh;
      }
      uint8_t ww;
      if (anyhit) { uint32_t hl = hitor & (uint32_t)M(ubtbWays - 1); ww = hl ? __builtin_ctz(hl) : ubtbWays - 1; }
      else {
        // XOR-fold of Cat(tags, s1_idx) into ubWayBits chunks: bit p lands on p % ubWayBits, so fold each
        // offset class once and rotate it into place
        uint32_t acc = 0;
        for (int r = 0; r < ubWayBits; r++) {
          uint64_t x = r == 0 ? ((s1_idx & M(idxBits)) ^ ub_tagxor[0]) : ub_tagxor[r];
          for (int s = 32; s >= ubWayBits; s >>= 1) x ^= x >> s;
          uint32_t f = (uint32_t)(x & M(ubWayBits));
          acc ^= r ? ((f << r) | (f >> (ubWayBits - r))) & (uint32_t)M(ubWayBits) : f;
        }
        ww = (uint8_t)acc;
      }
      e_ub_s1meta = (uint8_t)((hitsbits << ubWayBits) | ww);
    }
    // ---------- BIM (f2) ----------
    for (int w = 0; w < W; w++) e_bim_s2resp[w] = s2_valid && ((bim_s2_rdata >> (2 * w + 1)) & 1) && !bim_dr;
    // ---------- BTB (s1) ----------
    {
      uint64_t tag = (s1_idx >> btbIdxBits) & M(btbTagBits);
      bool anyhit = false; uint32_t ohor = 0;
      uint32_t par = 0;
      for (int w = 0; w < W; w++) {
        uint32_t m0 = btb_meta[0][btb_raddr][w], m1 = btb_meta[1][btb_raddr][w];
        bool h0 = (m0 & M(btbTagBits)) == tag, h1 = (m1 & M(btbTagBits)) == tag;
        bool hit = h0 || h1; int hw = h0 ? 0 : 1;
        ohor |= (h0 ? 1 : 0) | (h1 ? 2 : 0);
        uint32_t em = hw ? m1 : m0;
        uint16_t eb = btb_data[hw][btb_raddr][w];
        e_btb_hits[w] = hit;
        e_btb_rv[w] = !btb_dr && s1_valid && hit;
        e_btb_rb[w] = (eb & 1) ? (ebtb[btb_raddr] & M(vaddrBits))
                               : ((s1_pc + (uint64_t)(w * coreInstBytes) + (uint64_t)sext(eb >> 1, btbOffsetSz)) & M(vaddrBits));
        bool isbr = (em >> btbTagBits) & 1;
        e_btb_isbr[w] = !btb_dr && e_btb_rv[w] && isbr;
        e_btb_isjal[w] = !btb_dr && e_btb_rv[w] && !isbr;
        if (hit) anyhit = true;
        par ^= __builtin_parityll(m0 & M(btbTagBits)) ^ __builtin_parityll(m1 & M(btbTagBits));
      }
      par ^= __builtin_parityll(tag);
      e_btb_ww = anyhit ? ((ohor & 1) ? 0 : 1) : (uint8_t)par;
    }
    // ---------- f2 composition ----------
    for (int w = 0; w < W; w++) {
      Pred p = ub_f2[w];
      p.taken = e_bim_s2resp[w];
      if (btb_hits_r1[w]) {
        p.pv = btb_rv_r1[w]; p.pbits = btb_rb_r1[w]; p.is_br = btb_isbr_r1[w]; p.is_jal = btb_isjal_r1[w];
        if (btb_isjal_r1[w]) p.taken = true;
      }
      e_f2[w] = p;
    }
    // ---------- f3 composition up to btb ----------
    for (int w = 0; w < W; w++) {
      Pred p = ub_f3[w];
      p.taken = bim_f3_taken[w];
      if (btb_hits_r2[w]) {
        p.pv = btb_f3_pv[w]; p.pbits = btb_f3_pb[w]; p.is_br = btb_f3_isbr[w]; p.is_jal = btb_f3_isjal[w];
        if (btb_isjal_r2[w]) p.taken = true;
      }
      e_f3[w] = p;
      e_btbf3_taken[w] = p.taken;
    }
    // ---------- TAGE (f3) ----------
    {
      uint64_t meta = 0;
      for (int w = 0; w < W; w++) {
        bool bt = e_btbf3_taken[w];
        uint32_t hits = (tage_f3_hits >> (8 * w)) & 0xff;
        bool provided = hits != 0;
        int provider = provided ? 31 - __builtin_clz(hits) : 0;
        bool taken = bt, final_alt = bt;
        if (provided) {
          // altpred seen by the provider: the next lower hitting table's direction, else the btb/bim prediction
          uint32_t lower = hits & ~(1u << provider);
          bool alt = lower ? ((tt[31 - __builtin_clz(lower)].f3_ctr(w) >> 2) & 1) : bt;
          uint8_t ctr = tt[provider].f3_ctr(w);
          taken = (ctr == 3 || ctr == 4) ? alt : ((ctr >> 2) & 1);
          final_alt = alt;
        }
        e_tage_taken[w] = taken;
        uint32_t slots = (tage_f3_uz >> (8 * w)) & 0xff;
        if (provided) slots &= ~((2u << provider) - 1);
        int masked = pe8(slots & lfsr);
        int first = pe8(slots);
        int alloc = (masked < 8 && ((slots >> masked) & 1)) ? masked : first;
        uint64_t allocf = (uint64_t)(alloc & M(tageProvBits)) | ((slots != 0) ? (1ull << tageProvBits) : 0);
        meta |= allocf << (tA + 4 * w);
        meta |= (uint64_t)tt[provider].f3_ctr(w) << (tCtr + 3 * w);
        meta |= (uint64_t)tt[provider].f3_u(w) << (tU + 2 * w);
        meta |= (uint64_t)(final_alt != taken) << (tAlt + w);
        meta |= (uint64_t)((provider & M(tageProvBits)) | (provided ? (1ull << tageProvBits) : 0)) << (tProv + 4 * w);
      }
      e_tage_meta = meta;
    }
    // ---------- Loop (f3) ----------
    u128 loop_meta = 0;
    {
      u128 lm_all = s1u.meta >> loopMetaOff;
      for (int w = 0; w < W; w++) {
        const LoopCol& c = lc[w];
        uint16_t mscnt = (uint16_t)((uint64_t)(lm_all >> (loopCntBits * w)) & M(loopCntBits));
        bool rep = s1u.valid && ((s1u.br_mask >> w) & 1) && s1u.repair;
        bool mis = s1u.valid && ((s1u.br_mask >> w) & 1) && s1u.mispred && s1u.cfi_mispred;
        e_loop_upd_rep[w] = rep; e_loop_upd_mis[w] = mis;
        uint16_t f3_scnt = (rep && s1u.idx == c.f3_idx) ? mscnt : c.f3_entry.s_cnt;
        e_loop_scnt[w] = f3_scnt;
        bool pred = e_tage_taken[w];
        if (c.f3_entry.tag == c.f3_tag && f3_scnt == c.f3_entry.p_cnt && c.f3_entry.conf == 7) pred = !pred;
        e_f3[w].taken = pred;
        loop_meta |= (u128)f3_scnt << (loopCntBits * w);
      }
    }
    e_meta = (u128)bim_meta_r << bimMetaOff | ((u128)ub_m3 << ubMetaOff) | ((u128)(btb_m3 & M(btbMetaBits)) << btbMetaOff) |
             ((u128)e_tage_meta << tageMetaOff) | (loop_meta << loopMetaOff);
  }

  // `n` is this bank's io.update for the current cycle; `next_ghist` is io.f1_ghist for the next cycle.
  void latch(const BankIn& in, const Upd& n, uint64_t next_ghist) {
    bool reset = in.reset;
    bool f0_valid = in.f0_valid;
    uint64_t f0_pc = in.f0_pc;
    uint64_t s0_idx = f0_pc >> fetchIdxShift;
    uint8_t f0_mask = in.f0_mask;
    const Upd& u = s1u;
    bool commit = u.commit();

    // ================= uBTB =================
    {
      uint8_t um = (uint8_t)((uint64_t)(u.meta >> ubMetaOff) & M(ubMetaBits));
      int ww = um & M(ubWayBits);
      int64_t newoff = sext(u.target, vaddrBits) - sext((u.pc + ((uint64_t)u.cfi_idx * coreInstBytes)) & M(vaddrBits), vaddrBits);
      if (u.valid && u.cfi_taken && u.cfi_v && commit) ub_off[ww][u.cfi_idx] = (uint16_t)(newoff & M(ubtbOffsetSz));
      for (int w = 0; w < W; w++) {
        if (u.valid && commit && (((u.br_mask >> w) & 1) || (u.cfi_idx == w && u.cfi_taken && u.cfi_v))) {
          bool was_taken = u.cfi_idx == w && u.cfi_v && (u.cfi_taken || u.cfi_is_jal);
          UMeta& e = ub_meta[ww][w];
          bool hitw = (um >> (ubWayBits + w)) & 1;
          uint8_t nctr = !hitw ? (was_taken ? 3 : 0) : bimWrite(e.ctr, was_taken);
          e.is_br = (u.br_mask >> w) & 1;
          ub_tagxor[ubTagRot(ww, w)] ^= (ub_tag[w][ww] ^ u.idx) & M(idxBits);
          ub_tag[w][ww] = u.idx;
          e.ctr = nctr;
        }
      }
      if (reset) { std::memset(ub_meta, 0, sizeof(ub_meta)); std::memset(ub_tag, 0, sizeof(ub_tag)); std::memset(ub_tagxor, 0, sizeof(ub_tagxor)); }
      for (int w = 0; w < W; w++) { ub_f3[w] = ub_f2[w]; ub_f2[w] = e_f1[w]; }
      ub_m3 = ub_m2; ub_m2 = e_ub_s1meta;
    }
    // ================= BIM =================
    {
      uint8_t s1_rdata = bim_data[bim_raddr];
      uint8_t bm = (uint8_t)((uint64_t)(u.meta >> bimMetaOff) & M(bimMetaBits));
      uint32_t uidx = (uint32_t)(u.idx & M(bimIdxBits));
      bool h0 = !bim_dr && bim_wb_idxs[0] == uidx, h1 = !bim_dr && bim_wb_idxs[1] == uidx;
      bool hit = h0 || h1; int hidx = h0 ? 0 : 1;
      uint8_t wdata = 0, wmask = 0;
      for (int w = 0; w < W; w++) {
        bool wm = ((u.br_mask >> w) & 1) || (u.cfi_v && u.cfi_idx == w);
        bool was_taken = u.cfi_v && u.cfi_idx == w &&
                         ((u.cfi_is_br && ((u.br_mask >> w) & 1) && u.cfi_taken) || u.cfi_is_jal);
        uint8_t old = hit ? ((bim_wb[hidx] >> (2 * w)) & 3) : ((bm >> (2 * w)) & 3);
        wdata |= bimWrite(old, was_taken) << (2 * w);
        if (wm) wmask |= 1 << w;
      }
      if (bim_dr) {
        uint8_t init = 0;
        for (int w = 0; w < W; w++) init |= 2 << (2 * w);  // weakly taken
        bim_data[bim_ri] = init;
      } else if (u.valid && commit) {
        uint8_t& d = bim_data[uidx];
        for (int w = 0; w < W; w++) if ((wmask >> w) & 1) d = (d & ~(3 << (2 * w))) | (wdata & (3 << (2 * w)));
      }
      uint8_t n_enq = bim_wb_enq;
      if (wmask && u.valid && commit) {
        if (hit) bim_wb[hidx] = wdata;
        else { bim_wb[bim_wb_enq] = wdata; bim_wb_idxs[bim_wb_enq] = uidx; n_enq ^= 1; }
      }
      for (int w = 0; w < W; w++) bim_f3_taken[w] = e_bim_s2resp[w];
      bim_meta_r = bim_s2_rdata;
      bim_s2_rdata = s1_rdata;
      if (f0_valid) bim_raddr = (uint32_t)(s0_idx & M(bimIdxBits));
      bool n_dr = bim_dr; uint32_t n_ri = (bim_ri + (bim_dr ? 1 : 0)) & M(bimIdxBits);
      if (bim_ri == (uint32_t)(bimSets - 1)) n_dr = false;
      if (reset) { n_dr = true; n_ri = 0; n_enq = 0; }
      bim_dr = n_dr; bim_ri = n_ri; bim_wb_enq = n_enq;
    }
    // ================= BTB =================
    {
      int64_t newoff = sext(u.target, vaddrBits) - sext((u.pc + ((uint64_t)u.cfi_idx * coreInstBytes)) & M(vaddrBits), vaddrBits);
      const int64_t offMax = (1ll << (btbOffsetSz - 1)) - 1, offMin = -(1ll << (btbOffsetSz - 1));
      bool ext = newoff > offMax || newoff < offMin;
      uint8_t wbtb_mask = (u.cfi_v && u.valid && u.cfi_taken && commit) ? (1 << u.cfi_idx) : 0;
      uint8_t wmeta_mask = (wbtb_mask | u.br_mask) & (((u.valid && commit) ? M(W) : 0) | (u.valid ? u.btb_mis : 0));
      uint32_t uidx = (uint32_t)(u.idx & M(btbIdxBits));
      uint32_t utag = (uint32_t)((u.idx >> btbIdxBits) & M(btbTagBits));
      int ww = (int)((uint64_t)(u.meta >> btbMetaOff) & M(btbMetaBits));
      uint16_t bdata = (uint16_t)(((newoff & M(btbOffsetSz)) << 1) | (ext ? 1 : 0));
      for (int way = 0; way < btbWays; way++) {
        if (btb_dr) {
          for (int w = 0; w < W; w++) { btb_data[way][btb_ri][w] = 0; btb_meta[way][btb_ri][w] = 0; }
        } else if (ww == way) {
          for (int w = 0; w < W; w++) {
            if ((wbtb_mask >> w) & 1) btb_data[way][uidx][w] = bdata;
            if ((wmeta_mask >> w) & 1)
              btb_meta[way][uidx][w] = (((u.br_mask >> w) & 1) << btbTagBits) | (((u.btb_mis >> w) & 1) ? 0 : utag);
          }
        }
      }
      if (wbtb_mask && ext) ebtb[uidx] = u.target & M(vaddrBits);
      for (int w = 0; w < W; w++) {
        btb_f3_pv[w] = e_f2[w].pv; btb_f3_pb[w] = e_f2[w].pbits;
        btb_f3_isbr[w] = e_f2[w].is_br; btb_f3_isjal[w] = e_f2[w].is_jal;
        btb_hits_r2[w] = btb_hits_r1[w]; btb_isjal_r2[w] = btb_isjal_r1[w];
        btb_hits_r1[w] = e_btb_hits[w]; btb_rv_r1[w] = e_btb_rv[w]; btb_rb_r1[w] = e_btb_rb[w];
        btb_isbr_r1[w] = e_btb_isbr[w]; btb_isjal_r1[w] = e_btb_isjal[w];
      }
      btb_m3 = btb_m2; btb_m2 = e_btb_ww;
      if (f0_valid) btb_raddr = (uint32_t)(s0_idx & M(btbIdxBits));
      bool n_dr = btb_dr; uint32_t n_ri = (btb_ri + (btb_dr ? 1 : 0)) & M(btbIdxBits);
      if (btb_ri == (uint32_t)(btbSets - 1)) n_dr = false;
      if (reset) { n_dr = true; n_ri = 0; }
      btb_dr = n_dr; btb_ri = n_ri;
    }
    // ================= TAGE =================
    {
      [&]<int... I>(std::integer_sequence<int, I...>) {
        tage_f3_hits = 0; tage_f3_uz = 0;
        (tt[I].template latch<I>(reset, s1_valid, s1_pc, ghist_f1, tage_f3_hits, tage_f3_uz), ...);
      }(std::make_integer_sequence<int, tageNTables>{});
      // bank update -> table update regs
      if (!(u.valid && commit)) {
        // every mask term below requires u.valid && commit
        for (int i = 0; i < tageNTables; i++) { tt[i].u_mask = 0; tt[i].u_umask = 0; }
      } else {
      uint64_t tm = (uint64_t)(u.meta >> tageMetaOff) & M(tageMetaBits);
      bool g84 = u.cfi_mispred && u.cfi_v;
      int idx = u.cfi_idx;
      const int pv_bit = tageProvBits;
      bool alloc_v = (tm >> (tA + 4 * idx + pv_bit)) & 1;
      int alloc_b = (tm >> (tA + 4 * idx)) & M(tageProvBits);
      bool prov_idx_v = (tm >> (tProv + 4 * idx + pv_bit)) & 1;
      int prov_idx_b = (tm >> (tProv + 4 * idx)) & M(tageProvBits);
      uint8_t oldctr[W], nu[W];
      uint8_t pmask[tageNTables] = {};
      for (int w = 0; w < W; w++) {
        bool pv = (tm >> (tProv + 4 * w + pv_bit)) & 1;
        int pb = (tm >> (tProv + 4 * w)) & M(tageProvBits);
        oldctr[w] = (tm >> (tCtr + 3 * w)) & 7;
        uint8_t pu = (tm >> (tU + 2 * w)) & 3;
        bool altd = (tm >> (tAlt + w)) & 1;
        bool mispm = (idx == w) && u.cfi_mispred;
        nu[w] = !altd ? pu : mispm ? (pu == 0 ? 0 : pu - 1) : (pu == 3 ? 3 : pu + 1);
        if (((u.br_mask >> w) & 1) && pv && pb < tageNTables) pmask[pb] |= 1 << w;
      }
      uint8_t cfibit = (uint8_t)(1u << idx);
      uint8_t takenbase = (u.cfi_taken && u.cfi_v) ? cfibit : 0;
      for (int i = 0; i < tageNTables; i++) {
        TageTable& t = tt[i];
        uint8_t mask = pmask[i], umask = pmask[i], alloc = 0, uzero = 0;
        if (g84) {
          if (alloc_v) {
            if (alloc_b == i) { mask |= cfibit; umask |= cfibit; alloc = cfibit; uzero = cfibit; }
          } else if (prov_idx_v && i > prov_idx_b) {
            umask |= cfibit; uzero = cfibit;
          }
        }
        t.u_mask = mask;
        t.u_umask = umask;
        t.u_alloc = alloc;
        t.u_taken = u.cfi_taken ? (uint8_t)(alloc | takenbase) : 0;
        for (int w = 0; w < W; w++) {
          t.u_oldctr[w] = oldctr[w];
          t.u_u[w] = ((uzero >> w) & 1) ? 0 : nu[w];
        }
        t.u_pc = u.pc;
        t.u_hist = u.ghist;
      }
      }
      // LFSR (Fibonacci, taps 6,5)
      uint8_t fb = ((lfsr >> 5) ^ (lfsr >> 4)) & 1;
      uint8_t nl = (uint8_t)(((lfsr << 1) | fb) & 0x3F);
      lfsr = reset ? 1 : nl;
    }
    // ================= Loop =================
    {
      u128 lm_all = u.meta >> loopMetaOff;
      for (int w = 0; w < W; w++) {
        LoopCol& c = lc[w];
        uint16_t mscnt = (uint16_t)((uint64_t)(lm_all >> (loopCntBits * w)) & M(loopCntBits));
        bool rep = e_loop_upd_rep[w], mis = e_loop_upd_mis[w];
        bool f3_fire = s3_valid && ((s3_mask >> w) & 1) && in.f3_fire && loop_brv_r[w];
        // f2 entry
        LoopEntry f2e = c.entries[s2_idx & M(loopIdxBits)];
        if (rep && u.idx == s2_idx) f2e.s_cnt = mscnt;
        else if (mis && u.idx == s2_idx) f2e.s_cnt = 0;
        uint16_t f3_scnt = e_loop_scnt[w];
        // writes, in place: the update reads the pre-edge entry, so copy it before the f4 write
        LoopEntry* ent = c.entries;
        const LoopEntry e = c.entries[u.idx & M(loopIdxBits)];
        if (c.f4_fire && c.f4_entry.tag == c.f4_tag) {
          LoopEntry& d = ent[c.f4_idx & M(loopIdxBits)];
          if (c.f4_scnt == c.f4_entry.p_cnt && c.f4_entry.conf == 7) { d.age = 7; d.s_cnt = 0; }
          else { d.s_cnt = (c.f4_scnt + 1) & M(loopCntBits); d.age = c.f4_entry.age == 7 ? 7 : c.f4_entry.age + 1; }
        }
        uint16_t tag = (uint16_t)((u.idx >> loopIdxBits) & M(loopTagBits));
        bool tm_ = e.tag == tag, cm = e.p_cnt == mscnt;
        LoopEntry we = e;
        if (mis && !c.doing_reset) {
          if (e.conf == 7 && tm_) { we.s_cnt = 0; we.conf = 0; }
          else if (e.conf == 7 && !tm_) {}
          else if (e.conf != 0 && tm_ && cm) { we.conf = (e.conf + 1) & 7; we.s_cnt = 0; }
          else if (e.conf != 0 && tm_ && !cm) { we.conf = 0; we.s_cnt = 0; we.p_cnt = mscnt; }
          else if (e.conf != 0 && !tm_ && e.age == 0) { we.tag = tag; we.conf = 1; we.s_cnt = 0; we.p_cnt = mscnt; }
          else if (e.conf != 0 && !tm_ && e.age != 0) { we.age = e.age - 1; }
          else if (e.conf == 0 && tm_ && cm) { we.conf = 1; we.age = 7; we.s_cnt = 0; }
          else if (e.conf == 0 && tm_ && !cm) { we.p_cnt = mscnt; we.age = 7; we.s_cnt = 0; }
          else if (e.conf == 0 && !tm_) { we.tag = tag; we.conf = 1; we.age = 7; we.s_cnt = 0; we.p_cnt = mscnt; }
          ent[u.idx & M(loopIdxBits)] = we;
        } else if (rep && !c.doing_reset) {
          if (tm_ && !(c.f4_fire && u.idx == c.f4_idx)) { we.s_cnt = mscnt; ent[u.idx & M(loopIdxBits)] = we; }
        }
        if (c.doing_reset) ent[c.reset_idx & M(loopIdxBits)] = LoopEntry{0, 0, 0, 0, 0};
        // pipeline regs
        c.f4_fire = f3_fire; c.f4_entry = c.f3_entry; c.f4_tag = c.f3_tag; c.f4_scnt = f3_scnt; c.f4_idx = c.f3_idx;
        c.f3_entry = f2e; c.f3_tag = (uint16_t)((s2_idx >> loopIdxBits) & M(loopTagBits)); c.f3_idx = s2_idx;
        bool n_dr = c.doing_reset; uint8_t n_ri = (c.reset_idx + (c.doing_reset ? 1 : 0)) & M(loopIdxBits);
        if (c.reset_idx == loopSets - 1) n_dr = false;
        if (reset) { n_dr = true; n_ri = 0; }
        c.doing_reset = n_dr; c.reset_idx = n_ri;
        loop_brv_r[w] = e_f2[w].pv && e_f2[w].is_br;
      }
    }
    // ================= common pipeline regs =================
    s3_valid = s2_valid; s2_valid = s1_valid; s1_valid = f0_valid;
    s3_idx = s2_idx; s2_idx = s1_idx; s1_idx = s0_idx;
    s3_mask = s2_mask; s2_mask = s1_mask; s1_mask = f0_mask;
    s1_pc = f0_pc;
    s1u = n;
    ghist_f1 = next_ghist;
  }
};
}  // namespace bpd_detail

// Port names that only exist in some configurations are reached through these generic accessors
// (discarded `if constexpr` branches of a template are never instantiated).
namespace bpd_detail {
template <class O> std::array<uint64_t, 2>* resp_meta(O& o, int b) {
  if constexpr (requires { o.io_resp_f3_meta_1; }) { if (b == 1) return &o.io_resp_f3_meta_1; }
  return &o.io_resp_f3_meta_0;
}
template <class I> const std::array<uint64_t, 2>* upd_meta(const I& in, int b) {
  if constexpr (requires { in.io_update_bits_meta_1; }) { if (b == 1) return &in.io_update_bits_meta_1; }
  return &in.io_update_bits_meta_0;
}
// histories(1): old_history updated by the first bank's branches (only present with 2 banks)
template <class I> uint64_t f0_ghist_new(const I& in) {
  uint64_t h = in.io_f0_req_bits_ghist_old_history;
  if constexpr (requires { in.io_f0_req_bits_ghist_new_saw_branch_taken; }) {
    if (in.io_f0_req_bits_ghist_new_saw_branch_taken & 1) return (h << 1) | 1;
    if (in.io_f0_req_bits_ghist_new_saw_branch_not_taken & 1) return h << 1;
  }
  return h;
}
template <class I> uint64_t upd_ghist_new(const I& in) {
  uint64_t h = in.io_update_bits_ghist_old_history;
  if constexpr (requires { in.io_update_bits_ghist_new_saw_branch_taken; }) {
    if (in.io_update_bits_ghist_new_saw_branch_taken & 1) return (h << 1) | 1;
    if (in.io_update_bits_ghist_new_saw_branch_not_taken & 1) return h << 1;
  }
  return h;
}
}  // namespace bpd_detail

struct BranchPredictorModel : boomcpp::Module<BranchPredictorPorts> {
  typedef bpd_detail::u128 u128;
  typedef bpd_detail::Upd Upd;
  typedef bpd_detail::Pred Pred;
  static constexpr int NB = bpd_params::nBanks, W = bpd_params::bankWidth;
  static_assert(NB == 1 || NB == 2, "the Chisel wrapper supports 1 or 2 banks");

  // Output lanes are laid out as fetchWidth consecutive {taken, is_br, is_jal, pv, pbits} records.
  typedef BranchPredictorPorts P;
  static constexpr int kPredFields = 5;
  // each f1/f2/f3 group: fetchWidth consecutive records (lane fields are numbered _0_.._{fetchWidth-1}_)
  static_assert(offsetof(decltype(P::out), io_resp_f1_preds_1_taken) - offsetof(decltype(P::out), io_resp_f1_preds_0_taken) ==
                kPredFields * sizeof(uint64_t), "lane stride");
  static_assert(offsetof(decltype(P::out), io_resp_f2_preds_0_taken) - offsetof(decltype(P::out), io_resp_f1_preds_0_taken) ==
                kPredFields * bpd_params::fetchWidth * sizeof(uint64_t), "f1 group holds fetchWidth lanes");
  static_assert(sizeof(P::out.io_resp_f3_preds_0_taken) == sizeof(uint64_t), "lane fields are uint64_t");

  bpd_detail::Bank bank[NB];
  uint64_t f1_pc, f2_pc, f3_pc;
  bool banks_evaluated;   // bank evaluate() depends on bank state only: computed once per cycle, cleared by latch()

  void init() override {
    for (int b = 0; b < NB; b++) bank[b].init();
    f1_pc = f2_pc = f3_pc = 0;
    banks_evaluated = false;
  }

  // lanes [b*W, (b+1)*W) come from bank b ^ swap
  template <class F>
  void put(uint64_t* dst, F src, bool swap) {
    for (int j = 0; j < bpd_params::fetchWidth; j++) {
      int b = (j / W) ^ (swap ? 1 : 0);
      const Pred& p = src(bank[b])[j % W];
      uint64_t* d = dst + kPredFields * j;
      d[0] = p.taken; d[1] = p.is_br; d[2] = p.is_jal; d[3] = p.pv; d[4] = p.pbits;
    }
  }

  void evaluate() override {
    auto& o = ports.out;
    if (!banks_evaluated) {
      for (int b = 0; b < NB; b++) bank[b].evaluate();
      banks_evaluated = true;
    }
    const int sel = bpd_params::bankOffBits;  // pc bit choosing which bank holds the first half
    auto bsel = [&](uint64_t a) { return NB == 2 && ((a >> sel) & 1); };
    put(&o.io_resp_f1_preds_0_taken, [](const bpd_detail::Bank& k) { return k.e_f1; }, bsel(f1_pc));
    put(&o.io_resp_f2_preds_0_taken, [](const bpd_detail::Bank& k) { return k.e_f2; }, bsel(f2_pc));
    put(&o.io_resp_f3_preds_0_taken, [](const bpd_detail::Bank& k) { return k.e_f3; }, bsel(f3_pc));
    o.io_resp_f3_pc = f3_pc;
    for (int b = 0; b < NB; b++) {
      auto* mt = bpd_detail::resp_meta(o, b);
      (*mt)[0] = (uint64_t)bank[b].e_meta;
      (*mt)[1] = (uint64_t)(bank[b].e_meta >> 64);
    }
  }

  void latch() override {
    using namespace bpd_detail;
    if (!banks_evaluated) for (int b = 0; b < NB; b++) bank[b].evaluate();   // latch consumes this cycle's results
    const auto& in = ports.in;
    const int sel = bankOffBits;
    // isLastBankInBlock: addr(blockOffBits-1, log2(bankBytes)) === numChunks-1
    auto last_in_block = [&](uint64_t a) { return ((a >> sel) & M(log2c(numChunks))) == (uint64_t)(numChunks - 1); };
    bool reset = in.reset & 1;
    uint64_t pc = in.io_f0_req_bits_pc & M(vaddrBits);
    bool pc_hi = NB == 2 && ((pc >> sel) & 1);  // pc is in the second bank of its fetch packet
    uint64_t aligned = pc & ~M(sel);
    uint64_t next_bank = (aligned + bankBytes) & M(vaddrBits);
    uint8_t mask = (uint8_t)((M(W) << ((pc >> 1) & M(sel - 1))) & M(W));
    bool f0_valid = in.io_f0_req_valid & 1;
    bool f3_fire = in.io_f3_fire & 1;
    uint64_t gh_old = in.io_f0_req_bits_ghist_old_history;
    BankIn bi[NB];
    uint64_t ng[NB];
    for (int b = 0; b < NB; b++) { bi[b].reset = reset; bi[b].f3_fire = f3_fire; }
    if constexpr (NB == 1) {
      bi[0].f0_valid = f0_valid; bi[0].f0_pc = aligned; bi[0].f0_mask = mask;
      ng[0] = gh_old;
    } else {
      // bank 0 holds the second half when pc is in bank 1; it is idle if that half is in the next icache block
      bool last_bank = last_in_block(pc);
      bi[0].f0_valid = (!pc_hi || !last_bank) && f0_valid;
      bi[0].f0_pc = pc_hi ? next_bank : aligned;
      bi[0].f0_mask = pc_hi ? (uint8_t)M(W) : mask;
      bi[1].f0_valid = f0_valid;
      bi[1].f0_pc = pc_hi ? aligned : next_bank;
      bi[1].f0_mask = pc_hi ? mask : (uint8_t)M(W);
      // f1 ghist: the bank holding the second half sees the history updated by the first half
      uint64_t gh_new = f0_ghist_new(in);
      ng[0] = pc_hi ? gh_new : gh_old;
      ng[1] = pc_hi ? gh_old : gh_new;
    }

    // update
    uint64_t upc = in.io_update_bits_pc & M(vaddrBits);
    bool u_hi = NB == 2 && ((upc >> sel) & 1);
    uint64_t ualigned = upc & ~M(sel);
    uint64_t unext = (ualigned + bankBytes) & M(vaddrBits);
    bool ucv = in.io_update_bits_cfi_idx_valid & 1;
    uint8_t ucidx = in.io_update_bits_cfi_idx_bits & M(log2c(bpd_params::fetchWidth));
    bool ucidx_hi = NB == 2 && ((ucidx >> log2c(W)) & 1);
    bool uv = in.io_update_valid & 1;
    uint64_t ugh_old = in.io_update_bits_ghist_old_history;
    uint64_t ugh_new = NB == 2 ? upd_ghist_new(in) : ugh_old;
    Upd un[NB];
    for (int b = 0; b < NB; b++) {
      Upd& n = un[b];
      // half h of the fetchWidth-wide masks belongs to bank (h ^ u_hi)
      int half = b ^ (u_hi ? 1 : 0);
      n.mispred = in.io_update_bits_is_mispredict_update & 1;
      n.repair = in.io_update_bits_is_repair_update & 1;
      n.btb_mis = (in.io_update_bits_btb_mispredicts >> (W * half)) & M(W);
      n.br_mask = (in.io_update_bits_br_mask >> (W * half)) & M(W);
      n.cfi_v = ucv && (ucidx_hi == (half == 1));
      n.cfi_idx = ucidx & M(log2c(W));
      n.cfi_taken = in.io_update_bits_cfi_taken & 1;
      n.cfi_mispred = in.io_update_bits_cfi_mispredicted & 1;
      n.cfi_is_br = in.io_update_bits_cfi_is_br & 1;
      n.cfi_is_jal = in.io_update_bits_cfi_is_jal & 1;
      n.pc = (half == 0) ? ualigned : unext;
      n.idx = n.pc >> fetchIdxShift;
      n.ghist = (half == 0) ? ugh_old : ugh_new;
      n.target = in.io_update_bits_target & M(vaddrBits);
      const auto* um = upd_meta(in, b);
      n.meta = ((u128)(*um)[1] << 64) | (*um)[0];
    }
    if constexpr (NB == 1) {
      un[0].valid = uv;
    } else {
      bool u_last = last_in_block(upc);
      un[0].valid = ((!u_hi) || (!u_last && (!ucv || ucidx_hi))) && uv;
      un[1].valid = (u_hi || !ucv || ucidx_hi) && uv;
    }

    for (int b = 0; b < NB; b++) bank[b].latch(bi[b], un[b], ng[b]);
    f3_pc = f2_pc; f2_pc = f1_pc; f1_pc = pc;
    banks_evaluated = false;
  }
};

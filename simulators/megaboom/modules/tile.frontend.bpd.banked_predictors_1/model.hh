#pragma once
// ComposedBranchPredictorBank = ubtb -> bim -> btb -> tage -> loop (MediumBoomV3 TAGE-L config).
// All outputs depend only on state (no comb deps).  evaluate() computes outputs plus
// temporaries consumed by latch().
#include "kernel/module.hh"
#include "ComposedBranchPredictorBank_ports.hh"
#include <cstring>

// ---------------- configuration (BOOM parameters) ----------------
namespace cbpb_params {
  constexpr int vaddrBits     = 40;
  constexpr int fetchWidth    = 8;
  constexpr int nBanks        = 2;   // frontendBanks
  constexpr int coreInstBytes = 2;
  constexpr int bankWidth     = fetchWidth / nBanks;
  constexpr int fetchBytes    = fetchWidth * coreInstBytes;
  constexpr int log2c(int x) { return x <= 1 ? 0 : 1 + log2c((x + 1) / 2); }
  constexpr int fetchIdxShift = log2c(fetchBytes);              // fetchIdx(addr) = addr >> log2(fetchBytes)
  constexpr int idxBits       = vaddrBits - fetchIdxShift;      // s1_idx / ubtb tag width
  constexpr int btbNSets      = 128;
  constexpr int btbTagSz      = idxBits - log2c(btbNSets);
}

struct ComposedBranchPredictorBankModel : boomcpp::Module<ComposedBranchPredictorBankPorts> {
  typedef uint64_t u64;
  typedef unsigned __int128 u128;
  static constexpr u64 M40 = (1ull << cbpb_params::vaddrBits) - 1;
  static constexpr int IDX_SH = cbpb_params::fetchIdxShift;
  static constexpr int IDX_W = cbpb_params::idxBits;
  static constexpr int BTB_TAG_W = cbpb_params::btbTagSz;
  static_assert(cbpb_params::bankWidth == 4, "port struct has 4 lanes");
  static inline u64 sext(u64 v, int w) { return (u64)(((int64_t)(v << (64 - w))) >> (64 - w)); }
  static inline u64 bim_write(u64 v, bool t) {
    if (v == 3 && t) return 3;
    if (v == 0 && !t) return 0;
    return (t ? v + 1 : v - 1) & 3;
  }
  // PriorityEncoder over n bits, default n-1
  static inline unsigned prio(u64 v, unsigned n) {
    for (unsigned i = 0; i < n - 1; i++) if ((v >> i) & 1) return i;
    return n - 1;
  }

  // ---------------- shared pipeline regs (identical copies in each bank) ----------------
  struct Upd {
    bool valid, mispred, repair; u64 btb_mispredicts, pc, br_mask; bool cfi_valid; u64 cfi_idx;
    bool cfi_taken, cfi_mispredicted, cfi_is_br, cfi_is_jal; u64 ghist, target; u128 meta;
    bool commit() const { return !(mispred || repair || btb_mispredicts != 0); }
  };
  u64 s1_idx, s2_idx, s3_idx, s1_pc;
  bool s1_valid, s2_valid, s3_valid;
  u64 s1_mask, s2_mask, s3_mask;
  Upd s1u;

  // ---------------- uBTB ----------------
  struct UMeta { bool is_br; u64 tag; u64 ctr; };
  UMeta ub_meta[16][4];
  u64 ub_off[16][4];
  struct Pred { bool taken, is_br, is_jal, pc_valid; u64 pc; };
  Pred ub_f2[4], ub_f3[4];
  u64 ub_meta_r1, ub_meta_r2;

  // ---------------- BIM ----------------
  uint8_t bim_data[2048][4];
  u64 bim_raddr; bool bim_ren;
  bool bim_doing_reset; u64 bim_reset_idx;
  u64 bim_rdata[4];
  u64 bim_wb_idx[2]; u64 bim_wb[2][4]; u64 bim_wb_enq;
  bool bim_f3_taken[4]; u64 bim_f3_meta;

  // ---------------- BTB ----------------
  uint32_t btb_meta[2][cbpb_params::btbNSets][4];   // {is_br, tag[btbTagSz-1:0]}
  uint16_t btb_data[2][cbpb_params::btbNSets][4];   // {offset[12:0], extended}
  u64 btb_ebtb[cbpb_params::btbNSets];
  u64 btb_raddr; bool btb_ren;
  bool btb_doing_reset; u64 btb_reset_idx;
  u64 btb_ww1, btb_ww2;
  bool btb_REG[4], btb_REG1[4], btb_REG2[4], btb_REG3[4], btb_REG4[4], btb_REG5[4];
  Pred btb_f2r[4], btb_f3r[4];

  // ---------------- TAGE ----------------
  struct TT {
    int nRows, logRows, histLen, tagSz;
    uint16_t ent[256][4];   // valid<<15 | tag<<3 | ctr
    uint8_t hi[256][4], lo[256][4];
    u64 raddr; bool ren;
    u64 s2_tag;
    bool doing_reset; u64 reset_idx;
    bool r_valid[4]; u64 r_u[4], r_ctr[4];
    u64 clear_u_ctr;
    u64 wb_tag[2], wb_idx[2], wb[2][4]; u64 wb_enq;
    // registered update inputs
    bool u_mask[4], u_taken[4], u_alloc[4], u_umask[4]; u64 u_old[4], u_u[4];
  };
  TT tt[6];
  u64 tage_upd_pc, tage_upd_hist;
  u64 lfsr[4];

  // ---------------- Loop ----------------
  struct LEntry { u64 tag, conf, age, p_cnt, s_cnt; };
  struct LCol {
    bool doing_reset; u64 reset_idx;
    LEntry e[16];
    LEntry f3_entry, f4_entry; u64 f3_tag, f4_tag, f4_scnt, f4_idx; bool f4_fire;
  };
  LCol lc[4];
  bool loop_f2br[4];

  // ---------------- evaluate temporaries ----------------
  Pred t_f1[4], t_f2[4], t_f3_btb[4];
  bool t_ub_hits[4]; u64 t_ub_meta;
  bool t_bim_s2resp[4];
  bool t_btb_s1_hits[4], t_btb_s1_isjal[4]; Pred t_btb_s1[4]; u64 t_btb_ww;
  bool t_tt_hit[6][4];
  u64 t_tage_meta; bool t_tage_taken[4];
  u64 t_loop_scnt[4]; bool t_final_taken[4];

  static inline u64 fold(u64 hist, int histLen, int l) {
    u64 h = histLen >= 64 ? hist : (hist & ((1ull << histLen) - 1));
    u64 r = 0; u64 m = (1ull << l) - 1;
    for (int i = 0; i < histLen; i += l) r ^= (h >> i) & m;
    return r;
  }
  static inline void tt_hash(const TT& t, u64 pc, u64 hist, u64& idx, u64& tag) {
    u64 fi = (pc & M40) >> IDX_SH;
    idx = (fi ^ fold(hist, t.histLen, t.logRows)) & (t.nRows - 1);
    tag = ((fi >> t.logRows) ^ fold(hist, t.histLen, t.tagSz)) & ((1ull << t.tagSz) - 1);
  }

  void init() override {
    std::memset((void*)&s1_idx, 0, (char*)(&t_f1[0]) - (char*)&s1_idx);
    static const int info[6][3] = {{128, 2, 7}, {128, 4, 7}, {256, 8, 8}, {256, 16, 8}, {128, 32, 9}, {128, 64, 9}};
    for (int i = 0; i < 6; i++) {
      tt[i].nRows = info[i][0]; tt[i].histLen = info[i][1]; tt[i].tagSz = info[i][2];
      tt[i].logRows = info[i][0] == 256 ? 8 : 7;
    }
  }

  u64 s1u_idx() const { return (s1u.pc & M40) >> IDX_SH; }

  void evaluate() override {
    auto& o = ports.out;
    // ---------- uBTB f1 ----------
    u64 any_oh = 0;
    for (int w = 0; w < 4; w++) {
      u64 oh = 0;
      for (int k = 0; k < 16; k++) oh |= (u64)(ub_meta[k][w].tag == s1_idx) << k;
      any_oh |= oh;
      bool hit = oh != 0; t_ub_hits[w] = hit;
      unsigned hw = prio(oh, 16);
      const UMeta& em = ub_meta[hw][w];
      Pred& p = t_f1[w];
      p.pc_valid = s1_valid && hit;
      p.pc = (s1_pc + 2 * w + sext(ub_off[hw][w], 13)) & M40;
      p.is_br = p.pc_valid && em.is_br;
      p.is_jal = p.pc_valid && !em.is_br;
      p.taken = !em.is_br || ((em.ctr >> 1) & 1);
    }
    {
      u64 ww;
      if (any_oh) ww = prio(any_oh, 16);
      else {
        // fold of Cat(tags (way-major, lane-minor), s1_idx) in 4-bit chunks
        u64 acc = 0;
        auto add = [&](u64 v, unsigned off) {
          u64 f = v ^ (v >> 32); f ^= f >> 16; f ^= f >> 8; f ^= f >> 4; f &= 0xF;
          unsigned r = off & 3;
          if (r) f = ((f << r) | (f >> (4 - r))) & 0xF;
          acc ^= f;
        };
        add(s1_idx & ((1ull << IDX_W) - 1), 0);
        for (int k = 0; k < 16; k++) for (int w = 0; w < 4; w++) add(ub_meta[k][w].tag, IDX_W + IDX_W * (k * 4 + w));
        ww = acc;
      }
      u64 m = ww;
      for (int w = 0; w < 4; w++) m |= (u64)t_ub_hits[w] << (4 + w);
      t_ub_meta = m;
    }

    // ---------- BIM s2 ----------
    for (int w = 0; w < 4; w++) t_bim_s2resp[w] = s2_valid && ((bim_rdata[w] >> 1) & 1) && !bim_doing_reset;

    // ---------- BTB s1 ----------
    {
      const u64 TM = (1ull << BTB_TAG_W) - 1;
      u64 tagq = (s1_idx >> cbpb_params::log2c(cbpb_params::btbNSets)) & TM;
      bool any = false, any0 = false;
      u64 x = 0;
      for (int w = 0; w < 4; w++) {
        u64 m0 = btb_meta[0][btb_raddr][w], m1 = btb_meta[1][btb_raddr][w];
        bool h0 = (m0 & TM) == tagq, h1 = (m1 & TM) == tagq;
        bool hit = h0 || h1;
        t_btb_s1_hits[w] = hit; any |= hit; any0 |= h0;
        u64 m = h0 ? m0 : m1; u64 d = h0 ? btb_data[0][btb_raddr][w] : btb_data[1][btb_raddr][w];
        Pred& p = t_btb_s1[w];
        p.pc_valid = !btb_doing_reset && s1_valid && hit;
        p.pc = (d & 1) ? btb_ebtb[btb_raddr] : ((s1_pc + 2 * w + sext(d >> 1, 13)) & M40);
        bool isbr = (m >> BTB_TAG_W) & 1;
        p.is_br = p.pc_valid && isbr;
        p.is_jal = p.pc_valid && !isbr;
        p.taken = false;
        t_btb_s1_isjal[w] = p.is_jal;
        x ^= (m0 & TM) ^ (m1 & TM);
      }
      x ^= tagq;
      t_btb_ww = any ? (any0 ? 0 : 1) : (__builtin_popcountll(x) & 1);
    }

    // ---------- f2 / f3(btb) ----------
    for (int w = 0; w < 4; w++) {
      Pred f2 = ub_f2[w];
      if (btb_REG[w]) {
        f2.pc_valid = btb_f2r[w].pc_valid; f2.pc = btb_f2r[w].pc;
        f2.is_br = btb_f2r[w].is_br; f2.is_jal = btb_f2r[w].is_jal;
      }
      f2.taken = (btb_REG[w] && btb_REG1[w]) || t_bim_s2resp[w];
      t_f2[w] = f2;
      Pred f3 = ub_f3[w];
      if (btb_REG3[w]) {
        f3.pc_valid = btb_f3r[w].pc_valid; f3.pc = btb_f3r[w].pc;
        f3.is_br = btb_f3r[w].is_br; f3.is_jal = btb_f3r[w].is_jal;
      }
      f3.taken = (btb_REG3[w] && btb_REG5[w]) || bim_f3_taken[w];
      t_f3_btb[w] = f3;
    }

    // ---------- TAGE ----------
    for (int i = 0; i < 6; i++) {
      TT& t = tt[i];
      for (int w = 0; w < 4; w++) {
        u64 e = t.ent[t.raddr][w];
        t_tt_hit[i][w] = ((e >> 15) & 1) && ((e >> 3) & 0xFFF) == t.s2_tag && !t.doing_reset;
      }
    }
    {
      u64 meta = 0;
      for (int w = 0; w < 4; w++) {
        bool in = t_f3_btb[w].taken;
        bool altpred = in, final_alt = in, taken = in, provided = false; unsigned provider = 0;
        for (int i = 0; i < 6; i++) {
          bool hit = tt[i].r_valid[w]; u64 ctr = tt[i].r_ctr[w];
          if (hit) { taken = (ctr == 3 || ctr == 4) ? altpred : ((ctr >> 2) & 1); final_alt = altpred; }
          provided = provided || hit;
          if (hit) { provider = i; altpred = (ctr >> 2) & 1; }
        }
        t_tage_taken[w] = taken;
        u64 alloc = 0;
        for (int i = 0; i < 6; i++) alloc |= (u64)(!tt[i].r_valid[w] && tt[i].r_u[w] == 0) << i;
        if (provided) alloc &= ~((2ull << provider) - 1);
        u64 masked = prio(alloc & lfsr[w], 8);
        u64 first = prio(alloc, 8);
        u64 aent = ((alloc >> masked) & 1) ? masked : first;
        meta |= (u64)(((alloc != 0) ? 8 : 0) | aent) << (4 * w);
        meta |= tt[provider].r_ctr[w] << (16 + 3 * w);
        meta |= tt[provider].r_u[w] << (28 + 2 * w);
        meta |= (u64)(final_alt != taken) << (36 + w);
        meta |= (u64)((provided ? 8 : 0) | provider) << (40 + 4 * w);
      }
      t_tage_meta = meta;
    }

    // ---------- Loop f3 ----------
    u64 loop_meta_lo = 0;
    for (int w = 0; w < 4; w++) {
      const LCol& c = lc[w];
      bool repair = s1u.valid && ((s1u.br_mask >> w) & 1) && s1u.repair;
      u64 um = (u64)((s1u.meta >> (73 + 10 * w)) & 0x3FF);
      u64 scnt = (repair && s1u_idx() == s3_idx) ? um : c.f3_entry.s_cnt;
      t_loop_scnt[w] = scnt;
      bool pred = t_tage_taken[w];
      if (c.f3_entry.tag == c.f3_tag && scnt == c.f3_entry.p_cnt && c.f3_entry.conf == 7) pred = !pred;
      t_final_taken[w] = pred;
      loop_meta_lo |= scnt << (10 * w);
    }

    // ---------- drive outputs ----------
#define DRV(st, w, P) \
    o.io_resp_##st##_##w##_taken = P[w].taken; o.io_resp_##st##_##w##_is_br = P[w].is_br; \
    o.io_resp_##st##_##w##_is_jal = P[w].is_jal; o.io_resp_##st##_##w##_predicted_pc_valid = P[w].pc_valid; \
    o.io_resp_##st##_##w##_predicted_pc_bits = P[w].pc;
    DRV(f1, 0, t_f1) DRV(f1, 1, t_f1) DRV(f1, 2, t_f1) DRV(f1, 3, t_f1)
    DRV(f2, 0, t_f2) DRV(f2, 1, t_f2) DRV(f2, 2, t_f2) DRV(f2, 3, t_f2)
    DRV(f3, 0, t_f3_btb) DRV(f3, 1, t_f3_btb) DRV(f3, 2, t_f3_btb) DRV(f3, 3, t_f3_btb)
#undef DRV
    o.io_resp_f3_0_taken = t_final_taken[0]; o.io_resp_f3_1_taken = t_final_taken[1];
    o.io_resp_f3_2_taken = t_final_taken[2]; o.io_resp_f3_3_taken = t_final_taken[3];
    u128 m = (u128)bim_f3_meta | ((u128)ub_meta_r2 << 8) | ((u128)(btb_ww2 & 1) << 16) |
             ((u128)t_tage_meta << 17) | ((u128)loop_meta_lo << 73);
    o.io_f3_meta[0] = (u64)m; o.io_f3_meta[1] = (u64)(m >> 64) & ((1ull << 56) - 1);
  }

  void latch() override {
    const auto& in = ports.in;
    const bool rst = in.reset & 1;
    const u64 s0_idx = (in.io_f0_pc & M40) >> IDX_SH;
    const bool f0v = in.io_f0_valid & 1;
    const Upd& u = s1u;
    const u64 uidx = s1u_idx();
    const bool commit = u.commit();
    const u64 cfi = u.cfi_idx & 3;

    // ================= uBTB =================
    {
      for (int w = 0; w < 4; w++) { ub_f3[w] = ub_f2[w]; ub_f2[w] = t_f1[w]; }
      ub_meta_r2 = ub_meta_r1; ub_meta_r1 = t_ub_meta;
      u64 ww = (u64)(u.meta >> 8) & 0xF;
      if (u.valid && u.cfi_taken && u.cfi_valid && commit)
        ub_off[ww][cfi] = (u.target - (u.pc + (cfi << 1))) & 0x1FFF;
      for (int w = 0; w < 4; w++) {
        if (u.valid && commit && (((u.br_mask >> w) & 1) || (cfi == (u64)w && u.cfi_taken && u.cfi_valid))) {
          bool was_taken = cfi == (u64)w && u.cfi_valid && (u.cfi_taken || u.cfi_is_jal);
          bool hit = (u64)(u.meta >> (8 + 4 + w)) & 1;
          UMeta& e = ub_meta[ww][w];
          u64 nctr = !hit ? (was_taken ? 3 : 0) : bim_write(e.ctr, was_taken);
          e.is_br = (u.br_mask >> w) & 1; e.tag = uidx; e.ctr = nctr;
        }
      }
      if (rst) std::memset(ub_meta, 0, sizeof(ub_meta));
    }

    // ================= BIM =================
    {
      u64 meta = 0;
      for (int w = 0; w < 4; w++) meta |= bim_rdata[w] << (2 * w);
      bim_f3_meta = meta;
      for (int w = 0; w < 4; w++) { bim_f3_taken[w] = t_bim_s2resp[w]; bim_rdata[w] = bim_data[bim_raddr][w]; }
      u64 uidx11 = uidx & 2047;
      bool h0 = !bim_doing_reset && bim_wb_idx[0] == uidx11;
      bool h1 = !bim_doing_reset && bim_wb_idx[1] == uidx11;
      bool hit = h0 || h1; int hidx = h0 ? 0 : 1;
      u64 wd[4]; u64 wm = 0;
      for (int w = 0; w < 4; w++) {
        bool brm = (u.br_mask >> w) & 1;
        bool m = brm || (u.cfi_valid && cfi == (u64)w);
        bool wt = u.cfi_valid && cfi == (u64)w && ((u.cfi_is_br && brm && u.cfi_taken) || u.cfi_is_jal);
        u64 old = hit ? bim_wb[hidx][w] : (u64)(u.meta >> (2 * w)) & 3;
        wd[w] = bim_write(old, wt);
        wm |= (u64)m << w;
      }
      if (bim_doing_reset) {
        for (int w = 0; w < 4; w++) bim_data[bim_reset_idx][w] = 2;
      } else if (u.valid && commit) {
        for (int w = 0; w < 4; w++) if ((wm >> w) & 1) bim_data[uidx11][w] = (uint8_t)wd[w];
      }
      bool g0 = wm && u.valid && commit;
      if (g0) {
        if (hit) { for (int w = 0; w < 4; w++) bim_wb[hidx][w] = wd[w]; }
        else { for (int w = 0; w < 4; w++) bim_wb[bim_wb_enq][w] = wd[w]; bim_wb_idx[bim_wb_enq] = uidx11; }
      }
      if (rst) { bim_doing_reset = true; bim_reset_idx = 0; bim_wb_enq = 0; }
      else {
        if (g0 && !hit) bim_wb_enq ^= 1;
        bool nd = bim_reset_idx != 2047 && bim_doing_reset;
        bim_reset_idx = (bim_reset_idx + bim_doing_reset) & 2047;
        bim_doing_reset = nd;
      }
      if (f0v) bim_raddr = s0_idx & 2047;
    }

    // ================= BTB =================
    {
      for (int w = 0; w < 4; w++) {
        btb_f3r[w] = t_f2[w];
        btb_REG3[w] = btb_REG2[w]; btb_REG2[w] = t_btb_s1_hits[w];
        btb_REG5[w] = btb_REG4[w]; btb_REG4[w] = t_btb_s1_isjal[w];
        btb_REG[w] = t_btb_s1_hits[w]; btb_REG1[w] = t_btb_s1_isjal[w];
        btb_f2r[w] = t_btb_s1[w];
      }
      btb_ww2 = btb_ww1; btb_ww1 = t_btb_ww;
      u64 nov = (u.target - (u.pc + (cfi << 1))) & M40;
      int64_t snov = (int64_t)sext(nov, 40);
      bool ext = snov > 0xFFF || snov < -0x1000;
      u64 wbtb_mask = (u.cfi_valid && u.valid && u.cfi_taken && commit) ? (1ull << cfi) : 0;
      u64 wmeta_mask = (wbtb_mask | u.br_mask) & ((u.valid && commit ? 0xF : 0) | (u.valid ? u.btb_mispredicts : 0));
      u64 ww = (u64)(u.meta >> 16) & 1;
      u64 addr = btb_doing_reset ? btb_reset_idx : (uidx & (cbpb_params::btbNSets - 1));
      uint16_t bd = (uint16_t)(((nov & 0x1FFF) << 1) | (ext ? 1 : 0));
      for (int way = 0; way < 2; way++) {
        if (!(btb_doing_reset || ww == (u64)way)) continue;
        for (int w = 0; w < 4; w++) {
          if (btb_doing_reset) { btb_data[way][addr][w] = 0; btb_meta[way][addr][w] = 0; continue; }
          if ((wbtb_mask >> w) & 1) btb_data[way][addr][w] = bd;
          if ((wmeta_mask >> w) & 1) {
            u64 tg = ((u.btb_mispredicts >> w) & 1) ? 0 : ((uidx >> cbpb_params::log2c(cbpb_params::btbNSets)) & ((1ull << BTB_TAG_W) - 1));
            btb_meta[way][addr][w] = (uint32_t)((((u.br_mask >> w) & 1) << BTB_TAG_W) | tg);
          }
        }
      }
      if (wbtb_mask && ext) btb_ebtb[uidx & (cbpb_params::btbNSets - 1)] = u.target & M40;
      if (rst) { btb_doing_reset = true; btb_reset_idx = 0; }
      else {
        bool nd = btb_reset_idx != (u64)(cbpb_params::btbNSets - 1) && btb_doing_reset;
        btb_reset_idx = (btb_reset_idx + btb_doing_reset) & (cbpb_params::btbNSets - 1);
        btb_doing_reset = nd;
      }
      if (f0v) btb_raddr = s0_idx & (cbpb_params::btbNSets - 1);
    }

    // ================= TAGE =================
    {
      for (int i = 0; i < 6; i++) {
        TT& t = tt[i];
        for (int w = 0; w < 4; w++) {
          t.r_valid[w] = t_tt_hit[i][w];
          t.r_u[w] = ((u64)t.hi[t.raddr][w] << 1) | t.lo[t.raddr][w];
          t.r_ctr[w] = t.ent[t.raddr][w] & 7;
        }
        bool anyu = false;
        for (int w = 0; w < 4; w++) anyu |= t.u_mask[w] | t.u_umask[w];
        u64 uix = 0, utag = 0;
        if (anyu) tt_hash(t, tage_upd_pc, tage_upd_hist, uix, utag);
        int lb = 11 + t.logRows;
        bool dclr = (t.clear_u_ctr & 2047) == 0;
        bool dclr_hi = dclr && ((t.clear_u_ctr >> lb) & 1);
        bool dclr_lo = dclr && !((t.clear_u_ctr >> lb) & 1);
        u64 clr_idx = (t.clear_u_ctr >> 11) & (t.nRows - 1);
        bool wbh[2]; for (int k = 0; k < 2; k++) wbh[k] = !t.doing_reset && t.wb_tag[k] == utag && t.wb_idx[k] == uix;
        bool wbhit = wbh[0] || wbh[1]; int wbi = wbh[0] ? 0 : 1;
        u64 nctr[4]; bool anym = false;
        for (int w = 0; w < 4; w++) {
          auto inc = [](u64 c, bool tk) -> u64 { return !tk ? (c == 0 ? 0 : c - 1) : (c == 7 ? 7 : c + 1); };
          nctr[w] = t.u_alloc[w] ? (t.u_taken[w] ? 4 : 3) : (wbhit ? inc(t.wb[wbi][w], t.u_taken[w]) : inc(t.u_old[w], t.u_taken[w]));
          anym |= t.u_mask[w];
        }
        if (t.doing_reset) { for (int w = 0; w < 4; w++) t.ent[t.reset_idx][w] = 0; }
        else for (int w = 0; w < 4; w++) if (t.u_mask[w]) t.ent[uix][w] = (uint16_t)((1u << 15) | (utag << 3) | nctr[w]);
        {
          u64 a = t.doing_reset ? t.reset_idx : (dclr_hi ? clr_idx : uix);
          for (int w = 0; w < 4; w++) {
            if (t.doing_reset || dclr_hi) t.hi[a][w] = 0;
            else if (t.u_umask[w]) t.hi[a][w] = (t.u_u[w] >> 1) & 1;
          }
          a = t.doing_reset ? t.reset_idx : (dclr_lo ? clr_idx : uix);
          for (int w = 0; w < 4; w++) {
            if (t.doing_reset || dclr_lo) t.lo[a][w] = 0;
            else if (t.u_umask[w]) t.lo[a][w] = t.u_u[w] & 1;
          }
        }
        if (anym) {
          if (wbhit) { for (int w = 0; w < 4; w++) t.wb[wbi][w] = nctr[w]; }
          else {
            for (int w = 0; w < 4; w++) t.wb[t.wb_enq][w] = nctr[w];
            t.wb_tag[t.wb_enq] = utag; t.wb_idx[t.wb_enq] = uix;
          }
        }
        u64 clr_mask = (1ull << (lb + 1)) - 1;
        if (rst) { t.doing_reset = true; t.reset_idx = 0; t.wb_enq = 0; t.clear_u_ctr = 0; }
        else {
          if (anym && !wbhit) t.wb_enq ^= 1;
          t.clear_u_ctr = t.doing_reset ? 1 : ((t.clear_u_ctr + 1) & clr_mask);
          bool nd = t.reset_idx != (u64)(t.nRows - 1) && t.doing_reset;
          t.reset_idx = (t.reset_idx + t.doing_reset) & (t.nRows - 1);
          t.doing_reset = nd;
        }
        u64 sidx, stag; tt_hash(t, s1_pc, in.io_f1_ghist, sidx, stag);
        t.s2_tag = stag;
        if (s1_valid) t.raddr = sidx;
      }
      u64 tm = (u64)(u.meta >> 17);
      bool g84 = u.valid && commit && u.cfi_mispredicted && u.cfi_valid;
      bool allocv = (tm >> (4 * cfi + 3)) & 1;
      u64 allocb = (tm >> (4 * cfi)) & 7;
      bool pcv = (tm >> (40 + 4 * cfi + 3)) & 1;
      u64 pcb = (tm >> (40 + 4 * cfi)) & 7;
      u64 decr_mask = pcv ? (~((2ull << pcb) - 1) & 0x3F) : 0;
      for (int w = 0; w < 4; w++) {
        bool pv = (tm >> (40 + 4 * w + 3)) & 1; u64 pb = (tm >> (40 + 4 * w)) & 7;
        u64 pu = (tm >> (28 + 2 * w)) & 3; bool ad = (tm >> (36 + w)) & 1;
        u64 pctr = (tm >> (16 + 3 * w)) & 7;
        bool mispm = cfi == (u64)w && u.cfi_mispredicted;
        u64 new_u = !ad ? pu : (mispm ? (pu == 0 ? 0 : pu - 1) : (pu == 3 ? 3 : pu + 1));
        bool brv = ((u.br_mask >> w) & 1) && u.valid && commit && pv;
        bool tkn = u.cfi_valid && cfi == (u64)w && u.cfi_taken;
        for (int i = 0; i < 6; i++) {
          TT& t = tt[i];
          bool pm = brv && pb == (u64)i;
          bool ah_raw = allocb == (u64)i && cfi == (u64)w;
          bool ah = g84 && allocv && ah_raw;
          bool dc = ((decr_mask >> i) & 1) && cfi == (u64)w;
          bool zsel = g84 && (allocv ? ah_raw : dc);
          t.u_mask[w] = ah || pm;
          t.u_taken[w] = tkn;
          t.u_alloc[w] = ah;
          t.u_old[w] = pctr;
          t.u_umask[w] = zsel || pm;
          t.u_u[w] = zsel ? 0 : new_u;
        }
      }
      tage_upd_pc = u.pc; tage_upd_hist = u.ghist;
      for (int w = 0; w < 4; w++) {
        if (rst) lfsr[w] = 1;
        else { u64 s = lfsr[w]; lfsr[w] = ((s << 1) | (((s >> 5) ^ (s >> 4)) & 1)) & 0x3F; }
      }
    }

    // ================= Loop =================
    {
      for (int w = 0; w < 4; w++) {
        LCol& c = lc[w];
        bool brm = (u.br_mask >> w) & 1;
        bool upd_misp = u.valid && brm && u.mispred && u.cfi_mispredicted;
        bool upd_rep = u.valid && brm && u.repair;
        u64 um = (u64)((u.meta >> (73 + 10 * w)) & 0x3FF);
        bool f3_fire = s3_valid && ((s3_mask >> w) & 1) && (in.io_f3_fire & 1) && loop_f2br[w];
        LEntry f2e = c.e[s2_idx & 15];
        if (upd_rep && uidx == s2_idx) f2e.s_cnt = um;
        else if (upd_misp && uidx == s2_idx) f2e.s_cnt = 0;
        LEntry entry = c.e[uidx & 15];
        LEntry* ne = c.e;
        if (c.f4_fire && c.f4_entry.tag == c.f4_tag) {
          LEntry& x = ne[c.f4_idx & 15];
          if (c.f4_scnt == c.f4_entry.p_cnt && c.f4_entry.conf == 7) { x.age = 7; x.s_cnt = 0; }
          else { x.s_cnt = (c.f4_scnt + 1) & 0x3FF; x.age = c.f4_entry.age == 7 ? 7 : c.f4_entry.age + 1; }
        }
        u64 tag = (uidx >> 4) & 0x3FF;
        bool tmch = entry.tag == tag, cm = entry.p_cnt == um;
        LEntry we = entry;
        if (upd_misp && !c.doing_reset) {
          if (entry.conf == 7 && tmch) { we.s_cnt = 0; we.conf = 0; }
          else if (entry.conf == 7 && !tmch) {}
          else if (entry.conf != 0 && tmch && cm) { we.conf = (entry.conf + 1) & 7; we.s_cnt = 0; }
          else if (entry.conf != 0 && tmch && !cm) { we.conf = 0; we.s_cnt = 0; we.p_cnt = um; }
          else if (entry.conf != 0 && !tmch && entry.age == 0) { we.tag = tag; we.conf = 1; we.s_cnt = 0; we.p_cnt = um; }
          else if (entry.conf != 0 && !tmch && entry.age != 0) { we.age = (entry.age - 1) & 7; }
          else if (entry.conf == 0 && tmch && cm) { we.conf = 1; we.age = 7; we.s_cnt = 0; }
          else if (entry.conf == 0 && tmch && !cm) { we.p_cnt = um; we.age = 7; we.s_cnt = 0; }
          else if (entry.conf == 0 && !tmch) { we.tag = tag; we.conf = 1; we.age = 7; we.s_cnt = 0; we.p_cnt = um; }
          ne[uidx & 15] = we;
        } else if (upd_rep && !c.doing_reset) {
          if (tmch && !(c.f4_fire && uidx == c.f4_idx)) { we.s_cnt = um; ne[uidx & 15] = we; }
        }
        if (c.doing_reset) ne[c.reset_idx] = LEntry{0, 0, 0, 0, 0};
        c.f4_fire = f3_fire;
        c.f4_entry = c.f3_entry;
        c.f4_tag = c.f3_tag;
        c.f4_scnt = t_loop_scnt[w];
        c.f4_idx = s3_idx;
        c.f3_entry = f2e;
        c.f3_tag = (s2_idx >> 4) & 0x3FF;
        if (rst) { c.doing_reset = true; c.reset_idx = 0; }
        else {
          bool nd = c.reset_idx != 15 && c.doing_reset;
          c.reset_idx = (c.reset_idx + c.doing_reset) & 15;
          c.doing_reset = nd;
        }
        loop_f2br[w] = t_f2[w].pc_valid && t_f2[w].is_br;
      }
    }

    // ================= shared pipeline =================
    s3_idx = s2_idx; s2_idx = s1_idx; s1_idx = s0_idx;
    s3_valid = s2_valid; s2_valid = s1_valid; s1_valid = f0v;
    s3_mask = s2_mask; s2_mask = s1_mask; s1_mask = in.io_f0_mask & 0xF;
    s1_pc = in.io_f0_pc & M40;
    s1u.valid = in.io_update_valid & 1;
    s1u.mispred = in.io_update_bits_is_mispredict_update & 1;
    s1u.repair = in.io_update_bits_is_repair_update & 1;
    s1u.btb_mispredicts = in.io_update_bits_btb_mispredicts & 0xF;
    s1u.pc = in.io_update_bits_pc & M40;
    s1u.br_mask = in.io_update_bits_br_mask & 0xF;
    s1u.cfi_valid = in.io_update_bits_cfi_idx_valid & 1;
    s1u.cfi_idx = in.io_update_bits_cfi_idx_bits & 3;
    s1u.cfi_taken = in.io_update_bits_cfi_taken & 1;
    s1u.cfi_mispredicted = in.io_update_bits_cfi_mispredicted & 1;
    s1u.cfi_is_br = in.io_update_bits_cfi_is_br & 1;
    s1u.cfi_is_jal = in.io_update_bits_cfi_is_jal & 1;
    s1u.ghist = in.io_update_bits_ghist;
    s1u.target = in.io_update_bits_target & M40;
    s1u.meta = ((u128)in.io_update_bits_meta[1] << 64) | in.io_update_bits_meta[0];
  }
};

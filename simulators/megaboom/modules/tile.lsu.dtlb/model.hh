#pragma once
#include "kernel/module.hh"
#include "NBDTLB_ports.hh"
#include "params.hh"
// NBDTLB (tile.lsu.dtlb) model, translated from tlb.scala / the elaborated NBDTLB.sv.
// Entry data layout (39b): [38:14] ppn, 13 u, 12 g, 11 ae, 10 sw, 9 sx, 8 sr,
// 7 pw, 6 px, 5 pr, 4 pal, 3 paa, 2 eff, 1 c, 0 fragmented_superpage.
// Entry order (hit vectors): sectored 0..NS-1, superpage NS..NS+NSP-1, special.
struct NBDTLBModel : boomcpp::Module<NBDTLBPorts> {
  using u64 = uint64_t;
  using In = decltype(NBDTLBPorts::in);
  using Out = decltype(NBDTLBPorts::out);
  static constexpr int W = nbdtlb::memWidth, NS = nbdtlb::nSectoredEntries, NSP = nbdtlb::nSuperpageEntries;
  static constexpr int NSEC = nbdtlb::nSectors, NE = nbdtlb::nEntries, NPMP = nbdtlb::nPMPs;
  static constexpr int SPC = nbdtlb::nOrdinary;  // index of special entry
  static_assert(NE + 1 <= 64, "hit vectors held in u64");
  static constexpr u64 NEM = (1ull << NE) - 1, FULL = (1ull << (NE + 1)) - 1;
  static constexpr u64 PHYS = 3ull << (NE - 1);  // Fill(nPhysicalEntries, x) position

  static constexpr u64 bm(int hi, int lo) { return ((hi - lo + 1 >= 64) ? ~0ull : ((1ull << (hi - lo + 1)) - 1)) << lo; }
  static constexpr u64 B(u64 x, int hi, int lo) { return (x >> lo) & ((1ull << (hi - lo + 1)) - 1); }
  static constexpr u64 b(u64 x, int i) { return (x >> i) & 1; }

  // lane port tables
  static constexpr u64 In::*REQ_VALID[W] = {&In::io_req_0_valid, &In::io_req_1_valid};
  static constexpr u64 In::*REQ_VADDR[W] = {&In::io_req_0_bits_vaddr, &In::io_req_1_bits_vaddr};
  static constexpr u64 In::*REQ_PASS[W] = {&In::io_req_0_bits_passthrough, &In::io_req_1_bits_passthrough};
  static constexpr u64 In::*REQ_SIZE[W] = {&In::io_req_0_bits_size, &In::io_req_1_bits_size};
  static constexpr u64 In::*REQ_CMD[W] = {&In::io_req_0_bits_cmd, &In::io_req_1_bits_cmd};
  static constexpr u64 Out::*R_MISS[W] = {&Out::io_resp_0_miss, &Out::io_resp_1_miss};
  static constexpr u64 Out::*R_PADDR[W] = {&Out::io_resp_0_paddr, &Out::io_resp_1_paddr};
  static constexpr u64 Out::*R_PFLD[W] = {&Out::io_resp_0_pf_ld, &Out::io_resp_1_pf_ld};
  static constexpr u64 Out::*R_PFST[W] = {&Out::io_resp_0_pf_st, &Out::io_resp_1_pf_st};
  static constexpr u64 Out::*R_AELD[W] = {&Out::io_resp_0_ae_ld, &Out::io_resp_1_ae_ld};
  static constexpr u64 Out::*R_AEST[W] = {&Out::io_resp_0_ae_st, &Out::io_resp_1_ae_st};
  static constexpr u64 Out::*R_MALD[W] = {nullptr, &Out::io_resp_1_ma_ld};  // lane 0 ma pruned by firtool
  static constexpr u64 Out::*R_MAST[W] = {nullptr, &Out::io_resp_1_ma_st};
  static constexpr u64 Out::*R_C[W] = {&Out::io_resp_0_cacheable, &Out::io_resp_1_cacheable};
  static constexpr u64 In::*PMP_L[NPMP] = {&In::io_ptw_pmp_0_cfg_l, &In::io_ptw_pmp_1_cfg_l, &In::io_ptw_pmp_2_cfg_l, &In::io_ptw_pmp_3_cfg_l, &In::io_ptw_pmp_4_cfg_l, &In::io_ptw_pmp_5_cfg_l, &In::io_ptw_pmp_6_cfg_l, &In::io_ptw_pmp_7_cfg_l};
  static constexpr u64 In::*PMP_A[NPMP] = {&In::io_ptw_pmp_0_cfg_a, &In::io_ptw_pmp_1_cfg_a, &In::io_ptw_pmp_2_cfg_a, &In::io_ptw_pmp_3_cfg_a, &In::io_ptw_pmp_4_cfg_a, &In::io_ptw_pmp_5_cfg_a, &In::io_ptw_pmp_6_cfg_a, &In::io_ptw_pmp_7_cfg_a};
  static constexpr u64 In::*PMP_X[NPMP] = {&In::io_ptw_pmp_0_cfg_x, &In::io_ptw_pmp_1_cfg_x, &In::io_ptw_pmp_2_cfg_x, &In::io_ptw_pmp_3_cfg_x, &In::io_ptw_pmp_4_cfg_x, &In::io_ptw_pmp_5_cfg_x, &In::io_ptw_pmp_6_cfg_x, &In::io_ptw_pmp_7_cfg_x};
  static constexpr u64 In::*PMP_W[NPMP] = {&In::io_ptw_pmp_0_cfg_w, &In::io_ptw_pmp_1_cfg_w, &In::io_ptw_pmp_2_cfg_w, &In::io_ptw_pmp_3_cfg_w, &In::io_ptw_pmp_4_cfg_w, &In::io_ptw_pmp_5_cfg_w, &In::io_ptw_pmp_6_cfg_w, &In::io_ptw_pmp_7_cfg_w};
  static constexpr u64 In::*PMP_R[NPMP] = {&In::io_ptw_pmp_0_cfg_r, &In::io_ptw_pmp_1_cfg_r, &In::io_ptw_pmp_2_cfg_r, &In::io_ptw_pmp_3_cfg_r, &In::io_ptw_pmp_4_cfg_r, &In::io_ptw_pmp_5_cfg_r, &In::io_ptw_pmp_6_cfg_r, &In::io_ptw_pmp_7_cfg_r};
  static constexpr u64 In::*PMP_ADDR[NPMP] = {&In::io_ptw_pmp_0_addr, &In::io_ptw_pmp_1_addr, &In::io_ptw_pmp_2_addr, &In::io_ptw_pmp_3_addr, &In::io_ptw_pmp_4_addr, &In::io_ptw_pmp_5_addr, &In::io_ptw_pmp_6_addr, &In::io_ptw_pmp_7_addr};
  static constexpr u64 In::*PMP_MASK[NPMP] = {&In::io_ptw_pmp_0_mask, &In::io_ptw_pmp_1_mask, &In::io_ptw_pmp_2_mask, &In::io_ptw_pmp_3_mask, &In::io_ptw_pmp_4_mask, &In::io_ptw_pmp_5_mask, &In::io_ptw_pmp_6_mask, &In::io_ptw_pmp_7_mask};

  // state
  u64 sec_tag[NS], sec_data[NS][NSEC]; bool sec_valid[NS][NSEC];
  u64 sp_level[NSP], sp_tag[NSP], sp_data[NSP]; bool sp_valid[NSP];
  u64 spc_level, spc_tag, spc_data; bool spc_valid;
  u64 state, r_refill_tag, r_superpage_repl_addr, r_sectored_repl_addr, r_sectored_hit_addr;
  bool r_sectored_hit;
  u64 state_reg, state_reg_1;  // sectored / superpage PLRU

  // evaluate temporaries used by latch
  struct Attr { bool c, eff, paa, pal, pr, px, pw; };
  bool vm_enabled[W], tlb_miss[W], multipleHits[W];
  bool sp_hit[W][NSP], spc_hit[W];
  u64 sector_hits[W];  // bitmask over sectored entries
  Attr nE;             // lane-0 attributes for refill

  void init() override {
    for (int i = 0; i < NS; i++) { sec_tag[i] = 0; for (int j = 0; j < NSEC; j++) { sec_data[i][j] = 0; sec_valid[i][j] = false; } }
    for (int i = 0; i < NSP; i++) { sp_level[i] = sp_tag[i] = sp_data[i] = 0; sp_valid[i] = false; }
    spc_level = spc_tag = spc_data = 0; spc_valid = false;
    state = r_refill_tag = r_superpage_repl_addr = r_sectored_repl_addr = r_sectored_hit_addr = 0;
    r_sectored_hit = false;
    state_reg = state_reg_1 = 0;
  }

  // rocket PseudoLRU (tree) helpers
  static u64 plru_next(u64 st, u64 tw, int n) {
    if (n < 2) return 0;
    if (n == 2) return ~tw & 1;
    int half = n / 2, lg = nbdtlb::log2c(n);
    bool slo = !b(tw, lg - 1);
    u64 L = B(st, n - 3, half - 1), R = B(st, half - 2, 0);
    u64 nl = slo ? L : plru_next(L, tw & (half - 1), half);
    u64 nr = slo ? plru_next(R, tw & (half - 1), half) : R;
    return ((u64)slo << (n - 2)) | (nl << (half - 1)) | nr;
  }
  static u64 plru_way(u64 st, int n) {
    if (n < 2) return 0;
    if (n == 2) return st & 1;
    int half = n / 2, lg = nbdtlb::log2c(n);
    bool lo = b(st, n - 2);
    u64 L = B(st, n - 3, half - 1), R = B(st, half - 2, 0);
    return ((u64)lo << (lg - 1)) | (lo ? plru_way(L, half) : plru_way(R, half));
  }
  static u64 oh2u(u64 m) { u64 r = 0; for (int i = 0; m; i++, m >>= 1) if (m & 1) r |= i; return r; }

  // rocket PMPChecker, lgMaxSize = 3, pmpGranularity = 4, paddr 37 bits
  void pmp_check(u64 prv, u64 addr, u64 size, bool& r, bool& w, bool& x) const {
    const auto& I = ports.in;
    const u64 A = bm(nbdtlb::paddrBits - 1, 0);
    const bool dflt = prv > 1;
    const u64 lsbOH1 = (~(~0ull << size)) & 7;  // UIntToOH1(size, 3)
    const u64 x37 = addr & A;
    bool rr = dflt, ww = dflt, xx = dflt;
    // fold from last pmp down to pmp 0; earlier (lower index) wins
    for (int i = NPMP - 1; i >= 0; i--) {
      u64 cmp = (I.*PMP_ADDR[i] << 2) & A;
      u64 pcmp = i == 0 ? 0 : (I.*PMP_ADDR[i - 1] << 2) & A;
      u64 cfg_a = I.*PMP_A[i];
      bool napot = b(cfg_a, 1), torNN = b(cfg_a, 0);
      u64 mask = I.*PMP_MASK[i];
      bool msbM = (((x37 >> 3) ^ (cmp >> 3)) & ~(mask >> 3) & (A >> 3)) == 0;
      bool lsbM = (((x37 ^ cmp) & ~(mask | lsbOH1)) & 7) == 0;
      bool pow2 = msbM && lsbM;
      auto bound = [&](u64 c, u64 lsbMask) {
        u64 xm = x37 >> 3, cm = c >> 3;
        bool less = xm < cm, eq = xm == cm;
        bool lsbLess = ((x37 & 7) | lsbMask) < (c & 7);
        return less || (eq && lsbLess);
      };
      bool hit = napot ? pow2 : (torNN && !bound(pcmp, lsbOH1) && bound(cmp, 0));
      if (!hit) continue;
      bool sLow = ((x37 >> 3) == (pcmp >> 3)) && ((pcmp & 7) & ~(x37 & 7)) != 0;
      bool sUp = ((x37 >> 3) == (cmp >> 3)) && ((cmp & 7) & ((x37 & 7) | lsbOH1)) != 0;
      bool aligned = napot ? (lsbOH1 & ~(mask & 7)) == 0 : !(sLow || sUp);
      bool ignore = dflt && !(I.*PMP_L[i]);
      rr = aligned && (I.*PMP_R[i] || ignore);
      ww = aligned && (I.*PMP_W[i] || ignore);
      xx = aligned && (I.*PMP_X[i] || ignore);
    }
    r = rr; w = ww; x = xx;
  }

  // superpage-style ppn (superpageOnly forces ignore at the last level)
  static u64 sp_ppn(u64 p, u64 level, bool superpageOnly, u64 va) {
    bool ign1 = level < 1, ign2 = level < 2 || superpageOnly;
    return (B(p, 24, 18) << 18) | (((ign1 ? B(va, 29, 21) : 0) | B(p, 17, 9)) << 9) |
           ((ign2 ? B(va, 20, 12) : 0) | B(p, 8, 0));
  }
  static bool sp_tag_hit(u64 tag, u64 level, bool superpageOnly, u64 va) {
    return B(tag, 26, 18) == B(va, 38, 30) && (level < 1 || B(tag, 17, 9) == B(va, 29, 21)) &&
           (level < 2 || superpageOnly || B(tag, 8, 0) == B(va, 20, 12));
  }

  // address map + PMP attributes for physical page m
  Attr attrs(u64 m, u64 va, u64 prv, u64 size) const {
    auto Z = [&](u64 mask, u64 val) { return (m & mask) == val; };
    const u64 H = bm(24, 19);
    bool legal = m == 0 || m == 1 || m == 3 || (m >> 4) == 1 || m == 0x100 || m == 0x110 || (m >> 4) == 0x200 ||
                 m == 0x2010 || (m >> 4) == 0x800 || (m >> 14) == 3 || m == 0x10020 || m == 0x10030 ||
                 (m >> 19) == 1 || (m >> 20) == 1 || (m >> 21) == 1 || (m >> 22) == 1 || (m >> 23) == 1 ||
                 (m >> 19) == 0x20;
    bool gHi = B(m, 24, 19) == 1 || B(m, 24, 20) == 1 || B(m, 24, 21) == 1 || B(m, 24, 22) == 1 ||
               B(m, 24, 23) == 1 || B(m, 24, 19) == 0x20;
    Attr a;
    a.c = legal && (Z(H | bm(15, 14) | bm(4, 4), 2ull << 14) || gHi);
    bool pwRegion = Z(H | bm(16, 15) | bm(8, 8) | bm(4, 4), 0) ||
                    Z(H | bm(16, 15) | bm(13, 13) | bm(8, 8) | bm(0, 0), 1ull << 8) ||
                    Z(H | bm(16, 15) | bm(13, 13) | bm(8, 8) | bm(4, 4) | bm(0, 0), (1ull << 13) | (1ull << 4)) ||
                    Z(H | bm(16, 15), 1ull << 15) ||
                    Z(H | bm(16, 15) | bm(13, 13) | bm(8, 8) | bm(4, 4), 1ull << 15) ||
                    Z(H | bm(16, 15) | bm(13, 13) | bm(8, 8) | bm(0, 0), 1ull << 16) || gHi;
    a.eff = legal && (Z(H | bm(16, 13) | bm(8, 8) | bm(4, 4) | bm(1, 1), 0) ||
                      Z(H | bm(16, 13) | bm(8, 8) | bm(1, 0), 1ull << 8) ||
                      Z(H | bm(16, 13) | bm(8, 8) | bm(4, 4), 1ull << 13) ||
                      Z(H | bm(16, 13) | bm(8, 8) | bm(4, 4) | bm(1, 0), (1ull << 13) | (1ull << 4)) ||
                      Z(H | bm(16, 14), 3ull << 14) ||
                      Z(H | bm(16, 13) | bm(8, 8) | bm(1, 0), 1ull << 16));
    bool pr, pw, px;
    pmp_check(prv, (B(m, 24, 0) << 12) | B(va, 11, 0), size, pr, pw, px);
    a.pr = legal && pr;
    a.pw = legal && pwRegion && pw;
    a.pal = legal && pwRegion;
    a.paa = a.pal;
    a.px = legal && (Z(H | bm(16, 13) | bm(8, 8) | bm(4, 4) | bm(1, 0), 0) ||
                     Z(H | bm(16, 13) | bm(8, 8) | bm(4, 4) | bm(1, 0), 3) ||
                     Z(H | bm(16, 13) | bm(8, 8) | bm(4, 4), 1ull << 4) ||
                     Z(H | bm(16, 13) | bm(8, 8) | bm(4, 4), 1ull << 15) || gHi) && px;
    return a;
  }

  void evaluate() override {
    const auto& I = ports.in;
    auto& O = ports.out;
    const bool rv = I.io_ptw_resp_valid;
    const bool dprv0 = b(I.io_ptw_status_dprv, 0);
    for (int w = 0; w < W; w++) {
      const u64 va = I.*REQ_VADDR[w], cmd = I.*REQ_CMD[w], size = I.*REQ_SIZE[w];
      const bool pass = I.*REQ_PASS[w];
      const bool vm = b(I.io_ptw_ptbr_mode, 3) && !b(I.io_ptw_status_dprv, 1) && !pass;
      vm_enabled[w] = vm;
      u64 m;
      if (rv) m = B(I.io_ptw_resp_bits_pte_ppn, 24, 0);
      else if (vm) m = sp_ppn(B(spc_data, 38, 14), spc_level, false, va);
      else m = B(va, 39, 12);
      u64 prv = (rv || pass) ? 1 : I.io_ptw_status_dprv;
      Attr a = attrs(m, va, prv, size);
      if (w == 0) nE = a;

      // hits
      const u64 vtag = B(va, 38, 12) >> nbdtlb::sectorBits, sidx = B(va, 12 + nbdtlb::sectorBits - 1, 12);
      u64 hvec = 0, shits = 0;
      u64 d[NE];
      for (int e = 0; e < NS; e++) {
        bool tagEq = (sec_tag[e] >> nbdtlb::sectorBits) == vtag;
        bool anyv = false;
        for (int s = 0; s < NSEC; s++) anyv |= sec_valid[e][s];
        if (anyv && tagEq) shits |= 1ull << e;
        if (vm && sec_valid[e][sidx] && tagEq) hvec |= 1ull << e;
        d[e] = sec_data[e][sidx];
      }
      sector_hits[w] = shits;
      for (int i = 0; i < NSP; i++) {
        sp_hit[w][i] = sp_valid[i] && sp_tag_hit(sp_tag[i], sp_level[i], true, va);
        if (vm && sp_hit[w][i]) hvec |= 1ull << (NS + i);
        d[NS + i] = sp_data[i];
      }
      spc_hit[w] = spc_valid && sp_tag_hit(spc_tag, spc_level, false, va);
      if (vm && spc_hit[w]) hvec |= 1ull << SPC;
      d[SPC] = spc_data;
      const u64 hits = hvec | ((u64)!vm << NE);

      u64 u = 0, ae = 0, sw = 0, sx = 0, sr = 0, pwA = 0, prA = 0, palA = 0, paaA = 0, effA = 0, cA = 0;
      for (int i = 0; i < NE; i++) {
        u |= b(d[i], 13) << i; ae |= b(d[i], 11) << i; sw |= b(d[i], 10) << i; sx |= b(d[i], 9) << i; sr |= b(d[i], 8) << i;
      }
      for (int i = 0; i < nbdtlb::nOrdinary; i++) {
        pwA |= b(d[i], 7) << i; prA |= b(d[i], 5) << i; palA |= b(d[i], 4) << i; paaA |= b(d[i], 3) << i;
        effA |= b(d[i], 2) << i; cA |= b(d[i], 1) << i;
      }
      auto two = [](bool v) { return v ? PHYS : 0ull; };
      pwA |= two(a.pw); prA |= two(a.pr); palA |= two(a.pal); paaA |= two(a.paa); effA |= two(a.eff); cA |= two(a.c);

      u64 priv_rw_ok = ((!dprv0 || I.io_ptw_status_sum) ? u : 0) | (dprv0 ? (~u & NEM) : 0);
      u64 r_arr = priv_rw_ok & (sr | (I.io_ptw_status_mxr ? sx : 0));
      u64 w_arr = priv_rw_ok & sw;
      u64 not_ptw_ae = FULL & ~ae;
      bool misaligned = (B(va, 3, 0) & (((1u << size) - 1) & 0xF)) != 0;
      bool bad_va = vm && !(B(va, 39, 38) == 0 || B(va, 39, 38) == 3);
      bool c6 = cmd == 6, c7 = cmd == 7;
      bool amo_log = cmd == 4 || cmd == 9 || cmd == 10 || cmd == 11;
      bool amo_ari = cmd == 8 || cmd == 12 || cmd == 13 || cmd == 14 || cmd == 15;
      bool cmd_read = cmd == 0 || cmd == 16 || c6 || c7 || amo_log || amo_ari;
      bool cmd_write = cmd == 1 || cmd == 17 || c7 || amo_log || amo_ari;
      u64 ae_array = (misaligned ? effA : 0) | ((c6 || c7) ? (~cA & FULL) : 0);
      u64 ae_valid = FULL & ~((u64)rv << (NE - 1));
      tlb_miss[w] = vm && !bad_va && hvec == 0;
      multipleHits[w] = (hvec & (hvec - 1)) != 0;

      O.*R_MISS[w] = rv || tlb_miss[w] || multipleHits[w];
      u64 ppn = 0;
      for (int e = 0; e < NS; e++) if (b(hvec, e)) ppn |= B(d[e], 38, 14);
      for (int i = 0; i < NSP; i++) if (b(hvec, NS + i)) ppn |= sp_ppn(B(d[NS + i], 38, 14), sp_level[i], true, va);
      if (b(hvec, SPC)) ppn |= sp_ppn(B(spc_data, 38, 14), spc_level, false, va);
      if (!vm) ppn |= B(va, 36, 12);
      O.*R_PADDR[w] = (ppn << 12) | B(va, 11, 0);
      O.*R_PFLD[w] = (bad_va && cmd_read) || ((cmd_read ? (~(r_arr | ae) & NEM) : 0) & hvec);
      O.*R_PFST[w] = (bad_va && cmd_write) || ((cmd_write ? (~(w_arr | ae) & NEM) : 0) & hvec);
      O.*R_AELD[w] = (ae_valid & (cmd_read ? (ae_array | (~(prA & not_ptw_ae) & FULL)) : 0) & hits) != 0;
      u64 st = (cmd_write ? (ae_array | (~(pwA & not_ptw_ae) & FULL)) : 0) |
               (amo_log ? (~(palA | cA) & FULL) : 0) | (amo_ari ? (~(paaA | cA) & FULL) : 0);
      O.*R_AEST[w] = (ae_valid & st & hits) != 0;
      if (R_MALD[w]) O.*R_MALD[w] = ((misaligned && cmd_read ? (~effA & FULL) : 0) & hits) != 0;
      if (R_MAST[w]) O.*R_MAST[w] = ((misaligned && cmd_write ? (~effA & FULL) : 0) & hits) != 0;
      O.*R_C[w] = (cA & hits) != 0;
    }
    O.io_miss_rdy = state == 0;
    O.io_ptw_req_valid = state == 1;
    O.io_ptw_req_bits_valid = !I.io_kill;
    O.io_ptw_req_bits_bits_addr = r_refill_tag;
  }

  void latch() override {
    const auto& P = ports.in;
    const bool rv = P.io_ptw_resp_valid, homo = P.io_ptw_resp_bits_homogeneous;
    const u64 lvl = P.io_ptw_resp_bits_level;
    bool pvalid = P.io_ptw_resp_bits_pte_v && (P.io_ptw_resp_bits_pte_r || (P.io_ptw_resp_bits_pte_x && !P.io_ptw_resp_bits_pte_w)) && P.io_ptw_resp_bits_pte_a;
    bool nsr = pvalid && P.io_ptw_resp_bits_pte_r;
    bool nsw = pvalid && P.io_ptw_resp_bits_pte_w && P.io_ptw_resp_bits_pte_d;
    bool nsx = pvalid && P.io_ptw_resp_bits_pte_x;
    u64 newData = (B(P.io_ptw_resp_bits_pte_ppn, 24, 0) << 14) | ((u64)P.io_ptw_resp_bits_pte_u << 13) |
                  ((u64)P.io_ptw_resp_bits_pte_g << 12) | ((u64)P.io_ptw_resp_bits_ae_final << 11) |
                  ((u64)nsw << 10) | ((u64)nsx << 9) | ((u64)nsr << 8) | ((u64)nE.pw << 7) | ((u64)nE.px << 6) |
                  ((u64)nE.pr << 5) | ((u64)nE.pal << 4) | ((u64)nE.paa << 3) | ((u64)nE.eff << 2) | ((u64)nE.c << 1);
    bool anyMulti = false;
    for (int w = 0; w < W; w++) anyMulti |= multipleHits[w];
    const bool kill_all = anyMulti || P.reset;
    const bool sf = P.io_sfence_valid, rs1 = P.io_sfence_bits_rs1, rs2 = P.io_sfence_bits_rs2;
    u64 va[W];
    for (int w = 0; w < W; w++) va[w] = P.*REQ_VADDR[w];

    // replacement candidates (old valids)
    u64 sec_v = 0, sp_v = 0;
    for (int e = 0; e < NS; e++) for (int s = 0; s < NSEC; s++) if (sec_valid[e][s]) sec_v |= 1ull << e;
    for (int i = 0; i < NSP; i++) if (sp_valid[i]) sp_v |= 1ull << i;
    auto repl = [](u64 valids, int n, u64 alt) -> u64 {
      if (valids == (1ull << n) - 1) return alt;
      return (u64)__builtin_ctzll(~valids);
    };

    // sectored entries
    const u64 waddr = r_sectored_hit ? r_sectored_hit_addr : r_sectored_repl_addr;
    const bool wr_sec = rv && homo && lvl >= (u64)(nbdtlb::pgLevels - 1);
    const u64 rsec = B(r_refill_tag, nbdtlb::sectorBits - 1, 0);
    for (int e = 0; e < NS; e++) {
      bool sel = wr_sec && waddr == (u64)e;
      u64 clr = 0;  // sectors invalidated by sfence
      if (sf) {
        for (int s = 0; s < NSEC; s++) {
          bool frag = b(sec_data[e][s], 0), g = b(sec_data[e][s], 12);
          for (int w = 0; w < W; w++) {
            bool tEq = (sec_tag[e] >> nbdtlb::sectorBits) == (B(va[w], 38, 12) >> nbdtlb::sectorBits);
            bool topEq = B(sec_tag[e], 26, 18) == B(va[w], 38, 30);
            u64 sidx = B(va[w], 12 + nbdtlb::sectorBits - 1, 12);
            if (rs1) { if ((tEq && sidx == (u64)s) || (topEq && frag)) clr |= 1ull << s; }
            else if (!rs2 || !g) clr |= 1ull << s;
          }
        }
      }
      for (int s = 0; s < NSEC; s++) {
        bool v = sel ? ((rsec == (u64)s) || (r_sectored_hit && sec_valid[e][s])) : sec_valid[e][s];
        if (sel && rsec == (u64)s) sec_data[e][s] = newData;
        sec_valid[e][s] = !kill_all && v && !b(clr, s);
      }
      if (sel) sec_tag[e] = r_refill_tag;
    }
    // superpage entries
    const bool sp_wr = rv && homo && lvl < (u64)(nbdtlb::pgLevels - 1);
    for (int i = 0; i < NSP; i++) {
      bool wsel = sp_wr && r_superpage_repl_addr == (u64)i;
      bool v = wsel || sp_valid[i];
      bool clr = false;
      if (sf) {
        if (rs1) { for (int w = 0; w < W; w++) clr |= sp_hit[w][i]; }
        else clr = !rs2 || !b(sp_data[i], 12);
      }
      sp_valid[i] = !kill_all && v && !clr;
      if (wsel) { sp_level[i] = b(lvl, 0); sp_tag[i] = r_refill_tag; sp_data[i] = newData; }
    }
    // special entry
    {
      bool spc_w = rv && !homo;
      bool v = spc_w || spc_valid;
      bool clr = false;
      if (sf) {
        if (rs1) { for (int w = 0; w < W; w++) clr |= spc_hit[w]; }
        else clr = !rs2 || !b(spc_data, 12);
      }
      spc_valid = !kill_all && v && !clr;
      if (spc_w) { spc_level = lvl; spc_tag = r_refill_tag; spc_data = newData; }
    }

    // state machine, PLRU, refill regs (old values)
    u64 nstate = state, nsr_ = state_reg, nsr1 = state_reg_1;
    for (int w = 0; w < W; w++) {
      bool fire = P.*REQ_VALID[w] && tlb_miss[w] && state == 0;
      if (fire) {
        nstate = 1;
        r_refill_tag = B(va[w], 38, 12);
        r_superpage_repl_addr = repl(sp_v, NSP, plru_way(state_reg_1, NSP));
        r_sectored_repl_addr = repl(sec_v, NS, plru_way(state_reg, NS));
        r_sectored_hit_addr = oh2u(sector_hits[w]);
        r_sectored_hit = sector_hits[w] != 0;
      }
    }
    if (P.reset) { nstate = 0; nsr_ = 0; nsr1 = 0; }
    else {
      for (int w = 0; w < W; w++) {
        if (P.*REQ_VALID[w] && vm_enabled[w]) {
          if (sector_hits[w]) nsr_ = plru_next(state_reg, oh2u(sector_hits[w]), NS);
          u64 sph = 0;
          for (int i = 0; i < NSP; i++) sph |= (u64)sp_hit[w][i] << i;
          if (sph) nsr1 = plru_next(state_reg_1, oh2u(sph), NSP);
        }
      }
      if (state == 1) {
        if (sf) nstate = 0;
        if (P.io_ptw_req_ready) nstate = sf ? 3 : 2;
        if (P.io_kill) nstate = 0;
      }
      if (state == 2 && sf) nstate = 3;
      if (rv) nstate = 0;
    }
    state = nstate; state_reg = nsr_; state_reg_1 = nsr1;
  }
};

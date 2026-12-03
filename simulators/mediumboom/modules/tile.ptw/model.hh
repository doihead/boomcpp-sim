#pragma once
#include <cstdint>
#include <cstring>
#include "kernel/module.hh"
#include "PTW_ports.hh"

// ---- configuration (Chipyard rocket PTW params for this core; the only place to edit for another configuration) ----
// None of the BOOM size parameters reach the PTW: its ports and logic are identical for mega_v78 and medium_v2.
constexpr int PTW_nPTECacheEntries = 8;     // CoreParams.nPTECacheEntries: PTE cache (tags/data, 7-bit tree PLRU)
constexpr int PTW_nL2TLBEntries    = 512;   // CoreParams.nL2TLBEntries (nL2TLBWays = 1): L2 TLB RAM depth
constexpr int PTW_nPMPs            = 8;     // CoreParams.nPMPs
constexpr int PTW_PMPFields       = 7;     // cfg_l, cfg_a, cfg_x, cfg_w, cfg_r, addr, mask (8 bytes each in the port struct)
constexpr int PTW_PMPWords       = PTW_nPMPs * PTW_PMPFields;
constexpr int PTW_L2Words          = PTW_nL2TLBEntries / 64;   // valid/g bit vectors as 64-bit words
static_assert(PTW_nPTECacheEntries == 8, "PTE-cache PLRU update below is the elaborated 8-entry tree");

// Cycle-exact model of rocket-chip PTW as elaborated for MediumBoomV3 (see rtl/verilog/PTW.sv).
struct PTWModel : boomcpp::Module<PTWPorts> {
  // inline word-block compare/copy (N 64-bit words); kept local so the model does not pull a namespace into the SoC wrapper
  template <int N> static inline bool ptw_equal_words(const void* a, const void* b) {
    const uint64_t* x = static_cast<const uint64_t*>(a); const uint64_t* y = static_cast<const uint64_t*>(b);
    uint64_t d = 0;
    for (int k = 0; k < N; k++) d |= x[k] ^ y[k];
    return d == 0;
  }
  template <int N> static inline void ptw_copy_words(void* dst, const void* src) { std::memcpy(dst, src, N * 8); }
  // ---- registers ----
  uint8_t state, state_reg, valid, count, r_req_dest;
  bool l2_refill, resp_valid_0, resp_valid_1, invalidated;
  bool resp_ae_ptw, resp_ae_final, resp_pf, resp_gf, resp_hr, resp_hw, resp_hx;
  uint32_t r_req_addr; bool r_req_need_gpa;
  uint64_t r_pte_ppn; bool r_pte_d, r_pte_a, r_pte_g, r_pte_u, r_pte_x, r_pte_w, r_pte_r, r_pte_v;
  bool stage2, mem_resp_valid; uint64_t mem_resp_data;
  uint64_t tags[PTW_nPTECacheEntries]; uint32_t data[PTW_nPTECacheEntries];
  bool pte_hit;
  uint64_t g_0[PTW_L2Words], valid_2_0[PTW_L2Words];
  bool s1_valid, s2_valid; uint64_t r_2; bool s2_valid_vec, s2_g_vec_0;
  uint16_t ram_raddr;
  uint64_t ram[PTW_nL2TLBEntries];

  // ---- evaluate temporaries ----
  bool t_out_ready, t_out_valid, t_bits_valid, t_need_gpa, t_fire, t_homog;
  uint32_t t_addr; uint8_t t_chosen;
  // Passthrough memo (iteration 60).  The CSR passthrough outputs (homogeneous, ptbr_mode, status, pmp) are a pure function
  // of the io_dpath_* inputs and of (r_pte_ppn, count); eval_partial(1) and evaluate() both produced them every cycle (two
  // 448-byte block copies and the PMP scan each), while the CSR values change a handful of times per program.  The key
  // holds the inputs the output words were last computed from; on a hit the words already hold the values the full
  // computation would store (nothing else writes them; init() clears the memo).
  uint64_t pt_key_pmp[PTW_PMPWords]; uint64_t pt_key_misc[8]; bool pt_valid = false; bool pt_homog = false;
  // eval_state_outputs() memo (iteration 67): its outputs are a pure function of the state and of io_requestor_0_req_valid;
  // the state changes only in latch() (which bumps so_cycle_) and init() (which clears the stamp), so a second call in the
  // same cycle with the same req_valid (the owner calls it from eval_partial(0) and again from evaluate()) would rewrite
  // every word with the value it already holds and is skipped.
  uint64_t so_cycle_ = 0, so_stamp_ = ~0ull; bool so_req_valid_ = false;

  static inline bool bit(uint64_t v, int b) { return (v >> b) & 1; }
  static inline bool vbit(const uint64_t* v, unsigned i) { return (v[i >> 6] >> (i & 63)) & 1; }

  void init() override {
    state = state_reg = valid = count = r_req_dest = 0;
    pt_valid = false; pt_homog = false; so_cycle_ = 0; so_stamp_ = ~0ull;
    l2_refill = resp_valid_0 = resp_valid_1 = invalidated = false;
    resp_ae_ptw = resp_ae_final = resp_pf = resp_gf = resp_hr = resp_hw = resp_hx = false;
    r_req_addr = 0; r_req_need_gpa = false;
    r_pte_ppn = 0; r_pte_d = r_pte_a = r_pte_g = r_pte_u = r_pte_x = r_pte_w = r_pte_r = r_pte_v = false;
    stage2 = mem_resp_valid = false; mem_resp_data = 0;
    std::memset(tags, 0, sizeof tags); std::memset(data, 0, sizeof data);
    pte_hit = false;
    std::memset(g_0, 0, sizeof g_0); std::memset(valid_2_0, 0, sizeof valid_2_0);
    s1_valid = s2_valid = false; r_2 = 0; s2_valid_vec = s2_g_vec_0 = false;
    ram_raddr = 0; std::memset(ram, 0, sizeof ram);
  }

  bool homogeneous() const {
    const auto& i = ports.in;
    const uint64_t P = r_pte_ppn;
    const bool gen = count >= 2, c1 = count == 1;
    bool pma;
    bool common = (P >> 19) == 1 || (P >> 20) == 1 || (P >> 21) == 1 || (P >> 22) == 1 ||
                  (P >> 23) == 1 || (P >> 19) == 0x20;
    bool g8 = (P >> 14) == 3;
    if (gen)
      pma = (P >> 1) == 0 || P == 3 || (P >> 4) == 1 || (P & ~0x10ull) == 0x100 ||
            (P >> 4) == 0x200 || P == 0x2010 || (P >> 4) == 0x800 || g8 ||
            (P & ~0x10ull) == 0x10020 || common;
    else if (c1) pma = g8 || common;
    else pma = common;
    if (!pma) return false;
    const uint64_t M37 = (1ull << 37) - 1;
    const uint64_t m = gen ? 0x1FFFFFF000ull : c1 ? 0x1FFFE00000ull : 0x1FC0000000ull;
    const uint64_t T = P << 12, G6 = (P << 12) & M37;
    const uint64_t* pmp = &i.io_dpath_pmp_0_cfg_l;   // PTW_nPMPs records of PTW_PMPFields words (layout asserted below)
    uint64_t a[PTW_nPMPs], msk[PTW_nPMPs], ca[PTW_nPMPs];
    for (int k = 0; k < PTW_nPMPs; k++) { ca[k] = pmp[k * PTW_PMPFields + 1]; a[k] = pmp[k * PTW_PMPFields + 5]; msk[k] = pmp[k * PTW_PMPFields + 6]; }
    for (int k = 0; k < PTW_nPMPs; k++) {
      bool ok;
      if (ca[k] & 2) {
        bool mb = gen ? bit(msk[k], 11) : c1 ? bit(msk[k], 20) : bit(msk[k], 29);
        bool mism = gen ? P != (a[k] >> 10) : c1 ? (P >> 9) != (a[k] >> 19) : (P >> 18) != (a[k] >> 28);
        ok = mb || mism;
      } else if (!(ca[k] & 1)) {
        ok = true;
      } else {
        uint64_t prev = k ? a[k - 1] << 2 : 0, cur = a[k] << 2;
        ok = (G6 & m) < (prev & m) || T >= cur || (T >= prev && (G6 & m) < (cur & m));
      }
      if (!ok) return false;
    }
    return true;
  }

  void evaluate() override {
    const auto& i = ports.in;
    auto& o = ports.out;
    // Arbiter (in_0 > in_1 > in_2(tied off))
    t_out_ready = state == 0 && !l2_refill;
    t_out_valid = i.io_requestor_0_req_valid || i.io_requestor_1_req_valid;
    if (i.io_requestor_0_req_valid) {
      t_chosen = 0; t_bits_valid = i.io_requestor_0_req_bits_valid; t_addr = i.io_requestor_0_req_bits_bits_addr; t_need_gpa = false;
    } else if (i.io_requestor_1_req_valid) {
      t_chosen = 1; t_bits_valid = true; t_addr = i.io_requestor_1_req_bits_bits_addr; t_need_gpa = i.io_requestor_1_req_bits_bits_need_gpa;
    } else {
      t_chosen = 2; t_bits_valid = false; t_addr = 0; t_need_gpa = false;
    }
    t_fire = t_out_ready && t_out_valid;

    eval_state_outputs();
    eval_passthrough_memo();
    t_homog = pt_homog;
    (void)o;
  }
  // the CSR passthroughs (homogeneous, ptbr_mode, status, pmp) from the memo (see pt_key_*): recomputed only when an
  // input they depend on, or r_pte_ppn / count, differs from the last computation
  void eval_passthrough_memo() {
    const auto& i = ports.in; auto& o = ports.out;
    const uint64_t misc[8] = {i.io_dpath_ptbr_mode, i.io_dpath_status_dprv, i.io_dpath_status_mxr, i.io_dpath_status_sum,
                              i.io_dpath_status_debug, i.io_dpath_status_prv, r_pte_ppn, (uint64_t)count};
    static_assert(offsetof(PTWPorts, in.io_dpath_pmp_7_mask) - offsetof(PTWPorts, in.io_dpath_pmp_0_cfg_l) == (PTW_PMPWords - 1) * 8, "pmp layout");
    if (pt_valid && ptw_equal_words<PTW_PMPWords>(pt_key_pmp, &i.io_dpath_pmp_0_cfg_l) && ptw_equal_words<8>(pt_key_misc, misc)) return;   // inline word compares, not libc memcmp calls
    ptw_copy_words<PTW_PMPWords>(pt_key_pmp, &i.io_dpath_pmp_0_cfg_l); ptw_copy_words<8>(pt_key_misc, misc); pt_valid = true;
    pt_homog = homogeneous();
    o.io_requestor_0_resp_bits_homogeneous = o.io_requestor_1_resp_bits_homogeneous = pt_homog;
    eval_passthrough_outputs();
  }

  // Partial evaluation 0 for the owner's scheduled pass (modules/tile/model.hh eval_pass): the state-only outputs
  // (request readies, hellacache request / s1_kill, responses, perf), before the core has produced the CSR values.
  // Outputs only; evaluate() runs later in the same cycle and rewrites every output (see the LSU's eval_partial).
  //   0: the state-only outputs (below); 1: the passthroughs of the core's CSR outputs (homogeneous, ptbr_mode,
  //   status, pmp), once the core has produced them (read by the LSU's TLB before this module's full evaluation)
  void eval_partial(int which) {
    if (which == 0) eval_state_outputs();
    else if (which == 1) eval_passthrough_memo();   // t_homog (read by latch) is set by evaluate()
  }
  void eval_passthrough_outputs() {
    const auto& i = ports.in; auto& o = ports.out;
    o.io_requestor_0_ptbr_mode = o.io_requestor_1_ptbr_mode = i.io_dpath_ptbr_mode;
    o.io_requestor_0_status_dprv = i.io_dpath_status_dprv;
    o.io_requestor_0_status_mxr = i.io_dpath_status_mxr;
    o.io_requestor_0_status_sum = i.io_dpath_status_sum;
    o.io_requestor_1_status_debug = i.io_dpath_status_debug;
    o.io_requestor_1_status_prv = i.io_dpath_status_prv;
    // pmp 0..7 (cfg_l, cfg_a, cfg_x, cfg_w, cfg_r, addr, mask each): the same field order in io_dpath_pmp_* and both
    // io_requestor_*_pmp_* (spec order, 8 bytes per field): block copies
    static_assert(offsetof(PTWPorts, in.io_dpath_pmp_7_mask) - offsetof(PTWPorts, in.io_dpath_pmp_0_cfg_l) == (PTW_PMPWords - 1) * 8, "pmp layout");
    static_assert(offsetof(PTWPorts, out.io_requestor_0_pmp_7_mask) - offsetof(PTWPorts, out.io_requestor_0_pmp_0_cfg_l) == (PTW_PMPWords - 1) * 8, "pmp layout");
    static_assert(offsetof(PTWPorts, out.io_requestor_1_pmp_7_mask) - offsetof(PTWPorts, out.io_requestor_1_pmp_0_cfg_l) == (PTW_PMPWords - 1) * 8, "pmp layout");
    static_assert(offsetof(PTWPorts, in.io_dpath_pmp_0_mask) - offsetof(PTWPorts, in.io_dpath_pmp_0_cfg_l) == 6 * 8 && offsetof(PTWPorts, in.io_dpath_pmp_1_cfg_l) - offsetof(PTWPorts, in.io_dpath_pmp_0_cfg_l) == PTW_PMPFields * 8, "pmp layout");
    static_assert(offsetof(PTWPorts, out.io_requestor_0_pmp_0_mask) - offsetof(PTWPorts, out.io_requestor_0_pmp_0_cfg_l) == 6 * 8 && offsetof(PTWPorts, out.io_requestor_1_pmp_0_addr) - offsetof(PTWPorts, out.io_requestor_1_pmp_0_cfg_l) == 5 * 8, "pmp layout");
    std::memcpy(&o.io_requestor_0_pmp_0_cfg_l, &i.io_dpath_pmp_0_cfg_l, PTW_PMPWords * 8);
    std::memcpy(&o.io_requestor_1_pmp_0_cfg_l, &i.io_dpath_pmp_0_cfg_l, PTW_PMPWords * 8);
  }
  // Every output that is a function of this module's state and of io_requestor_0_req_valid only (not of the core's
  // CSR passthroughs: homogeneous, ptbr_mode, status, pmp); shared by evaluate() and eval_partial(0).
  void eval_state_outputs() {
    const auto& i = ports.in; auto& o = ports.out;
    const bool rv = i.io_requestor_0_req_valid != 0;
    if (so_stamp_ == so_cycle_ && so_req_valid_ == rv) return;   // already written this cycle from the same state and req_valid
    so_stamp_ = so_cycle_; so_req_valid_ = rv;
    const bool out_ready = state == 0 && !l2_refill;
    o.io_requestor_0_req_ready = out_ready;
    o.io_requestor_1_req_ready = out_ready && !i.io_requestor_0_req_valid;
    o.io_requestor_0_resp_valid = resp_valid_0;
    o.io_requestor_1_resp_valid = resp_valid_1;
    o.io_requestor_0_resp_bits_ae_final = o.io_requestor_1_resp_bits_ae_final = resp_ae_final;
    o.io_requestor_1_resp_bits_ae_ptw = resp_ae_ptw;
    o.io_requestor_1_resp_bits_pf = resp_pf;
    o.io_requestor_1_resp_bits_gf = resp_gf;
    o.io_requestor_1_resp_bits_hr = resp_hr;
    o.io_requestor_1_resp_bits_hw = resp_hw;
    o.io_requestor_1_resp_bits_hx = resp_hx;
#define PTE_OUT(n) \
    o.io_requestor_##n##_resp_bits_pte_ppn = r_pte_ppn; o.io_requestor_##n##_resp_bits_pte_d = r_pte_d; \
    o.io_requestor_##n##_resp_bits_pte_a = r_pte_a; o.io_requestor_##n##_resp_bits_pte_g = r_pte_g; \
    o.io_requestor_##n##_resp_bits_pte_u = r_pte_u; o.io_requestor_##n##_resp_bits_pte_x = r_pte_x; \
    o.io_requestor_##n##_resp_bits_pte_w = r_pte_w; o.io_requestor_##n##_resp_bits_pte_r = r_pte_r; \
    o.io_requestor_##n##_resp_bits_pte_v = r_pte_v; o.io_requestor_##n##_resp_bits_level = count; \
    
    PTE_OUT(0) PTE_OUT(1)
#undef PTE_OUT
    o.io_mem_req_valid = state == 1 || state == 3;
    o.io_mem_req_bits_addr = ((r_pte_ppn & 0x1FFFFFF) << 12) | (uint64_t(vpn_idx()) << 3);
    o.io_mem_s1_kill = l2_hit() || state != 2 || resp_gf;
    o.io_dpath_perf_l2miss = s2_valid && !s2_hit_vec_0();
  }
  uint32_t vpn_idx() const {
    return count >= 2 ? (r_req_addr & 0x1FF) : count == 1 ? ((r_req_addr >> 9) & 0x1FF) : ((r_req_addr >> 18) & 0x1FF);
  }
  bool s2_hit_vec_0() const { return s2_valid_vec && ((r_req_addr >> 9) & 0x3FFFF) == ((r_2 >> 31) & 0x3FFFF); }
  bool l2_hit() const { return s2_valid && s2_hit_vec_0(); }

  void latch() override {
    ++so_cycle_;   // the state changes below: eval_state_outputs() memo stamp
    const auto& i = ports.in;
    const uint64_t md = mem_resp_data;
    const bool rst = i.reset;
    const bool d0 = bit(md, 0), d1 = bit(md, 1), d2 = bit(md, 2), d3 = bit(md, 3), d4 = bit(md, 4),
               d6 = bit(md, 6), d7 = bit(md, 7);
    const bool c1b = bit(count, 1);
    const bool pte_v = !((d1 || d2 || d3) && ((!c1b && ((md >> 10) & 0x1FF)) || (count == 0 && ((md >> 19) & 0x1FF)))) && d0;
    const bool hi_zero = (md >> 54) == 0;
    const bool mid_nz = ((md >> 35) & 0x7FFFF) != 0;
    const bool traverse = pte_v && !d1 && !d2 && !d3 && !d7 && !d6 && !d4 && hi_zero && !mid_nz && !c1b;
    const bool ae = pte_v && mid_nz, pf = pte_v && !hi_zero;
    const bool leafish = pte_v && (d1 || (d3 && !d2)) && d6;
    const bool gf10 = stage2 && !(leafish && d1 && d4);

    const uint32_t idx = vpn_idx();
    const uint64_t tag = ((r_pte_ppn & 0x1FFFFFF) << 12) | (uint64_t(idx) << 3);
    uint8_t hits = 0;
    for (int k = 0; k < PTW_nPTECacheEntries; k++) if (tags[k] == tag) hits |= 1 << k;
    hits &= valid;
    const bool pte_cache_hit = hits && !c1b;
    const bool st0 = state == 0, st1 = state == 1, st2 = state == 2, st4 = state == 4, st7 = state == 7;

    const bool r2par = __builtin_parityll(r_2);
    const bool l2_error = s2_valid_vec && r2par;
    const bool hv = s2_hit_vec_0();
    const bool l2hit = s2_valid && hv;
    const bool gen28 = l2hit && !l2_error && !resp_gf;
    const bool r_pte_T_3 = gen28;
    const bool r_pte_T_7 = st1 && pte_cache_hit;
    const bool gen27 = r_pte_T_3 || r_pte_T_7;
    const bool fire = t_fire;
    const bool writeEnable = l2_refill && !invalidated;
    const bool readEnable = !l2_refill && fire;
    const unsigned writeAddr = r_req_addr & 0x1FF;
    const bool homog = t_homog;

    // ---- state ----
    uint8_t n_state;
    if (i.io_mem_s2_nack) n_state = 1;
    else if (mem_resp_valid) n_state = traverse;
    else if (gen28) n_state = 0;
    else switch (state) {
      case 0: n_state = fire ? (uint8_t)t_bits_valid : state; break;
      case 1: n_state = resp_gf ? 0 : pte_cache_hit ? state : i.io_mem_req_ready ? 2 : 1; break;
      case 2: n_state = l2hit ? 1 : 4; break;
      case 4: n_state = i.io_mem_s2_xcpt_ae_ld ? 0 : 5; break;
      case 7: n_state = 0; break;
      default: n_state = state;
    }

    // PLRU victim r
    uint8_t rr;
    const uint8_t sr = state_reg;
    if (valid == 0xFF) {
      bool s6 = bit(sr, 6);
      if (s6) { bool s5 = bit(sr, 5); rr = 4 | (s5 << 1) | (s5 ? bit(sr, 4) : bit(sr, 3)); }
      else { bool s2 = bit(sr, 2); rr = (s2 << 1) | (s2 ? bit(sr, 1) : bit(sr, 0)); }
    } else {
      uint8_t nv = ~valid & 0x7F;
      rr = nv ? (uint8_t)__builtin_ctz(nv) : 7;
    }
    const bool gen30 = mem_resp_valid && traverse && !hits && !invalidated;

    uint8_t n_sr = sr;
    if (pte_cache_hit && st1) {
      uint8_t hi = hits >> 4;
      uint8_t g29 = ((hi >> 1) | (hits >> 1)) & 7;
      bool t29 = bit(g29, 2) || bit(g29, 0);
      bool g21 = (g29 & 6) != 0;
      uint8_t b53 = hi ? (uint8_t)((!g21) << 2 | (g21 ? !t29 : bit(sr, 4)) << 1 | (g21 ? bit(sr, 3) : !t29)) : (sr >> 3) & 7;
      uint8_t b20 = hi ? sr & 7 : (uint8_t)((!g21) << 2 | (g21 ? !t29 : bit(sr, 1)) << 1 | (g21 ? bit(sr, 0) : !t29));
      n_sr = (uint8_t)((!hi) << 6 | b53 << 3 | b20);
    } else if (gen30) {
      bool r2 = bit(rr, 2), r1 = bit(rr, 1), r0 = bit(rr, 0);
      uint8_t b53 = r2 ? (uint8_t)((!r1) << 2 | (r1 ? !r0 : bit(sr, 4)) << 1 | (r1 ? bit(sr, 3) : !r0)) : (sr >> 3) & 7;
      uint8_t b20 = r2 ? sr & 7 : (uint8_t)((!r1) << 2 | (r1 ? !r0 : bit(sr, 1)) << 1 | (r1 ? bit(sr, 0) : !r0));
      n_sr = (uint8_t)((!r2) << 6 | b53 << 3 | b20);
    }
    uint8_t n_valid = (i.io_dpath_sfence_valid && !i.io_dpath_sfence_bits_rs1) ? 0 : (uint8_t)((gen30 ? 1u << rr : 0u) | valid);

    // resp_valid
    const bool g32 = r_req_dest == 0, g33 = r_req_dest == 1;
    auto g34f = [&](bool gd) {
      return !st0 && (st1 ? resp_gf && gd : !st2 && (st4 ? i.io_mem_s2_xcpt_ae_ld && gd : st7 && gd));
    };
    const bool g34 = g34f(g32), g35 = g34f(g33);
    const bool g38 = !mem_resp_valid || traverse;
    const bool n_rv0 = g38 ? ((gen28 && g32) || g34) : (g32 || (gen28 && g32) || g34);
    const bool n_rv1 = g38 ? ((gen28 && g33) || g35) : (g33 || (gen28 && g33) || g35);

    // count
    uint8_t n_count = count;
    if (mem_resp_valid) { if (traverse) n_count = (count + 1) & 3; }
    else if (gen28) n_count = 2;
    else if (st0) { if (fire) n_count = 0; }
    else if (st1) { if (pte_cache_hit) n_count = (count + 1) & 3; }
    else if (st2 || st4 || !(st7 && !homog)) {}
    else n_count = 2;

    bool n_ae_ptw, n_ae_final, n_pf, n_gf, n_hr, n_hw, n_hx;
    if (g38) {
      n_ae_ptw = st0 ? (!fire && resp_ae_ptw) : ((!(st1 || st2) && st4 && i.io_mem_s2_xcpt_ae_ld) || resp_ae_ptw);
      n_ae_final = !fire && resp_ae_final;
      n_pf = !fire && resp_pf;
      n_gf = !fire && resp_gf;
      n_hr = fire || resp_hr; n_hw = fire || resp_hw; n_hx = fire || resp_hx;
    } else {
      n_ae_ptw = ae && !c1b && !d1 && !d2 && !d3 && !d7 && !d6 && !d4 && hi_zero;
      n_ae_final = ae && (d1 || (d3 && !d2)) && d6;
      n_pf = pf && !stage2;
      n_gf = gf10 || (pf && stage2);
      bool base = !pf && !gf10 && leafish;
      n_hr = !stage2 || (base && d1 && d4);
      n_hw = !stage2 || (base && d2 && d7 && d4);
      n_hx = !stage2 || (base && d3 && d4);
    }

    // r_pte
    uint64_t n_ppn;
    if (r_pte_T_3) n_ppn = (r_2 >> 6) & 0x1FFFFFF;
    else if (r_pte_T_7) { uint64_t v = 0; for (int k = 0; k < PTW_nPTECacheEntries; k++) if (bit(hits, k)) v |= data[k]; n_ppn = v; }
    else if (mem_resp_valid) n_ppn = (md >> 10) & 0x1FFFFFF;
    else if (st7 && !homog && count != 2)
      n_ppn = bit(count, 0) ? ((r_pte_ppn & ~0x1FFull) | (r_req_addr & 0x1FF)) : ((r_pte_ppn & ~0x3FFFFull) | (r_req_addr & 0x3FFFF));
    else if (fire) n_ppn = i.io_dpath_ptbr_ppn;
    else n_ppn = r_pte_ppn;
    bool n_d, n_a, n_g, n_u, n_x, n_w, n_r;
    if (gen27) { n_d = bit(r_2, 5); n_a = bit(r_2, 4); n_g = s2_g_vec_0; n_u = bit(r_2, 3); n_x = bit(r_2, 2); n_w = bit(r_2, 1); n_r = bit(r_2, 0); }
    else if (mem_resp_valid) { n_d = d7; n_a = d6; n_g = bit(md, 5); n_u = d4; n_x = d3; n_w = d2; n_r = d1; }
    else { n_d = r_pte_d; n_a = r_pte_a; n_g = r_pte_g; n_u = r_pte_u; n_x = r_pte_x; n_w = r_pte_w; n_r = r_pte_r; }
    const bool n_v = r_pte_T_3 || r_pte_T_7 || (mem_resp_valid ? pte_v : r_pte_v);

    // pte cache fill
    if (gen30) { tags[rr] = tag; data[rr] = (md >> 10) & 0x1FFFFFF; }

    const bool n_l2_refill = mem_resp_valid && !traverse && pte_v && !ae && !pf && !gf10 && count == 2 && !r_req_need_gpa;

    // L2 TLB read pipeline (sampled before this edge's writes)
    if (s1_valid) {
      r_2 = ram[ram_raddr];
      s2_valid_vec = vbit(valid_2_0, writeAddr);  // r_req_addr[8:0]
      s2_g_vec_0 = vbit(g_0, writeAddr);
    }
    // valid_2_0 in place (after the read pipeline sampled it, before the RAM write updates g_0)
    if (rst || (s2_valid && l2_error)) std::memset(valid_2_0, 0, sizeof valid_2_0);
    else if (i.io_dpath_sfence_valid) {
      if (i.io_dpath_sfence_bits_rs1) {
        unsigned a = (i.io_dpath_sfence_bits_addr >> 12) & 0x1FF;
        valid_2_0[a >> 6] &= ~(1ull << (a & 63));
      } else if (i.io_dpath_sfence_bits_rs2) {
        for (int k = 0; k < PTW_L2Words; k++) valid_2_0[k] &= g_0[k];
      } else std::memset(valid_2_0, 0, sizeof valid_2_0);
    } else if (writeEnable) valid_2_0[writeAddr >> 6] |= 1ull << (writeAddr & 63);
    // L2 TLB RAM (write uses current r_pte / r_req_addr)
    if (writeEnable) {
      uint64_t w = ((uint64_t)((r_req_addr >> 9) & 0x3FFFF) << 31) | ((r_pte_ppn & 0x1FFFFFF) << 6) |
                   (uint64_t)r_pte_d << 5 | (uint64_t)r_pte_a << 4 | (uint64_t)r_pte_u << 3 |
                   (uint64_t)r_pte_x << 2 | (uint64_t)r_pte_w << 1 | (uint64_t)r_pte_r;
      w |= (uint64_t)__builtin_parityll(w) << 49;
      ram[writeAddr] = w;
      if (r_pte_g) g_0[writeAddr >> 6] |= 1ull << (writeAddr & 63);
      else g_0[writeAddr >> 6] &= ~(1ull << (writeAddr & 63));
    }
    if (readEnable) ram_raddr = t_addr & (PTW_nL2TLBEntries - 1);
    s2_valid = s1_valid;
    s1_valid = readEnable && !t_need_gpa && t_bits_valid;

    if (rst) { state = 0; state_reg = 0; valid = 0; }
    else { state = n_state; state_reg = n_sr; valid = n_valid; }
    resp_valid_0 = n_rv0; resp_valid_1 = n_rv1;
    invalidated = i.io_dpath_sfence_valid || (invalidated && !st0);
    count = n_count;
    resp_ae_ptw = n_ae_ptw; resp_ae_final = n_ae_final; resp_pf = n_pf; resp_gf = n_gf;
    resp_hr = n_hr; resp_hw = n_hw; resp_hx = n_hx;
    if (fire) { r_req_addr = t_addr; r_req_need_gpa = t_need_gpa; r_req_dest = t_chosen; }
    r_pte_ppn = n_ppn; r_pte_d = n_d; r_pte_a = n_a; r_pte_g = n_g; r_pte_u = n_u; r_pte_x = n_x; r_pte_w = n_w; r_pte_r = n_r; r_pte_v = n_v;
    stage2 = !fire && stage2;
    mem_resp_valid = i.io_mem_resp_valid;
    mem_resp_data = i.io_mem_resp_bits_data;
    pte_hit = !st0 && st1 && pte_cache_hit;
    l2_refill = n_l2_refill;
  }
};

#pragma once
#include "kernel/module.hh"
#include "IssueUnitCollapsing_ports.hh"
#include "params.hh"
#include <cstddef>

// Cold uop fields carried from dispatch into a slot and out on issue unchanged
// (br_mask, *_busy, iw_state, ppred live in the slot metadata instead).
#define IUC_FIELDS(X) \
  X(uopc) X(inst) X(debug_inst) X(is_rvc) X(debug_pc) X(iq_type) X(fu_code) X(is_br) X(is_jalr) X(is_jal) \
  X(is_sfb) X(br_tag) X(ftq_idx) X(edge_inst) X(pc_lob) X(taken) X(imm_packed) X(csr_addr) X(rob_idx) \
  X(ldq_idx) X(stq_idx) X(rxq_idx) X(pdst) X(prs1) X(prs2) X(prs3) \
  X(stale_pdst) X(exception) X(exc_cause) X(bypassable) X(mem_cmd) X(mem_size) X(mem_signed) X(is_fence) \
  X(is_fencei) X(is_amo) X(uses_ldq) X(uses_stq) X(is_sys_pc2epc) X(is_unique) X(flush_on_commit) X(ldst_is_rs1) \
  X(ldst) X(lrs1) X(lrs2) X(lrs3) X(ldst_val) X(dst_rtype) X(lrs1_rtype) X(lrs2_rtype) X(frs3_en) X(fp_val) \
  X(fp_single) X(xcpt_pf_if) X(xcpt_ae_if) X(xcpt_ma_if) X(bp_debug_if) X(bp_xcpt_if) X(debug_fsrc) X(debug_tsrc) \
  X(debug_seqno)

struct IucUop {
#define IUC_DECL(f) uint64_t f;
  IUC_FIELDS(IUC_DECL)
#undef IUC_DECL
};

struct IssueUnitCollapsingModel : boomcpp::Module<IssueUnitCollapsingPorts> {
  static constexpr int N = iuc_params::numIssueSlots, W = iuc_params::dispatchWidth;
  static constexpr int IW = iuc_params::issueWidth, NWK = iuc_params::numWakeupPorts;
  static constexpr int MAXSHIFT = W;  // maxShift = dispatchWidth
  static constexpr int POOL = N + W;
  static_assert(POOL <= 64, "pool bitmask is 64 bits");
  static constexpr uint64_t S_INV = 0, S_V1 = 1, S_V2 = 2, RT_X = 2, uopSTA = 2, uopSTD = 3;
  static constexpr uint32_t BR_MASK = (uint32_t)((1ull << iuc_params::maxBrCount) - 1);

  using In = decltype(IssueUnitCollapsingPorts::in);
  using Out = decltype(IssueUnitCollapsingPorts::out);
  // Lane strides in the generated port struct (all fields are uint64_t).
  // Lane strides in the generated port struct (all fields are uint64_t). Lanes are laid out
  // contiguously: dis_uops_* then wakeup_ports_* in In; dis ready, iss_valids, iss_uops_* in Out.
  static constexpr size_t DIS_STRIDE = (offsetof(In, io_wakeup_ports_0_valid) - offsetof(In, io_dis_uops_0_valid)) / 8 / W;
  static constexpr size_t ISS_STRIDE = (sizeof(Out) - offsetof(Out, io_iss_uops_0_uopc)) / 8 / IW;
  static constexpr size_t WK_STRIDE = (offsetof(In, io_fu_types_0) - offsetof(In, io_wakeup_ports_0_valid)) / 8 / NWK;
  static_assert(offsetof(In, io_dis_uops_0_bits_debug_seqno) - offsetof(In, io_dis_uops_0_valid) == (DIS_STRIDE - 1) * 8, "dis lanes");
  static_assert(offsetof(Out, io_iss_uops_0_debug_seqno) - offsetof(Out, io_iss_uops_0_uopc) == (ISS_STRIDE - 1) * 8, "iss lanes");
  static_assert(WK_STRIDE == 2, "wakeup lanes");
  static_assert(offsetof(Out, io_iss_valids_0) - offsetof(Out, io_dis_uops_0_ready) == W * 8, "ready lanes");
  static_assert(offsetof(Out, io_iss_uops_0_uopc) - offsetof(Out, io_iss_valids_0) == IW * 8, "valid lanes");
  template <class T> static T& lane(T& f0, int w, size_t stride) { return (&f0)[w * stride]; }

  // Slot register state (hot part); cold uop fields live in pool[u].
  struct Slot {
    uint8_t state, p1, p2, p3, ppred;
    uint8_t iw_state, b1, b2, b3, bp;  // slot_uop.iw_state / prs*_busy / ppred_busy
    uint8_t u;
    uint8_t prs1, prs2, prs3;
    uint16_t fu_code;
    uint32_t br_mask;
  };
  Slot s[N];
  IucUop pool[POOL];
  uint64_t ready_reg[W];

  // evaluate() temporaries
  uint8_t next_state[N], src[N];  // src: 0xff = no in_uop, else source index (>=N: dispatch)
  bool clear[N];
  int gidx[IW];
  uint64_t num_avail;
  bool out_idle[IW];  // ports.out lane already holds the no-issue defaults

  void init() override {
    for (auto& x : s) x = Slot{};
    for (auto& p : pool) p = IucUop{};
    for (auto& r : ready_reg) r = 0;
    for (auto& b : out_idle) b = false;
  }

  bool dis_valid(int w) const { return lane(ports.in.io_dis_uops_0_valid, w, DIS_STRIDE); }
  bool dis_wbv(int w) const {
    auto& i = ports.in;
    return lane(i.io_dis_uops_0_valid, w, DIS_STRIDE) && !lane(i.io_dis_uops_0_bits_exception, w, DIS_STRIDE) &&
           !lane(i.io_dis_uops_0_bits_is_fence, w, DIS_STRIDE) && !lane(i.io_dis_uops_0_bits_is_fencei, w, DIS_STRIDE);
  }

  void evaluate() override {
    auto& in = ports.in;
    auto& o = ports.out;
    const bool kill = in.io_flush_pipeline;
    const uint64_t mispred = in.io_brupdate_b1_mispredict_mask;
    uint64_t fut[IW];
    for (int w = 0; w < IW; w++) fut[w] = iuc_params::fuTypesIsPort[w] ? in.io_fu_types_0 : iuc_params::fuTypesConst[w];

    for (int w = 0; w < IW; w++) gidx[w] = -1;
    uint32_t port_issued = 0;
    bool wbv[N + W];
    int cnt = 0;  // saturating vacancy prefix count (one-hot in RTL)
    uint8_t shamt[N + W];
    for (int k = 0; k < N; k++) {
      const Slot& x = s[k];
      shamt[k] = cnt;
      if (x.state == S_INV) {
        next_state[k] = S_INV; wbv[k] = false;
        if (cnt < MAXSHIFT) cnt++;
        continue;
      }
      bool req = !kill && x.ppred && (x.state == S_V1 ? (x.p1 && x.p2 && x.p3) : x.state == S_V2 ? (x.p1 || x.p2) : false);
      bool g = false;
      if (req) {
        bool uop_issued = false;
        for (int w = 0; w < IW; w++) {
          bool can = (x.fu_code & fut[w]) != 0;
          bool was = port_issued >> w & 1;
          if (can && !uop_issued && !was) { g = true; gidx[w] = k; }
          if (can && !uop_issued) port_issued |= 1u << w;
          if (can && !was) uop_issued = true;
        }
      }
      bool full = x.state == S_V1 || (x.state == S_V2 && x.p1 && x.p2 && x.ppred);
      uint8_t ns = x.state;
      if (kill || (g && full)) ns = S_INV;
      else if (g && x.state == S_V2) ns = S_V1;
      if (mispred & x.br_mask) ns = S_INV;
      next_state[k] = ns;
      wbv[k] = !(g && full);
    }
    for (int w = 0; w < W; w++) {
      shamt[N + w] = cnt;
      wbv[N + w] = dis_wbv(w);
      if (!dis_valid(w) && cnt < MAXSHIFT) cnt++;
    }

    num_avail = 0;
    for (int i = 0; i < N; i++) {
      bool iv = false;
      src[i] = 0xff;
      for (int j = 1; j <= MAXSHIFT; j++) {
        if (i + j < N + W && shamt[i + j] == j) { iv = wbv[i + j]; src[i] = i + j; }
      }
      if (!iv) src[i] = 0xff;
      clear[i] = shamt[i] != 0;
      bool avail = (!(s[i].state != S_INV && wbv[i]) || clear[i]) && !iv;
      num_avail += avail;
    }

    for (int w = 0; w < W; w++) lane(o.io_dis_uops_0_ready, w, 1) = ready_reg[w];
    for (int w = 0; w < IW; w++) {
      lane(o.io_iss_valids_0, w, 1) = gidx[w] >= 0;
#define OF(f) lane(o.io_iss_uops_0_##f, w, ISS_STRIDE)
      if (gidx[w] >= 0) {
        out_idle[w] = false;
        const Slot& x = s[gidx[w]];
        const IucUop& u = pool[x.u];
#define IUC_OUT(f) OF(f) = u.f;
        IUC_FIELDS(IUC_OUT)
        OF(br_mask) = x.br_mask;
        OF(prs1_busy) = x.b1; OF(prs2_busy) = x.b2; OF(prs3_busy) = x.b3;
        OF(ppred_busy) = x.bp;
        OF(iw_state) = x.iw_state;
        OF(ppred) = 0;
        if (x.state == S_V2) {
          if (x.p1 && x.p2 && x.ppred) {}
          else if (x.p1 && x.ppred) { OF(lrs2_rtype) = RT_X; }
          else if (x.p2 && x.ppred) { OF(uopc) = uopSTD; OF(lrs1_rtype) = RT_X; }
        }
      } else if (!out_idle[w]) {
        out_idle[w] = true;
#define IUC_ZERO(f) OF(f) = 0;
        IUC_FIELDS(IUC_ZERO)
        OF(br_mask) = 0;
        OF(prs1_busy) = OF(prs2_busy) = OF(prs3_busy) = 0;
        OF(ppred_busy) = OF(iw_state) = OF(ppred) = 0;
        OF(dst_rtype) = OF(lrs1_rtype) = OF(lrs2_rtype) = RT_X;
      }
#undef OF
    }
  }

  void load_dis(int w, Slot& n, uint8_t idx) {
    auto& i = ports.in;
    IucUop& d = pool[idx];
#define IF(f) lane(i.io_dis_uops_0_bits_##f, w, DIS_STRIDE)
#define IUC_LD(f) d.f = IF(f);
    IUC_FIELDS(IUC_LD)
    n.br_mask = IF(br_mask);
    n.b1 = IF(prs1_busy); n.b2 = IF(prs2_busy); n.b3 = IF(prs3_busy);
#undef IF
    if (d.uopc == uopSTA) { d.lrs1_rtype = RT_X; n.b1 = 0; }
    n.bp = 0; n.iw_state = S_V1;
    n.prs1 = d.prs1; n.prs2 = d.prs2; n.prs3 = d.prs3; n.fu_code = d.fu_code;
  }

  void latch() override {
    auto& in = ports.in;
    for (int w = 0; w < W; w++) ready_reg[w] = num_avail > (uint64_t)w;
    if (in.reset) { for (auto& x : s) x = Slot{}; return; }
    const bool kill = in.io_flush_pipeline;
    const uint32_t nres = ~(uint32_t)in.io_brupdate_b1_resolve_mask & BR_MASK;

    // partial issue of an s_valid_2 slot rewrites its uop in place
    if (!kill) {
      for (int w = 0; w < IW; w++) {
        if (gidx[w] < 0) continue;
        const Slot& x = s[gidx[w]];
        if (x.state == S_V2 && !(x.p1 && x.p2 && x.ppred)) {
          if (x.p1) { pool[x.u].uopc = uopSTD; pool[x.u].lrs1_rtype = RT_X; } else pool[x.u].lrs2_rtype = RT_X;
        }
      }
    }

    Slot ns[N];
    uint64_t used = 0;
    int dis_slot[W];
    for (int w = 0; w < W; w++) dis_slot[w] = -1;
    for (int k = 0; k < N; k++) {
      Slot& n = ns[k];
      uint8_t j = src[k];
      if (j == 0xff) {
        n = s[k];
        n.state = (kill || clear[k]) ? S_INV : next_state[k];
        n.br_mask &= nres;
      } else if (j < N) {
        const Slot& x = s[j];
        n = x;
        n.iw_state = next_state[j];
        n.br_mask = x.br_mask & nres;
        n.b1 = !x.p1; n.b2 = !x.p2; n.b3 = !x.p3; n.bp = !x.ppred;
        n.state = kill ? S_INV : n.iw_state;
      } else {
        dis_slot[j - N] = k;
        continue;
      }
      if (n.state != S_INV) used |= 1ull << n.u;
    }
    for (int w = 0; w < W; w++) {
      int k = dis_slot[w];
      if (k < 0) continue;
      uint8_t idx = __builtin_ctzll(~used);
      used |= 1ull << idx;
      Slot& n = ns[k];
      n.u = idx;
      load_dis(w, n, idx);
      n.state = kill ? S_INV : n.iw_state;
    }
    for (int k = 0; k < N; k++) {
      Slot& n = ns[k];
      if (src[k] != 0xff) { n.p1 = !n.b1; n.p2 = !n.b2; n.p3 = !n.b3; n.ppred = !n.bp; }
      for (int p = 0; p < NWK; p++) {
        if (!lane(in.io_wakeup_ports_0_valid, p, WK_STRIDE)) continue;
        uint8_t pd = lane(in.io_wakeup_ports_0_bits_pdst, p, WK_STRIDE);
        n.p1 |= pd == n.prs1; n.p2 |= pd == n.prs2; n.p3 |= pd == n.prs3;
      }
      s[k] = n;
    }
  }
};

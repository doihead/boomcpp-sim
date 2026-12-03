#pragma once
#include "kernel/module.hh"
#include "kernel/uop_image.hh"
#include "FpPipeline_ports.hh"
#include "fpmath.hh"
#include "params.hh"
#include <cstring>
#include <string>

// Cycle model of BOOM v3 FpPipeline: IssueUnitCollapsing, RegisterRead, FP regfile,
// fpIssueWidth FPUExeUnits (unit fdivUnit has FDivSqrtUnit, unit fpiuUnit has the F2I queue
// and fp_sdq), ll write-back arbiter + extra ll write ports.  Sizes come from params.hh.
struct FpPipelineModel : ::boomcpp::Module<FpPipelinePorts> {
  using u128 = fpm::u128;
  static constexpr int IW = fpp::fpIssueWidth, DW = fpp::fpDispatchWidth, NS = fpp::fpIssueEntries;
  static constexpr int NLL = fpp::numLlPorts, NWK = fpp::numWakeupPorts, LAT = fpp::dfmaLatency;

  struct Uop {
    uint8_t uopc = 0, rob_idx = 0, stq_idx = 0, pdst = 0, prs1 = 0, prs2 = 0, prs3 = 0, dst_rtype = 0;
    uint16_t fu_code = 0; uint32_t br_mask = 0;
    uint32_t imm_packed = 0;
    bool is_amo = 0, uses_ldq = 0, uses_stq = 0, fp_val = 0;
    bool prs1_busy = 0, prs2_busy = 0, prs3_busy = 0;
    bool exception = 0, is_fence = 0, is_fencei = 0;
    uint8_t iw_state = 0;
  };
  static Uop nullUop() { Uop u; u.dst_rtype = 2; return u; }
  static bool isIdleUop(const Uop& u) {
    return u.uopc == 0 && u.rob_idx == 0 && u.stq_idx == 0 && u.pdst == 0 && u.prs1 == 0 && u.prs2 == 0 && u.prs3 == 0 &&
           u.dst_rtype == 2 && u.fu_code == 0 && u.br_mask == 0 && u.imm_packed == 0 && !u.is_amo && !u.uses_ldq &&
           !u.uses_stq && !u.fp_val && !u.prs1_busy && !u.prs2_busy && !u.prs3_busy && !u.exception && !u.is_fence &&
           !u.is_fencei && u.iw_state == 0;
  }
  struct Resp {   // ExeUnitResp subset
    Uop uop; u128 data = 0; bool predicated = 0;
  };
  template <int N> struct BKQueue {
    Resp ram[N]; bool valids[N]; Uop uops[N];
    int enq_ptr, deq_ptr; bool maybe_full;
    bool empty, full, deq_valid, do_enq, do_deq; Resp deq_bits;
    bool empty_after() const { return enq_ptr == deq_ptr && !maybe_full; }
  };

  // ---------------- port tables (resolved by name from the generated port descriptors) ----------------
  static uint64_t s_zero_in[2];
  uint64_t sink_out[2];
  struct DisIn {
    const uint64_t *valid, *uopc, *rob_idx, *stq_idx, *pdst, *prs1, *prs2, *prs3, *dst_rtype, *fu_code, *br_mask,
        *imm_packed, *is_amo, *uses_ldq, *uses_stq, *fp_val, *prs1_busy, *prs2_busy, *prs3_busy, *exception,
        *is_fence, *is_fencei;
  };
  struct LlIn { const uint64_t *valid, *rob_idx, *pdst, *mem_size, *dst_rtype, *fp_val, *data; };
  struct WkOut { uint64_t *valid, *rob_idx, *pdst, *dst_rtype, *fp_val, *predicated, *ff_valid, *ff_rob, *ff_flags, *wdata; };
  DisIn dis_in[DW]; uint64_t* dis_ready_out[DW];
  LlIn ll_in[NLL];
  WkOut wk_out[NWK];
  uint64_t* iss_valid_out[IW];
  bool ports_bound = false;

  template <class Desc> static uint64_t* findPort(const Desc* tbl, size_t n, void* base, const std::string& name) {
    size_t off = 0;
    for (size_t i = 0; i < n; i++) {
      if (name == tbl[i].name) return (uint64_t*)base + off;
      off += (tbl[i].width + 63) / 64;
    }
    return nullptr;
  }
  const uint64_t* inP(const std::string& n) {
    uint64_t* p = findPort(FpPipelinePorts::INPUTS, FpPipelinePorts::N_IN, (void*)&ports.in, n);
    return p ? p : s_zero_in;
  }
  uint64_t* outP(const std::string& n) {
    uint64_t* p = findPort(FpPipelinePorts::OUTPUTS, FpPipelinePorts::N_OUT, (void*)&ports.out, n);
    return p ? p : sink_out;
  }
  // Shared dispatch image (kernel/uop_image.hh; core glue DIS_SHARE in modules/tile.core/gen/vgen_sched.py): the owner points
  // lane w's MicroOp at the image the glue stores once for every dispatch consumer (*dis_base_ + dis_off_[w]: the LSU's
  // input words, or the core's output words); bind_dis() (init(), after bindPorts: the base pointer is final once the tree
  // is built) repoints the lane's DisIn field pointers at the image, so the reads are unchanged.  Without an owner the
  // pointers stay on ports.in.
  const uint64_t* const* dis_base_ = nullptr; uint32_t dis_off_[DW] = {};
  void alias_dis(int w, const uint64_t* const* base, uint32_t off) { dis_base_ = base; dis_off_[w] = off; }
  void bind_dis() {
    if (!dis_base_) return;
    for (int w = 0; w < DW; w++) {
      const boomcpp::UopImage* m = reinterpret_cast<const boomcpp::UopImage*>(*dis_base_ + dis_off_[w]); DisIn& D = dis_in[w];
      D.uopc = &m->uopc; D.rob_idx = &m->rob_idx; D.stq_idx = &m->stq_idx; D.pdst = &m->pdst; D.prs1 = &m->prs1; D.prs2 = &m->prs2; D.prs3 = &m->prs3; D.dst_rtype = &m->dst_rtype; D.fu_code = &m->fu_code; D.br_mask = &m->br_mask; D.imm_packed = &m->imm_packed; D.is_amo = &m->is_amo; D.uses_ldq = &m->uses_ldq; D.uses_stq = &m->uses_stq; D.fp_val = &m->fp_val; D.prs1_busy = &m->prs1_busy; D.prs2_busy = &m->prs2_busy; D.prs3_busy = &m->prs3_busy; D.exception = &m->exception; D.is_fence = &m->is_fence; D.is_fencei = &m->is_fencei;
    }
  }
  void bindPorts() {
    for (int w = 0; w < DW; w++) {
      std::string p = "io_dis_uops_" + std::to_string(w) + "_";
      auto b = [&](const char* f) { return inP(p + "bits_" + f); };
      dis_in[w] = DisIn{inP(p + "valid"), b("uopc"), b("rob_idx"), b("stq_idx"), b("pdst"), b("prs1"), b("prs2"), b("prs3"),
                        b("dst_rtype"), b("fu_code"), b("br_mask"), b("imm_packed"), b("is_amo"), b("uses_ldq"),
                        b("uses_stq"), b("fp_val"), b("prs1_busy"), b("prs2_busy"), b("prs3_busy"), b("exception"),
                        b("is_fence"), b("is_fencei")};
      dis_ready_out[w] = outP(p + "ready");
    }
    for (int i = 0; i < NLL; i++) {
      std::string p = "io_ll_wports_" + std::to_string(i) + "_";
      ll_in[i] = LlIn{inP(p + "valid"), inP(p + "bits_uop_rob_idx"), inP(p + "bits_uop_pdst"), inP(p + "bits_uop_mem_size"),
                      inP(p + "bits_uop_dst_rtype"), inP(p + "bits_uop_fp_val"), inP(p + "bits_data")};
    }
    for (int k = 0; k < NWK; k++) {
      std::string p = "io_wakeups_" + std::to_string(k) + "_";
      wk_out[k] = WkOut{outP(p + "valid"), outP(p + "bits_uop_rob_idx"), outP(p + "bits_uop_pdst"),
                        outP(p + "bits_uop_dst_rtype"), outP(p + "bits_uop_fp_val"), outP(p + "bits_predicated"),
                        outP(p + "bits_fflags_valid"), outP(p + "bits_fflags_bits_uop_rob_idx"),
                        outP(p + "bits_fflags_bits_flags"), outP("io_debug_wb_wdata_" + std::to_string(k))};
    }
    for (int w = 0; w < IW; w++) iss_valid_out[w] = outP("io_perf_iss_valids_" + std::to_string(w));
    ports_bound = true;
  }

  // ---------------- state ----------------
  // Slot contents are meaningful only where the slot bit is set in validm (invalid slots are never read).
  struct Slot { bool p1, p2, p3; Uop uop; };
  uint64_t validm = 0, rdym = 0;   // per slot: valid, valid && p1 && p2 && p3
  Slot slots[NS];
  bool dis_ready_reg[DW];
  int n_valid_slots = 0;
  bool steady = false, out_steady = false, fast = false;
  uint16_t fdivREG;
  // RegNext'd ll write ports (port 0 = ll_wbarb out, 1.. = ll_wports(i))
  bool wr_valid[NLL]; uint8_t wr_addr[NLL]; u128 wr_data[NLL];
  u128 rf[fpp::numFpPhysRegs];
  // register read (per issue lane)
  uint8_t rd_addr[IW][3];
  bool rrd_valid[IW]; Uop rrd_uop[IW]; bool rrd_zero[IW][3];
  bool exe_valid[IW]; Uop exe_uop[IW]; u128 exe_rs[IW][3];
  // FPUUnit per exe unit: valid pipe + internal pipes (unit 0 dfma,1 sfma,2 fpiu,3 fpmu)
  struct PStage { bool v; int unit; u128 data; int exc; bool dbl; };
  struct Fpu {
    bool fu_v[LAT]; Uop fu_u[LAT];
    PStage ps[LAT];
    u128 fin_data[4]; int fin_exc[4]; bool fpmu_dbl;
    u128 fpiu_in1, fpiu_in2;
  };
  Fpu fpu[IW];
  // queues (unit fpiuUnit)
  BKQueue<fpp::f2iQueueEntries> q;
  BKQueue<fpp::fpSdqEntries> sdq;
  // FDiv unit (unit fdivUnit)
  bool fd_buf_val; Uop fd_buf_uop; u128 fd_in1, fd_in2; int fd_rm; bool fd_div, fd_sqrt; int fd_tagIn;
  bool fd_dv; bool fd_killed; Uop fd_uop; int fd_fin_rm, fd_fin_tagIn; int fd_cnt; u128 fd_res; int fd_resflags; bool fd_fin_sqrt;
  bool fd_out_val; Uop fd_out_uop; u128 fd_out_wdata; int fd_out_flags;

  // ---------------- temporaries ----------------
  bool t_iss_valid[IW]; Uop t_iss_uop[IW]; int t_grant[IW];
  // wakeup ports (valid + pdst feed the issue unit)
  bool t_wk_valid[NWK]; uint8_t t_wk_pdst[NWK];
  // ll ports: index 0 = arbiter output
  bool t_llv[NLL]; Uop t_llu[NLL]; u128 t_lld[NLL];
  bool t_llpred, t_llffv; uint8_t t_llffrob, t_llffflags;
  // per exe unit
  bool t_fu_resp_v[IW]; Uop t_fu_resp_u[IW];
  bool t_fpu_valid_int[IW]; u128 t_fpu_data[IW]; int t_fpu_exc[IW];
  bool t_fresp_v[IW]; const Uop* t_fresp_u[IW]; u128 t_fresp_data[IW]; uint8_t t_fresp_pdst[IW], t_fresp_rtype[IW];
  bool t_fd_resp_v; u128 t_fd_data; int t_fd_flags;
  bool t_arb_ready, t_ll_iresp_v; Resp t_ll_iresp;
  bool t_fdiv_busy;
  Resp t_q_enq; bool t_q_enq_v; Resp t_sdq_enq; bool t_sdq_enq_v;

  struct IeeeMemo { u128 in = 0; uint64_t out = 0; bool v = false;
    inline uint64_t get(u128 x) { if (!v || x != in) { in = x; out = fpm::ieee(x); v = true; } return out; } };
  IeeeMemo m_wb[NWK], m_sdq;
  struct RecodeMemo { uint64_t in = 0; bool dbl = false; u128 out = 0; bool v = false;
    inline u128 get(uint64_t x, bool d) { if (!v || x != in || d != dbl) { in = x; dbl = d; out = fpm::recode(x, d); v = true; } return out; } };
  RecodeMemo m_rec[NLL];
  // cached FDiv output (depends only on fd_out_wdata / fd_fin_rm / fd_fin_tagIn / fd_out_flags)
  u128 c_fd_data = 0; int c_fd_flags = 0; bool c_fd_dirty = true;
  static inline u128 w2u(const uint64_t* a) { return ((u128)(a[1] & 1) << 64) | a[0]; }
  static inline void u2w(uint64_t* a, u128 v) { a[0] = (uint64_t)v; a[1] = (uint64_t)(v >> 64) & 1; }
  inline bool killed(uint32_t br_mask) const { return (ports.in.io_brupdate_b1_mispredict_mask & br_mask) != 0; }
  inline uint32_t newmask(uint32_t br_mask) const { return br_mask & ~(uint32_t)ports.in.io_brupdate_b1_resolve_mask; }
  static constexpr bool hasFdiv(int w) { return w == fpp::fdivUnit; }
  static constexpr bool hasFpiu(int w) { return w == fpp::fpiuUnit; }

  void init() override {
    if (!ports_bound) bindPorts();
    bind_dis();
    std::memset((void*)this->slots, 0, sizeof(slots));
    for (auto& r : dis_ready_reg) r = false;
    fdivREG = 0; n_valid_slots = 0; validm = rdym = 0; steady = out_steady = fast = false;
    for (int i = 0; i < NLL; i++) { wr_valid[i] = false; wr_addr[i] = 0; wr_data[i] = 0; }
    for (auto& r : rf) r = 0;
    for (int w = 0; w < IW; w++) {
      for (int k = 0; k < 3; k++) { rd_addr[w][k] = 0; rrd_zero[w][k] = false; exe_rs[w][k] = 0; }
      rrd_valid[w] = false; rrd_uop[w] = Uop(); exe_valid[w] = false; exe_uop[w] = Uop();
      Fpu& F = fpu[w];
      for (int i = 0; i < LAT; i++) { F.fu_v[i] = false; F.fu_u[i] = Uop(); F.ps[i] = PStage{false, 0, 0, 0, false}; }
      for (int i = 0; i < 4; i++) { F.fin_data[i] = 0; F.fin_exc[i] = 0; }
      F.fpmu_dbl = false; F.fpiu_in1 = F.fpiu_in2 = 0;
    }
    initq(q); initq(sdq);
    fd_buf_val = false; fd_buf_uop = Uop(); fd_in1 = fd_in2 = 0; fd_rm = 0; fd_div = fd_sqrt = false; fd_tagIn = 0;
    fd_dv = false; fd_killed = false; fd_uop = Uop(); fd_fin_rm = 0; fd_fin_tagIn = 0; fd_cnt = 0; fd_res = 0; fd_resflags = 0; fd_fin_sqrt = false;
    fd_out_val = false; fd_out_uop = Uop(); fd_out_wdata = 0; fd_out_flags = 0;
    for (auto& m : m_wb) m = IeeeMemo();
    m_sdq = IeeeMemo();
    for (auto& m : m_rec) m = RecodeMemo();
    c_fd_dirty = true;
  }
  template <int N> static void initq(BKQueue<N>& Q) {
    for (int i = 0; i < N; i++) { Q.ram[i] = Resp(); Q.valids[i] = false; Q.uops[i] = Uop(); }
    Q.enq_ptr = Q.deq_ptr = 0; Q.maybe_full = false;
  }

  bool anyDisValid() const {
    for (int w = 0; w < DW; w++) if (*dis_in[w].valid) return true;
    return false;
  }
  Uop disUop(int w) const {
    const DisIn& D = dis_in[w];
    Uop u;
    u.uopc = *D.uopc; u.rob_idx = *D.rob_idx; u.stq_idx = *D.stq_idx; u.pdst = *D.pdst;
    u.prs1 = *D.prs1; u.prs2 = *D.prs2; u.prs3 = *D.prs3; u.dst_rtype = *D.dst_rtype;
    u.fu_code = *D.fu_code; u.br_mask = *D.br_mask; u.imm_packed = *D.imm_packed;
    u.is_amo = *D.is_amo; u.uses_ldq = *D.uses_ldq; u.uses_stq = *D.uses_stq; u.fp_val = *D.fp_val;
    u.prs1_busy = *D.prs1_busy; u.prs2_busy = *D.prs2_busy; u.prs3_busy = *D.prs3_busy;
    u.exception = *D.exception; u.is_fence = *D.is_fence; u.is_fencei = *D.is_fencei;
    u.iw_state = 1;
    if (u.uopc == 2) u.prs1_busy = false;
    return u;
  }

  // FPU decode (UOPCodeFPUDecoder): returns false if not in table
  struct FpCtrl { bool ren2, ren3, swap23, toint, fastpipe, fma, wflags; int tagIn, tagOut; };
  static FpCtrl fpdec(int uopc) {
    FpCtrl c{false, false, false, false, false, false, false, 0, 0};
    auto set = [&](bool r2, bool r3, bool s23, int ti, int to, bool toint, bool fp, bool fma, bool wf) {
      c.ren2 = r2; c.ren3 = r3; c.swap23 = s23; c.tagIn = ti; c.tagOut = to; c.toint = toint; c.fastpipe = fp; c.fma = fma; c.wflags = wf;
    };
    switch (uopc) {
      case 82: set(0,0,0,0,0,1,0,0,0); break;  // FCLASS_S
      case 70: set(0,0,0,1,0,1,0,0,0); break;  // FMV_X_W
      case 78: set(0,0,0,0,0,1,0,0,1); break;  // FCVT_X_S
      case 80: set(1,0,0,0,0,1,0,0,1); break;  // CMPR_S
      case 72: set(1,0,0,0,0,0,1,0,0); break;  // FSGNJ_S
      case 84: set(1,0,0,0,0,0,1,0,1); break;  // FMINMAX_S
      case 87: case 88: set(1,0,1,0,0,0,0,1,1); break;  // FADD/FSUB_S
      case 89: set(1,0,0,0,0,0,0,1,1); break;  // FMUL_S
      case 93: case 94: case 95: case 96: set(1,1,0,0,0,0,0,1,1); break;
      case 83: set(0,0,0,1,1,1,0,0,0); break;  // FCLASS_D
      case 71: set(0,0,0,1,1,1,0,0,0); break;  // FMV_X_D
      case 74: set(0,0,0,1,0,0,1,0,1); break;  // FCVT_S_D
      case 75: set(0,0,0,0,1,0,1,0,1); break;  // FCVT_D_S
      case 79: set(0,0,0,1,1,1,0,0,1); break;  // FCVT_X_D
      case 81: set(1,0,0,1,1,1,0,0,1); break;  // CMPR_D
      case 73: set(1,0,0,1,1,0,1,0,0); break;  // FSGNJ_D
      case 85: set(1,0,0,1,1,0,1,0,1); break;  // FMINMAX_D
      case 90: case 91: set(1,0,1,1,1,0,0,1,1); break;
      case 92: set(1,0,0,1,1,0,0,1,1); break;
      case 97: case 98: case 99: case 100: set(1,1,0,1,1,0,0,1,1); break;
      default: break;
    }
    return c;
  }
  static int fmaCmd(int uopc) {
    switch (uopc) {
      case 88: case 91: case 94: case 98: return 1;
      case 95: case 99: return 3;
      case 96: case 100: return 2;
      default: return 0;
    }
  }

  void evalLl() {
    const auto& I = ports.in;
    // ---------- ll write-back arbiter (ll_wports(0) vs from_int) ----------
    if (*ll_in[0].valid) {
      t_llv[0] = true;
      Uop u; u.uopc = I.io_ll_wports_0_bits_uop_uopc; u.br_mask = I.io_ll_wports_0_bits_uop_br_mask;
      u.rob_idx = I.io_ll_wports_0_bits_uop_rob_idx; u.stq_idx = I.io_ll_wports_0_bits_uop_stq_idx;
      u.pdst = I.io_ll_wports_0_bits_uop_pdst; u.is_amo = I.io_ll_wports_0_bits_uop_is_amo;
      u.uses_stq = I.io_ll_wports_0_bits_uop_uses_stq; u.dst_rtype = I.io_ll_wports_0_bits_uop_dst_rtype;
      u.fp_val = I.io_ll_wports_0_bits_uop_fp_val;
      t_llu[0] = u;
      t_lld[0] = m_rec[0].get(ll_in[0].data[0], *ll_in[0].mem_size != 2);
      t_llpred = false; t_llffv = false; t_llffrob = 0; t_llffflags = 0;
    } else {
      t_llv[0] = I.io_from_int_valid;
      Uop u; u.uopc = I.io_from_int_bits_uop_uopc; u.br_mask = I.io_from_int_bits_uop_br_mask;
      u.rob_idx = I.io_from_int_bits_uop_rob_idx; u.stq_idx = I.io_from_int_bits_uop_stq_idx;
      u.pdst = I.io_from_int_bits_uop_pdst; u.is_amo = I.io_from_int_bits_uop_is_amo;
      u.uses_stq = I.io_from_int_bits_uop_uses_stq; u.dst_rtype = I.io_from_int_bits_uop_dst_rtype;
      u.fp_val = I.io_from_int_bits_uop_fp_val;
      t_llu[0] = u;
      t_lld[0] = w2u(I.io_from_int_bits_data.data());
      t_llpred = I.io_from_int_bits_predicated; t_llffv = I.io_from_int_bits_fflags_valid;
      t_llffrob = I.io_from_int_bits_fflags_bits_uop_rob_idx; t_llffflags = I.io_from_int_bits_fflags_bits_flags;
    }
    ports.out.io_from_int_ready = !*ll_in[0].valid;
    // ---------- other ll write ports: straight wakeups ----------
    for (int i = 1; i < NLL; i++) {
      const LlIn& L = ll_in[i];
      t_llv[i] = *L.valid;
      Uop u; u.rob_idx = *L.rob_idx; u.pdst = *L.pdst; u.dst_rtype = *L.dst_rtype; u.fp_val = *L.fp_val;
      t_llu[i] = u;
      t_lld[i] = m_rec[i].get(L.data[0], *L.mem_size != 2);
    }
    for (int i = 0; i < NLL; i++) {
      const WkOut& W = wk_out[i];
      *W.valid = t_llv[i];
      *W.rob_idx = t_llu[i].rob_idx;
      *W.pdst = t_llu[i].pdst;
      *W.dst_rtype = t_llu[i].dst_rtype;
      *W.fp_val = t_llu[i].fp_val;
      *W.predicated = i == 0 ? t_llpred : false;
      *W.ff_valid = i == 0 ? t_llffv : false;
      *W.ff_rob = i == 0 ? t_llffrob : 0;
      *W.ff_flags = i == 0 ? t_llffflags : 0;
      u2w(W.wdata, (u128)m_wb[i].get(t_lld[i]));
      t_wk_valid[i] = t_llv[i]; t_wk_pdst[i] = t_llu[i].pdst;
    }
  }

  // FPUUnit response for exe unit w
  void evalFpuResp(int w) {
    const Fpu& F = fpu[w];
    t_fu_resp_v[w] = F.fu_v[LAT - 1] && !killed(F.fu_u[LAT - 1].br_mask);
    t_fu_resp_u[w] = F.fu_u[LAT - 1]; t_fu_resp_u[w].br_mask = newmask(F.fu_u[LAT - 1].br_mask);
    const PStage& s = F.ps[LAT - 1];
    bool dv = s.v && s.unit == 0, sv = s.v && s.unit == 1, iv = s.v && s.unit == 2, mv = s.v && s.unit == 3;
    t_fpu_valid_int[w] = s.v;
    if (dv) { t_fpu_data[w] = s.data; t_fpu_exc[w] = s.exc; }
    else if (sv) { t_fpu_data[w] = fpm::boxS(s.data); t_fpu_exc[w] = s.exc; }
    else if (iv) { t_fpu_data[w] = s.data; t_fpu_exc[w] = s.exc; }
    else if (mv) { t_fpu_data[w] = fpm::box(s.data, s.dbl); t_fpu_exc[w] = s.exc; }
    else { t_fpu_data[w] = fpm::box(F.fin_data[3], F.fpmu_dbl); t_fpu_exc[w] = F.fin_exc[3]; }
  }

  void evaluate() override {
    // Steady (idle) state with outputs already produced in it: only the ll write ports can change an output.  Whether a
    // dispatch arrives this cycle matters to latch() only, and latch() decides it from the final inputs (the dispatch
    // inputs are written after this evaluation, see modules/tile.core/gen/vgen_sched.py EVAL_INS).
    if (steady && out_steady) { fast = true; evalLl(); return; }
    fast = false;
    evalFull();
  }
  void evalFull() {
    const auto& I = ports.in;
    auto& O = ports.out;
    evalLl();

    // ---------- exe unit responses ----------
    for (int w = 0; w < IW; w++) {
      evalFpuResp(w);
      bool fu_f2i = t_fu_resp_u[w].fu_code & fpp::FU_F2I;
      const WkOut& W = wk_out[NLL + w];
      bool ffv; uint8_t ffrob; int ffl;
      if (hasFdiv(w)) {
        t_fd_resp_v = fd_out_val && !killed(fd_out_uop.br_mask);
        if (c_fd_dirty) {
          int fl = 0;
          if (fd_fin_tagIn == 0) {
            u128 s = fpm::recToRec(fpm::FD, fpm::FS, fd_out_wdata, fd_fin_rm, fl, true);
            c_fd_data = fpm::boxS(s);
          } else c_fd_data = fd_out_wdata;
          c_fd_flags = fd_out_flags | (fd_fin_tagIn == 0 ? fl : 0);
          c_fd_dirty = false;
        }
        t_fd_data = c_fd_data; t_fd_flags = c_fd_flags;
        t_fresp_v[w] = (t_fu_resp_v[w] || t_fd_resp_v) && !(t_fu_resp_v[w] && fu_f2i);
        t_fresp_u[w] = t_fu_resp_v[w] ? &t_fu_resp_u[w] : &fd_out_uop;
        t_fresp_data[w] = t_fu_resp_v[w] ? t_fpu_data[w] : t_fd_data;
        ffv = t_fu_resp_v[w] ? t_fpu_valid_int[w] : t_fd_resp_v;
        ffrob = t_fresp_u[w]->rob_idx;
        ffl = t_fu_resp_v[w] ? t_fpu_exc[w] : t_fd_flags;
      } else {
        t_fresp_v[w] = t_fu_resp_v[w] && !fu_f2i;
        t_fresp_u[w] = &t_fu_resp_u[w];
        t_fresp_data[w] = t_fpu_data[w];
        ffv = t_fu_resp_v[w] && t_fpu_valid_int[w];
        ffrob = t_fu_resp_v[w] ? t_fu_resp_u[w].rob_idx : 0;
        ffl = t_fu_resp_v[w] ? t_fpu_exc[w] : 0;
      }
      const Uop& fru = *t_fresp_u[w];
      t_fresp_pdst[w] = fru.pdst; t_fresp_rtype[w] = fru.dst_rtype;
      *W.valid = t_fresp_v[w] && fru.dst_rtype == 1;
      *W.rob_idx = fru.rob_idx;
      *W.pdst = fru.pdst;
      *W.dst_rtype = fru.dst_rtype;
      *W.fp_val = fru.fp_val;
      *W.predicated = false;
      *W.ff_valid = ffv;
      *W.ff_rob = ffrob;
      *W.ff_flags = ffl;
      u2w(W.wdata, (u128)m_wb[NLL + w].get(t_fresp_data[w]));
      t_wk_valid[NLL + w] = *W.valid; t_wk_pdst[NLL + w] = fru.pdst;
    }

    // ---------- F2I queue / fp_sdq / resp arb (unit fpiuUnit) ----------
    {
      constexpr int u = fpp::fpiuUnit;
      bool fu_f2i = t_fu_resp_u[u].fu_code & fpp::FU_F2I;
      t_arb_ready = I.io_to_sdq_ready && I.io_to_int_ready;
      t_q_enq_v = t_fu_resp_v[u] && fu_f2i && t_fu_resp_u[u].uopc != 2;
      t_q_enq.uop = t_fu_resp_u[u]; t_q_enq.data = t_fpu_data[u]; t_q_enq.predicated = false;
      t_sdq_enq_v = exe_valid[u] && exe_uop[u].uopc == 2 && !killed(exe_uop[u].br_mask);
      t_sdq_enq.uop = exe_uop[u]; t_sdq_enq.data = (u128)m_sdq.get(exe_rs[u][1]); t_sdq_enq.predicated = false;
      evalQ(q, t_q_enq_v, t_q_enq, t_arb_ready);
      evalQ(sdq, t_sdq_enq_v, t_sdq_enq, t_arb_ready && !q.deq_valid);
      t_ll_iresp_v = q.deq_valid || sdq.deq_valid;
      t_ll_iresp = q.deq_valid ? q.deq_bits : sdq.deq_bits;
      bool fire = t_ll_iresp_v && t_arb_ready;
      bool is_sta = t_ll_iresp.uop.uopc == 2;
      O.io_to_sdq_valid = fire && is_sta;
      O.io_to_int_valid = fire && !is_sta;
      O.io_to_sdq_bits_uop_br_mask = t_ll_iresp.uop.br_mask;
      O.io_to_sdq_bits_uop_rob_idx = t_ll_iresp.uop.rob_idx;
      O.io_to_sdq_bits_uop_stq_idx = t_ll_iresp.uop.stq_idx;
      O.io_to_sdq_bits_data = (uint64_t)t_ll_iresp.data;
      O.io_to_int_bits_uop_rob_idx = t_ll_iresp.uop.rob_idx;
      O.io_to_int_bits_uop_pdst = t_ll_iresp.uop.pdst;
      O.io_to_int_bits_uop_is_amo = t_ll_iresp.uop.is_amo;
      O.io_to_int_bits_uop_uses_stq = t_ll_iresp.uop.uses_stq;
      O.io_to_int_bits_uop_dst_rtype = t_ll_iresp.uop.dst_rtype;
      O.io_to_int_bits_data = (uint64_t)t_ll_iresp.data;
      O.io_to_int_bits_predicated = t_ll_iresp.predicated;
    }

    // ---------- FU types ----------
    constexpr int fdu = fpp::fdivUnit;
    t_fdiv_busy = fd_buf_val || (exe_valid[fdu] && (exe_uop[fdu].fu_code & fpp::FU_FDV));
    O.io_perf_fdiv_busy = t_fdiv_busy;
    uint16_t fu_types[IW];
    for (int w = 0; w < IW; w++) {
      uint16_t t = fpp::FU_FPU;
      if (hasFpiu(w) && q.empty && sdq.empty) t |= fpp::FU_F2I;
      if (hasFdiv(w)) { if (!t_fdiv_busy) t |= fpp::FU_FDV; t &= fdivREG; }
      fu_types[w] = t;
    }

    // ---------- issue select ----------
    bool flush = I.io_flush_pipeline;
    for (int w = 0; w < IW; w++) t_grant[w] = -1;
    if (!flush && n_valid_slots) {
      bool port_issued[IW] = {};
      int nissued = 0;
      for (uint64_t m = rdym; m && nissued < IW; m &= m - 1) {
        const int i = __builtin_ctzll(m);
        const Slot& s = slots[i];
        bool uop_issued = false;
        for (int w = 0; w < IW; w++) {
          bool can = (s.uop.fu_code & fu_types[w]) != 0;
          bool was = port_issued[w];
          if (!uop_issued && can && !was) { t_grant[w] = i; nissued++; }
          port_issued[w] = (!uop_issued && can) || was;
          uop_issued = (can && !was) || uop_issued;
        }
      }
    }
    for (int w = 0; w < IW; w++) {
      t_iss_valid[w] = t_grant[w] >= 0;
      t_iss_uop[w] = t_iss_valid[w] ? slots[t_grant[w]].uop : nullUop();
      *iss_valid_out[w] = t_iss_valid[w];
    }
    for (int w = 0; w < DW; w++) *dis_ready_out[w] = dis_ready_reg[w];
    out_steady = steady;
  }

  template <int N> void evalQ(BKQueue<N>& Q, bool enq_v, const Resp& enq, bool deq_ready) {
    bool flush = ports.in.io_flush_pipeline;
    bool ptr_match = Q.enq_ptr == Q.deq_ptr;
    Q.empty = ptr_match && !Q.maybe_full;
    Q.full = ptr_match && Q.maybe_full;
    Q.do_enq = enq_v && !Q.full;
    Q.do_deq = (deq_ready || !Q.valids[Q.deq_ptr]) && !Q.empty;
    if (Q.empty) {
      Q.deq_valid = enq_v;
      Q.deq_bits = enq; Q.deq_bits.uop.br_mask = newmask(enq.uop.br_mask);
      Q.do_deq = false;
      if (deq_ready) Q.do_enq = false;
    } else {
      const Uop& u = Q.uops[Q.deq_ptr];
      Q.deq_valid = Q.valids[Q.deq_ptr] && !killed(u.br_mask) && !flush;
      Q.deq_bits = Q.ram[Q.deq_ptr]; Q.deq_bits.uop = u; Q.deq_bits.uop.br_mask = newmask(u.br_mask);
    }
  }
  template <int N> void latchQ(BKQueue<N>& Q, const Resp& enq) {
    bool flush = ports.in.io_flush_pipeline;
    for (int i = 0; i < N; i++) {
      if (Q.valids[i]) {
        bool k = killed(Q.uops[i].br_mask) || flush;
        Q.uops[i].br_mask = newmask(Q.uops[i].br_mask);
        if (k) Q.valids[i] = false;
      }
    }
    if (Q.do_enq) {
      Q.ram[Q.enq_ptr] = enq; Q.valids[Q.enq_ptr] = true;
      Q.uops[Q.enq_ptr] = enq.uop; Q.uops[Q.enq_ptr].br_mask = newmask(enq.uop.br_mask);
      Q.enq_ptr = (Q.enq_ptr + 1 == N) ? 0 : Q.enq_ptr + 1;
    }
    if (Q.do_deq) {
      Q.valids[Q.deq_ptr] = false;
      Q.deq_ptr = (Q.deq_ptr + 1 == N) ? 0 : Q.deq_ptr + 1;
    }
    if (Q.do_enq != Q.do_deq) Q.maybe_full = Q.do_enq;
  }

  // FPU computation at stage 1 (from exe-stage inputs captured at stage 0)
  void fpuIssue(Fpu& F, const Uop& u, u128 rs1, u128 rs2, u128 rs3, int fcsr_rm, PStage& out) {
    FpCtrl c = fpdec(u.uopc);
    int rmf = u.imm_packed & 7;
    int rm = rmf == 7 ? fcsr_rm : rmf;
    int typ = (u.imm_packed >> 8) & 3;
    int fmt = c.tagIn == 0 ? 0 : 1;
    if (u.uopc == 70) fmt = 0;
    out.v = false;
    if (c.fma) {
      bool dbl = c.tagOut == 1;
      u128 a, b, cc;
      if (dbl) { a = rs1; b = rs2; cc = rs3; }
      else { a = fpm::unboxS(rs1); b = fpm::unboxS(rs2); cc = fpm::unboxS(rs3); }
      if (c.swap23) cc = b;
      fpm::Fmt f = dbl ? fpm::FD : fpm::FS;
      int top = f.expW + f.sigW;
      if (c.swap23) b = (u128)1 << (top - 1);
      if (!(c.ren3 || c.swap23)) cc = (a ^ b) & ((u128)1 << top);
      int fl = 0;
      u128 r = fpm::mulAdd(f, a, b, cc, fmaCmd(u.uopc), rm, fl);
      out = PStage{true, dbl ? 0 : 1, r, fl, dbl};
      return;
    }
    u128 in1 = fpm::unboxNone(rs1, c.tagIn), in2 = fpm::unboxNone(rs2, c.tagIn);
    bool fpiu_v = c.toint || (c.fastpipe && c.wflags);
    // FPToInt
    if (fpiu_v) { F.fpiu_in1 = in1; F.fpiu_in2 = in2; }
    bool lt_cmp = false;
    {
      fpm::Cmp cm = fpm::compareD(F.fpiu_in1, F.fpiu_in2, !((rm >> 1) & 1));
      bool sa = (F.fpiu_in1 >> 64) & 1, sb = (F.fpiu_in2 >> 64) & 1;
      lt_cmp = cm.lt || (sa && !sb);
    }
    if (c.toint) {
      uint64_t store = c.tagOut == 0 ? ((fpm::ieee(in1) & 0xFFFFFFFFull) * 0x100000001ull) : fpm::ieee(in1);
      uint64_t toint = store; int intType = fmt & 1; int exc = 0;
      if (rm & 1) {
        uint64_t cls = c.tagOut == 0 ? fpm::classify(fpm::unsafeD2S(in1), fpm::FS) : fpm::classify(in1, fpm::FD);
        toint = cls | (store & 0xFFFFFFFF00000000ull); intType = 0;
      }
      if (c.wflags) {
        fpm::Cmp cm = fpm::compareD(in1, in2, !((rm >> 1) & 1));
        toint = (((~rm) & ((cm.lt ? 2 : 0) | (cm.eq ? 1 : 0))) & 3 ? 1 : 0) | (store & 0xFFFFFFFF00000000ull);
        exc = cm.flags; intType = 0;
        if (!c.ren2) {
          int cvtType = (typ >> 1) & 1;
          intType = cvtType;
          bool signedOut = !(typ & 1);
          int fl64; uint64_t r64 = fpm::recToIN(in1, rm, signedOut, 64, fl64);
          toint = r64;
          exc = ((fl64 & 6) ? 16 : 0) | (fl64 & 1);
          if (cvtType == 0) {
            int fl32; fpm::recToIN(in1, rm, signedOut, 32, fl32);
            fpm::Raw r = fpm::rawRec(in1, fpm::FD);
            bool excSign = r.sign && !r.isNaN;
            uint64_t excOut = ((signedOut == excSign) ? 0x80000000ull : 0) | (!excSign ? 0x7FFFFFFFull : 0);
            bool invalid = (fl64 & 4) || (fl32 & 2);
            if (invalid) toint = (r64 & 0xFFFFFFFF00000000ull) | excOut;
            exc = (invalid ? 16 : 0) | ((!invalid && (fl64 & 1)) ? 1 : 0);
          }
        }
      }
      uint64_t res = intType ? toint : (uint64_t)(int64_t)(int32_t)(uint32_t)toint;
      out = PStage{true, 2, (u128)res, exc, false};
      return;
    }
    if (c.fastpipe) {
      // FPToFP
      u128 signNum = ((rm >> 1) & 1) ? (in1 ^ in2) : ((rm & 1) ? ~in2 : in2);
      u128 data = (((signNum >> 64) & 1) << 64) | (in1 & fpm::mask128(64));
      int exc = 0;
      if (c.wflags) {
        bool n1 = fpm::isNaN_D(in1), n2 = fpm::isNaN_D(in2);
        bool sn1 = n1 && !((in1 >> 51) & 1), sn2 = n2 && !((in2 >> 51) & 1);
        bool isLHS = n2 || (((rm & 1) != lt_cmp) && !n1);
        exc = (sn1 || sn2) ? 16 : 0;
        data = (n1 && n2) ? fpm::qNaN_D() : (isLHS ? in1 : in2);
      }
      u128 mux = data; int mexc = exc;
      if (c.tagOut == 0) mux = ((data >> 33) << 33) | fpm::unsafeD2S(data);
      if (c.wflags && !c.ren2) {
        bool n1 = fpm::isNaN_D(in1);
        data = n1 ? fpm::qNaN_D() : in1;
        exc = (n1 && !((in1 >> 51) & 1)) ? 16 : 0;
        mux = data; mexc = exc;
        if (c.tagOut == 0) {
          int fl = 0;
          u128 nr = fpm::recToRec(fpm::FD, fpm::FS, in1, rm, fl);
          mux = ((data >> 33) << 33) | nr; mexc = fl;
        }
      }
      out = PStage{true, 3, mux, mexc, c.tagOut == 1};
      return;
    }
  }

  // Regfile write ports: 0..NLL-1 = RegNext'd ll ports, NLL+w = exe unit w fresp.
  // The macro applies the highest-numbered port first, so port 0 wins on a (forbidden) conflict.
  void latchRF() {
    for (int w = IW - 1; w >= 0; w--) {
      if (t_fresp_v[w] && t_fresp_rtype[w] != 2) rf[t_fresp_pdst[w] & fpp::pregMask] = t_fresp_data[w];
    }
    for (int i = NLL - 1; i >= 0; i--) if (wr_valid[i]) rf[wr_addr[i] & fpp::pregMask] = wr_data[i];
    for (int i = 0; i < NLL; i++) {
      wr_valid[i] = t_llv[i] && t_llu[i].dst_rtype == 1;
      wr_addr[i] = t_llu[i].pdst & fpp::pregMask;
      wr_data[i] = t_lld[i];
    }
  }
  bool computeSteady() const {
    if (n_valid_slots || fd_buf_val || fd_dv || fd_out_val) return false;
    if (!q.empty_after() || !sdq.empty_after()) return false;
    if (fdivREG != fpp::fuTypesMask) return false;
    for (int w = 0; w < DW; w++) if (!dis_ready_reg[w]) return false;
    for (int w = 0; w < IW; w++) {
      if (rrd_valid[w] || exe_valid[w]) return false;
      for (int k = 0; k < LAT; k++) if (fpu[w].fu_v[k] || fpu[w].ps[k].v) return false;
      // units without an FDiv expose the FPUUnit resp uop directly on their wakeup port
      if (!hasFdiv(w)) for (int k = 0; k < LAT; k++) if (!isIdleUop(fpu[w].fu_u[k])) return false;
      for (int k = 0; k < 3; k++) if (!rrd_zero[w][k] || rd_addr[w][k] || exe_rs[w][k]) return false;
      if (!isIdleUop(rrd_uop[w]) || !isIdleUop(exe_uop[w])) return false;
    }
    return true;
  }
  void latch() override {
    const auto& I = ports.in;
    bool reset = I.reset;
    bool flush = I.io_flush_pipeline;
    if (fast) {
      // a dispatch arrived in the steady state: the full combinational evaluation (same outputs, idempotent) provides the
      // temporaries the issue / pipeline latch below reads; without one, only the ll write ports have anything to do
      if (anyDisValid()) { fast = false; evalFull(); }
      else { for (int w = 0; w < IW; w++) t_fresp_v[w] = false; latchRF(); return; }
    }

    // ---- FDiv/FSqrt unit ----
    latchFDiv();

    // ---- queues ----
    latchQ(q, t_q_enq);
    latchQ(sdq, t_sdq_enq);

    for (int w = 0; w < IW; w++) {
      Fpu& F = fpu[w];
      bool req = exe_valid[w] && (exe_uop[w].fu_code & (fpp::FU_FPU | fpp::FU_F2I));
      // ---- FPU internal pipes ----
      PStage n0{false, 0, 0, 0, false};
      if (req) fpuIssue(F, exe_uop[w], exe_rs[w][0], exe_rs[w][1], exe_rs[w][2], (int)I.io_fcsr_rm, n0);
      const PStage& last = F.ps[LAT - 1];
      if (last.v) {
        F.fin_data[last.unit] = last.data; F.fin_exc[last.unit] = last.exc;
        if (last.unit == 3) F.fpmu_dbl = last.dbl;
      }
      for (int k = LAT - 1; k >= 1; k--) {
        if (F.ps[k - 1].v) F.ps[k] = F.ps[k - 1]; else F.ps[k].v = false;
      }
      F.ps[0] = n0;
      // ---- FPUUnit valid pipe ----
      for (int k = LAT - 1; k >= 1; k--) {
        F.fu_v[k] = reset ? false : (F.fu_v[k - 1] && !killed(F.fu_u[k - 1].br_mask) && !flush);
        F.fu_u[k] = F.fu_u[k - 1]; F.fu_u[k].br_mask = newmask(F.fu_u[k - 1].br_mask);
      }
      F.fu_v[0] = reset ? false : (req && !killed(exe_uop[w].br_mask) && !flush);
      F.fu_u[0] = exe_uop[w]; F.fu_u[0].br_mask = newmask(exe_uop[w].br_mask);
    }
    // ---- register read: exe stage ----
    for (int w = 0; w < IW; w++) {
      bool k = flush || killed(rrd_uop[w].br_mask);
      for (int i = 0; i < 3; i++) exe_rs[w][i] = rrd_zero[w][i] ? 0 : rf[rd_addr[w][i] & fpp::pregMask];
      exe_valid[w] = reset ? false : (!k && rrd_valid[w]);
      if (k) { uint32_t bm = newmask(rrd_uop[w].br_mask); exe_uop[w] = nullUop(); exe_uop[w].br_mask = bm; }
      else { exe_uop[w] = rrd_uop[w]; exe_uop[w].br_mask = newmask(rrd_uop[w].br_mask); }
    }
    // ---- rrd stage ----
    for (int w = 0; w < IW; w++) {
      const Uop& iu = t_iss_uop[w];
      rrd_valid[w] = t_iss_valid[w] && !killed(iu.br_mask);
      rrd_uop[w] = iu; rrd_uop[w].br_mask = newmask(iu.br_mask);
      rrd_zero[w][0] = iu.prs1 == 0; rrd_zero[w][1] = iu.prs2 == 0; rrd_zero[w][2] = iu.prs3 == 0;
      rd_addr[w][0] = iu.prs1; rd_addr[w][1] = iu.prs2; rd_addr[w][2] = iu.prs3;
    }

    // ---- regfile writes ----
    latchRF();
    // ---- fdiv REG: RegNext(~Mux(fdiv_issued, FU_FDV, 0)) ----
    {
      constexpr int fdu = fpp::fdivUnit;
      bool fdiv_issued = t_iss_valid[fdu] && (t_iss_uop[fdu].fu_code & fpp::FU_FDV);
      fdivREG = fpp::fuTypesMask & ~(fdiv_issued ? fpp::FU_FDV : 0u);
    }

    // ---- issue unit ----
    latchIssue();
    steady = computeSteady();
  }

  void latchIssue() {
    const auto& I = ports.in;
    if (validm == 0 && !anyDisValid()) {
      for (auto& r : dis_ready_reg) r = true;
      return;
    }
    const bool reset = I.reset;
    const bool flush = I.io_flush_pipeline;
    constexpr int N = NS + DW;
    static_assert(N <= 64, "slot + dispatch lane masks are u64");
    constexpr uint64_t SLOTS = NS == 64 ? ~0ull : ((1ull << NS) - 1);
    const uint32_t misp = I.io_brupdate_b1_mispredict_mask, resolve = I.io_brupdate_b1_resolve_mask;
    uint64_t granted = 0;
    for (int w = 0; w < IW; w++) if (t_grant[w] >= 0) granted |= 1ull << t_grant[w];
    // Bit masks over slots (bits 0..NS-1) and dispatch lanes (bits NS..N-1): V occupied, W will-be-valid
    // (occupied and not granted), live = W and not killed by a mispredict, vac vacant.
    const uint64_t V = validm;
    uint64_t W = V & ~granted, vac = ~V & SLOTS;
    uint64_t K = granted;
    if (misp) for (uint64_t m = V; m; m &= m - 1) { const int i = __builtin_ctzll(m); if (misp & slots[i].uop.br_mask) K |= 1ull << i; }
    uint64_t live = V & ~K;
    for (int w = 0; w < DW; w++) {
      const DisIn& D = dis_in[w];
      if (!*D.valid) vac |= 1ull << (NS + w);
      else if (!(*D.exception || *D.is_fence || *D.is_fencei)) { W |= 1ull << (NS + w); live |= 1ull << (NS + w); }
    }
    // Collapse: with sh[p] = min(DW, #vacancies in [0, p-1]), every occupied entry p with sh[p] != 0 moves to
    // slot p - sh[p] (if < NS); slots below the first vacancy f have sh == 0 and stay in place, every slot >= f
    // that receives no will-be-valid entry becomes (or stays) invalid.
    const int f = vac ? __builtin_ctzll(vac) : 64;
    const int low = f < NS ? f : NS;
    const uint64_t lowm = low == 64 ? ~0ull : ((1ull << low) - 1);
    int avail = __builtin_popcountll(granted & lowm) + (NS - low);
    if (flush || reset) {
      for (int p = f + 1, cnt = (f < N); p < N; p++) {
        if (((W >> p) & 1) && p - cnt < NS) avail--;
        if (cnt < DW && ((vac >> p) & 1)) ++cnt;
      }
      validm = rdym = 0; n_valid_slots = 0;
      for (int w = 0; w < DW; w++) dis_ready_reg[w] = avail > w;
      return;
    }
    // wakeup pdsts as a bitmap over the (8-bit) physical register space
    uint64_t wm[4] = {0, 0, 0, 0}; bool any_wk = false;
    for (int k = 0; k < NWK; k++) if (t_wk_valid[k]) { wm[t_wk_pdst[k] >> 6] |= 1ull << (t_wk_pdst[k] & 63); any_wk = true; }
    auto hit = [&](uint8_t r) -> bool { return (wm[r >> 6] >> (r & 63)) & 1; };
    uint64_t nV = 0, nR = 0;
    auto finish = [&](Slot& n, int i) {
      if (any_wk) {
        if (hit(n.uop.prs1)) n.p1 = true;
        if (hit(n.uop.prs2)) n.p2 = true;
        if (hit(n.uop.prs3)) n.p3 = true;
      }
      nV |= 1ull << i;
      if (n.p1 && n.p2 && n.p3) nR |= 1ull << i;
    };
    // slots below the first vacancy: stay in place
    {
      const uint64_t stay = live & lowm;
      if (resolve) for (uint64_t m = stay; m; m &= m - 1) slots[__builtin_ctzll(m)].uop.br_mask &= ~resolve;
      nV = stay; nR = stay & rdym;   // a ready slot stays ready; only waiting slots can be woken up
      if (any_wk) for (uint64_t m = stay & ~rdym; m; m &= m - 1) { const int i = __builtin_ctzll(m); finish(slots[i], i); }
    }
    // entries above the first vacancy: ascending, each writes a slot strictly below itself, so every source is
    // read before it can be overwritten
    for (int p = f + 1, cnt = (f < N); p < N; p++) {
      if ((W >> p) & 1) {
        const int t = p - cnt;
        if (t < NS) {
          avail--;
          if ((live >> p) & 1) {
            Slot& n = slots[t];
            if (p < NS) {
              const Slot& s = slots[p];
              n.uop = s.uop; n.uop.iw_state = 1; n.uop.br_mask = s.uop.br_mask & ~resolve;
              n.uop.prs1_busy = !s.p1; n.uop.prs2_busy = !s.p2; n.uop.prs3_busy = !s.p3;
              n.p1 = s.p1; n.p2 = s.p2; n.p3 = s.p3;
            } else {
              n.uop = disUop(p - NS);
              n.p1 = !n.uop.prs1_busy; n.p2 = !n.uop.prs2_busy; n.p3 = !n.uop.prs3_busy;
            }
            finish(n, t);
          }
        }
      }
      if (cnt < DW && ((vac >> p) & 1)) ++cnt;
    }
    validm = nV; rdym = nR; n_valid_slots = __builtin_popcountll(nV);
    for (int w = 0; w < DW; w++) dis_ready_reg[w] = avail > w;
  }

  // FDivSqrtUnit + hardfloat DivSqrtRecF64 (latency: div 18, sqrt 26, special 1 cycles after fire)
  static void fdivDec(int uopc, bool& div, bool& sqrt, int& tag) {
    div = sqrt = false; tag = 0;
    switch (uopc) {
      case 101: div = true; tag = 0; break;
      case 102: div = true; tag = 1; break;
      case 103: sqrt = true; tag = 0; break;
      case 104: sqrt = true; tag = 1; break;
      default: break;
    }
  }
  void latchFDiv() {
    const auto& I = ports.in;
    constexpr int fdu = fpp::fdivUnit;
    const Uop& eu = exe_uop[fdu];
    bool reset = I.reset;
    bool flush = I.io_flush_pipeline;
    bool req = exe_valid[fdu] && (eu.fu_code & fpp::FU_FDV);
    // buffer
    bool nbv = !killed(fd_buf_uop.br_mask) && !flush && fd_buf_val;
    Uop nbuf = fd_buf_uop; nbuf.br_mask = newmask(fd_buf_uop.br_mask);
    if (req && !killed(eu.br_mask) && !flush) {
      nbv = true; nbuf = eu; nbuf.br_mask = newmask(eu.br_mask);
      fdivDec(eu.uopc, fd_div, fd_sqrt, fd_tagIn);
      int rmf = eu.imm_packed & 7;
      fd_rm = rmf == 7 ? (int)I.io_fcsr_rm : rmf;
      if (fd_tagIn == 0) {
        int fl = 0;
        fd_in1 = fpm::recToRec(fpm::FS, fpm::FD, fpm::unboxS(exe_rs[fdu][0]), 0, fl);
        fd_in2 = fpm::recToRec(fpm::FS, fpm::FD, fpm::unboxS(exe_rs[fdu][1]), 0, fl);
      } else { fd_in1 = exe_rs[fdu][0]; fd_in2 = exe_rs[fdu][1]; }
    }
    // divsqrt
    bool fire = fd_buf_val && (fd_div || fd_sqrt) && !fd_dv && !fd_out_val;
    bool outValid = fd_dv && fd_cnt == 0;
    bool nkilled = fd_killed || killed(fd_uop.br_mask) || flush;
    Uop nduop = fd_uop; nduop.br_mask = newmask(fd_uop.br_mask);
    bool ndv = fd_dv;
    if (fd_dv && fd_cnt > 0) fd_cnt--;
    if (fire) {
      nbv = false; ndv = true;
      fd_fin_rm = fd_rm; fd_fin_tagIn = fd_tagIn; fd_fin_sqrt = fd_sqrt; c_fd_dirty = true;
      nduop = fd_buf_uop; nduop.br_mask = newmask(fd_buf_uop.br_mask);
      nkilled = killed(fd_buf_uop.br_mask) || flush;
      int fl = 0;
      fpm::Raw ra = fpm::rawRec(fd_in1, fpm::FD), rb = fpm::rawRec(fd_in2, fpm::FD);
      bool normal = fd_sqrt ? (!ra.isNaN && !ra.isInf && !ra.isZero && !ra.sign)
                            : (!ra.isNaN && !ra.isInf && !ra.isZero && !rb.isNaN && !rb.isInf && !rb.isZero);
      fd_res = fpm::divSqrtD(fd_sqrt, fd_in1, fd_sqrt ? fd_in1 : fd_in2, fd_rm, fl);
      fd_resflags = fl;
      int lat = normal ? (fd_sqrt ? 26 : 18) : 1;
      fd_cnt = lat - 1;
    }
    // output buffer
    bool nov = fd_out_val;
    Uop nouop = fd_out_uop; nouop.br_mask = newmask(fd_out_uop.br_mask);
    bool resp_ready = !t_fu_resp_v[fdu];
    if (resp_ready || killed(fd_out_uop.br_mask) || flush) nov = false;
    if (outValid) {
      ndv = false;
      nov = !fd_killed && !killed(fd_uop.br_mask) && !flush;
      nouop = fd_uop; nouop.br_mask = newmask(fd_uop.br_mask);
      fd_out_wdata = fd_res; fd_out_flags = fd_resflags; c_fd_dirty = true;
    }
    fd_buf_val = reset ? false : nbv; fd_buf_uop = nbuf;
    fd_dv = reset ? false : ndv; fd_killed = nkilled; fd_uop = nduop;
    fd_out_val = reset ? false : nov; fd_out_uop = nouop;
  }
};
inline uint64_t FpPipelineModel::s_zero_in[2] = {0, 0};

#pragma once
#include "kernel/module.hh"
#include "FPUExeUnit_ports.hh"
#include "hf.hh"
#include "muladd.hh"

namespace fpux {
using hf::u128;
// ---- configuration (MediumBoom/Mega parameters this module depends on)
constexpr int maxBrCount   = 20;  // core maxBrCount -> br_mask width
constexpr int dfmaLatency  = 4;   // FPU dfmaLatency
constexpr int fpiuQEntries = dfmaLatency + 10;  // execution-unit.scala: queue entries
constexpr int fpSdqEntries = 3;                 // execution-unit.scala: fp_sdq entries
static_assert(maxBrCount <= 32, "BrMask type too narrow");
using BrMask = uint32_t;
constexpr BrMask brMaskAll = (BrMask)((1ull << maxBrCount) - 1);
struct Uop {
  uint16_t uopc = 0, fu_code = 0; BrMask br_mask = 0;
  uint8_t rob_idx = 0, pdst = 0, stq_idx = 0, dst_rtype = 0;
  bool is_amo = 0, uses_ldq = 0, uses_stq = 0, fp_val = 0;
};
struct Entry { Uop uop; u128 data = 0; bool predicated = 0; bool fflags_valid = 0; uint8_t fflags_rob = 0, flags = 0; };
static inline u128 get65(const std::array<uint64_t, 2>& a) { return (u128)a[0] | ((u128)(a[1] & 1) << 64); }
static inline void set65(std::array<uint64_t, 2>& a, u128 v) { a[0] = (uint64_t)v; a[1] = (uint64_t)(v >> 64) & 1; }

// FPU ctrl decode (fpu.scala UOPCodeFPUDecoder, X=0)
struct Ctrl { bool ren2 = 0, ren3 = 0, swap23 = 0, toint = 0, fastpipe = 0, fma = 0, wflags = 0; int tin = 0, tout = 0; bool hit = 0; };
static inline Ctrl decode(unsigned u) {
  Ctrl c; c.hit = true;
  // tags: S=0 D=1
  switch (u) {
    case 82: c.toint = 1; break;                                   // FCLASS_S
    case 68: c.tout = 1; break;                                    // FMV_W_X
    case 70: c.tin = 1; c.toint = 1; break;                        // FMV_X_W
    case 76: break;                                                // FCVT_S_X
    case 78: c.toint = 1; c.wflags = 1; break;                     // FCVT_X_S
    case 80: c.ren2 = 1; c.toint = 1; c.wflags = 1; break;         // CMPR_S
    case 72: c.ren2 = 1; c.fastpipe = 1; break;                    // FSGNJ_S
    case 84: c.ren2 = 1; c.fastpipe = 1; c.wflags = 1; break;      // FMINMAX_S
    case 87: case 88: c.ren2 = 1; c.swap23 = 1; c.fma = 1; c.wflags = 1; break;
    case 89: c.ren2 = 1; c.fma = 1; c.wflags = 1; break;
    case 93: case 94: case 95: case 96: c.ren2 = 1; c.ren3 = 1; c.fma = 1; c.wflags = 1; break;
    case 83: c.tin = c.tout = 1; c.toint = 1; break;               // FCLASS_D
    case 69: c.tin = c.tout = 1; break;                            // FMV_D_X
    case 71: c.tin = c.tout = 1; c.toint = 1; break;               // FMV_X_D
    case 74: c.tin = 1; c.tout = 0; c.fastpipe = 1; c.wflags = 1; break; // FCVT_S_D
    case 75: c.tin = 0; c.tout = 1; c.fastpipe = 1; c.wflags = 1; break; // FCVT_D_S
    case 77: c.tin = c.tout = 1; c.wflags = 1; break;              // FCVT_D_X
    case 79: c.tin = c.tout = 1; c.toint = 1; c.wflags = 1; break; // FCVT_X_D
    case 81: c.tin = c.tout = 1; c.ren2 = 1; c.toint = 1; c.wflags = 1; break; // CMPR_D
    case 73: c.tin = c.tout = 1; c.ren2 = 1; c.fastpipe = 1; break; // FSGNJ_D
    case 85: c.tin = c.tout = 1; c.ren2 = 1; c.fastpipe = 1; c.wflags = 1; break;
    case 90: case 91: c.tin = c.tout = 1; c.ren2 = 1; c.swap23 = 1; c.fma = 1; c.wflags = 1; break;
    case 92: c.tin = c.tout = 1; c.ren2 = 1; c.fma = 1; c.wflags = 1; break;
    case 97: case 98: case 99: case 100: c.tin = c.tout = 1; c.ren2 = 1; c.ren3 = 1; c.fma = 1; c.wflags = 1; break;
    default: c.hit = false;
  }
  return c;
}
static inline unsigned fmaCmd(unsigned u) {
  switch (u) { case 88: case 91: case 94: case 98: return 1; case 95: case 99: return 3; case 96: case 100: return 2; default: return 0; }
}

} // namespace fpux

struct FPUExeUnitModel : boomcpp::Module<FPUExeUnitPorts> {
  using u128 = hf::u128;
  using Uop = fpux::Uop;
  using Entry = fpux::Entry;
  // ---- FPUUnit outer pipeline
  bool r_valid[4];
  Uop r_uop[4];
  // inner FPU result pipe: kind 0 none, 1 dfma, 2 sfma, 3 fpiu
  uint8_t ip_kind[4]; u128 ip_data[4]; uint8_t ip_exc[4];
  // fpmu Pipe: valid + held bits
  bool mu_v[4]; u128 mu_data[4]; uint8_t mu_exc[4]; bool mu_dbl[4];
  // ---- queues
  template <int N> struct BKQ {
    Entry ram[N]; bool valids[N]; fpux::BrMask brm[N]; int enq_ptr, deq_ptr; bool maybe_full;
    void reset() { for (int i = 0; i < N; i++) valids[i] = 0; enq_ptr = deq_ptr = 0; maybe_full = 0; }
    bool empty() const { return enq_ptr == deq_ptr && !maybe_full; }
    bool full() const { return enq_ptr == deq_ptr && maybe_full; }
  };
  BKQ<fpux::fpiuQEntries> q; BKQ<fpux::fpSdqEntries> sdq;
  // ---- fdiv
  bool fd_buf_val; Uop fd_buf_uop; bool fd_buf_div, fd_buf_sqrt; uint8_t fd_buf_rm, fd_buf_tin; u128 fd_buf_in1, fd_buf_in2;
  bool fd_ds_val, fd_ds_killed; Uop fd_ds_uop; bool fd_ds_div, fd_ds_sqrt; uint8_t fd_ds_rm, fd_ds_tin;
  int fd_cnt; u128 fd_res; uint8_t fd_res_flags;
  uint64_t gs_expPC, gs_fract; bool gs_E, gs_carry;
  bool fd_out_val; Uop fd_out_uop; uint8_t fd_out_flags; u128 fd_out_wdata;

  // temporaries
  bool t_fpu_valid, t_q_enq_valid, t_q_deq_valid, t_sdq_enq_valid, t_sdq_deq_valid, t_fdiv_resp_valid;
  Entry t_q_enq, t_sdq_enq;

  void init() override {
    for (int i = 0; i < 4; i++) { r_valid[i] = 0; r_uop[i] = Uop(); ip_kind[i] = 0; ip_data[i] = 0; ip_exc[i] = 0; mu_v[i] = 0; mu_data[i] = 0; mu_exc[i] = 0; mu_dbl[i] = 0; }
    q = decltype(q)(); sdq = decltype(sdq)();
    for (auto& e : q.ram) e = Entry(); for (auto& e : sdq.ram) e = Entry();
    for (auto& b : q.brm) b = 0; for (auto& b : sdq.brm) b = 0;
    q.reset(); sdq.reset();
    fd_buf_val = 0; fd_buf_uop = Uop(); fd_buf_div = fd_buf_sqrt = 0; fd_buf_rm = fd_buf_tin = 0; fd_buf_in1 = fd_buf_in2 = 0;
    fd_ds_val = fd_ds_killed = 0; fd_ds_uop = Uop(); fd_ds_div = fd_ds_sqrt = 0; fd_ds_rm = fd_ds_tin = 0;
    fd_cnt = 0; fd_res = 0; fd_res_flags = 0;
    gs_expPC = gs_fract = 0; gs_E = gs_carry = 0;
    fd_out_val = 0; fd_out_uop = Uop(); fd_out_flags = 0; fd_out_wdata = 0;
    fdivRecalc();
  }

  Uop inUop() const {
    auto& i = ports.in; Uop u;
    u.uopc = i.io_req_bits_uop_uopc; u.fu_code = i.io_req_bits_uop_fu_code; u.br_mask = i.io_req_bits_uop_br_mask;
    u.rob_idx = i.io_req_bits_uop_rob_idx; u.pdst = i.io_req_bits_uop_pdst; u.stq_idx = i.io_req_bits_uop_stq_idx;
    u.dst_rtype = i.io_req_bits_uop_dst_rtype; u.is_amo = i.io_req_bits_uop_is_amo; u.uses_ldq = i.io_req_bits_uop_uses_ldq;
    u.uses_stq = i.io_req_bits_uop_uses_stq; u.fp_val = i.io_req_bits_uop_fp_val;
    return u;
  }
  bool killed(fpux::BrMask m) const { return (ports.in.io_brupdate_b1_mispredict_mask & m) != 0; }
  fpux::BrMask newMask(fpux::BrMask m) const { return m & ~(fpux::BrMask)ports.in.io_brupdate_b1_resolve_mask & fpux::brMaskAll; }

  // fdiv output data (combinational from registers; cached, recomputed when its inputs change)
  u128 fdc_data; uint8_t fdc_flags;
  void fdivRecalc() {
    if (fd_ds_tin == 0) {
      hf::RoundOut d = hf::recDtoS(fd_out_wdata, fd_ds_rm, false);
      fdc_data = hf::box(d.out, false); fdc_flags = fd_out_flags | d.flags;
    } else { fdc_data = hf::box(fd_out_wdata, true); fdc_flags = fd_out_flags; }
  }
  void fdivOut(u128& data, uint8_t& flags) const { data = fdc_data; flags = fdc_flags; }

  template <int N> void qDeq(const BKQ<N>& Q, bool enqValid, const Entry& enq, bool& valid, Entry& out) const {
    if (Q.empty()) { valid = enqValid; out = enq; out.uop.br_mask = newMask(enq.uop.br_mask); return; }
    out = Q.ram[Q.deq_ptr]; out.uop.br_mask = newMask(Q.brm[Q.deq_ptr]);
    valid = Q.valids[Q.deq_ptr] && !killed(Q.brm[Q.deq_ptr]) && !ports.in.io_req_bits_kill;
  }

  void evaluate() override {
    auto& i = ports.in; auto& o = ports.out;
    // FPUUnit response
    t_fpu_valid = r_valid[3] && !killed(r_uop[3].br_mask);
    const Uop& fu = r_uop[3];
    u128 fpu_data; uint8_t fpu_exc; bool fpu_fflags_valid;
    if (ip_kind[3] == 1) { fpu_data = hf::box(ip_data[3], true); fpu_exc = ip_exc[3]; }
    else if (ip_kind[3] == 2) { fpu_data = hf::box(ip_data[3], false); fpu_exc = ip_exc[3]; }
    else if (ip_kind[3] == 3) { fpu_data = ip_data[3]; fpu_exc = ip_exc[3]; }
    else { fpu_data = hf::box(mu_data[3], mu_dbl[3]); fpu_exc = mu_exc[3]; }
    fpu_fflags_valid = ip_kind[3] != 0 || mu_v[3];
    // FDiv response
    t_fdiv_resp_valid = fd_out_val && !killed(fd_out_uop.br_mask);
    u128 fd_data; uint8_t fd_flags; fdivOut(fd_data, fd_flags);
    const Uop& su = t_fpu_valid ? fu : fd_out_uop;
    o.io_fresp_valid = (t_fpu_valid || t_fdiv_resp_valid) && !(t_fpu_valid && (fu.fu_code >> 9 & 1));
    o.io_fresp_bits_uop_rob_idx = su.rob_idx; o.io_fresp_bits_uop_pdst = su.pdst; o.io_fresp_bits_uop_is_amo = su.is_amo;
    o.io_fresp_bits_uop_uses_ldq = su.uses_ldq; o.io_fresp_bits_uop_uses_stq = su.uses_stq; o.io_fresp_bits_uop_dst_rtype = su.dst_rtype;
    o.io_fresp_bits_uop_fp_val = su.fp_val;
    fpux::set65(o.io_fresp_bits_data, t_fpu_valid ? fpu_data : fd_data);
    o.io_fresp_bits_fflags_valid = t_fpu_valid ? fpu_fflags_valid : t_fdiv_resp_valid;
    o.io_fresp_bits_fflags_bits_uop_rob_idx = su.rob_idx;
    o.io_fresp_bits_fflags_bits_flags = t_fpu_valid ? fpu_exc : fd_flags;
    // queue enq
    t_q_enq_valid = t_fpu_valid && (fu.fu_code >> 9 & 1) && fu.uopc != 2;
    t_q_enq.uop = fu; t_q_enq.uop.br_mask = newMask(fu.br_mask); t_q_enq.data = fpu_data; t_q_enq.predicated = 0;
    t_q_enq.fflags_valid = fpu_fflags_valid; t_q_enq.fflags_rob = fu.rob_idx; t_q_enq.flags = fpu_exc;
    // sdq enq
    Uop iu = inUop();
    t_sdq_enq_valid = i.io_req_valid && iu.uopc == 2 && !killed(iu.br_mask);
    t_sdq_enq.uop = iu; t_sdq_enq.data = hf::ieeeBox(fpux::get65(i.io_req_bits_rs2_data)); t_sdq_enq.predicated = 0;
    Entry qo, so;
    qDeq(q, t_q_enq_valid, t_q_enq, t_q_deq_valid, qo);
    qDeq(sdq, t_sdq_enq_valid, t_sdq_enq, t_sdq_deq_valid, so);
    const Entry& ao = t_q_deq_valid ? qo : so;
    o.io_ll_iresp_valid = t_q_deq_valid || t_sdq_deq_valid;
    o.io_ll_iresp_bits_uop_uopc = ao.uop.uopc; o.io_ll_iresp_bits_uop_br_mask = ao.uop.br_mask;
    o.io_ll_iresp_bits_uop_rob_idx = ao.uop.rob_idx; o.io_ll_iresp_bits_uop_stq_idx = ao.uop.stq_idx;
    o.io_ll_iresp_bits_uop_pdst = ao.uop.pdst; o.io_ll_iresp_bits_uop_is_amo = ao.uop.is_amo;
    o.io_ll_iresp_bits_uop_uses_stq = ao.uop.uses_stq; o.io_ll_iresp_bits_uop_dst_rtype = ao.uop.dst_rtype;
    fpux::set65(o.io_ll_iresp_bits_data, ao.data);
    o.io_ll_iresp_bits_predicated = ao.predicated;
    bool fdiv_busy = fd_buf_val || (i.io_req_valid && (i.io_req_bits_uop_fu_code >> 7 & 1));
    o.io_perf_div_busy = fdiv_busy;
    o.io_fu_types = ((uint64_t)(q.empty() && sdq.empty()) << 9) | ((uint64_t)!fdiv_busy << 7) | 0x40;
  }

  template <int N> void qLatch(BKQ<N>& Q, bool enqValid, const Entry& enq, bool deqReady) {
    auto& i = ports.in;
    bool empty = Q.empty();
    bool do_enq = enqValid && !Q.full();
    bool do_deq = (deqReady || !Q.valids[Q.deq_ptr]) && !empty;
    if (empty) { do_deq = false; if (deqReady) do_enq = false; }
    for (int k = 0; k < N; k++) {
      bool v = Q.valids[k];
      Q.valids[k] = v && !killed(Q.brm[k]) && !i.io_req_bits_kill;
      if (v) Q.brm[k] = newMask(Q.brm[k]);
    }
    if (do_enq) {
      Q.ram[Q.enq_ptr] = enq; Q.valids[Q.enq_ptr] = true; Q.brm[Q.enq_ptr] = newMask(enq.uop.br_mask);
      Q.enq_ptr = (Q.enq_ptr + 1) % N;
    }
    if (do_deq) { Q.valids[Q.deq_ptr] = false; Q.deq_ptr = (Q.deq_ptr + 1) % N; }
    if (do_enq != do_deq) Q.maybe_full = do_enq;
  }

  void latch() override {
    auto& i = ports.in;
    bool rst = i.reset;
    bool kill = i.io_req_bits_kill;
    Uop iu = inUop();
    // queues (arbiter readiness)
    bool q_ready = i.io_ll_iresp_ready;
    bool sdq_ready = i.io_ll_iresp_ready && !t_q_deq_valid;
    qLatch(q, t_q_enq_valid, t_q_enq, q_ready);
    qLatch(sdq, t_sdq_enq_valid, t_sdq_enq, sdq_ready);
    if (rst) { q.reset(); sdq.reset(); }

    // ---- inner FPU pipes (compute new stage-0 values)
    bool fpu_req = i.io_req_valid && ((i.io_req_bits_uop_fu_code >> 6 & 1) || (i.io_req_bits_uop_fu_code >> 9 & 1));
    uint8_t nk = 0; u128 nd = 0; uint8_t ne = 0;
    bool mv = false; u128 md = 0; uint8_t me = 0; bool mdbl = false;
    if (i.io_req_valid) {
      fpux::Ctrl c = fpux::decode(iu.uopc);
      unsigned rmf = i.io_req_bits_uop_imm_packed & 7;
      unsigned rm = rmf == 7 ? (unsigned)i.io_fcsr_rm : rmf;
      unsigned typ = (i.io_req_bits_uop_imm_packed >> 8) & 3;
      u128 rs1 = fpux::get65(i.io_req_bits_rs1_data), rs2 = fpux::get65(i.io_req_bits_rs2_data), rs3 = fpux::get65(i.io_req_bits_rs3_data);
      if (c.fma) {
        bool isD = c.tout == 1;
        hf::FT t = isD ? hf::D : hf::S;
        int ex = isD ? 1 : 0;
        u128 a = hf::unbox(rs1, c.tin, ex), b = hf::unbox(rs2, c.tin, ex), cc = hf::unbox(rs3, c.tin, ex);
        if (c.swap23) cc = b;
        if (c.swap23) b = (u128)1 << (t.sig + t.exp - 1);
        if (!(c.ren3 || c.swap23)) cc = (a ^ b) & ((u128)1 << (t.sig + t.exp));
        hf::RoundOut r = hf::mulAdd(a, b, cc, fpux::fmaCmd(iu.uopc), rm, t);
        nk = isD ? 1 : 2; nd = isD ? hf::sanitizeNaN_D(r.out) : r.out; ne = r.flags;
      }
      u128 in1 = hf::unbox(rs1, c.tin, -1), in2 = hf::unbox(rs2, c.tin, -1);
      if (c.toint && !c.fastpipe) {
        // FPToInt
        nk = 3;
        unsigned fmt = (c.tin == 0 ? 0 : 1); if (iu.uopc == 70) fmt = 0;
        u128 store;
        if (c.tout == 1) store = hf::ieeeBox(in1);
        else { u128 s = hf::ieeeBox(in1) & hf::mask(32); store = s | (s << 32); }
        uint64_t toint = (uint64_t)store; unsigned intType = fmt & 1; ne = 0;
        if (rm & 1) {
          uint64_t cl = c.tout == 1 ? hf::classify(in1, hf::D) : hf::classify(hf::unsafeConvert(in1, hf::D, hf::S), hf::S);
          toint = cl | ((toint >> 32) << 32);
          intType = 0;
        }
        if (c.wflags) {
          intType = 0;
          hf::Cmp cm = hf::compare(in1, in2, !(rm & 2));
          toint = (((~rm) & (((unsigned)cm.lt << 1) | (unsigned)cm.eq) & 3) ? 1 : 0) | ((toint >> 32) << 32);
          ne = cm.flags;
          if (!c.ren2) {
            unsigned cvtType = (typ >> 1) & 1; intType = cvtType;
            bool signedOut = !(typ & 1);
            hf::IntOut cv = hf::recToIN(in1, rm, signedOut, 64);
            toint = cv.out;
            ne = (((cv.flags >> 1) & 3) ? 0x10 : 0) | (cv.flags & 1);
            if (cvtType == 0) {
              hf::IntOut nw = hf::recToIN(in1, rm, signedOut, 32);
              bool excSign = hf::bit(in1, 64) && !hf::isNaN(in1, hf::D);
              uint64_t excOut = ((uint64_t)(signedOut == excSign) << 31) | (!excSign ? 0x7fffffffull : 0);
              bool invalid = (cv.flags >> 2 & 1) || (nw.flags >> 1 & 1);
              if (invalid) toint = ((cv.out >> 32) << 32) | excOut;
              ne = (invalid ? 0x10 : 0) | ((!invalid && (cv.flags & 1)) ? 1 : 0);
            }
          }
        }
        uint64_t r = intType ? toint : (uint64_t)(int64_t)(int32_t)(uint32_t)toint;
        nd = r;
      }
      if (c.fastpipe) {
        mv = true; mdbl = c.tout == 1;
        // FPToFP
        u128 signNum = (rm & 2) ? (in1 ^ in2) : ((rm & 1) ? ~in2 : in2);
        u128 fsg = ((u128)hf::bit(signNum, 64) << 64) | (in1 & hf::mask(64));
        u128 fdata = fsg; uint8_t fexc = 0;
        if (c.wflags) {
          hf::Cmp cm = hf::compare(in1, in2, !(rm & 2));
          bool lt = cm.lt || (hf::bit(in1, 64) && !hf::bit(in2, 64));
          bool n1 = hf::isNaN(in1, hf::D), n2 = hf::isNaN(in2, hf::D);
          bool inv = hf::isSNaN(in1, hf::D) || hf::isSNaN(in2, hf::D);
          bool isLHS = n2 || (((rm & 1) != (unsigned)lt) && !n1);
          fexc = inv ? 0x10 : 0;
          fdata = (n1 && n2) ? hf::qNaN(hf::D) : (isLHS ? in1 : in2);
        }
        u128 mdata = fdata; uint8_t mexc = fexc;
        if (c.tout == 0) mdata = ((fdata >> 33) << 33) | hf::unsafeConvert(fdata, hf::D, hf::S);
        if (c.wflags && !c.ren2) {
          u128 widened = hf::isNaN(in1, hf::D) ? hf::qNaN(hf::D) : in1;
          fdata = widened; fexc = hf::isSNaN(in1, hf::D) ? 0x10 : 0;
          mdata = fdata; mexc = fexc;
          if (c.tout == 0) mdata = ((fdata >> 33) << 33) | hf::unsafeConvert(fdata, hf::D, hf::S);
          if (c.tout == 0) {
            hf::RoundOut nr = hf::recDtoS(in1, rm, true);
            mdata = ((fdata >> 33) << 33) | nr.out; mexc = nr.flags;
          }
        }
        md = mdata; me = mexc;
      }
    }
    if (!fpu_req) { nk = 0; }
    // shift inner pipes (inner valids are not gated by the FPUUnit's kill; gated only by req.valid)
    for (int k = 3; k > 0; k--) {
      ip_kind[k] = ip_kind[k - 1]; if (ip_kind[k - 1]) { ip_data[k] = ip_data[k - 1]; ip_exc[k] = ip_exc[k - 1]; }
      if (mu_v[k - 1]) { mu_data[k] = mu_data[k - 1]; mu_exc[k] = mu_exc[k - 1]; mu_dbl[k] = mu_dbl[k - 1]; }
      mu_v[k] = mu_v[k - 1];
    }
    ip_kind[0] = nk; if (nk) { ip_data[0] = nd; ip_exc[0] = ne; }
    mv = mv && fpu_req;
    mu_v[0] = mv; if (mv) { mu_data[0] = md; mu_exc[0] = me; mu_dbl[0] = mdbl; }

    // outer pipeline
    for (int k = 3; k > 0; k--) {
      r_valid[k] = r_valid[k - 1] && !killed(r_uop[k - 1].br_mask) && !kill;
      r_uop[k] = r_uop[k - 1]; r_uop[k].br_mask = newMask(r_uop[k - 1].br_mask);
    }
    r_valid[0] = fpu_req && !killed(iu.br_mask) && !kill;
    r_uop[0] = iu; r_uop[0].br_mask = newMask(iu.br_mask);
    if (rst) for (int k = 0; k < 4; k++) r_valid[k] = 0;

    // ---- fdiv
    bool fdChanged = false;
    {
      // values sampled before any update (all 'when's read current regs)
      bool buf_val = fd_buf_val, ds_val = fd_ds_val, out_val = fd_out_val;
      Uop buf_uop = fd_buf_uop, ds_uop = fd_ds_uop;
      bool ds_killed = fd_ds_killed;
      bool may_fire = buf_val && (fd_buf_div || fd_buf_sqrt) && !ds_val && !out_val;
      bool outValid = ds_val && fd_cnt == 1;
      // r_buffer
      bool nbuf_val = !killed(buf_uop.br_mask) && !kill && buf_val;
      fd_buf_uop.br_mask = newMask(buf_uop.br_mask);
      if (i.io_req_valid && (i.io_req_bits_uop_fu_code >> 7 & 1) && !killed(iu.br_mask) && !kill) {
        nbuf_val = true;
        fd_buf_uop = iu; fd_buf_uop.br_mask = newMask(iu.br_mask);
        unsigned u = iu.uopc;
        fd_buf_div = (u == 101 || u == 102); fd_buf_sqrt = (u == 103 || u == 104);
        unsigned rmf = i.io_req_bits_uop_imm_packed & 7;
        fd_buf_rm = rmf == 7 ? (unsigned)i.io_fcsr_rm : rmf;
        fd_buf_tin = (u == 102 || u == 104) ? 1 : 0;
        u128 rs1 = fpux::get65(i.io_req_bits_rs1_data), rs2 = fpux::get65(i.io_req_bits_rs2_data);
        if (fd_buf_tin == 1) { fd_buf_in1 = rs1; fd_buf_in2 = rs2; }
        else { fd_buf_in1 = hf::recStoD(hf::unbox(rs1, 0, 0)).out; fd_buf_in2 = hf::recStoD(hf::unbox(rs2, 0, 0)).out; }
      }
      // divsqrt in-flight
      bool nds_killed = ds_killed || killed(ds_uop.br_mask) || kill;
      fd_ds_uop.br_mask = newMask(ds_uop.br_mask);
      bool nds_val = ds_val;
      if (ds_val && fd_cnt > 0) fd_cnt--;
      if (may_fire) {
        nbuf_val = false; nds_val = true; fdChanged = true;
        fd_ds_div = fd_buf_div; fd_ds_sqrt = fd_buf_sqrt; fd_ds_rm = fd_buf_rm; fd_ds_tin = fd_buf_tin;
        fd_ds_uop = buf_uop; fd_ds_uop.br_mask = newMask(buf_uop.br_mask);
        nds_killed = killed(buf_uop.br_mask) || kill;
        hf::RoundOut r = hf::divSqrt(fd_buf_in1, fd_buf_in2, fd_buf_sqrt, fd_buf_rm);
        hf::Raw A = hf::rawFromRec(fd_buf_in1, hf::D), B = hf::rawFromRec(fd_buf_in2, hf::D);
        bool normal = fd_buf_sqrt ? (!(A.isNaN || A.isInf || A.isZero) && !A.sign)
                                  : (!(A.isNaN || A.isInf || A.isZero) && !(B.isNaN || B.isInf || B.isZero));
        if (normal) {
          // leftover DivSqrtRecF64 state, visible in later special-case results
          uint64_t eA = hf::bits(fd_buf_in1, 63, 52), eB = hf::bits(fd_buf_in2, 63, 52);
          uint64_t base;
          if (fd_buf_sqrt) { gs_expPC = eA; gs_E = !(eA & 1) && (fd_buf_in1 & hf::mask(52)) == 0; base = (eA >> 1) + 0x400; }
          else {
            gs_expPC = (eA - eB + 2047) & 0x3fff;
            gs_E = (fd_buf_in1 & hf::mask(52)) < (fd_buf_in2 & hf::mask(52));
            base = gs_E ? gs_expPC : gs_expPC + 1;
          }
          gs_carry = ((base & 0xfff) != hf::bits(r.out, 63, 52));
          gs_fract = (uint64_t)(r.out & hf::mask(52));
        } else {
          uint64_t sExpY = fd_buf_sqrt ? (gs_expPC >> 1) + 0x400 + gs_carry
                                       : gs_expPC + (gs_E ? 0 : 1) + gs_carry;
          uint64_t expY = sExpY & 0xfff;
          uint64_t ec = hf::bits(r.out, 63, 61);
          bool isNaNOut = ec == 7, isInfOut = ec == 6, isZeroOut = ec == 0;
          uint64_t e = expY;
          if (isZeroOut) e &= ~0xe00ull;
          if (isInfOut) e = (e & ~0x200ull) | 0xc00;
          if (isNaNOut) e |= 0xe00;
          u128 fr = isNaNOut ? ((u128)1 << 51) : isZeroOut ? 0 : (u128)gs_fract;
          r.out = (r.out & ((u128)1 << 64)) | ((u128)e << 52) | fr;
        }
        fd_res = r.out; fd_res_flags = r.flags;
        fd_cnt = normal ? (fd_buf_sqrt ? 26 : 18) : 1;
      }
      // output buffer
      bool nout_val = out_val;
      if (!t_fpu_valid || killed(fd_out_uop.br_mask) || kill) nout_val = false;
      fd_out_uop.br_mask = newMask(fd_out_uop.br_mask);
      if (outValid) {
        nds_val = false; fdChanged = true;
        nout_val = !ds_killed && !killed(ds_uop.br_mask) && !kill;
        fd_out_uop = ds_uop; fd_out_uop.br_mask = newMask(ds_uop.br_mask);
        fd_out_wdata = hf::sanitizeNaN_D(fd_res); fd_out_flags = fd_res_flags;
      }
      fd_buf_val = nbuf_val; fd_ds_val = nds_val; fd_ds_killed = nds_killed; fd_out_val = nout_val;
    }
    if (fdChanged) fdivRecalc();
    if (rst) { fd_buf_val = fd_ds_val = fd_out_val = 0; }
  }
};

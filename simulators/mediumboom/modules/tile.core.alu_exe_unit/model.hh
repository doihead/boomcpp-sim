#pragma once
#include "kernel/module.hh"
#include "ALUExeUnit_1_ports.hh"
#include "params.hh"
#include <cstring>
#include <cstddef>
#include <array>
// ALUExeUnit (tile.core.alu_exe_unit): ALUUnit + [PipelinedMulUnit if hasMul] + IntToFPUnit
// + BranchKillableQueue (queueEntries) flattened. Configuration in params.hh.
namespace aluexe {
typedef unsigned __int128 u128;
static inline uint64_t bit(uint64_t x, unsigned k) { return (x >> k) & 1; }
static inline uint64_t mask(unsigned w) { return w >= 64 ? ~0ull : ((1ull << w) - 1); }
static inline uint64_t rev64(uint64_t x) {
  x = ((x >> 1) & 0x5555555555555555ull) | ((x & 0x5555555555555555ull) << 1);
  x = ((x >> 2) & 0x3333333333333333ull) | ((x & 0x3333333333333333ull) << 2);
  x = ((x >> 4) & 0x0F0F0F0F0F0F0F0Full) | ((x & 0x0F0F0F0F0F0F0F0Full) << 4);
  return __builtin_bswap64(x);
}
static inline uint64_t rocket_alu(uint64_t dw, uint64_t fn, uint64_t in2, uint64_t in1) {
  uint64_t f3 = bit(fn, 3);
  uint64_t in2_inv = f3 ? ~in2 : in2;
  uint64_t adder = in1 + in2_inv + f3;
  uint64_t shin_hi = dw ? (in1 >> 32) : ((f3 & bit(in1, 31)) ? 0xFFFFFFFFull : 0);
  uint64_t shr = (shin_hi << 32) | (in1 & 0xFFFFFFFFull);
  bool srlike = fn == 5 || fn == 0xB || fn == 0x12 || fn == 0x13;
  uint64_t shin = srlike ? shr : rev64(shr);
  unsigned shamt = (unsigned)(((bit(in2, 5) & dw) << 5) | (in2 & 31));
  uint64_t sgn = f3 & bit(shin, 63);
  uint64_t so = shamt == 0 ? shin : ((shin >> shamt) | (sgn ? (~0ull << (64 - shamt)) : 0));
  uint64_t out;
  if (fn == 0xA || fn == 0) out = adder;
  else {
    out = 0;
    if (fn > 0xB && !bit(fn, 4))
      out |= (bit(in1, 63) == bit(in2, 63)) ? bit(adder, 63) : (bit(fn, 1) ? bit(in2, 63) : bit(in1, 63));
    if (fn == 4 || fn == 6 || fn == 0x19 || fn == 0x1A) out |= in1 ^ in2_inv;
    if (fn == 6 || fn == 7 || fn == 0x19 || fn == 0x18) out |= in1 & in2_inv;
    if (fn == 5 || fn == 0xB || fn == 0x13) out |= so;
    if (fn == 1) out |= rev64(so);
  }
  return dw ? out : (uint64_t)(int64_t)(int32_t)(uint32_t)out;
}
// INToRecFN core: returns recoded value; flags via ref.
static inline void int_to_raw(bool signedIn, uint64_t in, bool& sign, bool& isZero, uint64_t& sExp, uint64_t& sig) {
  sign = signedIn && (in >> 63);
  uint64_t a = sign ? (0 - in) : in;
  unsigned nd = 63;
  if (a >> 2) nd = __builtin_clzll(a);
  else nd = bit(a, 1) ? 62 : 63;
  sig = a << nd;
  isZero = !(sig >> 63);
  sExp = 0x80 | (~nd & 0x3F);
}
static inline bool rnd_up(uint64_t rm, bool sign, uint64_t g1, bool any) {
  return ((rm == 0 || rm == 4) && g1) || (((rm == 2 && sign) || (rm == 3 && !sign)) && any);
}
static inline uint64_t i2f_s(bool signedIn, uint64_t in, uint64_t rm, uint64_t& flags) {
  bool sign, isZero; uint64_t sExp, sig; int_to_raw(signedIn, in, sign, isZero, sExp, sig);
  uint64_t g1 = bit(sig, 39);
  bool rest = (sig & mask(39)) != 0;
  bool any = g1 || rest;
  uint64_t hi = sig >> 40;
  uint64_t rs;
  if (rnd_up(rm, sign, g1, any)) rs = ((hi + 1) & mask(26)) & ~(uint64_t)((rm == 0 && g1 && !rest) ? 1 : 0);
  else rs = hi | ((rm == 6 && any) ? 1 : 0);
  uint64_t e = ((sExp + ((rs >> 24) & 3) + 0x80) & ~(isZero ? 0x1C0ull : 0)) & 0x1FF;
  flags = (!isZero && any) ? 1 : 0;
  return ((uint64_t)sign << 32) | (e << 23) | (isZero ? 0 : (rs & mask(23)));
}
static inline u128 i2f_d(bool signedIn, uint64_t in, uint64_t rm, uint64_t& flags) {
  bool sign, isZero; uint64_t sExp, sig; int_to_raw(signedIn, in, sign, isZero, sExp, sig);
  uint64_t g1 = bit(sig, 10);
  bool rest = (sig & mask(10)) != 0;
  bool any = g1 || rest;
  uint64_t hi = sig >> 11;
  uint64_t rs;
  if (rnd_up(rm, sign, g1, any)) rs = ((hi + 1) & mask(55)) & ~(uint64_t)((rm == 0 && g1 && !rest) ? 1 : 0);
  else rs = hi | ((rm == 6 && any) ? 1 : 0);
  uint64_t e = ((sExp + ((rs >> 53) & 3) + 0x780) & ~(isZero ? 0xE00ull : 0)) & 0xFFF;
  flags = (!isZero && any) ? 1 : 0;
  return ((u128)sign << 64) | ((u128)e << 52) | (isZero ? 0 : (rs & mask(52)));
}
}  // namespace aluexe

struct ALUExeUnit_1Model : boomcpp::Module<ALUExeUnit_1Ports> {
  static constexpr unsigned NS = aluexe_params::numBypassStages, ML = aluexe_params::imulLatency;
  static constexpr unsigned QN = aluexe_params::queueEntries, RB = aluexe_params::robAddrSz;
  static constexpr bool HAS_MUL = aluexe_params::hasMul;
  typedef aluexe::u128 u128;
  struct Uop { uint64_t br_mask, rob_idx, pdst, bypassable, is_amo, uses_stq, dst_rtype; };
  struct BypassLane { uint64_t valid, pdst, dst_rtype; std::array<uint64_t, 2> data; };
  // The overlay is valid only if the last lane sits where NS contiguous BypassLanes put it (checked when present).
  template <class O> static constexpr bool lanes_contiguous() {
    if constexpr (requires { &O::io_bypass_2_valid; })
      return offsetof(O, io_bypass_2_valid) - offsetof(O, io_bypass_0_valid) == 2 * sizeof(BypassLane) &&
             offsetof(O, io_bypass_2_bits_data) - offsetof(O, io_bypass_2_valid) == offsetof(BypassLane, data);
    return offsetof(O, io_bypass_0_bits_data) - offsetof(O, io_bypass_0_valid) == offsetof(BypassLane, data);
  }
  // ALUUnit
  bool a_v[NS]; Uop a_u[NS]; bool a_rv[NS]; uint64_t a_d[NS];
  // PipelinedMulUnit
  bool m_v[ML]; Uop m_u[ML];
  bool m_in_v; uint64_t m_fn, m_dw, m_in1, m_in2; bool m_pv; uint64_t m_pb, m_ppb;
  // IntToFPUnit
  struct FUop { uint64_t uopc, br_mask, rob_idx, stq_idx, pdst, is_amo, uses_stq, dst_rtype, fp_val; };
  bool f_v[2]; FUop f_u[2]; bool f_dv; bool f_db, f_dpb;
  bool i_inv; uint64_t i_tag, i_wflags, i_rm, i_typ, i_in1; bool i_ov; u128 i_data; uint64_t i_exc;
  // queue
  bool q_val[QN]; FUop q_u[QN]; u128 q_data[QN]; uint64_t q_meta[QN];  // meta: flags<<(RB+1)|rob<<1|fv
  uint64_t q_enq, q_deq; bool q_mf;

  // evaluate temporaries
  uint64_t alu_out, alu_vin, mul_vin, f_vin;
  bool e_ival; FUop e_iu; u128 e_idata; uint64_t e_ifv, e_iflags;
  bool q_empty_t, q_full_t, q_dv_t;   // queue state as seen by evaluate() (pre-latch)
  bool q_do_enq, q_do_deq;            // decided in latch(): io_ll_fresp_ready is a latch-only input (written after the evaluation)

  void init() override { std::memset((void*)&a_v, 0, (char*)&q_do_deq - (char*)&a_v + sizeof(q_do_deq)); }

  static uint64_t imm_bits(uint64_t sel, uint64_t imm, uint64_t& i30_20, uint64_t& i19_12, uint64_t& i11,
                           uint64_t& i10_5, uint64_t& i4_1, uint64_t& i0) {
    using namespace aluexe;
    bool s3 = sel == 3, s4 = sel == 4;
    uint64_t b19 = bit(imm, 19);
    i30_20 = s3 ? ((imm >> 8) & 0x7FF) : (b19 ? 0x7FF : 0);
    i19_12 = (s3 || s4) ? (imm & 0xFF) : (b19 ? 0xFF : 0);
    i11 = !s3 && ((s4 || sel == 2) ? bit(imm, 8) : b19);
    i10_5 = s3 ? 0 : ((imm >> 14) & 31);
    i4_1 = s3 ? 0 : ((imm >> 9) & 31);
    i0 = (sel == 1 || sel == 0) && bit(imm, 8);
    return b19;
  }

  void evaluate() override {
    using namespace aluexe;
    auto& I = ports.in; auto& O = ports.out;
    const uint64_t misp = I.io_brupdate_b1_mispredict_mask, resv = I.io_brupdate_b1_resolve_mask;
    const uint64_t fu = I.io_req_bits_uop_fu_code;
    const uint64_t rs1 = I.io_req_bits_rs1_data[0], rs2 = I.io_req_bits_rs2_data[0];
    alu_vin = I.io_req_valid && (fu == 1 || fu == 2 || (fu == 0x20 && I.io_req_bits_uop_uopc != 0x6C));
    mul_vin = HAS_MUL && I.io_req_valid && bit(fu, 3);
    f_vin = I.io_req_valid && bit(fu, 8);

    // ---- ALUUnit ----
    uint64_t i30_20, i19_12, i11, i10_5, i4_1, i0;
    uint64_t sel = I.io_req_bits_uop_ctrl_imm_sel, imm = I.io_req_bits_uop_imm_packed;
    uint64_t b19 = imm_bits(sel, imm, i30_20, i19_12, i11, i10_5, i4_1, i0);
    uint64_t low31 = (i30_20 << 20) | (i19_12 << 12) | (i11 << 11) | (i10_5 << 6) | (i4_1 << 1) | i0;
    uint64_t pc = ((((I.io_get_ftq_pc_pc >> 6) << 6) | I.io_req_bits_uop_pc_lob) - (I.io_req_bits_uop_edge_inst << 1)) & mask(40);
    uint64_t op2 = I.io_req_bits_uop_ctrl_op2_sel, op1 = I.io_req_bits_uop_ctrl_op1_sel;
    uint64_t in2 = op2 == 1 ? ((b19 ? (~0ull << 31) : 0) | low31)
                 : op2 == 4 ? (I.io_req_bits_uop_prs1 & 31)
                 : op2 == 0 ? rs2
                 : (op2 == 3 ? (I.io_req_bits_uop_is_rvc ? 2 : 4) : 0);
    uint64_t in1 = op1 == 0 ? rs1 : op1 == 2 ? (bit(pc, 39) ? (pc | (~0ull << 40)) : pc) : 0;
    alu_out = I.io_req_bits_uop_uopc == 0x6D ? rs2 : rocket_alu(I.io_req_bits_uop_ctrl_fcn_dw, I.io_req_bits_uop_ctrl_op_fcn, in2, in1);

    bool ltu = rs1 < rs2;
    bool lt = ((bit(rs1, 63) == bit(rs2, 63)) && ltu) || (bit(rs1, 63) && !bit(rs2, 63));
    uint64_t bt = I.io_req_bits_uop_ctrl_br_type, pc_sel;
    switch (bt) {
      case 8: pc_sel = 2; break; case 7: pc_sel = 1; break; case 6: pc_sel = ltu; break;
      case 5: pc_sel = lt; break; case 4: pc_sel = rs1 >= rs2; break; case 3: pc_sel = !lt; break;
      case 2: pc_sel = rs1 == rs2; break; case 1: pc_sel = rs1 != rs2; break; default: pc_sel = 0;
    }
    bool nk = !I.io_req_bits_kill && (misp & I.io_req_bits_uop_br_mask) == 0;
    bool is_br = alu_vin && nk && I.io_req_bits_uop_is_br && !I.io_req_bits_uop_is_sfb;
    bool is_jalr = alu_vin && nk && I.io_req_bits_uop_is_jalr;
    bool bv = is_br || is_jalr;
    uint64_t toff = ((i30_20 & 1) << 20) | (low31 & mask(20));
    uint64_t jt = rs1 + (((i30_20 & 1) ? (~0ull << 20) : 0) | toff);
    uint64_t top = jt >> 39;
    uint64_t b39 = (top == 0 || top == mask(25)) ? bit(jt, 39) : !bit(jt, 38);
    uint64_t jalr_target = ((b39 << 39) | (jt & mask(39))) & 0xFFFFFFFFFEull;
    O.io_brinfo_uop_is_rvc = I.io_req_bits_uop_is_rvc;
    O.io_brinfo_uop_br_mask = I.io_req_bits_uop_br_mask;
    O.io_brinfo_uop_br_tag = I.io_req_bits_uop_br_tag;
    O.io_brinfo_uop_ftq_idx = I.io_req_bits_uop_ftq_idx;
    O.io_brinfo_uop_edge_inst = I.io_req_bits_uop_edge_inst;
    O.io_brinfo_uop_pc_lob = I.io_req_bits_uop_pc_lob;
    O.io_brinfo_uop_rob_idx = I.io_req_bits_uop_rob_idx;
    O.io_brinfo_uop_ldq_idx = I.io_req_bits_uop_ldq_idx;
    O.io_brinfo_uop_stq_idx = I.io_req_bits_uop_stq_idx;
    O.io_brinfo_uop_debug_fsrc = I.io_req_bits_uop_debug_fsrc;
    O.io_brinfo_valid = bv;
    O.io_brinfo_mispredict = pc_sel == 2
        ? (!I.io_get_ftq_pc_next_val || I.io_get_ftq_pc_next_pc != jalr_target || !I.io_get_ftq_pc_entry_cfi_idx_valid ||
           I.io_get_ftq_pc_entry_cfi_idx_bits !=
               (((I.io_req_bits_uop_pc_lob ^ (I.io_get_ftq_pc_entry_start_bank ? aluexe_params::bankBytes : 0)) >> 1) &
                (aluexe_params::fetchWidth - 1)))
        : (bv && (pc_sel == 1 ? !I.io_req_bits_uop_taken : (pc_sel == 0 && I.io_req_bits_uop_taken)));
    O.io_brinfo_taken = alu_vin && nk && (I.io_req_bits_uop_is_br || I.io_req_bits_uop_is_jalr || I.io_req_bits_uop_is_jal) && pc_sel != 0;
    O.io_brinfo_cfi_type = is_jalr ? 3 : (is_br ? 1 : 0);
    O.io_brinfo_pc_sel = pc_sel;
    O.io_brinfo_jalr_target = jalr_target;
    O.io_brinfo_target_offset = toff;

    // Bypass lanes: lane 0 is combinational, lanes 1..NS-1 are the registered ALU stages. The generated port
    // struct lays the lanes out contiguously with identical fields, so they are written through an overlay.
    BypassLane* bl = reinterpret_cast<BypassLane*>(&O.io_bypass_0_valid);
    bl[0] = {alu_vin, I.io_req_bits_uop_pdst, I.io_req_bits_uop_dst_rtype, {alu_out, 0}};
    for (unsigned i = 1; i < NS; ++i) bl[i] = {a_rv[i - 1], a_u[i - 1].pdst, a_u[i - 1].dst_rtype, {a_d[i - 1], 0}};

    bool arv = a_v[NS - 1] && (misp & a_u[NS - 1].br_mask) == 0;
    bool mrv = HAS_MUL && m_v[ML - 1] && (misp & m_u[ML - 1].br_mask) == 0;
    const bool alu_sel = arv || !HAS_MUL;
    const Uop& ru = alu_sel ? a_u[NS - 1] : m_u[ML - 1];
    O.io_iresp_valid = arv || mrv;
    O.io_iresp_bits_uop_rob_idx = ru.rob_idx;
    O.io_iresp_bits_uop_pdst = ru.pdst;
    O.io_iresp_bits_uop_bypassable = ru.bypassable;
    O.io_iresp_bits_uop_is_amo = ru.is_amo;
    O.io_iresp_bits_uop_uses_stq = ru.uses_stq;
    O.io_iresp_bits_uop_dst_rtype = ru.dst_rtype;
    O.io_iresp_bits_data = {alu_sel ? a_d[NS - 1] : m_ppb, 0};

    // ---- IntToFPUnit response ----
    e_ival = f_v[1] && (misp & f_u[1].br_mask) == 0;
    e_iu = f_u[1];
    e_iu.br_mask = f_u[1].br_mask & ~resv;
    if (f_dpb) e_idata = i_data;
    else {
      u128 d = i_data;
      e_idata = ((u128)0xFFF << 53) | ((u128)((uint64_t)(d >> 31) & 1) << 52) | ((u128)0xFFFFF << 32) |
                ((u128)((uint64_t)(d >> 32) & 1) << 31) | (u128)((uint64_t)d & mask(31));
    }
    e_ifv = i_ov; e_iflags = i_exc;

    // ---- queue ----
    bool ptr_match = q_enq == q_deq;
    bool empty = ptr_match && !q_mf;
    bool full = ptr_match && q_mf;
    unsigned dp = (unsigned)(q_deq < QN ? q_deq : 0);
    bool dv = q_val[dp];
    const FUop& du = q_u[dp];
    q_empty_t = empty; q_full_t = full; q_dv_t = dv;
    O.io_fu_types = (empty ? 0x100 : 0) | (HAS_MUL ? 0x8 : 0) | 0x3;
    O.io_ll_fresp_valid = empty ? e_ival : (dv && (misp & du.br_mask) == 0 && !I.io_req_bits_kill);
    const FUop& ou = empty ? e_iu : du;
    O.io_ll_fresp_bits_uop_uopc = ou.uopc;
    O.io_ll_fresp_bits_uop_br_mask = (empty ? e_iu.br_mask : du.br_mask) & ~resv;
    O.io_ll_fresp_bits_uop_rob_idx = ou.rob_idx;
    O.io_ll_fresp_bits_uop_stq_idx = ou.stq_idx;
    O.io_ll_fresp_bits_uop_pdst = ou.pdst;
    O.io_ll_fresp_bits_uop_is_amo = ou.is_amo;
    O.io_ll_fresp_bits_uop_uses_stq = ou.uses_stq;
    O.io_ll_fresp_bits_uop_dst_rtype = ou.dst_rtype;
    O.io_ll_fresp_bits_uop_fp_val = ou.fp_val;
    unsigned rp = (unsigned)(q_deq & mask(aluexe_params::queuePtrBits));
    u128 rdata = rp < QN ? q_data[rp] : 0; uint64_t rmeta = rp < QN ? q_meta[rp] : 0;
    u128 od = empty ? e_idata : rdata;
    O.io_ll_fresp_bits_data = {(uint64_t)od, (uint64_t)(od >> 64) & 1};
    O.io_ll_fresp_bits_predicated = 0;
    O.io_ll_fresp_bits_fflags_valid = empty ? e_ifv : (rmeta & 1);
    O.io_ll_fresp_bits_fflags_bits_uop_rob_idx = empty ? e_iu.rob_idx : ((rmeta >> 1) & mask(RB));
    O.io_ll_fresp_bits_fflags_bits_flags = empty ? e_iflags : ((rmeta >> (RB + 1)) & 31);
  }

  void latch() override {
    using namespace aluexe;
    auto& I = ports.in;
    const uint64_t misp = I.io_brupdate_b1_mispredict_mask, resv = I.io_brupdate_b1_resolve_mask;
    const bool rst = I.reset, kill = I.io_req_bits_kill;
    const uint64_t rs1 = I.io_req_bits_rs1_data[0], rs2 = I.io_req_bits_rs2_data[0];
    Uop nu{I.io_req_bits_uop_br_mask & ~resv, I.io_req_bits_uop_rob_idx, I.io_req_bits_uop_pdst,
           I.io_req_bits_uop_bypassable, I.io_req_bits_uop_is_amo, I.io_req_bits_uop_uses_stq,
           I.io_req_bits_uop_dst_rtype};
    // ALUUnit / MulUnit pipes
    auto adv = [&](bool* v, Uop* u, unsigned n, bool vin) {
      for (unsigned i = n - 1; i > 0; --i) {
        v[i] = !rst && v[i - 1] && (misp & u[i - 1].br_mask) == 0 && !kill;
        u[i] = u[i - 1]; u[i].br_mask = u[i - 1].br_mask & ~resv;
      }
      v[0] = !rst && vin && (misp & I.io_req_bits_uop_br_mask) == 0 && !kill;
      u[0] = nu;
    };
    adv(a_v, a_u, NS, alu_vin);
    for (unsigned i = NS - 1; i > 0; --i) { a_rv[i] = !rst && a_rv[i - 1]; a_d[i] = a_d[i - 1]; }
    a_rv[0] = !rst && alu_vin; a_d[0] = alu_out;
    if constexpr (HAS_MUL) {
    adv(m_v, m_u, ML, mul_vin);
    // PipelinedMultiplier
    if (m_pv) m_ppb = m_pb;
    if (m_in_v) {
      uint64_t f = m_fn;
      bool s1 = (f & 3) != 3, s2 = !bit(f, 1);
      u128 a = s1 ? (u128)(__int128)(int64_t)m_in1 : (u128)m_in1;
      u128 b = s2 ? (u128)(__int128)(int64_t)m_in2 : (u128)m_in2;
      u128 p = a * b;
      m_pb = (f & 3) ? (uint64_t)(p >> 64) : (m_dw ? (uint64_t)p : (uint64_t)(int64_t)(int32_t)(uint32_t)p);
    }
    if (mul_vin) { m_fn = I.io_req_bits_uop_ctrl_op_fcn; m_dw = I.io_req_bits_uop_ctrl_fcn_dw; m_in1 = rs1; m_in2 = rs2; }
    if (rst) { m_in_v = m_pv = false; } else { m_pv = m_in_v; m_in_v = mul_vin; }
    }

    // queue (uses evaluate temporaries computed from pre-latch IntToFP state); the dequeue ready (the FpPipeline's
    // from_int_ready) is read here: no output depends on it, so it is written after this unit's evaluation (vgen_sched.py)
    {
      const bool deq_ready = I.io_ll_fresp_ready;
      q_do_deq = !q_empty_t && (deq_ready || !q_dv_t);
      q_do_enq = !(q_empty_t && deq_ready) && !q_full_t && e_ival;
      bool nv[QN];
      for (unsigned k = 0; k < QN; ++k) {
        bool en = q_do_enq && q_enq == k;
        nv[k] = !(q_do_deq && q_deq == k) && (en || (q_val[k] && (misp & q_u[k].br_mask) == 0 && !kill));
        if (en) { q_u[k] = e_iu; /* br_mask = enq.br_mask & ~resolve; e_iu.br_mask already has &~resv */ }
        else q_u[k].br_mask = (q_val[k] ? ~resv : ~0ull) & q_u[k].br_mask;
      }
      if (q_do_enq) {
        unsigned k = (unsigned)q_enq;
        if (k < QN) { q_data[k] = e_idata; q_meta[k] = (e_iflags << (RB + 1)) | (e_iu.rob_idx << 1) | e_ifv; }
      }
      if (rst) { for (auto& v : q_val) v = false; q_enq = q_deq = 0; q_mf = false; }
      else {
        for (unsigned k = 0; k < QN; ++k) q_val[k] = nv[k];
        bool de = q_do_enq, dd = q_do_deq;
        const uint64_t pm = mask(aluexe_params::queuePtrBits);
        if (de) q_enq = q_enq == QN - 1 ? 0 : (q_enq + 1) & pm;
        if (dd) q_deq = q_deq == QN - 1 ? 0 : (q_deq + 1) & pm;
        if (de != dd) q_mf = de;
      }
    }

    // IntToFPUnit
    uint64_t u = I.io_req_bits_uop_uopc;
    auto b = [&](unsigned k) { return (bool)bit(u, k); };
    bool T3 = b(0) && b(2) && !b(4) && !b(5) && b(6);
    bool T14 = !b(1) && b(4) && !b(5) && b(6);
    bool T22 = b(0) && b(2) && b(4) && !b(5) && b(6);
    bool T27 = b(1) && !b(2) && b(3) && b(4) && !b(5) && b(6);
    bool T28 = !b(0) && !b(1) && b(2) && b(3) && b(4) && !b(5) && b(6);
    bool T31 = !b(0) && !b(1) && !b(3) && !b(4) && b(5) && b(6);
    bool T32 = !b(2) && !b(3) && !b(4) && b(5) && b(6);
    bool T33 = b(0) && !b(2) && !b(3) && !b(4) && b(5) && b(6);
    bool T34 = b(1) && !b(2) && !b(3) && !b(4) && b(5) && b(6);
    bool tagIn = T3 || (b(1) && b(2) && !b(3) && !b(4) && !b(5) && b(6)) || (b(0) && !b(1) && b(3) && !b(4) && !b(5) && b(6)) ||
                 (!b(0) && b(1) && !b(2) && b(3) && !b(5) && b(6)) || (b(0) && !b(1) && !b(3) && b(4) && !b(5) && b(6)) ||
                 (b(0) && b(1) && !b(2) && b(4) && !b(5) && b(6)) || T28 || T33 || T34 ||
                 (!b(0) && !b(1) && b(2) && !b(3) && !b(4) && b(5) && b(6));
    bool tagOut = (!b(0) && !b(1) && b(2) && !b(3) && !b(4) && b(6)) || (b(0) && !b(1) && b(2) && !b(3) && !b(5) && b(6)) || T3 ||
                  (b(0) && b(3) && !b(4) && !b(5) && b(6)) || (b(0) && !b(2) && !b(3) && b(4) && !b(5) && b(6)) || T27 || T28 || T33 || T34;
    bool wflags = (b(1) && b(3) && !b(5) && b(6)) || (b(2) && b(3) && !b(5) && b(6)) || T14 || T22 || T31 || T32;

    // IntToFP stage 2 (from in_pipe)
    if (i_inv) {
      uint64_t D = (bit(i_tag, 0) ? 0 : 0xFFFFFFFF00000000ull) | i_in1;
      if (i_wflags) {
        bool sIn = !bit(i_typ, 0);
        uint64_t iv = bit(i_typ, 1) ? i_in1 : ((sIn && bit(i_in1, 31)) ? (0xFFFFFFFF00000000ull | (i_in1 & 0xFFFFFFFFull)) : (i_in1 & 0xFFFFFFFFull));
        uint64_t fd, fs;
        u128 dd = i2f_d(sIn, iv, i_rm, fd);
        if (((uint64_t)(dd >> 61) & 7) == 7) dd &= (((u128)0x1EFEFFFFFFFFFFFFFull) | ((u128)1 << 64));
        if (bit(i_tag, 0)) { i_data = dd; i_exc = fd; }
        else {
          uint64_t s = i2f_s(sIn, iv, i_rm, fs);
          i_data = ((dd >> 33) << 33) | (u128)s; i_exc = fs;
        }
      } else {
        bool isZ = ((D >> 52) & 0x7FF) == 0;
        uint64_t f52 = D & mask(52);
        unsigned nd = (D & (mask(50) << 2)) ? (unsigned)(__builtin_clzll(f52) - 12) : (bit(D, 1) ? 50 : 51);
        uint64_t adj = ((isZ ? (0xFC0 | (~(uint64_t)nd & 0x3F)) : ((D >> 52) & 0x7FF)) + (0x400 | (isZ ? 2 : 1))) & 0xFFF;
        uint64_t osig = isZ ? (((f52 << nd) & mask(51)) << 1) : f52;
        uint64_t T4 = (isZ && f52 == 0) ? 0 : (adj >> 9) & 7;
        uint64_t G = (T4 & 1) | ((((adj >> 10) & 3) == 3) && f52 != 0);
        bool isZ1 = ((D >> 23) & 0xFF) == 0;
        uint64_t f23 = D & mask(23);
        unsigned nd1 = (D & (mask(22) << 1)) ? (unsigned)(__builtin_clzll(f23) - 41) : 22;
        uint64_t adj9 = ((isZ1 ? (0x1E0 | (~(uint64_t)nd1 & 0x1F)) : ((D >> 23) & 0xFF)) + (0x80 | (isZ1 ? 2 : 1))) & 0x1FF;
        uint64_t T13 = (isZ1 && f23 == 0) ? 0 : (adj9 >> 6) & 7;
        u128 low61;
        if (((T4 >> 1) & 3) == 3 && G) {
          uint64_t sig20 = (osig >> 32) & mask(20);
          uint64_t x = 0;
          x = (sig20 == mask(20) ? 1ull : 0ull);
          x = (x << 7) | ((adj >> 1) & 0x7F);
          x = (x << 1) | ((T13 >> 2) & 1);
          x = (x << 20) | sig20;
          x = (x << 1) | bit(D, 31);
          x = (x << 1) | ((T13 >> 1) & 1);
          x = (x << 1) | ((T13 & 1) | ((((adj9 >> 7) & 3) == 3) && f23 != 0));
          x = (x << 6) | (adj9 & 63);
          x = (x << 23) | (isZ1 ? (((f23 << nd1) & mask(22)) << 1) : f23);
          low61 = x;
        } else {
          low61 = ((u128)(adj & 0x1FF) << 52) | osig;
        }
        i_data = ((u128)bit(D, 63) << 64) | ((u128)((T4 >> 1) & 3) << 62) | ((u128)G << 61) | low61;
        i_exc = 0;
      }
    }
    if (f_vin) {
      i_tag = tagIn; i_wflags = wflags;
      uint64_t rm = I.io_req_bits_uop_imm_packed & 7;
      i_rm = rm == 7 ? I.io_fcsr_rm : rm;
      i_typ = (I.io_req_bits_uop_imm_packed >> 8) & 3;
      i_in1 = rs1;
    }
    if (f_dv) f_dpb = f_db;
    if (f_vin) f_db = tagOut;
    {
      bool v0 = f_vin && (misp & I.io_req_bits_uop_br_mask) == 0 && !kill;
      bool v1 = f_v[0] && (misp & f_u[0].br_mask) == 0 && !kill;
      FUop n0{I.io_req_bits_uop_uopc, I.io_req_bits_uop_br_mask & ~resv, I.io_req_bits_uop_rob_idx,
              I.io_req_bits_uop_stq_idx, I.io_req_bits_uop_pdst, I.io_req_bits_uop_is_amo,
              I.io_req_bits_uop_uses_stq, I.io_req_bits_uop_dst_rtype, I.io_req_bits_uop_fp_val};
      f_u[1] = f_u[0]; f_u[1].br_mask = f_u[0].br_mask & ~resv;
      f_u[0] = n0;
      if (rst) { f_v[0] = f_v[1] = false; f_dv = false; i_inv = i_ov = false; }
      else { f_v[1] = v1; f_v[0] = v0; f_dv = f_vin; i_ov = i_inv; i_inv = f_vin; }
    }
  }
};
static_assert(ALUExeUnit_1Model::lanes_contiguous<decltype(ALUExeUnit_1Ports::out)>());

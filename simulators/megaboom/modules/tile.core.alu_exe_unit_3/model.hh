#pragma once
#include <cstddef>
#include <type_traits>
#include <utility>
#include "kernel/module.hh"
#include "kernel/exe_memo.hh"
#include "ALUExeUnit_5_ports.hh"

// ---- configuration (MediumBoomV3 "mega"); everything else derives from these ----
namespace alu5_params {
constexpr unsigned maxBrCount = 20;        // -> br_mask width, br_tag width
constexpr unsigned numRobEntries = 128;    // -> rob_idx width
constexpr unsigned ftqEntries = 40;        // -> ftq_idx width
constexpr unsigned numLdqEntries = 32;     // -> ldq_idx width
constexpr unsigned numStqEntries = 32;     // -> stq_idx width
constexpr unsigned xLen = 64;
// exe-unit instance flags (execution-units.scala: hasJmpUnit = is_nth(0), hasCSR = is_nth(1))
constexpr bool hasJmpUnit = false;
constexpr bool hasCSR = false;
constexpr unsigned log2Up(unsigned n) { unsigned r = 0; while ((1u << r) < n) ++r; return r ? r : 1; }
constexpr uint64_t mask(unsigned w) { return w >= 64 ? ~0ULL : ((1ULL << w) - 1); }
constexpr uint64_t brMaskBits = mask(maxBrCount);
constexpr uint64_t robIdxBits = mask(log2Up(numRobEntries));
// FU type codes (consts.scala)
constexpr unsigned FU_CSR_bit = 5;
}

struct ALUExeUnit_5Model : boomcpp::Module<ALUExeUnit_5Ports> {
  static constexpr bool kHasCSR = alu5_params::hasCSR;
  typedef unsigned __int128 u128;
  typedef __int128 s128;
  // ALUUnit (1 stage)
  bool a_val;      // r_valids(0)
  uint64_t a_data; // r_data(0)
  uint64_t a_csr_cmd, a_imm, a_rob, a_pdst, a_byp, a_amo, a_stq, a_rtype, a_brmask;
  // DivUnit r_uop
  uint64_t d_rob, d_pdst, d_byp, d_amo, d_stq, d_rtype, d_brmask;
  // MulDiv
  uint8_t state;
  uint64_t req_dw;
  uint8_t count;
  bool neg_out, isHi, resHi;
  u128 divisor;   // 65 bits
  u128 rem_lo;    // remainder: 130 bits -> rem_lo low 128, rem_hi bits 129:128
  uint64_t rem_hi;

  // temporaries
  bool t_alu_req, t_div_fire, t_do_kill, t_alu_resp_valid, t_div_resp_valid_raw;
  uint64_t t_alu_out;

  enum { s_ready, s_neg_inputs, s_mul, s_div, s_dummy, s_neg_output, s_done_mul, s_done_div };

  void init() override {
    memo_.init();
    a_val = false; a_data = 0; a_csr_cmd = a_imm = a_rob = a_pdst = a_byp = a_amo = a_stq = a_rtype = a_brmask = 0;
    d_rob = d_pdst = d_byp = d_amo = d_stq = d_rtype = d_brmask = 0;
    state = 0; req_dw = 0; count = 0; neg_out = isHi = resHi = false; divisor = 0; rem_lo = 0; rem_hi = 0;
  }

  static uint64_t immgen(uint64_t ip, uint64_t isel) {
    uint64_t sign = (ip >> 19) & 1;
    bool U = isel == 3, J = isel == 4, B = isel == 2, S = isel == 1, I = isel == 0;
    uint64_t i30_20 = U ? ((ip >> 8) & 0x7FF) : (sign ? 0x7FF : 0);
    uint64_t i19_12 = (U || J) ? (ip & 0xFF) : (sign ? 0xFF : 0);
    uint64_t i11 = U ? 0 : ((J || B) ? ((ip >> 8) & 1) : sign);
    uint64_t i10_5 = U ? 0 : ((ip >> 14) & 0x1F);
    uint64_t i4_1 = U ? 0 : ((ip >> 9) & 0x1F);
    uint64_t i0 = (S || I) ? ((ip >> 8) & 1) : 0;
    return (sign << 31) | (i30_20 << 20) | (i19_12 << 12) | (i11 << 11) | (i10_5 << 6) | (i4_1 << 1) | i0;
  }

  static uint64_t rev64(uint64_t x) {
    x = ((x >> 1) & 0x5555555555555555ULL) | ((x & 0x5555555555555555ULL) << 1);
    x = ((x >> 2) & 0x3333333333333333ULL) | ((x & 0x3333333333333333ULL) << 2);
    x = ((x >> 4) & 0x0F0F0F0F0F0F0F0FULL) | ((x & 0x0F0F0F0F0F0F0F0FULL) << 4);
    return __builtin_bswap64(x);
  }

  static uint64_t alu(uint64_t in1, uint64_t in2, uint64_t fn, uint64_t dw) {
    bool sub = (fn >> 3) & 1;
    uint64_t in2_inv = sub ? ~in2 : in2;
    uint64_t x = in1 ^ in2_inv, a = in1 & in2_inv;
    uint64_t adder = in1 + in2_inv + (sub ? 1 : 0);
    bool s1 = in1 >> 63, s2 = in2 >> 63;
    bool slt = (s1 == s2) ? (adder >> 63) : (((fn >> 1) & 1) ? s2 : s1);
    bool cmp = (fn & 1) ^ (!((fn >> 3) & 1) ? (x == 0) : slt);
    uint64_t shin_hi = dw ? (in1 >> 32) : ((sub && ((in1 >> 31) & 1)) ? 0xFFFFFFFFULL : 0);
    unsigned shamt = (in2 & 0x1F) | ((dw ? (in2 >> 5) & 1 : 0) << 5);
    uint64_t shin_r = (shin_hi << 32) | (in1 & 0xFFFFFFFFULL);
    bool isR = (fn == 5 || fn == 11);
    uint64_t shin = isR ? shin_r : rev64(shin_r);
    bool fillb = sub && (shin >> 63);
    uint64_t shout_r = (uint64_t)((int64_t)shin >> shamt);
    if (!fillb) shout_r = shin >> shamt;
    uint64_t shout = (isR ? shout_r : 0) | (fn == 1 ? rev64(shout_r) : 0);
    uint64_t logic = ((fn == 4 || fn == 6) ? x : 0) | ((fn == 6 || fn == 7) ? a : 0);
    bool isCmp = fn >= 12;
    uint64_t sl = ((isCmp && cmp) ? 1 : 0) | logic | shout;
    uint64_t out = (fn == 0 || fn == 10) ? adder : sl;
    if (!dw) out = (uint64_t)(int64_t)(int32_t)(uint32_t)out;
    return out;
  }

  // MulDiv decode
  static void decode(uint64_t fn, bool& cmdMul, bool& cmdHi, bool& lS, bool& rS) {
    switch (fn & 7) {
      case 0: cmdMul = 1; cmdHi = 0; lS = 0; rS = 0; break;
      case 1: cmdMul = 1; cmdHi = 1; lS = 1; rS = 1; break;
      case 2: cmdMul = 1; cmdHi = 1; lS = 1; rS = 0; break;
      case 3: cmdMul = 1; cmdHi = 1; lS = 0; rS = 0; break;
      case 4: cmdMul = 0; cmdHi = 0; lS = 1; rS = 1; break;
      case 5: cmdMul = 0; cmdHi = 0; lS = 0; rS = 0; break;
      case 6: cmdMul = 0; cmdHi = 1; lS = 1; rS = 1; break;
      default: cmdMul = 0; cmdHi = 1; lS = 0; rS = 0; break;
    }
  }

  uint64_t md_result() const {
    // resHi ? remainder(128,65) : remainder(63,0)
    return resHi ? (uint64_t)(rem_lo >> 65) : (uint64_t)rem_lo;
  }

  // ---- idle-lane evaluation memo (iteration 68, kernel/exe_memo.hh): with the null uop on the lane (valid 0, fu_code 0,
  // br_mask 0) nothing fires, so the kill / branch-update inputs cannot change an output, and once the pipeline has
  // drained (1 edge with that same request) the latch leaves every output-relevant state word unchanged: the
  // outputs are those of the last full evaluation.  Request changes are detected through register read's per-lane write
  // generation (bind_req_gen).  The check build runs the full evaluation on every skipped cycle and aborts if a byte
  // would differ. ----
  using In = std::remove_reference_t<decltype(std::declval<ALUExeUnit_5Ports&>().in)>;
  static constexpr size_t REQ_OFF = offsetof(In, io_req_valid), REQ_END = offsetof(In, io_req_bits_rs2_data) + sizeof(In::io_req_bits_rs2_data);
  static_assert(offsetof(In, reset) < REQ_OFF && offsetof(In, io_req_bits_kill) == REQ_END, "request words: every input but reset, kill and the branch update");
  boomcpp::ExeMemo memo_;
  void bind_req_gen(const uint64_t* g) { memo_.gen = g; }
  const void* req_words() const { return reinterpret_cast<const uint8_t*>(&ports.in) + REQ_OFF; }
  bool null_req() const { return !ports.in.io_req_valid && ports.in.io_req_bits_uop_fu_code == 0 && ports.in.io_req_bits_uop_br_mask == 0; }
  void evaluate() override {
    if (memo_.fast(req_words(), REQ_END - REQ_OFF)) {
      // the one temporary that depends on the per-pass inputs under a null request (no divider request fires, so the full
      // evaluation computes exactly this); latch() reads it only while the divider is busy
      t_do_kill = ((ports.in.io_brupdate_b1_mispredict_mask & d_brmask) != 0) || ports.in.io_req_bits_kill;
#ifndef BOOMCPP_TRUST_SCHEDULE
      boomcpp::exe_memo_verify(*this, [&] { evaluate_full(); }, "alu_exe_unit_3");
#endif
      return;
    }
    evaluate_full();
    memo_.after_full(req_words(), REQ_END - REQ_OFF, null_req());
  }
  void evaluate_full() {
    auto& i = ports.in; auto& o = ports.out;
    uint64_t fu = i.io_req_bits_uop_fu_code;
    t_alu_req = i.io_req_valid && (fu == 1 || fu == 2 || (fu == 0x20 && i.io_req_bits_uop_uopc != 0x6C));
    bool killed_br = (i.io_brupdate_b1_mispredict_mask & i.io_req_bits_uop_br_mask) != 0;
    bool killed = i.io_req_bits_kill || killed_br;

    // ALU
    uint64_t imm = immgen(i.io_req_bits_uop_imm_packed, i.io_req_bits_uop_ctrl_imm_sel);
    uint64_t rs1 = i.io_req_bits_rs1_data[0], rs2 = i.io_req_bits_rs2_data[0];
    uint64_t op1 = i.io_req_bits_uop_ctrl_op1_sel == 0 ? rs1 : 0;
    uint64_t s2 = i.io_req_bits_uop_ctrl_op2_sel, op2;
    if (s2 == 1) op2 = (uint64_t)(int64_t)(int32_t)(uint32_t)imm;
    else if (s2 == 4) op2 = i.io_req_bits_uop_prs1 & 0x1F;
    else if (s2 == 0) op2 = rs2;
    else if (s2 == 3) op2 = i.io_req_bits_uop_is_rvc ? 2 : 4;
    else op2 = 0;
    uint64_t aout = alu(op1, op2, i.io_req_bits_uop_ctrl_op_fcn, i.io_req_bits_uop_ctrl_fcn_dw);
    t_alu_out = (i.io_req_bits_uop_uopc == 109) ? rs2 : aout;

    // branch
    bool br_eq = rs1 == rs2;
    bool br_ltu = rs1 < rs2;
    bool r1s = rs1 >> 63, r2s = rs2 >> 63;
    bool br_lt = (!(r1s ^ r2s) && br_ltu) || (r1s && !r2s);
    uint64_t pc_sel = 0;
    switch (i.io_req_bits_uop_ctrl_br_type) {
      case 1: pc_sel = !br_eq; break;
      case 2: pc_sel = br_eq; break;
      case 3: pc_sel = !br_lt; break;
      case 4: pc_sel = !br_ltu; break;
      case 5: pc_sel = br_lt; break;
      case 6: pc_sel = br_ltu; break;
      case 7: pc_sel = 1; break;
      case 8: pc_sel = 2; break;
      default: pc_sel = 0;
    }
    bool av = t_alu_req && !killed;
    bool is_taken = av && (i.io_req_bits_uop_is_br || i.io_req_bits_uop_is_jalr || i.io_req_bits_uop_is_jal) && pc_sel != 0;
    bool is_br = av && i.io_req_bits_uop_is_br && !i.io_req_bits_uop_is_sfb;
    bool is_jalr = av && i.io_req_bits_uop_is_jalr;
    bool mispredict = false;
    if (is_br || is_jalr) {
      if (pc_sel == 0) mispredict = i.io_req_bits_uop_taken;
      if (pc_sel == 1) mispredict = !i.io_req_bits_uop_taken;
    }
    o.io_brinfo_uop_is_rvc = i.io_req_bits_uop_is_rvc;
    o.io_brinfo_uop_br_mask = i.io_req_bits_uop_br_mask;
    o.io_brinfo_uop_br_tag = i.io_req_bits_uop_br_tag;
    o.io_brinfo_uop_ftq_idx = i.io_req_bits_uop_ftq_idx;
    o.io_brinfo_uop_edge_inst = i.io_req_bits_uop_edge_inst;
    o.io_brinfo_uop_pc_lob = i.io_req_bits_uop_pc_lob;
    o.io_brinfo_uop_rob_idx = i.io_req_bits_uop_rob_idx;
    o.io_brinfo_uop_ldq_idx = i.io_req_bits_uop_ldq_idx;
    o.io_brinfo_uop_stq_idx = i.io_req_bits_uop_stq_idx;
    o.io_brinfo_uop_debug_fsrc = i.io_req_bits_uop_debug_fsrc;
    o.io_brinfo_valid = is_br || is_jalr;
    o.io_brinfo_mispredict = mispredict;
    o.io_brinfo_taken = is_taken;
    o.io_brinfo_cfi_type = is_jalr ? 3 : (is_br ? 1 : 0);
    o.io_brinfo_pc_sel = pc_sel;
    o.io_brinfo_target_offset = imm & 0x1FFFFF;

    o.io_bypass_0_valid = t_alu_req;
    o.io_bypass_0_bits_uop_pdst = i.io_req_bits_uop_pdst;
    o.io_bypass_0_bits_uop_dst_rtype = i.io_req_bits_uop_dst_rtype;
    o.io_bypass_0_bits_data[0] = t_alu_out; o.io_bypass_0_bits_data[1] = 0;

    t_alu_resp_valid = a_val && !((i.io_brupdate_b1_mispredict_mask & a_brmask) != 0);

    // Div
    bool d_ready = state == s_ready;
    bool dreq_valid = i.io_req_valid && ((fu >> 4) & 1);
    bool fire = dreq_valid && d_ready;
    t_do_kill = fire ? killed : (((i.io_brupdate_b1_mispredict_mask & d_brmask) != 0) || i.io_req_bits_kill);
    t_div_fire = dreq_valid && !t_do_kill && d_ready;
    t_div_resp_valid_raw = state == s_done_mul || state == s_done_div;
    bool div_resp_valid = t_div_resp_valid_raw && !t_do_kill;
    bool div_busy = !d_ready || dreq_valid;
    o.io_fu_types = ((kHasCSR ? 1 : 0) << alu5_params::FU_CSR_bit) | ((div_busy ? 0 : 1) << 4) | 1;
    o.io_perf_div_busy = div_busy;

    uint64_t res = md_result();
    bool halfW = req_dw == 0;
    bool outMul = (state & 1) == 0;
    uint64_t lo = (halfW && outMul) ? (res >> 32) & 0xFFFFFFFFULL : res & 0xFFFFFFFFULL;
    uint64_t hi = halfW ? (((lo >> 31) & 1) ? 0xFFFFFFFFULL : 0) : (res >> 32);
    uint64_t ddata = (hi << 32) | lo;

    bool A = t_alu_resp_valid;
    o.io_iresp_valid = A || div_resp_valid;
    if constexpr (kHasCSR) emit_csr(o);
    o.io_iresp_bits_uop_rob_idx = A ? a_rob : d_rob;
    o.io_iresp_bits_uop_pdst = A ? a_pdst : d_pdst;
    o.io_iresp_bits_uop_bypassable = A ? a_byp : d_byp;
    o.io_iresp_bits_uop_is_amo = A ? a_amo : d_amo;
    o.io_iresp_bits_uop_uses_stq = A ? a_stq : d_stq;
    o.io_iresp_bits_uop_dst_rtype = A ? a_rtype : d_rtype;
    o.io_iresp_bits_data[0] = A ? a_data : ddata; o.io_iresp_bits_data[1] = 0;
  }

  template <class O> void emit_csr(O& o) const {
    if constexpr (requires { o.io_iresp_bits_uop_csr_addr; }) {
      o.io_iresp_bits_uop_ctrl_csr_cmd = a_csr_cmd;
      o.io_iresp_bits_uop_csr_addr = (a_imm >> 8) & 0xFFF;
    }
  }

  static unsigned log2f(uint64_t x) { return x ? 63 - __builtin_clzll(x) : 0; }

  void latch() override {
    auto& i = ports.in;
    const bool was_ready = state == s_ready;   // idle divider: this edge changes no output-relevant state under a null request (exe_memo)
    uint64_t mm = i.io_brupdate_b1_mispredict_mask, rm = i.io_brupdate_b1_resolve_mask;
    bool killed_br = (mm & i.io_req_bits_uop_br_mask) != 0;
    bool reset = i.reset;

    // ALU pipe
    bool nval = t_alu_req && !killed_br && !i.io_req_bits_kill;
    a_val = reset ? false : nval;
    a_data = t_alu_out;
    a_csr_cmd = i.io_req_bits_uop_ctrl_csr_cmd; a_imm = i.io_req_bits_uop_imm_packed;
    a_rob = i.io_req_bits_uop_rob_idx; a_pdst = i.io_req_bits_uop_pdst; a_byp = i.io_req_bits_uop_bypassable;
    a_amo = i.io_req_bits_uop_is_amo; a_stq = i.io_req_bits_uop_uses_stq; a_rtype = i.io_req_bits_uop_dst_rtype;
    a_brmask = i.io_req_bits_uop_br_mask & ~rm & alu5_params::brMaskBits;

    // Div r_uop
    bool d_ready = state == s_ready;
    bool dreq_valid = i.io_req_valid && ((i.io_req_bits_uop_fu_code >> 4) & 1);
    if (dreq_valid && d_ready) {
      d_rob = i.io_req_bits_uop_rob_idx; d_pdst = i.io_req_bits_uop_pdst; d_byp = i.io_req_bits_uop_bypassable;
      d_amo = i.io_req_bits_uop_is_amo; d_stq = i.io_req_bits_uop_uses_stq; d_rtype = i.io_req_bits_uop_dst_rtype;
      d_brmask = i.io_req_bits_uop_br_mask & ~rm;
    } else {
      d_brmask = d_brmask & ~rm;
    }

    // MulDiv
    const int w = 64;
    u128 M65 = ((u128)1 << 65) - 1;
    uint8_t n_state = state; uint8_t n_count = count;
    bool n_neg_out = neg_out, n_isHi = isHi, n_resHi = resHi;
    u128 n_divisor = divisor, n_rem_lo = rem_lo; uint64_t n_rem_hi = rem_hi;
    // remainder(128,64)
    u128 rem_128_64 = (rem_lo >> 64) | ((u128)(rem_hi & 1) << 64);
    u128 subtractor = (rem_128_64 - divisor) & M65;
    uint64_t result = md_result();
    uint64_t neg_res = (uint64_t)0 - result;

    if (state == s_neg_inputs) {
      if ((rem_lo >> 63) & 1) { n_rem_lo = neg_res; n_rem_hi = 0; }
      if ((divisor >> 63) & 1) n_divisor = subtractor;
      n_state = s_div;
    }
    if (state == s_neg_output) {
      n_rem_lo = neg_res; n_rem_hi = 0;
      n_state = s_done_div; n_resHi = false;
    }
    if (state == s_mul) {
      // mulReg = Cat(remainder(129,65), remainder(63,0)) : 129 bits
      u128 r129_65 = (rem_lo >> 65) | ((u128)(rem_hi & 3) << 63); // 65 bits
      bool mplierSign = (rem_lo >> 64) & 1;
      uint64_t mplier = (uint64_t)rem_lo;
      // accum = mulReg(128,64) = r129_65 (65 bits) signed
      s128 accum = (s128)(r129_65 << 63) >> 63;
      s128 mpcand = (s128)(divisor << 63) >> 63;
      int two = (int)((mplierSign ? 2 : 0) | (mplier & 1));
      s128 m = (two & 2) ? (two - 4) : two;
      s128 prod = m * mpcand + accum; // 67-bit wrap irrelevant for kept bits
      // nextMulReg = Cat(prod(66:0), mplier(63,1)) ; nextMulReg1 = Cat(nextMulReg(128,64), nextMulReg(63,0))
      uint64_t lo64 = (mplier >> 1) | ((uint64_t)prod << 63);
      u128 hi65 = ((u128)prod >> 1) & M65;
      bool nms = count == 62 && neg_out;
      // remainder := Cat(hi65, nms, lo64)
      n_rem_lo = (u128)lo64 | ((u128)(nms ? 1 : 0) << 64) | (hi65 << 65);
      n_rem_hi = (uint64_t)(hi65 >> 63) & 3;
      n_count = (count + 1) & 0x7F;
      if (count == 63) { n_state = s_done_mul; n_resHi = isHi; }
    }
    if (state == s_div) {
      bool less = (subtractor >> 64) & 1;
      uint64_t top = less ? (uint64_t)(rem_lo >> 64) : (uint64_t)subtractor;
      // Cat(top(64b), rem(63,0), !less) 129 bits
      uint64_t lo = (uint64_t)rem_lo;
      n_rem_lo = ((u128)(lo << 1) | (less ? 0 : 1)) | ((u128)((top << 1) | (lo >> 63)) << 64);
      n_rem_hi = top >> 63;
      if (count == 64) {
        n_state = neg_out ? s_neg_output : s_done_div;
        n_resHi = isHi;
      }
      n_count = (count + 1) & 0x7F;
      bool divby0 = count == 0 && !((subtractor >> 64) & 1);
      unsigned divisorMSB = log2f((uint64_t)divisor);
      unsigned dividendMSB = log2f((uint64_t)rem_lo);
      unsigned eOutPos = (~(dividendMSB - divisorMSB)) & 63;
      bool eOut = count == 0 && !divby0 && eOutPos >= 1;
      if (eOut) {
        // remainder(63,0) << eOutPos, truncated to 130 bits
        u128 v = (u128)(uint64_t)rem_lo << eOutPos;
        n_rem_lo = v; n_rem_hi = 0;
        n_count = eOutPos;
      }
      if (divby0 && !isHi) n_neg_out = false;
    }
    bool resp_fire = t_div_resp_valid_raw && !t_alu_resp_valid;
    if (resp_fire || t_do_kill) n_state = s_ready;
    if (t_div_fire) {
      bool cmdMul, cmdHi, lS, rS;
      decode(i.io_req_bits_uop_ctrl_op_fcn, cmdMul, cmdHi, lS, rS);
      bool halfW = i.io_req_bits_uop_ctrl_fcn_dw == 0;
      uint64_t in1 = i.io_req_bits_rs1_data[0], in2 = i.io_req_bits_rs2_data[0];
      auto sext = [&](uint64_t x, bool sg, bool& sign) {
        sign = sg && (halfW ? ((x >> 31) & 1) : ((x >> 63) & 1));
        uint64_t hi = halfW ? (sign ? 0xFFFFFFFFULL : 0) : (x >> 32);
        return (hi << 32) | (x & 0xFFFFFFFFULL);
      };
      bool lsign, rsign;
      uint64_t lhs = sext(in1, lS, lsign), rhs = sext(in2, rS, rsign);
      n_state = cmdMul ? s_mul : ((lsign || rsign) ? s_neg_inputs : s_div);
      n_isHi = cmdHi; n_resHi = false;
      n_count = (cmdMul && halfW) ? 32 : 0;
      n_neg_out = cmdHi ? lsign : (lsign != rsign);
      n_divisor = (u128)rhs | ((u128)(rsign ? 1 : 0) << 64);
      n_rem_lo = lhs; n_rem_hi = 0;
      req_dw = i.io_req_bits_uop_ctrl_fcn_dw;
    }
    if (reset) n_state = s_ready;
    state = n_state; count = n_count; neg_out = n_neg_out; isHi = n_isHi; resHi = n_resHi;
    divisor = n_divisor; rem_lo = n_rem_lo; rem_hi = n_rem_hi;
    memo_.after_latch(1, was_ready);
  }
};

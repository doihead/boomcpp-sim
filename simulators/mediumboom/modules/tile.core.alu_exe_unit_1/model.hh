#pragma once
#include <cstddef>
#include <type_traits>
#include <utility>
#include "kernel/module.hh"
#include <cstring>
#include "ALUExeUnit_2_ports.hh"

// ---- configuration (MediumBoomV3, alu_exe_unit_1) ----
namespace alu_exe_unit_1_params {
constexpr unsigned xLen = 64;
constexpr unsigned maxBrCount = 12;          // br_mask width
constexpr unsigned numRobEntries = 64;
constexpr unsigned ftqEntries = 32;
constexpr unsigned numLdqEntries = 16, numStqEntries = 16;
constexpr unsigned numIntPhysRegisters = 80;
// this instance carries the DivUnit (rocket MulDiv, BOOM mulDivParams = MulDivParams(divEarlyOut = true))
constexpr bool hasDiv = true;
constexpr unsigned mulUnroll = 1, divUnroll = 1, divEarlyOutGranularity = 1;
constexpr bool fastMulW = mulUnroll != 0 && xLen / 2 > mulUnroll && xLen % (2 * mulUnroll) == 0;
constexpr bool divEarlyOut = true;
static_assert(xLen == 64 && divUnroll == 1 && divEarlyOutGranularity == 1 && divEarlyOut, "MulDiv model assumes these");
constexpr unsigned log2Up(unsigned n) { unsigned r = 0; while ((1u << r) < n) ++r; return r ? r : 1; }
constexpr unsigned brTagSz = log2Up(maxBrCount), robAddrSz = log2Up(numRobEntries),
                   ftqSz = log2Up(ftqEntries), ldqAddrSz = log2Up(numLdqEntries),
                   stqAddrSz = log2Up(numStqEntries), pregSz = log2Up(numIntPhysRegisters);
constexpr uint64_t brMaskAll = (maxBrCount >= 64) ? ~0ULL : ((1ULL << maxBrCount) - 1);
// 1-stage ALU (numBypassStages = 1)
constexpr unsigned numBypassStages = 1;
}

// Idle-lane evaluation memo (same contract as kernel/exe_memo.hh, kept local so the model builds inside a namespace).
struct AluExe1Memo {
  const uint64_t* gen = nullptr;
  uint64_t seen = ~0ull;
  bool ok = false, eq_null = false;
  uint8_t nrun = 0;
  void init() { seen = ~0ull; ok = eq_null = false; nrun = 0; }
  bool fast() { const bool same = gen != nullptr && *gen == seen; eq_null = ok && same; return eq_null; }
  void after_full(bool null_req) {
    const uint64_t g = gen != nullptr ? *gen : ~0ull;
    if (g != seen) { seen = g; nrun = 0; }
    eq_null = null_req; ok = null_req && gen != nullptr;
  }
  void after_latch(unsigned K, bool steady) {
    if (eq_null && gen != nullptr && *gen == seen) { ok = ok && nrun >= K && steady; if (nrun < 255) ++nrun; }
    else { ok = false; nrun = 0; }
  }
};

struct ALUExeUnit_2Model : boomcpp::Module<ALUExeUnit_2Ports> {
  // ALUUnit pipeline register (numBypassStages = 1): r_valids(0), r_data(0), r_uops(0)
  bool a_val;
  uint64_t a_data;
  uint64_t a_csr_cmd, a_imm, a_rob, a_pdst, a_byp, a_amo, a_stq, a_rtype, a_brmask;

  // DivUnit (IterativeFunctionalUnit r_uop + rocket MulDiv)
  enum : uint8_t { s_ready, s_neg_inputs, s_mul, s_div, s_dummy, s_neg_output, s_done_mul, s_done_div };
  uint8_t d_state;
  uint64_t d_rob, d_pdst, d_byp, d_amo, d_stq, d_rtype, d_brmask;     // r_uop
  bool d_neg_out, d_isHi, d_resHi, d_dw;
  uint64_t d_count;
  uint64_t d_div_lo; bool d_div_hi;                                  // divisor (65 bits)
  uint64_t d_rem_lo, d_rem_hi, d_rem_top;                            // remainder bits 63:0, 127:64, 129:128

  // temporaries
  bool t_alu_req;
  uint64_t t_alu_out;

  void init() override {
    memo_.init();
    a_val = false; a_data = 0;
    a_csr_cmd = a_imm = a_rob = a_pdst = a_byp = a_amo = a_stq = a_rtype = a_brmask = 0;
    d_state = s_ready;
    d_rob = d_pdst = d_byp = d_amo = d_stq = d_rtype = d_brmask = 0;
    d_neg_out = d_isHi = d_resHi = d_dw = false;
    d_count = 0; d_div_lo = 0; d_div_hi = false; d_rem_lo = d_rem_hi = d_rem_top = 0;
  }

  // MulDiv result = Mux(resHi, remainder(2w, w+1), remainder(w-1, 0))
  uint64_t div_result() const { return d_resHi ? ((d_rem_top & 1) << 63) | (d_rem_hi >> 1) : d_rem_lo; }
  // io.resp.bits.data: outMul = (state & (s_done_mul ^ s_done_div)) === (s_done_mul & ~s_done_div) holds in every even
  // state (s_ready included); with fastMulW a 32-bit request then takes the low word from result(w-1, w/2).
  uint64_t div_resp_data() const {
    uint64_t r = div_result();
    if (d_dw) return r;
    const bool outMul = (d_state & (s_done_mul ^ s_done_div)) == (s_done_mul & ~s_done_div);
    return (uint64_t)(int64_t)(int32_t)(uint32_t)((alu_exe_unit_1_params::fastMulW && outMul) ? r >> 32 : r);
  }
  bool div_unit_req(const decltype(ports.in)& i) const { return i.io_req_valid && ((i.io_req_bits_uop_fu_code >> 4) & 1); }
  // IterativeFunctionalUnit.do_kill
  bool div_do_kill(const decltype(ports.in)& i) const {
    bool fire = div_unit_req(i) && d_state == s_ready;
    uint64_t bm = fire ? i.io_req_bits_uop_br_mask : d_brmask;
    return (i.io_brupdate_b1_mispredict_mask & bm) != 0 || i.io_req_bits_kill;
  }
  static unsigned log2_64(uint64_t x) { return x ? 63 - __builtin_clzll(x) : 0; }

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

  // ---- idle-lane evaluation memo (iteration 68, kernel/exe_memo.hh): with the null uop on the lane (valid 0, fu_code 0,
  // br_mask 0) nothing fires, so the kill / branch-update inputs cannot change an output, and once the pipeline has
  // drained (1 edge with that same request) the latch leaves every output-relevant state word unchanged: the
  // outputs are those of the last full evaluation.  Request changes are detected through register read's per-lane write
  // generation (bind_req_gen).  The check build runs the full evaluation on every skipped cycle and aborts if a byte
  // would differ. ----
  using In = std::remove_reference_t<decltype(std::declval<ALUExeUnit_2Ports&>().in)>;
  static constexpr size_t REQ_OFF = offsetof(In, io_req_valid), REQ_END = offsetof(In, io_req_bits_rs2_data) + sizeof(In::io_req_bits_rs2_data);
  static_assert(offsetof(In, reset) < REQ_OFF && offsetof(In, io_req_bits_kill) == REQ_END, "request words: every input but reset, kill and the branch update");
  AluExe1Memo memo_;
  void bind_req_gen(const uint64_t* g) { memo_.gen = g; }
  const void* req_words() const { return reinterpret_cast<const uint8_t*>(&ports.in) + REQ_OFF; }
  bool null_req() const { return !ports.in.io_req_valid && ports.in.io_req_bits_uop_fu_code == 0 && ports.in.io_req_bits_uop_br_mask == 0; }
  void evaluate() override {
    if (memo_.fast()) return;
    evaluate_full();
    memo_.after_full(null_req());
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

    // response: PriorityMux(ALU r_*(numBypassStages-1), DivUnit)
    bool alu_v = a_val && !((i.io_brupdate_b1_mispredict_mask & a_brmask) != 0);
    bool div_v = (d_state == s_done_mul || d_state == s_done_div) && !div_do_kill(i);
    bool div_busy = d_state != s_ready || div_unit_req(i);
    o.io_fu_types = 0x21 | (uint64_t(!div_busy) << 4);
    o.io_perf_div_busy = div_busy;
    o.io_iresp_valid = alu_v || div_v;
    o.io_iresp_bits_uop_ctrl_csr_cmd = a_csr_cmd;
    o.io_iresp_bits_uop_csr_addr = (a_imm >> 8) & 0xFFF;
    o.io_iresp_bits_uop_rob_idx = alu_v ? a_rob : d_rob;
    o.io_iresp_bits_uop_pdst = alu_v ? a_pdst : d_pdst;
    o.io_iresp_bits_uop_bypassable = alu_v ? a_byp : d_byp;
    o.io_iresp_bits_uop_is_amo = alu_v ? a_amo : d_amo;
    o.io_iresp_bits_uop_uses_stq = alu_v ? a_stq : d_stq;
    o.io_iresp_bits_uop_dst_rtype = alu_v ? a_rtype : d_rtype;
    o.io_iresp_bits_data[0] = alu_v ? a_data : div_resp_data(); o.io_iresp_bits_data[1] = 0;
  }

  void latch_div(bool alu_resp_v) {
    auto& i = ports.in;
    const bool unit_req = div_unit_req(i);
    const bool unit_fire = unit_req && d_state == s_ready;
    const bool kill = div_do_kill(i);
    const bool md_fire = unit_req && !kill && d_state == s_ready;
    const bool md_resp_fire = (d_state == s_done_mul || d_state == s_done_div) && !alu_resp_v;
    // r_uop
    if (unit_fire) {
      d_rob = i.io_req_bits_uop_rob_idx; d_pdst = i.io_req_bits_uop_pdst; d_byp = i.io_req_bits_uop_bypassable;
      d_amo = i.io_req_bits_uop_is_amo; d_stq = i.io_req_bits_uop_uses_stq; d_rtype = i.io_req_bits_uop_dst_rtype;
      d_brmask = i.io_req_bits_uop_br_mask & ~i.io_brupdate_b1_resolve_mask & alu_exe_unit_1_params::brMaskAll;
    } else {
      d_brmask &= ~i.io_brupdate_b1_resolve_mask;
    }
    // MulDiv
    using u128 = unsigned __int128;
    const u128 m65 = ((u128)1 << 65) - 1;
    const u128 remHi65 = ((u128)(d_rem_top & 1) << 64) | d_rem_hi;
    const u128 divisor = ((u128)d_div_hi << 64) | d_div_lo;
    const u128 subtractor = (remHi65 - divisor) & m65;
    uint8_t st = d_state;
    if (d_state == s_neg_inputs) {
      if ((d_rem_lo >> 63) & 1) { d_rem_lo = -div_result(); d_rem_hi = 0; d_rem_top = 0; }
      if ((d_div_lo >> 63) & 1) { d_div_lo = (uint64_t)subtractor; d_div_hi = (subtractor >> 64) & 1; }
      st = s_div;
    }
    if (d_state == s_neg_output) {
      d_rem_lo = -div_result(); d_rem_hi = 0; d_rem_top = 0;
      st = s_done_div; d_resHi = false;
    }
    if (d_state == s_div) {
      const uint64_t lo = d_rem_lo, hi = d_rem_hi;
      const bool less = (subtractor >> 64) & 1;
      const uint64_t m = less ? hi : (uint64_t)subtractor;
      d_rem_lo = (lo << 1) | (less ? 0 : 1);
      d_rem_hi = (m << 1) | (lo >> 63);
      d_rem_top = m >> 63;
      const uint64_t count = d_count;
      if (count == 64) { st = d_neg_out ? s_neg_output : s_done_div; d_resHi = d_isHi; }
      d_count = (count + 1) & 0x7F;
      const bool divby0 = count == 0 && !((subtractor >> 64) & 1);
      const unsigned divisorMSB = log2_64(d_div_lo), dividendMSB = log2_64(lo);
      const unsigned eOutPos = ~(dividendMSB - divisorMSB) & 63;
      if (count == 0 && !divby0 && eOutPos >= 1) {
        d_rem_lo = lo << eOutPos; d_rem_hi = lo >> (64 - eOutPos); d_rem_top = 0;
        d_count = eOutPos;
      }
      if (divby0 && !d_isHi) d_neg_out = false;
    }
    if (md_resp_fire || kill) st = s_ready;
    if (md_fire) {
      const uint64_t fn = i.io_req_bits_uop_ctrl_op_fcn;
      const bool cmdMul = (fn >> 3) & 1, cmdHi = (fn >> 1) & 1, sgn = !(fn & 1);
      const bool halfW = i.io_req_bits_uop_ctrl_fcn_dw == 0;
      auto sext = [&](uint64_t x, bool& sign) {
        sign = sgn && (halfW ? (x >> 31) & 1 : (x >> 63) & 1);
        return halfW ? (sign ? 0xFFFFFFFF00000000ULL : 0) | (x & 0xFFFFFFFFULL) : x;
      };
      bool ls, rs;
      const uint64_t lhs = sext(i.io_req_bits_rs1_data[0], ls), rhs = sext(i.io_req_bits_rs2_data[0], rs);
      st = cmdMul ? s_mul : ((ls || rs) ? s_neg_inputs : s_div);
      d_isHi = cmdHi; d_resHi = false; d_count = 0;
      d_neg_out = cmdHi ? ls : (ls != rs);
      d_div_lo = rhs; d_div_hi = rs;
      d_rem_lo = lhs; d_rem_hi = 0; d_rem_top = 0;
      d_dw = i.io_req_bits_uop_ctrl_fcn_dw & 1;
    }
    if (i.reset) st = s_ready;
    d_state = st;
  }

  void latch() override {
    auto& i = ports.in;
    uint64_t mm = i.io_brupdate_b1_mispredict_mask, rm = i.io_brupdate_b1_resolve_mask;
    bool a_val_old_resp = a_val && !((mm & a_brmask) != 0);   // ALU io.resp.valid this cycle
    bool killed_br = (mm & i.io_req_bits_uop_br_mask) != 0;
    a_val = i.reset ? false : (t_alu_req && !killed_br && !i.io_req_bits_kill);
    a_data = t_alu_out;
    a_csr_cmd = i.io_req_bits_uop_ctrl_csr_cmd; a_imm = i.io_req_bits_uop_imm_packed;
    a_rob = i.io_req_bits_uop_rob_idx; a_pdst = i.io_req_bits_uop_pdst; a_byp = i.io_req_bits_uop_bypassable;
    a_amo = i.io_req_bits_uop_is_amo; a_stq = i.io_req_bits_uop_uses_stq; a_rtype = i.io_req_bits_uop_dst_rtype;
    a_brmask = i.io_req_bits_uop_br_mask & ~rm & alu_exe_unit_1_params::brMaskAll;
    bool div_idle = d_state == s_ready;
    if constexpr (alu_exe_unit_1_params::hasDiv) latch_div(a_val_old_resp);
    memo_.after_latch(1, div_idle);
  }
};

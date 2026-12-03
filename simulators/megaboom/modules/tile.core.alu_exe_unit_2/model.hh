#pragma once
#include <cstddef>
#include <type_traits>
#include <utility>
#include "kernel/module.hh"
#include "kernel/exe_memo.hh"
#include "ALUExeUnit_4_ports.hh"

// ---- configuration (BOOM parameters) ----
namespace alu_exe_cfg {
constexpr int xLen = 64;
constexpr int imulLatency = 3;          // BoomCoreParams.imulLatency
constexpr bool hasMul = true;           // this exe unit carries a PipelinedMulUnit
constexpr bool hasDiv = false;
// ALUUnit numStages = (hasAlu && hasMul) ? imulLatency : 1 ; numBypassStages = numStages
constexpr int aluStages = hasMul ? imulLatency : 1;
constexpr int mulStages = imulLatency;
// pc_sel by br_type and (eq | lt<<1 | ltu<<2)
struct PcSelTab { uint8_t t[16][8]; };
constexpr PcSelTab mk_pcsel() {
  PcSelTab r{};
  for (int k = 0; k < 8; k++) {
    bool eq = k & 1, lt = k & 2, ltu = k & 4;
    r.t[1][k] = !eq; r.t[2][k] = eq; r.t[3][k] = !lt; r.t[4][k] = !ltu;
    r.t[5][k] = lt; r.t[6][k] = ltu; r.t[7][k] = 1; r.t[8][k] = 2;
  }
  return r;
}
inline constexpr PcSelTab PCSEL_T = mk_pcsel();
}

struct ALUExeUnit_4Model : boomcpp::Module<ALUExeUnit_4Ports> {
  static constexpr int NA = alu_exe_cfg::aluStages;
  static constexpr int NM = alu_exe_cfg::mulStages;
  static_assert(NA == 3 && NM == 3, "bypass lanes and latch() are written out for 3 stages");
  struct Uop { uint64_t rob, pdst, byp, amo, stq, rtype, brmask; };

  // PipelinedFunctionalUnit state (ALU)
  bool a_valid[NA];      // r_valids (kill-aware)
  Uop a_uop[NA];         // r_uops
  bool a_val[NA];        // ALUUnit r_val (plain)
  uint64_t a_data[NA];   // r_data
  // PipelinedFunctionalUnit state (Mul)
  bool m_valid[NM];   // the Mul pipe's r_uops always equal the ALU pipe's (same req, unconditional shift): shared a_uop
  // PipelinedMultiplier: in = Pipe(io.req), then Pipe(in.valid, muxed, latency-1)
  bool in_valid; uint64_t in_fn, in_dw, in1, in2;
  bool p_valid[NM - 1]; uint64_t p_data[NM - 1];

  // ALU memo (keyed on the ALU operands only)
  uint64_t memo_in1 = 0, memo_in2 = 0, memo_fn = 0, memo_dw = 1, memo_out = 0;

  // temporaries
  bool t_alu_req;
  uint64_t t_alu_out;

  void init() override {
    memo_.init();
    for (int s = 0; s < NA; s++) { a_valid[s] = a_val[s] = false; a_uop[s] = {}; a_data[s] = 0; }
    for (int s = 0; s < NM; s++) m_valid[s] = false;
    in_valid = false; in_fn = in_dw = in1 = in2 = 0;
    for (int s = 0; s < NM - 1; s++) { p_valid[s] = false; p_data[s] = 0; }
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

  // same function as alu(), computing only the selected op (fn is 4 bits)
  static inline uint64_t alu_fast(uint64_t in1, uint64_t in2, uint64_t fn, uint64_t dw) {
    uint64_t out;
    unsigned shamt = (in2 & 0x1F) | (dw ? (in2 & 0x20) : 0);
    switch (fn) {
      case 0: out = in1 + in2; break;
      case 10: out = in1 - in2; break;
      case 1: out = (dw ? in1 : (in1 & 0xFFFFFFFFULL)) << shamt; break;
      case 5: out = (dw ? in1 : (in1 & 0xFFFFFFFFULL)) >> shamt; break;
      case 11: out = (uint64_t)((dw ? (int64_t)in1 : (int64_t)(int32_t)(uint32_t)in1) >> shamt); break;
      case 4: out = in1 ^ in2; break;
      case 6: out = in1 | in2; break;
      case 7: out = in1 & in2; break;
      case 2: case 3: case 8: case 9: out = 0; break;
      case 12: case 13: out = (fn & 1) ^ ((int64_t)in1 < (int64_t)in2); break;
      case 14: case 15: out = (fn & 1) ^ (in1 < in2); break;
      default: return alu(in1, in2, fn, dw);
    }
    if (!dw) out = (uint64_t)(int64_t)(int32_t)(uint32_t)out;
    return out;
  }

  uint64_t mul_muxed() const {
    bool cmdHi = (in_fn & 3) != 0;
    bool lS = (in_fn & 3) == 1 || (in_fn & 3) == 2, rS = (in_fn & 3) == 1;
    typedef __int128 s128; typedef unsigned __int128 u128;
    s128 l = lS ? (s128)(int64_t)in1 : (s128)in1;
    s128 r = rS ? (s128)(int64_t)in2 : (s128)in2;
    u128 prod = (u128)(l * r);
    if (cmdHi) return (uint64_t)(prod >> 64);
    if (in_dw == 0) return (uint64_t)(int64_t)(int32_t)(uint32_t)prod;
    return (uint64_t)prod;
  }

  // ---- idle-lane evaluation memo (iteration 68, kernel/exe_memo.hh): with the null uop on the lane (valid 0, fu_code 0,
  // br_mask 0) nothing fires, so the kill / branch-update inputs cannot change an output, and once the pipeline has
  // drained (3 edges with that same request) the latch leaves every output-relevant state word unchanged: the
  // outputs are those of the last full evaluation.  Request changes are detected through register read's per-lane write
  // generation (bind_req_gen).  The check build runs the full evaluation on every skipped cycle and aborts if a byte
  // would differ. ----
  using In = std::remove_reference_t<decltype(std::declval<ALUExeUnit_4Ports&>().in)>;
  static constexpr size_t REQ_OFF = offsetof(In, io_req_valid), REQ_END = offsetof(In, io_req_bits_rs2_data) + sizeof(In::io_req_bits_rs2_data);
  static_assert(offsetof(In, reset) < REQ_OFF && offsetof(In, io_req_bits_kill) == REQ_END, "request words: every input but reset, kill and the branch update");
  boomcpp::ExeMemo memo_;
  void bind_req_gen(const uint64_t* g) { memo_.gen = g; }
  const void* req_words() const { return reinterpret_cast<const uint8_t*>(&ports.in) + REQ_OFF; }
  bool null_req() const { return !ports.in.io_req_valid && ports.in.io_req_bits_uop_fu_code == 0 && ports.in.io_req_bits_uop_br_mask == 0; }
  void evaluate() override {
    if (memo_.fast(req_words(), REQ_END - REQ_OFF)) {
#ifndef BOOMCPP_TRUST_SCHEDULE
      boomcpp::exe_memo_verify(*this, [&] { evaluate_full(); }, "alu_exe_unit_2");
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
    uint64_t fn = i.io_req_bits_uop_ctrl_op_fcn, dw = i.io_req_bits_uop_ctrl_fcn_dw;
    // memo of the last ALU computation (pure function of its operands; never stale)
    if (op1 != memo_in1 || op2 != memo_in2 || fn != memo_fn || dw != memo_dw) {
      memo_in1 = op1; memo_in2 = op2; memo_fn = fn; memo_dw = dw; memo_out = alu_fast(op1, op2, fn, dw);
    }
    uint64_t aout = memo_out;
    t_alu_out = (i.io_req_bits_uop_uopc == 109) ? rs2 : aout;

    // branch
    bool br_eq = rs1 == rs2;
    bool br_ltu = rs1 < rs2;
    bool r1s = rs1 >> 63, r2s = rs2 >> 63;
    bool br_lt = (!(r1s ^ r2s) && br_ltu) || (r1s && !r2s);
    uint64_t bt = i.io_req_bits_uop_ctrl_br_type;
    uint64_t pc_sel = bt < 16 ? alu_exe_cfg::PCSEL_T.t[bt][br_eq | (br_lt << 1) | (br_ltu << 2)] : 0;
    bool av = t_alu_req && !killed;
    bool is_taken = av && (i.io_req_bits_uop_is_br | i.io_req_bits_uop_is_jalr | i.io_req_bits_uop_is_jal) && pc_sel != 0;
    bool is_br = av && i.io_req_bits_uop_is_br && !i.io_req_bits_uop_is_sfb;
    bool is_jalr = av && i.io_req_bits_uop_is_jalr;
    bool tk = i.io_req_bits_uop_taken != 0;
    bool mispredict = (is_br | is_jalr) & ((pc_sel == 0 && tk) | (pc_sel == 1 && !tk));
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

    // bypass(0) = this cycle's ALU result; bypass(s) = stage s-1 registers
    o.io_bypass_0_valid = t_alu_req; o.io_bypass_0_bits_uop_pdst = i.io_req_bits_uop_pdst;
    o.io_bypass_0_bits_uop_dst_rtype = i.io_req_bits_uop_dst_rtype;
    o.io_bypass_0_bits_data[0] = t_alu_out; o.io_bypass_0_bits_data[1] = 0;
    o.io_bypass_1_valid = a_val[0]; o.io_bypass_1_bits_uop_pdst = a_uop[0].pdst;
    o.io_bypass_1_bits_uop_dst_rtype = a_uop[0].rtype;
    o.io_bypass_1_bits_data[0] = a_data[0]; o.io_bypass_1_bits_data[1] = 0;
    o.io_bypass_2_valid = a_val[1]; o.io_bypass_2_bits_uop_pdst = a_uop[1].pdst;
    o.io_bypass_2_bits_uop_dst_rtype = a_uop[1].rtype;
    o.io_bypass_2_bits_data[0] = a_data[1]; o.io_bypass_2_bits_data[1] = 0;

    uint64_t mm = i.io_brupdate_b1_mispredict_mask;
    bool A = a_valid[NA - 1] && !(mm & a_uop[NA - 1].brmask);
    bool M = m_valid[NM - 1] && !(mm & a_uop[NM - 1].brmask);
    const Uop& u = a_uop[NA - 1];
    o.io_iresp_valid = A || M;
    o.io_iresp_bits_uop_rob_idx = u.rob;
    o.io_iresp_bits_uop_pdst = u.pdst;
    o.io_iresp_bits_uop_bypassable = u.byp;
    o.io_iresp_bits_uop_is_amo = u.amo;
    o.io_iresp_bits_uop_uses_stq = u.stq;
    o.io_iresp_bits_uop_dst_rtype = u.rtype;
    o.io_iresp_bits_data[0] = A ? a_data[NA - 1] : p_data[NM - 2]; o.io_iresp_bits_data[1] = 0;
  }

  void latch() override {
    auto& i = ports.in;
    uint64_t mm = i.io_brupdate_b1_mispredict_mask, nrm = ~i.io_brupdate_b1_resolve_mask;
    bool live = !(i.io_req_bits_kill || i.reset);   // !kill && !reset
    bool reset = i.reset;
    uint64_t rbm = i.io_req_bits_uop_br_mask;
    bool req_ok = live && !(mm & rbm);
    // ALU pipe (stages shift from the end so each reads its predecessor's pre-edge value)
    a_valid[2] = live && a_valid[1] && !(mm & a_uop[1].brmask);
    a_valid[1] = live && a_valid[0] && !(mm & a_uop[0].brmask);
    a_valid[0] = req_ok && t_alu_req;
    a_val[2] = !reset && a_val[1]; a_data[2] = a_data[1];
    a_val[1] = !reset && a_val[0]; a_data[1] = a_data[0];
    a_val[0] = !reset && t_alu_req; a_data[0] = t_alu_out;
    // Mul pipe
    bool mreq = i.io_req_valid && ((i.io_req_bits_uop_fu_code >> 3) & 1);
    m_valid[2] = live && m_valid[1] && !(mm & a_uop[1].brmask);
    m_valid[1] = live && m_valid[0] && !(mm & a_uop[0].brmask);
    m_valid[0] = req_ok && mreq;
    Uop req{i.io_req_bits_uop_rob_idx, i.io_req_bits_uop_pdst, i.io_req_bits_uop_bypassable,
            i.io_req_bits_uop_is_amo, i.io_req_bits_uop_uses_stq, i.io_req_bits_uop_dst_rtype,
            rbm & nrm};
    a_uop[2] = a_uop[1]; a_uop[2].brmask &= nrm;
    a_uop[1] = a_uop[0]; a_uop[1].brmask &= nrm;
    a_uop[0] = req;
    if (p_valid[0]) p_data[1] = p_data[0];
    p_valid[1] = !reset && p_valid[0];
    if (in_valid) p_data[0] = mul_muxed();
    p_valid[0] = !reset && in_valid;
    if (mreq) { in_fn = i.io_req_bits_uop_ctrl_op_fcn; in_dw = i.io_req_bits_uop_ctrl_fcn_dw;
                in1 = i.io_req_bits_rs1_data[0]; in2 = i.io_req_bits_rs2_data[0]; }
    in_valid = !reset && mreq;
    memo_.after_latch(3, true);
  }
};

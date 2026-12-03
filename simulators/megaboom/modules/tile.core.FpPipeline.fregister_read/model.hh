#pragma once
#include "kernel/module.hh"
#include "RegisterRead_ports.hh"
#include <array>
#include <cstdint>
#include "params.hh"

// Uop fields passed straight from io_iss_uops_0_* through the rrd and exe registers.
// (name, value-when-killed)
#define RR_PASS_FIELDS(X, A) \
  X(A,uopc,0) X(A,inst,0) X(A,debug_inst,0) X(A,is_rvc,0) X(A,debug_pc,0) X(A,iq_type,0) X(A,fu_code,0) \
  X(A,iw_state,0) X(A,is_br,0) X(A,is_jalr,0) X(A,is_jal,0) X(A,is_sfb,0) X(A,br_tag,0) X(A,ftq_idx,0) \
  X(A,edge_inst,0) X(A,pc_lob,0) X(A,taken,0) X(A,csr_addr,0) X(A,rob_idx,0) X(A,ldq_idx,0) \
  X(A,stq_idx,0) X(A,rxq_idx,0) X(A,pdst,0) X(A,prs1,0) X(A,prs2,0) X(A,prs3,0) X(A,ppred,0) X(A,prs1_busy,0) \
  X(A,prs2_busy,0) X(A,prs3_busy,0) X(A,ppred_busy,0) X(A,stale_pdst,0) X(A,exception,0) X(A,exc_cause,0) \
  X(A,bypassable,0) X(A,mem_cmd,0) X(A,mem_size,0) X(A,mem_signed,0) X(A,is_fence,0) X(A,is_fencei,0) \
  X(A,is_amo,0) X(A,uses_ldq,0) X(A,uses_stq,0) X(A,is_sys_pc2epc,0) X(A,is_unique,0) \
  X(A,flush_on_commit,0) X(A,ldst_is_rs1,0) X(A,ldst,0) X(A,lrs1,0) X(A,lrs2,0) X(A,lrs3,0) X(A,ldst_val,0) \
  X(A,dst_rtype,2) X(A,lrs1_rtype,0) X(A,lrs2_rtype,0) X(A,frs3_en,0) X(A,fp_val,0) X(A,fp_single,0) \
  X(A,xcpt_pf_if,0) X(A,xcpt_ae_if,0) X(A,xcpt_ma_if,0) X(A,bp_debug_if,0) X(A,bp_xcpt_if,0) \
  X(A,debug_fsrc,0) X(A,debug_tsrc,0) X(A,debug_seqno,0)

// Fields written by RegisterReadDecode (plus br_mask/imm_packed which get special handling).
#define RR_CTRL_FIELDS(X, A) \
  X(A,ctrl_br_type) X(A,ctrl_op1_sel) X(A,ctrl_op2_sel) X(A,ctrl_imm_sel) X(A,ctrl_op_fcn) X(A,ctrl_fcn_dw) \
  X(A,ctrl_csr_cmd) X(A,ctrl_is_load) X(A,ctrl_is_sta) X(A,ctrl_is_std) X(A,br_mask) X(A,imm_packed) \
  X(A,iw_p1_poisoned) X(A,iw_p2_poisoned)

struct RegisterReadModel : boomcpp::Module<RegisterReadPorts> {
  struct Uop {
#define RR_DECL(A, n, k) uint64_t n;
    RR_PASS_FIELDS(RR_DECL, _)
#undef RR_DECL
#define RR_DECL(A, n) uint64_t n;
    RR_CTRL_FIELDS(RR_DECL, _)
#undef RR_DECL
  };

  // Decoded ctrl signals per uopc: br_type, op1_sel, op2_sel, imm_sel, op_fcn, fcn_dw
  struct Dec { uint8_t br, op1, op2, imm, fcn, dw; };
  static const std::array<Dec, 128>& dec_table() {
    static const std::array<Dec, 128> t = [] {
      std::array<Dec, 128> a{};
      // default row: FN_ADD, DW_X=1, OP1/OP2/IS X (minimised to op2=IMM, observed on uopc 0/2)
      for (auto& d : a) d = Dec{0, 0, 1, 0, 0, 1};
      // FpuRRdDecode / FDivRRdDecode rows: all ctrl X except DW_X=1; observed minimised value
      // (op_fcn=31, sels 0) on 71..97, assumed for the rest of the FP rows
      for (int u : {70, 71, 72, 73, 74, 75, 78, 79, 80, 81, 82, 83, 84, 85, 87, 88, 89, 90, 91, 92,
                    93, 94, 95, 96, 97, 98, 99, 100, 101, 102, 103, 104})
        a[u] = Dec{0, 0, 0, 0, 31, 1};
      auto set = [&](int u, Dec d) { a[u] = d; };
      // AluRRdDecode (fully specified rows)
      set(4,  {0, 1, 1, 3, 0, 1});  // LUI
      set(5,  {0, 0, 1, 0, 0, 1});  // ADDI
      set(6,  {0, 0, 1, 0, 7, 1});  // ANDI
      set(7,  {0, 0, 1, 0, 6, 1});  // ORI
      set(8,  {0, 0, 1, 0, 4, 1});  // XORI
      set(9,  {0, 0, 1, 0, 12, 1}); // SLTI
      set(10, {0, 0, 1, 0, 14, 1}); // SLTIU
      set(11, {0, 0, 1, 0, 1, 1});  // SLLI
      set(12, {0, 0, 1, 0, 11, 1}); // SRAI
      set(13, {0, 0, 1, 0, 5, 1});  // SRLI
      set(43, {0, 0, 1, 0, 0, 0});  // ADDIW
      set(46, {0, 0, 1, 0, 1, 0});  // SLLIW
      set(48, {0, 0, 1, 0, 11, 0}); // SRAIW
      set(50, {0, 0, 1, 0, 5, 0});  // SRLIW
      set(15, {0, 0, 0, 0, 0, 1});  // ADD
      set(14, {0, 0, 0, 0, 1, 1});  // SLL
      set(16, {0, 0, 0, 0, 10, 1}); // SUB
      set(17, {0, 0, 0, 0, 12, 1}); // SLT
      set(18, {0, 0, 0, 0, 14, 1}); // SLTU
      set(19, {0, 0, 0, 0, 7, 1});  // AND
      set(20, {0, 0, 0, 0, 6, 1});  // OR
      set(21, {0, 0, 0, 0, 4, 1});  // XOR
      set(22, {0, 0, 0, 0, 11, 1}); // SRA
      set(23, {0, 0, 0, 0, 5, 1});  // SRL
      set(44, {0, 0, 0, 0, 0, 0});  // ADDW
      set(45, {0, 0, 0, 0, 10, 0}); // SUBW
      set(47, {0, 0, 0, 0, 1, 0});  // SLLW
      set(49, {0, 0, 0, 0, 11, 0}); // SRAW
      set(51, {0, 0, 0, 0, 5, 0});  // SRLW
      set(24, {2, 0, 0, 2, 10, 1}); // BEQ
      set(25, {1, 0, 0, 2, 10, 1}); // BNE
      set(26, {3, 0, 0, 2, 12, 1}); // BGE (FN_SLT)
      set(27, {4, 0, 0, 2, 14, 1}); // BGEU (FN_SLTU)
      set(28, {5, 0, 0, 2, 12, 1}); // BLT
      set(29, {6, 0, 0, 2, 14, 1}); // BLTU
      return a;
    }();
    return t;
  }

  using In = decltype(RegisterReadPorts::in);
  using Out = decltype(RegisterReadPorts::out);
  using Wide = std::array<uint64_t, 2>;
  static constexpr int W = rr_params::issueWidth;
  static constexpr int NRP = rr_params::numReadPortsPerLane;

  // Per-lane member-pointer tables into the flat port structs.
  struct LaneIn {
    uint64_t In::* valid;
#define RR_DECL(A, n, k) uint64_t In::* n;
    RR_PASS_FIELDS(RR_DECL, _)
#undef RR_DECL
    uint64_t In::* br_mask; uint64_t In::* imm_packed;
  };
  struct LaneOut {
    uint64_t Out::* valid;
#define RR_DECL(A, n, k) uint64_t Out::* n;
    RR_PASS_FIELDS(RR_DECL, _)
#undef RR_DECL
#define RR_DECL(A, n) uint64_t Out::* n;
    RR_CTRL_FIELDS(RR_DECL, _)
#undef RR_DECL
    Wide Out::* rs[NRP];
  };
  static const std::array<LaneIn, W>& lane_in() {
    static const std::array<LaneIn, W> t = {{
#define RR_P(L, n, k) &In::io_iss_uops_##L##_##n,
#define RR_LANE(L) LaneIn{&In::io_iss_valids_##L, RR_PASS_FIELDS(RR_P, L) &In::io_iss_uops_##L##_br_mask, &In::io_iss_uops_##L##_imm_packed},
      RR_FOR_LANES(RR_LANE)
#undef RR_LANE
#undef RR_P
    }};
    return t;
  }
  static const std::array<LaneOut, W>& lane_out() {
    static const std::array<LaneOut, W> t = {{
#define RR_O(L, n, k) &Out::io_exe_reqs_##L##_bits_uop_##n,
#define RR_C(L, n) &Out::io_exe_reqs_##L##_bits_uop_##n,
#define RR_LANE(L) LaneOut{&Out::io_exe_reqs_##L##_valid, RR_PASS_FIELDS(RR_O, L) RR_CTRL_FIELDS(RR_C, L) \
      {&Out::io_exe_reqs_##L##_bits_rs1_data, &Out::io_exe_reqs_##L##_bits_rs2_data, &Out::io_exe_reqs_##L##_bits_rs3_data}},
      RR_FOR_LANES(RR_LANE)
#undef RR_LANE
#undef RR_O
#undef RR_C
    }};
    return t;
  }
  static constexpr Wide In::* rf_data[rr_params::numRegisterReadPorts] = {
#define RR_RP(p) &In::io_rf_read_ports_##p##_data,
    RR_FOR_RPORTS(RR_RP)
#undef RR_RP
  };
  static constexpr uint64_t Out::* rf_addr[rr_params::numRegisterReadPorts] = {
#define RR_RP(p) &Out::io_rf_read_ports_##p##_addr,
    RR_FOR_RPORTS(RR_RP)
#undef RR_RP
  };

  std::array<uint64_t, W> exe_valid, rrd_valid;
  std::array<Uop, W> exe, rrd;
  std::array<std::array<Wide, NRP>, W> exe_rs;
  std::array<std::array<bool, NRP>, W> rrd_rs_zero;

  void init() override {
    exe_valid.fill(0); rrd_valid.fill(0);
    exe.fill(Uop{}); rrd.fill(Uop{});
    for (auto& l : exe_rs) l.fill(Wide{0, 0});
    for (auto& l : rrd_rs_zero) l.fill(false);
  }

  void evaluate() override {
    auto& i = ports.in; auto& o = ports.out;
    for (int w = 0; w < W; w++) {
      const LaneIn& li = lane_in()[w];
      const LaneOut& lo = lane_out()[w];
      o.*rf_addr[w * NRP + 0] = i.*li.prs1;
      o.*rf_addr[w * NRP + 1] = i.*li.prs2;
      o.*rf_addr[w * NRP + 2] = i.*li.prs3;
      const Uop& u = exe[w];
      o.*lo.valid = exe_valid[w];
#define RR_OUT(A, n, k) o.*lo.n = u.n;
      RR_PASS_FIELDS(RR_OUT, _)
#undef RR_OUT
#define RR_OUT(A, n) o.*lo.n = u.n;
      RR_CTRL_FIELDS(RR_OUT, _)
#undef RR_OUT
      for (int r = 0; r < NRP; r++) o.*lo.rs[r] = exe_rs[w][r];
    }
  }

  void latch() override {
    auto& i = ports.in;
    const uint64_t resolve = i.io_brupdate_b1_resolve_mask;
    const uint64_t mispred = i.io_brupdate_b1_mispredict_mask;
    for (int w = 0; w < W; w++) {
      const LaneIn& li = lane_in()[w];
      Uop& e = exe[w]; Uop& r = rrd[w];
      // exe stage <- rrd stage
      const bool kill = i.io_kill || (mispred & r.br_mask);
      if (i.reset) exe_valid[w] = 0; else exe_valid[w] = !kill && rrd_valid[w];
      if (kill) {
        const uint64_t bm = r.br_mask & ~resolve;
        e = Uop{};
#define RR_K(A, n, k) e.n = k;
        RR_PASS_FIELDS(RR_K, _)
#undef RR_K
        e.br_mask = bm;
      } else {
        e = r;
        e.br_mask = r.br_mask & ~resolve;
      }
      for (int p = 0; p < NRP; p++)
        exe_rs[w][p] = rrd_rs_zero[w][p] ? Wide{0, 0} : i.*rf_data[w * NRP + p];

      // rrd stage <- issue (through RegisterReadDecode)
      const uint64_t iss_bm = i.*li.br_mask;
      rrd_valid[w] = i.*li.valid && !(mispred & iss_bm);
#define RR_IN(A, n, k) r.n = i.*li.n;
      RR_PASS_FIELDS(RR_IN, _)
#undef RR_IN
      const uint64_t u = r.uopc;
      const Dec& d = dec_table()[u & 127];
      r.ctrl_br_type = d.br; r.ctrl_op1_sel = d.op1; r.ctrl_op2_sel = d.op2;
      r.ctrl_imm_sel = d.imm; r.ctrl_op_fcn = d.fcn; r.ctrl_fcn_dw = d.dw;
      r.ctrl_csr_cmd = 0;
      r.ctrl_is_load = u == 1;
      r.ctrl_is_sta = u == 2 || u == 67;
      r.ctrl_is_std = u == 3 || (r.ctrl_is_sta && r.lrs2_rtype == 0);
      r.imm_packed = (u == 67 || (u == 1 && r.mem_cmd == 6)) ? 0 : i.*li.imm_packed;
      r.br_mask = iss_bm & ~resolve;
      r.iw_p1_poisoned = r.iw_p2_poisoned = 0;
      rrd_rs_zero[w][0] = r.prs1 == 0;
      rrd_rs_zero[w][1] = r.prs2 == 0;
      rrd_rs_zero[w][2] = r.prs3 == 0;
    }
  }
};

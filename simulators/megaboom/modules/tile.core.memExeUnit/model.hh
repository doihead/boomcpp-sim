#pragma once
#include <cstddef>
#include <type_traits>
#include <utility>
#include "kernel/module.hh"
#include "kernel/exe_memo.hh"
#include "ALUExeUnit_ports.hh"
// ALUExeUnit (memExeUnit): purely combinational wrapper around MemAddrCalcUnit
// (numStages = 0) plus pass-through of LSU ll responses. No state.
struct ALUExeUnitModel final : boomcpp::Module<ALUExeUnitPorts> {
  // ---- idle-lane evaluation memo (iteration 68, kernel/exe_memo.hh): the unit is stateless; with the null uop on the
  // lane (valid 0, fu_code 0, br_mask 0) the request-side outputs are a function of the request words alone (the branch
  // update only enters through br_mask and the fired valid), so they equal those of the last full evaluation while
  // register read's write generation of the lane is unchanged; only the ll response pass-throughs are refreshed.
  // Verified in the check build. ----
  using In = std::remove_reference_t<decltype(std::declval<ALUExeUnitPorts&>().in)>;
  static constexpr size_t REQ_OFF = offsetof(In, io_req_valid), REQ_END = offsetof(In, io_req_bits_rs2_data) + sizeof(In::io_req_bits_rs2_data);
  static_assert(offsetof(In, reset) < REQ_OFF && offsetof(In, io_brupdate_b1_resolve_mask) == REQ_END, "request words: every input but reset, the branch update and the responses");
  boomcpp::ExeMemo memo_;
  void bind_req_gen(const uint64_t* g) { memo_.gen = g; }
  const void* req_words() const { return reinterpret_cast<const uint8_t*>(&ports.in) + REQ_OFF; }
  bool null_req() const { return !ports.in.io_req_valid && ports.in.io_req_bits_uop_fu_code == 0 && ports.in.io_req_bits_uop_br_mask == 0; }
  void init() override { memo_.init(); }
  void evaluate() override {
    if (memo_.fast(req_words(), REQ_END - REQ_OFF)) {
      eval_ll();
#ifndef BOOMCPP_TRUST_SCHEDULE
      boomcpp::exe_memo_verify(*this, [&] { eval_req(); }, "memExeUnit");
#endif
      return;
    }
    eval_ll(); eval_req();
    memo_.after_full(req_words(), REQ_END - REQ_OFF, null_req());
  }
  void eval_ll() {
    auto& i = ports.in;
    auto& o = ports.out;
    o.io_ll_iresp_valid = i.io_lsu_io_iresp_valid;
    o.io_ll_iresp_bits_data[0] = i.io_lsu_io_iresp_bits_data;
    o.io_ll_iresp_bits_data[1] = 0;
    o.io_ll_fresp_valid = i.io_lsu_io_fresp_valid;
    o.io_ll_fresp_bits_data = i.io_lsu_io_fresp_bits_data;
    o.io_ll_iresp_bits_uop_rob_idx = i.io_lsu_io_iresp_bits_uop_rob_idx;
    o.io_ll_iresp_bits_uop_pdst = i.io_lsu_io_iresp_bits_uop_pdst;
    o.io_ll_iresp_bits_uop_is_amo = i.io_lsu_io_iresp_bits_uop_is_amo;
    o.io_ll_iresp_bits_uop_uses_stq = i.io_lsu_io_iresp_bits_uop_uses_stq;
    o.io_ll_iresp_bits_uop_dst_rtype = i.io_lsu_io_iresp_bits_uop_dst_rtype;
    o.io_ll_fresp_bits_uop_uopc = i.io_lsu_io_fresp_bits_uop_uopc;
    o.io_ll_fresp_bits_uop_br_mask = i.io_lsu_io_fresp_bits_uop_br_mask;
    o.io_ll_fresp_bits_uop_rob_idx = i.io_lsu_io_fresp_bits_uop_rob_idx;
    o.io_ll_fresp_bits_uop_stq_idx = i.io_lsu_io_fresp_bits_uop_stq_idx;
    o.io_ll_fresp_bits_uop_pdst = i.io_lsu_io_fresp_bits_uop_pdst;
    o.io_ll_fresp_bits_uop_mem_size = i.io_lsu_io_fresp_bits_uop_mem_size;
    o.io_ll_fresp_bits_uop_is_amo = i.io_lsu_io_fresp_bits_uop_is_amo;
    o.io_ll_fresp_bits_uop_uses_stq = i.io_lsu_io_fresp_bits_uop_uses_stq;
    o.io_ll_fresp_bits_uop_dst_rtype = i.io_lsu_io_fresp_bits_uop_dst_rtype;
    o.io_ll_fresp_bits_uop_fp_val = i.io_lsu_io_fresp_bits_uop_fp_val;
  }
  void eval_req() {
    auto& i = ports.in;
    auto& o = ports.out;
    const uint64_t vld = i.io_req_valid & (i.io_req_bits_uop_fu_code >> 2) & 1;
    o.io_lsu_io_req_valid = vld &
        ((i.io_req_bits_uop_br_mask & i.io_brupdate_b1_mispredict_mask) == 0);
    o.io_lsu_io_req_bits_uop_uopc = i.io_req_bits_uop_uopc;
    o.io_lsu_io_req_bits_uop_inst = i.io_req_bits_uop_inst;
    o.io_lsu_io_req_bits_uop_debug_inst = i.io_req_bits_uop_debug_inst;
    o.io_lsu_io_req_bits_uop_is_rvc = i.io_req_bits_uop_is_rvc;
    o.io_lsu_io_req_bits_uop_debug_pc = i.io_req_bits_uop_debug_pc;
    o.io_lsu_io_req_bits_uop_iq_type = i.io_req_bits_uop_iq_type;
    o.io_lsu_io_req_bits_uop_fu_code = i.io_req_bits_uop_fu_code;
    o.io_lsu_io_req_bits_uop_ctrl_br_type = i.io_req_bits_uop_ctrl_br_type;
    o.io_lsu_io_req_bits_uop_ctrl_op1_sel = i.io_req_bits_uop_ctrl_op1_sel;
    o.io_lsu_io_req_bits_uop_ctrl_op2_sel = i.io_req_bits_uop_ctrl_op2_sel;
    o.io_lsu_io_req_bits_uop_ctrl_imm_sel = i.io_req_bits_uop_ctrl_imm_sel;
    o.io_lsu_io_req_bits_uop_ctrl_op_fcn = i.io_req_bits_uop_ctrl_op_fcn;
    o.io_lsu_io_req_bits_uop_ctrl_fcn_dw = i.io_req_bits_uop_ctrl_fcn_dw;
    o.io_lsu_io_req_bits_uop_ctrl_csr_cmd = i.io_req_bits_uop_ctrl_csr_cmd;
    o.io_lsu_io_req_bits_uop_ctrl_is_load = i.io_req_bits_uop_ctrl_is_load;
    o.io_lsu_io_req_bits_uop_ctrl_is_sta = i.io_req_bits_uop_ctrl_is_sta;
    o.io_lsu_io_req_bits_uop_ctrl_is_std = i.io_req_bits_uop_ctrl_is_std;
    o.io_lsu_io_req_bits_uop_iw_state = i.io_req_bits_uop_iw_state;
    o.io_lsu_io_req_bits_uop_is_br = i.io_req_bits_uop_is_br;
    o.io_lsu_io_req_bits_uop_is_jalr = i.io_req_bits_uop_is_jalr;
    o.io_lsu_io_req_bits_uop_is_jal = i.io_req_bits_uop_is_jal;
    o.io_lsu_io_req_bits_uop_is_sfb = i.io_req_bits_uop_is_sfb;
    o.io_lsu_io_req_bits_uop_br_mask = i.io_req_bits_uop_br_mask & ~i.io_brupdate_b1_resolve_mask;
    o.io_lsu_io_req_bits_uop_br_tag = i.io_req_bits_uop_br_tag;
    o.io_lsu_io_req_bits_uop_ftq_idx = i.io_req_bits_uop_ftq_idx;
    o.io_lsu_io_req_bits_uop_edge_inst = i.io_req_bits_uop_edge_inst;
    o.io_lsu_io_req_bits_uop_pc_lob = i.io_req_bits_uop_pc_lob;
    o.io_lsu_io_req_bits_uop_taken = i.io_req_bits_uop_taken;
    o.io_lsu_io_req_bits_uop_imm_packed = i.io_req_bits_uop_imm_packed;
    o.io_lsu_io_req_bits_uop_csr_addr = i.io_req_bits_uop_csr_addr;
    o.io_lsu_io_req_bits_uop_rob_idx = i.io_req_bits_uop_rob_idx;
    o.io_lsu_io_req_bits_uop_ldq_idx = i.io_req_bits_uop_ldq_idx;
    o.io_lsu_io_req_bits_uop_stq_idx = i.io_req_bits_uop_stq_idx;
    o.io_lsu_io_req_bits_uop_rxq_idx = i.io_req_bits_uop_rxq_idx;
    o.io_lsu_io_req_bits_uop_pdst = i.io_req_bits_uop_pdst;
    o.io_lsu_io_req_bits_uop_prs1 = i.io_req_bits_uop_prs1;
    o.io_lsu_io_req_bits_uop_prs2 = i.io_req_bits_uop_prs2;
    o.io_lsu_io_req_bits_uop_prs3 = i.io_req_bits_uop_prs3;
    o.io_lsu_io_req_bits_uop_ppred = i.io_req_bits_uop_ppred;
    o.io_lsu_io_req_bits_uop_prs1_busy = i.io_req_bits_uop_prs1_busy;
    o.io_lsu_io_req_bits_uop_prs2_busy = i.io_req_bits_uop_prs2_busy;
    o.io_lsu_io_req_bits_uop_prs3_busy = i.io_req_bits_uop_prs3_busy;
    o.io_lsu_io_req_bits_uop_ppred_busy = i.io_req_bits_uop_ppred_busy;
    o.io_lsu_io_req_bits_uop_stale_pdst = i.io_req_bits_uop_stale_pdst;
    o.io_lsu_io_req_bits_uop_exception = i.io_req_bits_uop_exception;
    o.io_lsu_io_req_bits_uop_exc_cause = i.io_req_bits_uop_exc_cause;
    o.io_lsu_io_req_bits_uop_bypassable = i.io_req_bits_uop_bypassable;
    o.io_lsu_io_req_bits_uop_mem_cmd = i.io_req_bits_uop_mem_cmd;
    o.io_lsu_io_req_bits_uop_mem_size = i.io_req_bits_uop_mem_size;
    o.io_lsu_io_req_bits_uop_mem_signed = i.io_req_bits_uop_mem_signed;
    o.io_lsu_io_req_bits_uop_is_fence = i.io_req_bits_uop_is_fence;
    o.io_lsu_io_req_bits_uop_is_fencei = i.io_req_bits_uop_is_fencei;
    o.io_lsu_io_req_bits_uop_is_amo = i.io_req_bits_uop_is_amo;
    o.io_lsu_io_req_bits_uop_uses_ldq = i.io_req_bits_uop_uses_ldq;
    o.io_lsu_io_req_bits_uop_uses_stq = i.io_req_bits_uop_uses_stq;
    o.io_lsu_io_req_bits_uop_is_sys_pc2epc = i.io_req_bits_uop_is_sys_pc2epc;
    o.io_lsu_io_req_bits_uop_is_unique = i.io_req_bits_uop_is_unique;
    o.io_lsu_io_req_bits_uop_flush_on_commit = i.io_req_bits_uop_flush_on_commit;
    o.io_lsu_io_req_bits_uop_ldst_is_rs1 = i.io_req_bits_uop_ldst_is_rs1;
    o.io_lsu_io_req_bits_uop_ldst = i.io_req_bits_uop_ldst;
    o.io_lsu_io_req_bits_uop_lrs1 = i.io_req_bits_uop_lrs1;
    o.io_lsu_io_req_bits_uop_lrs2 = i.io_req_bits_uop_lrs2;
    o.io_lsu_io_req_bits_uop_lrs3 = i.io_req_bits_uop_lrs3;
    o.io_lsu_io_req_bits_uop_ldst_val = i.io_req_bits_uop_ldst_val;
    o.io_lsu_io_req_bits_uop_dst_rtype = i.io_req_bits_uop_dst_rtype;
    o.io_lsu_io_req_bits_uop_lrs1_rtype = i.io_req_bits_uop_lrs1_rtype;
    o.io_lsu_io_req_bits_uop_lrs2_rtype = i.io_req_bits_uop_lrs2_rtype;
    o.io_lsu_io_req_bits_uop_frs3_en = i.io_req_bits_uop_frs3_en;
    o.io_lsu_io_req_bits_uop_fp_val = i.io_req_bits_uop_fp_val;
    o.io_lsu_io_req_bits_uop_fp_single = i.io_req_bits_uop_fp_single;
    o.io_lsu_io_req_bits_uop_xcpt_pf_if = i.io_req_bits_uop_xcpt_pf_if;
    o.io_lsu_io_req_bits_uop_xcpt_ae_if = i.io_req_bits_uop_xcpt_ae_if;
    o.io_lsu_io_req_bits_uop_xcpt_ma_if = i.io_req_bits_uop_xcpt_ma_if;
    o.io_lsu_io_req_bits_uop_bp_debug_if = i.io_req_bits_uop_bp_debug_if;
    o.io_lsu_io_req_bits_uop_bp_xcpt_if = i.io_req_bits_uop_bp_xcpt_if;
    o.io_lsu_io_req_bits_uop_debug_fsrc = i.io_req_bits_uop_debug_fsrc;
    o.io_lsu_io_req_bits_uop_debug_tsrc = i.io_req_bits_uop_debug_tsrc;
    o.io_lsu_io_req_bits_uop_debug_seqno = i.io_req_bits_uop_debug_seqno;
    // address calculation: rs1 + sext(imm_packed[19:8])
    const uint64_t rs1 = i.io_req_bits_rs1_data[0];
    const int64_t imm = (int64_t)((i.io_req_bits_uop_imm_packed >> 8) & 0xfff) << 52 >> 52;
    const uint64_t sum = rs1 + (uint64_t)imm;
    const uint64_t hi = sum >> 39;
    const uint64_t ea_sign = ((sum >> 38) & 1) ? (hi == 0x1ffffff) : (hi != 0);
    const uint64_t ea = (ea_sign << 39) | (sum & ((1ull << 39) - 1));
    o.io_lsu_io_req_bits_addr = ea;
    o.io_lsu_io_req_bits_data = i.io_req_bits_rs2_data[0];
    const uint64_t sz = i.io_req_bits_uop_mem_size;
    // mem_size is a 2-bit port: misaligned iff any of the low sz address bits is set
    const uint64_t mis = (ea & ((1ull << (sz & 3)) - 1)) != 0;
    const uint64_t uopc = i.io_req_bits_uop_uopc;
    const uint64_t ldst = (uopc == 1) | (uopc == 2) | (uopc == 67);
    o.io_lsu_io_req_bits_mxcpt_valid = vld & mis & ldst;
    o.io_lsu_io_req_bits_sfence_valid = vld & (i.io_req_bits_uop_mem_cmd == 0x14);
    o.io_lsu_io_req_bits_sfence_bits_rs1 = sz & 1;
    o.io_lsu_io_req_bits_sfence_bits_rs2 = (sz >> 1) & 1;
    o.io_lsu_io_req_bits_sfence_bits_addr = rs1 & ((1ull << 39) - 1);
  }
  void latch() override {}
};

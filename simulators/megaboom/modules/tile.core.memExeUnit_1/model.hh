#pragma once
#include "kernel/module.hh"
#include "kernel/copy.hh"
#include "ALUExeUnit_ports.hh"
#include <cstddef>
#include <cstring>
// ALUExeUnit (memExeUnit): purely combinational wrapper around MemAddrCalcUnit
// (numStages = 0) plus pass-through of LSU ll responses. No state.
struct ALUExeUnitModel : boomcpp::Module<ALUExeUnitPorts> {
  void init() override {}
  using In = decltype(Ports::in);
  using Out = decltype(Ports::out);
  // The pass-through uop fields are laid out in the same order on both sides: copy them as blocks.
  static constexpr size_t kReqBytes =
      offsetof(In, io_req_bits_uop_debug_seqno) + 8 - offsetof(In, io_req_valid);
  static_assert(offsetof(Out, io_lsu_io_req_bits_uop_debug_seqno) + 8 - offsetof(Out, io_lsu_io_req_valid) == kReqBytes);
  static_assert(kReqBytes == 79 * 8);
  static constexpr size_t kIrespBytes =
      offsetof(In, io_lsu_io_iresp_bits_uop_dst_rtype) + 8 - offsetof(In, io_lsu_io_iresp_valid);
  static_assert(offsetof(Out, io_ll_iresp_bits_uop_dst_rtype) + 8 - offsetof(Out, io_ll_iresp_valid) == kIrespBytes);
  static_assert(kIrespBytes == 6 * 8);
  static constexpr size_t kFrespBytes =
      offsetof(In, io_lsu_io_fresp_bits_uop_fp_val) + 8 - offsetof(In, io_lsu_io_fresp_valid);
  static_assert(offsetof(Out, io_ll_fresp_bits_uop_fp_val) + 8 - offsetof(Out, io_ll_fresp_valid) == kFrespBytes);
  static_assert(kFrespBytes == 11 * 8);
  void evaluate() override {
    auto& i = ports.in;
    auto& o = ports.out;
    boomcpp::copy_words<kIrespBytes>(&o.io_ll_iresp_valid, &i.io_lsu_io_iresp_valid);   // inline copies (kernel/copy.hh), not libc calls
    o.io_ll_iresp_bits_data[0] = i.io_lsu_io_iresp_bits_data;
    o.io_ll_iresp_bits_data[1] = 0;
    boomcpp::copy_words<kFrespBytes>(&o.io_ll_fresp_valid, &i.io_lsu_io_fresp_valid);
    o.io_ll_fresp_bits_data = i.io_lsu_io_fresp_bits_data;
    boomcpp::copy_words<kReqBytes>(&o.io_lsu_io_req_valid, &i.io_req_valid);
    const uint64_t vld = i.io_req_valid & (i.io_req_bits_uop_fu_code >> 2) & 1;
    o.io_lsu_io_req_valid = vld &
        ((i.io_req_bits_uop_br_mask & i.io_brupdate_b1_mispredict_mask) == 0);
    o.io_lsu_io_req_bits_uop_br_mask = i.io_req_bits_uop_br_mask & ~i.io_brupdate_b1_resolve_mask;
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
    const bool mis = sz < 4 && (ea & ((1ull << sz) - 1)) != 0;
    const uint64_t uopc = i.io_req_bits_uop_uopc;
    o.io_lsu_io_req_bits_mxcpt_valid = vld & mis & (uopc == 1 || uopc == 2 || uopc == 67);
    o.io_lsu_io_req_bits_sfence_valid = vld & (i.io_req_bits_uop_mem_cmd == 0x14);
    o.io_lsu_io_req_bits_sfence_bits_rs1 = sz & 1;
    o.io_lsu_io_req_bits_sfence_bits_rs2 = (sz >> 1) & 1;
    o.io_lsu_io_req_bits_sfence_bits_addr = rs1 & ((1ull << 39) - 1);
  }
  void latch() override {}
};

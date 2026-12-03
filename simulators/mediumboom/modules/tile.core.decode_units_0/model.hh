#pragma once
#include "kernel/module.hh"
#include "DecodeUnit_ports.hh"
// DecodeUnit (tile.core.decode_units_0): purely combinational, no state.
// decode_body.inc is generated from DecodeUnit.sv by gen_decode.py.
// Speed: everything that depends only on the instruction word (the PLA) is computed by decode_body.inc with all other
// inputs zero and memoized in a direct-mapped table keyed by the full inst value; evaluate() then folds in the few
// non-inst inputs (exception, exc_cause, flush_on_commit, passthroughs) with the same expressions as the RTL.
// Configuration constants (the only place configuration values live).
namespace decode_params {
constexpr unsigned ftqEntries = 40;
constexpr unsigned log2Ceil(unsigned n) { unsigned b = 0; while ((1u << b) < n) ++b; return b; }
constexpr unsigned ftqIdxBits = log2Ceil(ftqEntries);  // MicroOp.ftq_idx width
constexpr uint64_t ftqIdxMask = (1ull << ftqIdxBits) - 1;
}  // namespace decode_params

struct DecodeUnitModel : boomcpp::Module<DecodeUnitPorts> {
  static constexpr bool STATELESS = true;
  struct Entry {
    uint64_t tag;       // inst (~0 = empty; inst is 32 bits wide so never matches)
    uint32_t imm;       // imm_packed
    uint16_t fu;        // fu_code
    uint8_t uopc, iq, mem_cmd, mem_size, rt;  // rt = dst_rtype | lrs1_rtype<<2 | lrs2_rtype<<4
    uint32_t fl;        // flag bits, see F_*
  };
  enum : uint32_t {
    F_IS_BR = 1u << 0, F_JALR = 1u << 1, F_JAL = 1u << 2, F_BYP = 1u << 3, F_SIGNED = 1u << 4, F_FENCE = 1u << 5,
    F_FENCEI = 1u << 6, F_AMO = 1u << 7, F_LDQ = 1u << 8, F_STQ = 1u << 9, F_PC2EPC = 1u << 10, F_UNIQUE = 1u << 11,
    F_FLUSH = 1u << 12, F_LDST_VAL = 1u << 13, F_FRS3 = 1u << 14, F_FPVAL = 1u << 15, F_FPSINGLE = 1u << 16,
    F_ILLEGAL = 1u << 17, F_CSR_EN = 1u << 18, F_CSR_REN = 1u << 19, F_SYS = 1u << 20,
  };
  static constexpr unsigned CACHE_BITS = 11;
  Entry cache_[1u << CACHE_BITS];

  DecodeUnitModel() { clear_cache(); }
  void clear_cache() { for (auto& e : cache_) e.tag = ~0ull; }
  void init() override { clear_cache(); }

  __attribute__((noinline)) static void fill(Entry& ent, const uint64_t inst) {
    DecodeUnitPorts p{};
    p.in.io_enq_uop_inst = inst;
    auto& in = p.in; auto& out = p.out;
#include "decode_body.inc"
    // with every non-inst input zero: exception == illegal-instruction term, flush_on_commit == inst-only term
    ent.tag = inst;
    ent.imm = (uint32_t)out.io_deq_uop_imm_packed;
    ent.fu = (uint16_t)out.io_deq_uop_fu_code;
    ent.uopc = (uint8_t)out.io_deq_uop_uopc;
    ent.iq = (uint8_t)out.io_deq_uop_iq_type;
    ent.mem_cmd = (uint8_t)out.io_deq_uop_mem_cmd;
    ent.mem_size = (uint8_t)out.io_deq_uop_mem_size;
    ent.rt = (uint8_t)(out.io_deq_uop_dst_rtype | (out.io_deq_uop_lrs1_rtype << 2) | (out.io_deq_uop_lrs2_rtype << 4));
    uint32_t f = 0;
    f |= out.io_deq_uop_is_br ? F_IS_BR : 0;
    f |= out.io_deq_uop_is_jalr ? F_JALR : 0;
    f |= out.io_deq_uop_is_jal ? F_JAL : 0;
    f |= out.io_deq_uop_bypassable ? F_BYP : 0;
    f |= out.io_deq_uop_mem_signed ? F_SIGNED : 0;
    f |= out.io_deq_uop_is_fence ? F_FENCE : 0;
    f |= out.io_deq_uop_is_fencei ? F_FENCEI : 0;
    f |= out.io_deq_uop_is_amo ? F_AMO : 0;
    f |= out.io_deq_uop_uses_ldq ? F_LDQ : 0;
    f |= out.io_deq_uop_uses_stq ? F_STQ : 0;
    f |= out.io_deq_uop_is_sys_pc2epc ? F_PC2EPC : 0;
    f |= out.io_deq_uop_is_unique ? F_UNIQUE : 0;
    f |= out.io_deq_uop_flush_on_commit ? F_FLUSH : 0;
    f |= out.io_deq_uop_ldst_val ? F_LDST_VAL : 0;
    f |= out.io_deq_uop_frs3_en ? F_FRS3 : 0;
    f |= out.io_deq_uop_fp_val ? F_FPVAL : 0;
    f |= out.io_deq_uop_fp_single ? F_FPSINGLE : 0;
    f |= out.io_deq_uop_exception ? F_ILLEGAL : 0;
    f |= (csr_en & 1) ? F_CSR_EN : 0;
    f |= (csr_ren & 1) ? F_CSR_REN : 0;
    f |= ((uint64_t)(cs_uopc == 0x6Bull) | (uint64_t)(cs_csr_cmd == 0x4ull)) ? F_SYS : 0;
    ent.fl = f;
  }

  void evaluate() override {
    auto& in = ports.in; auto& out = ports.out;
    const uint64_t inst = in.io_enq_uop_inst;
    Entry& e = cache_[((uint32_t)inst * 0x9E3779B1u) >> (32 - CACHE_BITS)];
    if (__builtin_expect(e.tag != inst, 0)) fill(e, inst);
    const uint32_t f = e.fl;
    const uint64_t csr_en = (f >> 18) & 1, ncsr_ren = (~f >> 19) & 1;
    const uint64_t _GEN = (in.io_interrupt & (~in.io_enq_uop_is_sfb & 0x1ull));
    out.io_deq_uop_uopc = e.uopc;
    out.io_deq_uop_inst = inst & 0xFFFFFFFFull;
    out.io_deq_uop_debug_inst = in.io_enq_uop_debug_inst & 0xFFFFFFFFull;
    out.io_deq_uop_is_rvc = in.io_enq_uop_is_rvc & 0x1ull;
    out.io_deq_uop_debug_pc = in.io_enq_uop_debug_pc & 0xFFFFFFFFFFull;
    out.io_deq_uop_iq_type = e.iq;
    out.io_deq_uop_fu_code = e.fu;
    out.io_deq_uop_is_br = f & 1;
    out.io_deq_uop_is_jalr = (f >> 1) & 1;
    out.io_deq_uop_is_jal = (f >> 2) & 1;
    out.io_deq_uop_is_sfb = in.io_enq_uop_is_sfb & 0x1ull;
    out.io_deq_uop_ftq_idx = in.io_enq_uop_ftq_idx & decode_params::ftqIdxMask;
    out.io_deq_uop_edge_inst = in.io_enq_uop_edge_inst & 0x1ull;
    out.io_deq_uop_pc_lob = in.io_enq_uop_pc_lob & 0x3Full;
    out.io_deq_uop_taken = in.io_enq_uop_taken & 0x1ull;
    out.io_deq_uop_imm_packed = e.imm;
    out.io_deq_uop_exception = ((((((((_GEN | in.io_enq_uop_bp_debug_if) | in.io_enq_uop_bp_xcpt_if) |
        in.io_enq_uop_xcpt_pf_if) | in.io_enq_uop_xcpt_ae_if) | ((f >> 17) & 1)) |
        (((f >> 15) & 1) & in.io_csr_decode_fp_illegal)) |
        (csr_en & (in.io_csr_decode_read_illegal | (ncsr_ren & in.io_csr_decode_write_illegal)))) |
        (((f >> 20) & 1) & in.io_csr_decode_system_illegal)) & 0x1ull;
    out.io_deq_uop_exc_cause = (_GEN ? in.io_interrupt_cause : (((uint64_t)0x0ull << 4) | (uint64_t)(in.io_enq_uop_bp_debug_if ? 0xEull : (in.io_enq_uop_bp_xcpt_if ? 0x3ull : (in.io_enq_uop_xcpt_pf_if ? 0xCull : (((uint64_t)0x0ull << 2) | (uint64_t)(in.io_enq_uop_xcpt_ae_if ? 0x1ull : 0x2ull))))))) & 0xFFFFFFFFFFFFFFFFull;
    out.io_deq_uop_bypassable = (f >> 3) & 1;
    out.io_deq_uop_mem_cmd = e.mem_cmd;
    out.io_deq_uop_mem_size = e.mem_size;
    out.io_deq_uop_mem_signed = (f >> 4) & 1;
    out.io_deq_uop_is_fence = (f >> 5) & 1;
    out.io_deq_uop_is_fencei = (f >> 6) & 1;
    out.io_deq_uop_is_amo = (f >> 7) & 1;
    out.io_deq_uop_uses_ldq = (f >> 8) & 1;
    out.io_deq_uop_uses_stq = (f >> 9) & 1;
    out.io_deq_uop_is_sys_pc2epc = (f >> 10) & 1;
    out.io_deq_uop_is_unique = (f >> 11) & 1;
    out.io_deq_uop_flush_on_commit = (((f >> 12) & 1) | ((csr_en & ncsr_ren) & in.io_csr_decode_write_flush)) & 0x1ull;
    out.io_deq_uop_ldst = (inst >> 7) & 0x1Full;
    out.io_deq_uop_lrs1 = (inst >> 15) & 0x1Full;
    out.io_deq_uop_lrs2 = (inst >> 20) & 0x1Full;
    out.io_deq_uop_lrs3 = (inst >> 27) & 0x1Full;
    out.io_deq_uop_ldst_val = (f >> 13) & 1;
    out.io_deq_uop_dst_rtype = e.rt & 3;
    out.io_deq_uop_lrs1_rtype = (e.rt >> 2) & 3;
    out.io_deq_uop_lrs2_rtype = (e.rt >> 4) & 3;
    out.io_deq_uop_frs3_en = (f >> 14) & 1;
    out.io_deq_uop_fp_val = (f >> 15) & 1;
    out.io_deq_uop_fp_single = (f >> 16) & 1;
    out.io_deq_uop_xcpt_pf_if = in.io_enq_uop_xcpt_pf_if & 0x1ull;
    out.io_deq_uop_xcpt_ae_if = in.io_enq_uop_xcpt_ae_if & 0x1ull;
    out.io_deq_uop_bp_debug_if = in.io_enq_uop_bp_debug_if & 0x1ull;
    out.io_deq_uop_bp_xcpt_if = in.io_enq_uop_bp_xcpt_if & 0x1ull;
    out.io_deq_uop_debug_fsrc = in.io_enq_uop_debug_fsrc & 0x3ull;
    out.io_csr_decode_inst = inst & 0xFFFFFFFFull;
  }
  // Partial evaluation 0 (modules/tile.core/gen/vgen_sched.py PARTIALS): the CSR decode request is the instruction word
  // itself, written before the CSR file's decode runs; the full evaluate() follows with the CSR decode results.
  void eval_partial(int) { ports.out.io_csr_decode_inst = ports.in.io_enq_uop_inst & 0xFFFFFFFFull; }
  void latch() override {}
};

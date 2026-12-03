#pragma once
#include "kernel/module.hh"
#include "DecodeUnit_ports.hh"
// DecodeUnit (tile.core.decode_units_N): purely combinational, no state.
// decode_body.inc is generated from rtl/verilog/DecodeUnit.sv by gen_decode.py
// (re-run `python3 gen_decode.py ../../rtl/verilog/DecodeUnit.sv decode_body.inc` on a config change).
//
// Speed: every inst-only output is a pure function of io_enq_uop_inst, so it is memoized in a direct-mapped table
// (decode_memo).  The input-dependent outputs (exception, flush_on_commit) are monotone ORs of products in which
// each csr_decode input appears once, so the table stores, per inst, the value with all those inputs 0 and with each
// one alone set; the per-cycle value is recombined from those bits.  The table caches a pure function, so it never
// needs invalidation and is shared by all instances.

// ---- configuration (the only config-dependent value this module sees) ----
namespace decode_params {
constexpr unsigned ftqEntries = 40;
constexpr unsigned log2Ceil(unsigned n) { unsigned b = 0; while ((1u << b) < n) ++b; return b; }
constexpr unsigned ftqIdxBits = log2Ceil(ftqEntries);  // width of uop.ftq_idx
constexpr uint64_t ftqIdxMask = (1ull << ftqIdxBits) - 1;
}  // namespace decode_params

namespace decode_memo {
// The generated decode, verbatim (full output for given inputs).
inline void decode_full(const decltype(DecodeUnitPorts::in)& in, decltype(DecodeUnitPorts::out)& out) {
  const uint64_t inst = in.io_enq_uop_inst;
#include "decode_body.inc"
}

struct Entry {
  uint32_t key;
  uint32_t imm_packed;
  uint16_t fu_code;
  uint8_t uopc, iq_type, mem_cmd, mem_size, dst_rtype, lrs1_rtype, lrs2_rtype;
  uint8_t is_br, is_jalr, is_jal, bypassable, mem_signed, is_fence, is_fencei, is_amo, uses_ldq, uses_stq;
  uint8_t is_sys_pc2epc, is_unique, ldst_val, frs3_en, fp_val, fp_single;
  uint8_t exc;    // bit0: base, bit1: &fp_illegal, bit2: &read_illegal, bit3: &write_illegal, bit4: &system_illegal
  uint8_t flush;  // bit0: base, bit1: &write_flush
};

inline void fill(Entry& e, uint32_t inst) {
  decltype(DecodeUnitPorts::in) in{};
  decltype(DecodeUnitPorts::out) o{};
  in.io_enq_uop_inst = inst;
  decode_full(in, o);
  e.key = inst;
  e.imm_packed = (uint32_t)o.io_deq_uop_imm_packed; e.fu_code = (uint16_t)o.io_deq_uop_fu_code;
  e.uopc = o.io_deq_uop_uopc; e.iq_type = o.io_deq_uop_iq_type; e.mem_cmd = o.io_deq_uop_mem_cmd;
  e.mem_size = o.io_deq_uop_mem_size; e.dst_rtype = o.io_deq_uop_dst_rtype;
  e.lrs1_rtype = o.io_deq_uop_lrs1_rtype; e.lrs2_rtype = o.io_deq_uop_lrs2_rtype;
  e.is_br = o.io_deq_uop_is_br; e.is_jalr = o.io_deq_uop_is_jalr; e.is_jal = o.io_deq_uop_is_jal;
  e.bypassable = o.io_deq_uop_bypassable; e.mem_signed = o.io_deq_uop_mem_signed; e.is_fence = o.io_deq_uop_is_fence;
  e.is_fencei = o.io_deq_uop_is_fencei; e.is_amo = o.io_deq_uop_is_amo; e.uses_ldq = o.io_deq_uop_uses_ldq;
  e.uses_stq = o.io_deq_uop_uses_stq; e.is_sys_pc2epc = o.io_deq_uop_is_sys_pc2epc; e.is_unique = o.io_deq_uop_is_unique;
  e.ldst_val = o.io_deq_uop_ldst_val; e.frs3_en = o.io_deq_uop_frs3_en; e.fp_val = o.io_deq_uop_fp_val;
  e.fp_single = o.io_deq_uop_fp_single;
  uint8_t exc = (uint8_t)o.io_deq_uop_exception, flush = (uint8_t)o.io_deq_uop_flush_on_commit;
  in.io_csr_decode_fp_illegal = 1; decode_full(in, o); exc |= (uint8_t)(o.io_deq_uop_exception << 1);
  in.io_csr_decode_fp_illegal = 0; in.io_csr_decode_read_illegal = 1; decode_full(in, o);
  exc |= (uint8_t)(o.io_deq_uop_exception << 2);
  in.io_csr_decode_read_illegal = 0; in.io_csr_decode_write_illegal = 1; decode_full(in, o);
  exc |= (uint8_t)(o.io_deq_uop_exception << 3);
  in.io_csr_decode_write_illegal = 0; in.io_csr_decode_system_illegal = 1; decode_full(in, o);
  exc |= (uint8_t)(o.io_deq_uop_exception << 4);
  in.io_csr_decode_system_illegal = 0; in.io_csr_decode_write_flush = 1; decode_full(in, o);
  flush |= (uint8_t)(o.io_deq_uop_flush_on_commit << 1);
  e.exc = exc; e.flush = flush;
}

constexpr unsigned BITS = 10, SIZE = 1u << BITS;
struct Table {
  Entry e[SIZE];
  Table() { Entry z; fill(z, 0); for (auto& x : e) x = z; }  // every slot valid (key 0 decoded)
};
inline Table table;
inline unsigned index(uint32_t inst) { return (inst * 0x9E3779B1u) >> (32 - BITS); }
}  // namespace decode_memo

struct DecodeUnitModel : boomcpp::Module<DecodeUnitPorts> {
  // No state: the outputs are a pure function of the inputs, so the tree may skip even the first evaluation of a
  // cycle when the inputs equal those of the last evaluation (kernel/merged.hh, LeafNode).
  static constexpr bool STATELESS = true;
  void init() override {}
  void evaluate() override {
    auto& in = ports.in; auto& out = ports.out;
    const uint32_t inst = (uint32_t)in.io_enq_uop_inst;
    decode_memo::Entry& e = decode_memo::table.e[decode_memo::index(inst)];
    if (__builtin_expect(e.key != inst, 0)) decode_memo::fill(e, inst);
    out.io_deq_uop_uopc = e.uopc;
    out.io_deq_uop_inst = inst;
    out.io_deq_uop_debug_inst = in.io_enq_uop_debug_inst & 0xFFFFFFFFull;
    out.io_deq_uop_is_rvc = in.io_enq_uop_is_rvc & 0x1ull;
    out.io_deq_uop_debug_pc = in.io_enq_uop_debug_pc & 0xFFFFFFFFFFull;
    out.io_deq_uop_iq_type = e.iq_type;
    out.io_deq_uop_fu_code = e.fu_code;
    out.io_deq_uop_is_br = e.is_br;
    out.io_deq_uop_is_jalr = e.is_jalr;
    out.io_deq_uop_is_jal = e.is_jal;
    out.io_deq_uop_is_sfb = in.io_enq_uop_is_sfb & 0x1ull;
    // ftq_idx is a pass-through whose width follows ftqEntries.
    out.io_deq_uop_ftq_idx = in.io_enq_uop_ftq_idx & decode_params::ftqIdxMask;
    out.io_deq_uop_edge_inst = in.io_enq_uop_edge_inst & 0x1ull;
    out.io_deq_uop_pc_lob = in.io_enq_uop_pc_lob & 0x3Full;
    out.io_deq_uop_taken = in.io_enq_uop_taken & 0x1ull;
    out.io_deq_uop_imm_packed = e.imm_packed;
    const uint64_t _GEN = (in.io_interrupt & (~in.io_enq_uop_is_sfb & 0x1ull));
    const uint64_t x = e.exc;
    out.io_deq_uop_exception =
        (_GEN | in.io_enq_uop_bp_debug_if | in.io_enq_uop_bp_xcpt_if | in.io_enq_uop_xcpt_pf_if |
         in.io_enq_uop_xcpt_ae_if | x | ((x >> 1) & in.io_csr_decode_fp_illegal) |
         ((x >> 2) & in.io_csr_decode_read_illegal) | ((x >> 3) & in.io_csr_decode_write_illegal) |
         ((x >> 4) & in.io_csr_decode_system_illegal)) & 0x1ull;
    out.io_deq_uop_exc_cause = (_GEN ? in.io_interrupt_cause : (uint64_t)(in.io_enq_uop_bp_debug_if ? 0xEull : (in.io_enq_uop_bp_xcpt_if ? 0x3ull : (in.io_enq_uop_xcpt_pf_if ? 0xCull : (in.io_enq_uop_xcpt_ae_if ? 0x1ull : 0x2ull)))));
    out.io_deq_uop_bypassable = e.bypassable;
    out.io_deq_uop_mem_cmd = e.mem_cmd;
    out.io_deq_uop_mem_size = e.mem_size;
    out.io_deq_uop_mem_signed = e.mem_signed;
    out.io_deq_uop_is_fence = e.is_fence;
    out.io_deq_uop_is_fencei = e.is_fencei;
    out.io_deq_uop_is_amo = e.is_amo;
    out.io_deq_uop_uses_ldq = e.uses_ldq;
    out.io_deq_uop_uses_stq = e.uses_stq;
    out.io_deq_uop_is_sys_pc2epc = e.is_sys_pc2epc;
    out.io_deq_uop_is_unique = e.is_unique;
    const uint64_t f = e.flush;
    out.io_deq_uop_flush_on_commit = (f | ((f >> 1) & in.io_csr_decode_write_flush)) & 0x1ull;
    out.io_deq_uop_ldst = (inst >> 7) & 0x1Fu;
    out.io_deq_uop_lrs1 = (inst >> 15) & 0x1Fu;
    out.io_deq_uop_lrs2 = (inst >> 20) & 0x1Fu;
    out.io_deq_uop_lrs3 = (inst >> 27) & 0x1Fu;
    out.io_deq_uop_ldst_val = e.ldst_val;
    out.io_deq_uop_dst_rtype = e.dst_rtype;
    out.io_deq_uop_lrs1_rtype = e.lrs1_rtype;
    out.io_deq_uop_lrs2_rtype = e.lrs2_rtype;
    out.io_deq_uop_frs3_en = e.frs3_en;
    out.io_deq_uop_fp_val = e.fp_val;
    out.io_deq_uop_fp_single = e.fp_single;
    out.io_deq_uop_xcpt_pf_if = in.io_enq_uop_xcpt_pf_if & 0x1ull;
    out.io_deq_uop_xcpt_ae_if = in.io_enq_uop_xcpt_ae_if & 0x1ull;
    out.io_deq_uop_bp_debug_if = in.io_enq_uop_bp_debug_if & 0x1ull;
    out.io_deq_uop_bp_xcpt_if = in.io_enq_uop_bp_xcpt_if & 0x1ull;
    out.io_deq_uop_debug_fsrc = in.io_enq_uop_debug_fsrc & 0x3ull;
    out.io_csr_decode_inst = inst;
  }
  // Partial evaluation 0 (modules/tile.core/gen/vgen_sched.py PARTIALS): the CSR decode request is the instruction word
  // itself, written before the CSR file's decode runs; the full evaluate() follows with the CSR decode results.
  void eval_partial(int) { ports.out.io_csr_decode_inst = ports.in.io_enq_uop_inst & 0xFFFFFFFFull; }
  void latch() override {}
};

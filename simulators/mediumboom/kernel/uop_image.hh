// Shared dispatch-uop image (iteration 50, modules/tile.core/gen/vgen_sched.py DIS_SHARE).  One MicroOp as the core glue
// stores it for the LSU (io_lsu_dis_uops_<w>_bits_*: the full MicroOp, one 64-bit word per field in port-spec order).
// The core glue writes each dispatched uop ONCE, into this layout (the LSU's input words through the forward pointer, or
// the core's own output words when nobody forwards), and the other dispatch consumers (int/mem issue units, FpPipeline,
// ROB) read their lanes through a pointer to it instead of receiving copies.  The glue static_asserts every field offset
// against BoomCorePorts (fixup_setup); a consumer static_asserts the fields it reads exist.  Field widths (bits) in
// comments; every field is a whole uint64_t word holding the zero-extended value, as in the port structs.
#pragma once
#include <cstdint>
namespace boomcpp {
struct UopImage {
  uint64_t uopc;  // 7
  uint64_t inst;  // 32
  uint64_t debug_inst;  // 32
  uint64_t is_rvc;  // 1
  uint64_t debug_pc;  // 40
  uint64_t iq_type;  // 3
  uint64_t fu_code;  // 10
  uint64_t ctrl_br_type;  // 4
  uint64_t ctrl_op1_sel;  // 2
  uint64_t ctrl_op2_sel;  // 3
  uint64_t ctrl_imm_sel;  // 3
  uint64_t ctrl_op_fcn;  // 5
  uint64_t ctrl_fcn_dw;  // 1
  uint64_t ctrl_csr_cmd;  // 3
  uint64_t ctrl_is_load;  // 1
  uint64_t ctrl_is_sta;  // 1
  uint64_t ctrl_is_std;  // 1
  uint64_t iw_state;  // 2
  uint64_t iw_p1_poisoned;  // 1
  uint64_t iw_p2_poisoned;  // 1
  uint64_t is_br;  // 1
  uint64_t is_jalr;  // 1
  uint64_t is_jal;  // 1
  uint64_t is_sfb;  // 1
  uint64_t br_mask;  // 20
  uint64_t br_tag;  // 5
  uint64_t ftq_idx;  // 6
  uint64_t edge_inst;  // 1
  uint64_t pc_lob;  // 6
  uint64_t taken;  // 1
  uint64_t imm_packed;  // 20
  uint64_t csr_addr;  // 12
  uint64_t rob_idx;  // 7
  uint64_t ldq_idx;  // 5
  uint64_t stq_idx;  // 5
  uint64_t rxq_idx;  // 2
  uint64_t pdst;  // 7
  uint64_t prs1;  // 7
  uint64_t prs2;  // 7
  uint64_t prs3;  // 7
  uint64_t prs1_busy;  // 1
  uint64_t prs2_busy;  // 1
  uint64_t prs3_busy;  // 1
  uint64_t stale_pdst;  // 7
  uint64_t exception;  // 1
  uint64_t exc_cause;  // 64
  uint64_t bypassable;  // 1
  uint64_t mem_cmd;  // 5
  uint64_t mem_size;  // 2
  uint64_t mem_signed;  // 1
  uint64_t is_fence;  // 1
  uint64_t is_fencei;  // 1
  uint64_t is_amo;  // 1
  uint64_t uses_ldq;  // 1
  uint64_t uses_stq;  // 1
  uint64_t is_sys_pc2epc;  // 1
  uint64_t is_unique;  // 1
  uint64_t flush_on_commit;  // 1
  uint64_t ldst_is_rs1;  // 1
  uint64_t ldst;  // 6
  uint64_t lrs1;  // 6
  uint64_t lrs2;  // 6
  uint64_t lrs3;  // 6
  uint64_t ldst_val;  // 1
  uint64_t dst_rtype;  // 2
  uint64_t lrs1_rtype;  // 2
  uint64_t lrs2_rtype;  // 2
  uint64_t frs3_en;  // 1
  uint64_t fp_val;  // 1
  uint64_t fp_single;  // 1
  uint64_t xcpt_pf_if;  // 1
  uint64_t xcpt_ae_if;  // 1
  uint64_t xcpt_ma_if;  // 1
  uint64_t bp_debug_if;  // 1
  uint64_t bp_xcpt_if;  // 1
  uint64_t debug_fsrc;  // 2
  uint64_t debug_tsrc;  // 2
  uint64_t debug_seqno;  // 64
};
static_assert(sizeof(UopImage) == 78 * 8, "UopImage: one word per field");
}  // namespace boomcpp

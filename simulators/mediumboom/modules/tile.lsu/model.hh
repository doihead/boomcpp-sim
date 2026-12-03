#pragma once
// LSU (tile.lsu) model.  Configuration constants (lane counts, queue sizes, TLB geometry) live in params.hh;
// lane-indexed ports are addressed through their per-lane strides (lanes.hh).  The NBDTLB child is modelled
// in dtlb.hh (Sv39 + PMA/PMP + PTW refill).
#include "kernel/module.hh"
#include "LSU_ports.hh"
#include "params.hh"
#include "lanes.hh"
#include "dtlb.hh"
#include "kernel/sect_prof.hh"
#include <cstring>

namespace lsu {

#define LSU_UOP_COMMON(X) X(uopc) X(inst) X(debug_inst) X(is_rvc) X(debug_pc) X(iq_type) X(fu_code) \
  X(ctrl_br_type) X(ctrl_op1_sel) X(ctrl_op2_sel) X(ctrl_imm_sel) X(ctrl_op_fcn) X(ctrl_fcn_dw) X(ctrl_csr_cmd) \
  X(ctrl_is_load) X(ctrl_is_sta) X(ctrl_is_std) X(iw_state) X(is_br) X(is_jalr) X(is_jal) X(is_sfb) X(br_mask) \
  X(br_tag) X(ftq_idx) X(edge_inst) X(pc_lob) X(taken) X(imm_packed) X(csr_addr) X(rob_idx) X(ldq_idx) X(stq_idx) \
  X(rxq_idx) X(pdst) X(prs1) X(prs2) X(prs3) X(prs1_busy) X(prs2_busy) X(prs3_busy) X(stale_pdst) X(exception) \
  X(exc_cause) X(bypassable) X(mem_cmd) X(mem_size) X(mem_signed) X(is_fence) X(is_fencei) X(is_amo) X(uses_ldq) \
  X(uses_stq) X(is_sys_pc2epc) X(is_unique) X(flush_on_commit) X(ldst_is_rs1) X(ldst) X(lrs1) X(lrs2) X(lrs3) \
  X(ldst_val) X(dst_rtype) X(lrs1_rtype) X(lrs2_rtype) X(frs3_en) X(fp_val) X(fp_single) X(xcpt_pf_if) \
  X(xcpt_ae_if) X(xcpt_ma_if) X(bp_debug_if) X(bp_xcpt_if) X(debug_fsrc) X(debug_tsrc) X(debug_seqno)
#define LSU_UOP_DISONLY(X) X(iw_p1_poisoned) X(iw_p2_poisoned)
#define LSU_UOP_EXEONLY(X) X(ppred) X(ppred_busy)
#define LSU_UOP_ALL(X) LSU_UOP_COMMON(X) LSU_UOP_DISONLY(X) LSU_UOP_EXEONLY(X)

// Compact storage: the wide fields get 64/32-bit slots, br_mask (maxBrCount bits) 64, everything else <= 16 bits.
// Field order: the 24-byte prefix is the RespUop layout and its first 16 bytes the MiniUop layout (pinned below), so
// the pipeline-register copies of a uop are plain block copies.
struct Uop {
  uint64_t br_mask;
  uint8_t rob_idx, ldq_idx, stq_idx, pdst, fp_val, uses_ldq, mem_size, is_amo;
  uint8_t uopc, uses_stq, dst_rtype, pad_[5];
  uint64_t debug_pc, exc_cause, debug_seqno;
  uint32_t inst, debug_inst, imm_packed;
  uint16_t fu_code, csr_addr;
  uint8_t is_rvc, iq_type, ctrl_br_type, ctrl_op1_sel, ctrl_op2_sel, ctrl_imm_sel, ctrl_op_fcn, ctrl_fcn_dw,
    ctrl_csr_cmd, ctrl_is_load, ctrl_is_sta, ctrl_is_std, iw_state, is_br, is_jalr, is_jal, is_sfb, br_tag, ftq_idx,
    edge_inst, pc_lob, taken, rxq_idx, prs1, prs2, prs3, prs1_busy, prs2_busy,
    prs3_busy, stale_pdst, exception, bypassable, mem_cmd, mem_signed, is_fence, is_fencei,
    is_sys_pc2epc, is_unique, flush_on_commit, ldst_is_rs1, ldst, lrs1, lrs2, lrs3, ldst_val,
    lrs1_rtype, lrs2_rtype, frs3_en, fp_single, xcpt_pf_if, xcpt_ae_if, xcpt_ma_if, bp_debug_if,
    bp_xcpt_if, debug_fsrc, debug_tsrc, iw_p1_poisoned, iw_p2_poisoned, ppred, ppred_busy;
};
inline Uop null_uop() { Uop u; std::memset(&u, 0, sizeof u); u.dst_rtype = 2; return u; }
inline Uop zero_uop() { Uop u; std::memset(&u, 0, sizeof u); return u; }
inline const Uop kNullUop = null_uop();
inline const Uop kHellaUop = [] { Uop u = null_uop(); u.mem_size = 3; return u; }();
// The few uop fields the pipeline registers below need: the first 16 bytes of a Uop.
struct MiniUop { uint64_t br_mask; uint8_t rob_idx, ldq_idx, stq_idx, pdst, fp_val, uses_ldq, mem_size, is_amo; };
// The uop fields the registered iresp / fresp outputs read: the first 24 bytes of a Uop.
struct RespUop { uint64_t br_mask; uint8_t rob_idx, ldq_idx, stq_idx, pdst, fp_val, uses_ldq, mem_size, is_amo; uint8_t uopc, uses_stq, dst_rtype, pad_[5]; };
#define LSU_SAME_OFF(T, f) static_assert(offsetof(T, f) == offsetof(Uop, f), "uop prefix layout: " #T "::" #f)
LSU_SAME_OFF(MiniUop, br_mask); LSU_SAME_OFF(MiniUop, rob_idx); LSU_SAME_OFF(MiniUop, ldq_idx); LSU_SAME_OFF(MiniUop, stq_idx);
LSU_SAME_OFF(MiniUop, pdst); LSU_SAME_OFF(MiniUop, fp_val); LSU_SAME_OFF(MiniUop, uses_ldq); LSU_SAME_OFF(MiniUop, mem_size); LSU_SAME_OFF(MiniUop, is_amo);
LSU_SAME_OFF(RespUop, br_mask); LSU_SAME_OFF(RespUop, rob_idx); LSU_SAME_OFF(RespUop, stq_idx); LSU_SAME_OFF(RespUop, pdst);
LSU_SAME_OFF(RespUop, mem_size); LSU_SAME_OFF(RespUop, is_amo); LSU_SAME_OFF(RespUop, uopc); LSU_SAME_OFF(RespUop, uses_stq);
LSU_SAME_OFF(RespUop, dst_rtype); LSU_SAME_OFF(RespUop, fp_val);
#undef LSU_SAME_OFF
static_assert(sizeof(MiniUop) == 16 && sizeof(RespUop) == 24 && sizeof(Uop) >= 24, "uop prefix sizes");
inline RespUop resp_uop(const Uop& u) { RespUop r; std::memcpy(&r, &u, sizeof r); return r; }
inline MiniUop mini(const Uop& u) { MiniUop r; std::memcpy(&r, &u, sizeof r); return r; }

using QMask = uint64_t;  // one bit per LDQ / STQ entry

// The 1-bit-per-entry flags of the queues live in QMask bit vectors of the model (lq_* / sq_*), the LDQ store
// dependence masks in a dense array (lq_dep); the entries keep the wide payload only.
struct LdqE {
  Uop uop;
  uint64_t addr;
  uint32_t youngest_stq_idx;
  uint32_t forward_stq_idx;
};
struct StqE {
  Uop uop;
  uint64_t addr;
  uint64_t data;
};
static inline bool tb(QMask m, uint32_t i) { return (m >> i) & 1; }
static inline void setb(QMask& m, uint32_t i, bool v) { m = (m & ~(1ull << i)) | ((QMask)v << i); }
// Stage-1 copy of a queue entry: only what the mem stage reads.
struct MemE { bool valid, addr_valid, addr_is_virtual, data_valid; QMask st_dep_mask; MiniUop uop; };
inline const MemE kZeroMemE{};

template <int N> static inline uint32_t wrap_inc(uint32_t x) { return x + 1 == (uint32_t)N ? 0 : x + 1; }
static inline uint32_t ldq_inc(uint32_t x) { return wrap_inc<numLdqEntries>(x); }
static inline uint32_t stq_inc(uint32_t x) { return wrap_inc<numStqEntries>(x); }
static inline bool is_older(uint32_t i0, uint32_t i1, uint32_t head) { return (i0 < i1) ^ (i0 < head) ^ (i1 < head); }
static inline QMask bit(uint32_t i) { return 1ull << i; }
static inline uint32_t gen_byte_mask(uint64_t addr, uint64_t size) {
  switch (size & 3) {
    case 0: return (1u << (addr & 7)) & 0xff;
    case 1: return (3u << (((addr >> 1) & 3) << 1)) & 0xff;
    case 2: return (addr & 4) ? 0xf0 : 0x0f;
    default: return 0xff;
  }
}
// AgePriorityEncoder over N entries (all-zero input gives 2^log2Ceil(N) - 1).
template <int N> static inline uint32_t age_pe(QMask in, uint32_t head) {
  QMask hi = in & ~(bit(head) - 1);
  if (hi) return __builtin_ctzll(hi);
  if (in) return __builtin_ctzll(in);
  return (1u << log2Ceil(N)) - 1;
}
static inline uint64_t store_gen(uint64_t size, uint64_t data) {
  switch (size & 3) {
    case 0: { uint64_t b = data & 0xff; return b * 0x0101010101010101ull; }
    case 1: { uint64_t h = data & 0xffff; return h * 0x0001000100010001ull; }
    case 2: { uint64_t w = data & 0xffffffffull; return w | (w << 32); }
    default: return data;
  }
}
static inline uint64_t load_gen(uint64_t size, bool sgn, uint64_t addr, uint64_t data) {
  uint64_t res = data;
  { uint64_t sh = (addr & 4) ? (res >> 32) : (res & 0xffffffffull);
    uint64_t hi = (size == 2) ? ((sgn && (sh >> 31 & 1)) ? 0xffffffffull : 0) : (res >> 32);
    res = (hi << 32) | sh; }
  { uint64_t sh = (addr & 2) ? ((res >> 16) & 0xffff) : (res & 0xffff);
    uint64_t hi = (size == 1) ? ((sgn && (sh >> 15 & 1)) ? 0xffffffffffffull : 0) : (res >> 16);
    res = (hi << 16) | sh; }
  { uint64_t sh = (addr & 1) ? ((res >> 8) & 0xff) : (res & 0xff);
    uint64_t hi = (size == 0) ? ((sgn && (sh >> 7 & 1)) ? 0xffffffffffffffull : 0) : (res >> 8);
    res = (hi << 8) | sh; }
  return res;
}

// ---- lane strides of the port groups ----
using In = decltype(LSUPorts::in);
using Out = decltype(LSUPorts::out);
LSU_LANE_CHECK(In, io_core_exe_0_req_valid, io_core_dis_uops_0_valid, memWidth);
LSU_LANE_CHECK(In, io_core_dis_uops_0_valid, io_core_dis_uops_valid_early_0, coreWidth);
LSU_LANE_CHECK(In, io_core_commit_uops_0_uses_ldq, io_core_commit_load_at_rob_head, coreWidth);
LSU_LANE_CHECK(In, io_dmem_resp_0_valid, io_dmem_nack_0_valid, memWidth);
LSU_LANE_CHECK(In, io_dmem_nack_0_valid, io_dmem_release_valid, memWidth);
LSU_LANE_CHECK(Out, io_core_exe_0_iresp_valid, io_core_dis_ldq_idx_0, memWidth);
LSU_LANE_CHECK(Out, io_core_clr_bsy_0_valid, io_core_spec_ld_wakeup_0_valid, memWidth + 1);
LSU_LANE_CHECK(Out, io_core_spec_ld_wakeup_0_valid, io_core_ld_miss, memWidth);
LSU_LANE_CHECK(Out, io_dmem_req_bits_0_valid, io_dmem_s1_kill_0, memWidth);
constexpr size_t EXE_S  = LSU_LANE_STRIDE(In, io_core_exe_0_req_valid, io_core_dis_uops_0_valid, memWidth);
constexpr size_t DIS_S  = LSU_LANE_STRIDE(In, io_core_dis_uops_0_valid, io_core_dis_uops_valid_early_0, coreWidth);
constexpr size_t CMT_S  = LSU_LANE_STRIDE(In, io_core_commit_uops_0_uses_ldq, io_core_commit_load_at_rob_head, coreWidth);
constexpr size_t RESP_S = LSU_LANE_STRIDE(In, io_dmem_resp_0_valid, io_dmem_nack_0_valid, memWidth);
constexpr size_t NACK_S = LSU_LANE_STRIDE(In, io_dmem_nack_0_valid, io_dmem_release_valid, memWidth);
constexpr size_t XRSP_S = LSU_LANE_STRIDE(Out, io_core_exe_0_iresp_valid, io_core_dis_ldq_idx_0, memWidth);
constexpr size_t CLR_S  = LSU_LANE_STRIDE(Out, io_core_clr_bsy_0_valid, io_core_spec_ld_wakeup_0_valid, memWidth + 1);
constexpr size_t SPEC_S = LSU_LANE_STRIDE(Out, io_core_spec_ld_wakeup_0_valid, io_core_ld_miss, memWidth);
constexpr size_t DREQ_S = LSU_LANE_STRIDE(Out, io_dmem_req_bits_0_valid, io_dmem_s1_kill_0, memWidth);

} // namespace lsu

// lane w of an input / output field named after its lane-0 instance
#define LIN(f0, S, w) (lsu::lane(in.f0, (S), (w)))
#define LOUT(f0, S, w) (lsu::lane(o.f0, (S), (w)))
#define DLIN(f0, S, w) (lsu::lane(DIN.f0, (S), (w)))   // dcache-fed input lanes (read through the alias, see dc_src_)

struct LSUModel : boomcpp::Module<LSUPorts> {
  using Uop = lsu::Uop; using LdqE = lsu::LdqE; using StqE = lsu::StqE; using MemE = lsu::MemE;
  using MiniUop = lsu::MiniUop; using QMask = lsu::QMask;
  static constexpr int MW = lsu::memWidth, CW = lsu::coreWidth;
  static constexpr int NLDQ = lsu::numLdqEntries, NSTQ = lsu::numStqEntries;

  // ---------------- registered state ----------------
  LdqE ldq[NLDQ]; StqE stq[NSTQ];
  QMask lq_v, lq_av, lq_virt, lq_unc, lq_exe, lq_succ, lq_ofail, lq_obs, lq_fwdv;  // ldq valid/addr_valid/addr_is_virtual/
  // addr_is_uncacheable/executed/succeeded/order_fail/observed/forward_std_val
  QMask sq_v, sq_av, sq_virt, sq_dv, sq_cmt, sq_succ;  // stq valid/addr_valid/addr_is_virtual/data_valid/committed/succeeded
  QMask lq_dep[NLDQ];  // ldq st_dep_mask
  uint32_t ldq_head, ldq_tail, stq_head, stq_tail, stq_commit_head, stq_execute_head;
  uint32_t hella_state; uint64_t hella_req_addr; uint64_t hella_paddr;
  bool hella_xcpt_ae_ld, hella_xcpt_any;
  QMask live_store_mask;
  QMask p1_block_load_mask, p2_block_load_mask;
  uint32_t ldq_retry_idx, stq_retry_idx, ldq_wakeup_idx;
  bool miss_rdy_r;
  lsu::Dtlb<lsu::In> dtlb;
  bool mem_xcpt_valids[MW]; MiniUop mem_xcpt_uops[MW]; uint32_t mem_xcpt_causes[MW]; uint64_t mem_xcpt_vaddrs[MW];
  bool fired_load_incoming[MW], fired_stad_incoming[MW], fired_sta_incoming[MW], fired_std_incoming[MW],
       fired_sfence[MW], fired_release[MW], fired_load_retry[MW], fired_sta_retry[MW], fired_store_commit[MW],
       fired_load_wakeup[MW], fired_hella_incoming[MW], fired_hella_wakeup[MW];
  bool fired_stdf_incoming;
  MiniUop mem_incoming_uop[MW];
  MemE mem_ldq_incoming_e[MW], mem_stq_incoming_e[MW];
  MemE mem_ldq_wakeup_e, mem_ldq_retry_e, mem_stq_retry_e;
  uint64_t mem_stdf_uop_br_mask, mem_stdf_uop_rob_idx, mem_stdf_uop_stq_idx;
  bool mem_tlb_miss[MW], mem_tlb_uncacheable[MW]; uint64_t mem_paddr[MW];
  bool clr_bsy_valid[MW]; uint64_t clr_bsy_rob_idx[MW], clr_bsy_brmask[MW];
  bool stdf_clr_bsy_valid; uint64_t stdf_clr_bsy_rob_idx, stdf_clr_bsy_brmask;
  bool exc_r1, exc_r2;
  uint64_t lcam_paddr_r[MW], release_addr_r; uint32_t ldq_wakeup_idx_r, ldq_retry_idx_r, stq_retry_idx_r;
  QMask nacking_loads_r;
  bool dmem_req_fire_r[MW];
  QMask s1_executing_loads;
  bool dreq_null_[MW];   // lane w of io_dmem_req_bits holds the idle request words (see evaluate())
  bool wb_forward_valid[MW]; uint32_t wb_forward_ldq_idx[MW]; uint64_t wb_forward_ld_addr[MW]; uint32_t wb_forward_stq_idx[MW];
  QMask nacking_loads_perf, failed_loads_perf; bool will_fire_lwk_perf[MW], mem_fwd_stall_perf;
  bool block_load_wakeup_r; uint32_t store_blocked_counter;  // memWidth == 1 only
  bool r_xcpt_valid; uint64_t r_xcpt_br_mask, r_xcpt_rob_idx, r_xcpt_cause, r_xcpt_badvaddr;
  bool iresp_valid_r[MW], fresp_valid_r[MW]; lsu::RespUop iresp_uop_r[MW], fresp_uop_r[MW]; uint64_t iresp_data_r[MW], fresp_data_r[MW];
  bool ld_miss_r, spec_succ_r[MW]; uint64_t spec_succ_idx_r[MW];

  // ---------------- evaluate() temporaries ----------------
  struct Tmp {
    bool dis_ld_val[CW], dis_st_val[CW];
    uint32_t ld_enq_idx[CW], st_enq_idx[CW], ld_enq_final, st_enq_final;
    QMask next_live_store_mask_at[CW], next_live_store_mask_final;
    bool clear_store, store_needs_order;
    int exe_src[MW];  // which io.core.exe lane feeds pipe w (an sfence is replicated to every pipe)
    bool wf_load_incoming[MW], wf_stad[MW], wf_sta[MW], wf_std[MW], wf_sfence[MW], wf_release[MW], wf_hella_in[MW],
         wf_hella_wk[MW], wf_load_retry[MW], wf_sta_retry[MW], wf_load_wakeup[MW], wf_store_commit[MW];
    bool can_fire_store_commit[MW];
    QMask block_load_mask;
    bool tlb_valid[MW]; const Uop* exe_tlb_uop[MW]; uint64_t exe_tlb_vaddr[MW];
    lsu::DtlbReq dreq[MW]; lsu::DtlbSfence sfence; bool tlb_kill;
    bool exe_tlb_miss[MW], exe_tlb_uncacheable[MW]; uint64_t exe_tlb_paddr[MW];
    bool pf_st[MW], ma_ld[MW], ma_st[MW], pf_ld[MW], ae_ld[MW], ae_st[MW];
    bool dmem_req_valid[MW], dmem_req_fire[MW]; uint64_t dmem_addr[MW];
    QMask s0_executing_loads;
    bool fp_stdata_ready, fp_stdata_fire;
    // mem stage
    bool do_st_search[MW], do_ld_search[MW];
    uint64_t lcam_addr[MW]; MiniUop lcam_uop[MW]; uint32_t lcam_ldq_idx[MW];
    QMask failed_loads, nacking_loads, observed_set, order_fail_set, s1_set_execute;
    uint32_t forwarding_idx[MW];
    bool mem_forward_valid[MW], mem_forward_stalled[MW];
    bool block_load_wakeup;
    // wb
    bool dmem_resp_fired[MW], wb_forward_success[MW];
    bool ld_iresp_valid[MW], ld_fresp_valid[MW]; const Uop* ld_iresp_uop[MW]; const Uop* ld_fresp_uop[MW];
    uint64_t ld_data[MW];
  } t;
  Uop eu_s[MW];  // evaluate() scratch: the exe request uop of each pipe that takes one

  // Input aliasing (modules/tile/gen/split_wiring.py ALIAS, iteration 49): the PTW-fed range (io_ptw_req_ready ..
  // io_ptw_pmp_7_mask) is read through ptw_src_ (PIN) and the dcache-fed range (io_dmem_req_ready .. io_dmem_refill_in_flight)
  // through dc_src_ (DIN / DLIN); the tile points them at the producers' output structs shifted so that this struct's own
  // offsets land on the producers' words, and its copies of the ranges disappear.  Nothing in this model writes the ranges;
  // pre_snapshot() refreshes ports.in from the aliases before a record is packed.
  using In = decltype(LSUPorts::in);
  static constexpr size_t PTW_RNG_OFF = offsetof(LSUPorts, in.io_ptw_req_ready) - offsetof(LSUPorts, in);
  static constexpr size_t PTW_RNG_LEN = offsetof(LSUPorts, in.io_ptw_pmp_7_mask) + 8 - offsetof(LSUPorts, in.io_ptw_req_ready);
  static constexpr size_t DC_RNG_OFF = offsetof(LSUPorts, in.io_dmem_req_ready) - offsetof(LSUPorts, in);
  static constexpr size_t DC_RNG_LEN = offsetof(LSUPorts, in.io_dmem_refill_in_flight) + 8 - offsetof(LSUPorts, in.io_dmem_req_ready);
  const In* ptw_src_ = &ports.in; const In* dc_src_ = &ports.in;
#define PIN (*ptw_src_)
#define DIN (*dc_src_)
  void alias_in_ptw(const void* base, size_t doff, size_t n) {
    if (doff != PTW_RNG_OFF || n != PTW_RNG_LEN) { fprintf(stderr, "lsu alias_in_ptw: range mismatch (%zu, %zu)\n", doff, n); abort(); }
    ptw_src_ = static_cast<const In*>(base);
  }
  void alias_in_dcache(const void* base, size_t doff, size_t n) {
    if (doff != DC_RNG_OFF || n != DC_RNG_LEN) { fprintf(stderr, "lsu alias_in_dcache: range mismatch (%zu, %zu)\n", doff, n); abort(); }
    dc_src_ = static_cast<const In*>(base);
  }
  void pre_snapshot() {
    if (ptw_src_ != &ports.in) std::memcpy(reinterpret_cast<char*>(&ports.in) + PTW_RNG_OFF, reinterpret_cast<const char*>(ptw_src_) + PTW_RNG_OFF, PTW_RNG_LEN);
    if (dc_src_ != &ports.in) std::memcpy(reinterpret_cast<char*>(&ports.in) + DC_RNG_OFF, reinterpret_cast<const char*>(dc_src_) + DC_RNG_OFF, DC_RNG_LEN);
  }
  void init() override {
    std::memset((void*)ldq, 0, sizeof ldq); std::memset((void*)stq, 0, sizeof stq);
    lq_v = lq_av = lq_virt = lq_unc = lq_exe = lq_succ = lq_ofail = lq_obs = lq_fwdv = 0;
    sq_v = sq_av = sq_virt = sq_dv = sq_cmt = sq_succ = 0;
    for (int i = 0; i < NLDQ; ++i) lq_dep[i] = 0;
    ldq_head = ldq_tail = stq_head = stq_tail = stq_commit_head = stq_execute_head = 0;
    hella_state = 0; hella_req_addr = hella_paddr = 0; hella_xcpt_ae_ld = hella_xcpt_any = false;
    live_store_mask = 0; p1_block_load_mask = p2_block_load_mask = 0;
    ldq_retry_idx = stq_retry_idx = ldq_wakeup_idx = 0; miss_rdy_r = false;
    dtlb.init();
    for (int w = 0; w < MW; ++w) {
      mem_xcpt_valids[w] = false; mem_xcpt_uops[w] = MiniUop{}; mem_xcpt_causes[w] = 0; mem_xcpt_vaddrs[w] = 0;
      fired_load_incoming[w] = fired_stad_incoming[w] = fired_sta_incoming[w] = fired_std_incoming[w] =
        fired_sfence[w] = fired_release[w] = fired_load_retry[w] = fired_sta_retry[w] = fired_store_commit[w] =
        fired_load_wakeup[w] = fired_hella_incoming[w] = fired_hella_wakeup[w] = false;
      mem_incoming_uop[w] = MiniUop{}; mem_ldq_incoming_e[w] = mem_stq_incoming_e[w] = MemE{};
      mem_tlb_miss[w] = mem_tlb_uncacheable[w] = false; mem_paddr[w] = 0;
      clr_bsy_valid[w] = false; clr_bsy_rob_idx[w] = clr_bsy_brmask[w] = 0;
      dreq_null_[w] = false;
      lcam_paddr_r[w] = 0; dmem_req_fire_r[w] = false;
      wb_forward_valid[w] = false; wb_forward_ldq_idx[w] = 0; wb_forward_ld_addr[w] = 0; wb_forward_stq_idx[w] = 0;
      will_fire_lwk_perf[w] = false;
      iresp_valid_r[w] = fresp_valid_r[w] = false; iresp_uop_r[w] = fresp_uop_r[w] = lsu::RespUop{};
      iresp_data_r[w] = fresp_data_r[w] = 0;
      spec_succ_r[w] = false; spec_succ_idx_r[w] = 0;
      eu_s[w] = lsu::zero_uop();
    }
    fired_stdf_incoming = false;
    mem_ldq_wakeup_e = mem_ldq_retry_e = mem_stq_retry_e = MemE{};
    mem_stdf_uop_br_mask = mem_stdf_uop_rob_idx = mem_stdf_uop_stq_idx = 0;
    stdf_clr_bsy_valid = false; stdf_clr_bsy_rob_idx = stdf_clr_bsy_brmask = 0;
    exc_r1 = exc_r2 = false; release_addr_r = 0; ldq_wakeup_idx_r = ldq_retry_idx_r = stq_retry_idx_r = 0;
    nacking_loads_r = 0; s1_executing_loads = 0;
    nacking_loads_perf = failed_loads_perf = 0; mem_fwd_stall_perf = false;
    block_load_wakeup_r = false; store_blocked_counter = 0;
    r_xcpt_valid = false; r_xcpt_br_mask = r_xcpt_rob_idx = r_xcpt_cause = r_xcpt_badvaddr = 0;
    ld_miss_r = false;
    eval_core_facing_state();   // registered outputs: ports.out holds their reset image (zero registers) after init()
  }

  Uop dis_uop(int w) const {
    const auto& in = ports.in; Uop u = lsu::zero_uop();
#define F(n) u.n = LIN(io_core_dis_uops_0_bits_##n, lsu::DIS_S, w);
    LSU_UOP_COMMON(F) LSU_UOP_DISONLY(F)
#undef F
    return u;
  }
  void fill_exe_uop(Uop& u, int src) const {
    const auto& in = ports.in;
#define F(n) u.n = LIN(io_core_exe_0_req_bits_uop_##n, lsu::EXE_S, src);
    LSU_UOP_COMMON(F) LSU_UOP_EXEONLY(F)
#undef F
    u.iw_p1_poisoned = 0; u.iw_p2_poisoned = 0;
  }

  static bool killed(uint64_t mispredict_mask, uint64_t br_mask) { return (mispredict_mask & br_mask) != 0; }

  void evaluate() override {
    const auto& in = ports.in; auto& o = ports.out;
    const uint64_t mpm = in.io_core_brupdate_b1_mispredict_mask;
    // ---------- dispatch ----------
    QMask nlsm = live_store_mask;
    {
      const StqE& h = stq[stq_head];
      t.clear_store = false; t.store_needs_order = false;
      if (lsu::tb(sq_v & sq_cmt, stq_head)) {
        if (h.uop.is_fence && !DIN.io_dmem_ordered) t.store_needs_order = true;
        t.clear_store = h.uop.is_fence ? (bool)DIN.io_dmem_ordered : lsu::tb(sq_succ, stq_head);
      }
    }
    if (t.clear_store) nlsm &= ~lsu::bit(stq_head);
    {
      uint32_t le = ldq_tail, se = stq_tail, lf = ldq_tail, sf = stq_tail;
      for (int w = 0; w < CW; ++w) {
        LOUT(io_core_ldq_full_0, 1, w) = lsu::ldq_inc(lf) == ldq_head;
        LOUT(io_core_dis_ldq_idx_0, 1, w) = le;
        LOUT(io_core_stq_full_0, 1, w) = lsu::stq_inc(sf) == stq_head;
        LOUT(io_core_dis_stq_idx_0, 1, w) = se;
        const bool v = LIN(io_core_dis_uops_0_valid, lsu::DIS_S, w);
        const bool ul = LIN(io_core_dis_uops_0_bits_uses_ldq, lsu::DIS_S, w);
        const bool us = LIN(io_core_dis_uops_0_bits_uses_stq, lsu::DIS_S, w);
        const bool ex = LIN(io_core_dis_uops_0_bits_exception, lsu::DIS_S, w);
        t.dis_ld_val[w] = v && ul && !ex; t.dis_st_val[w] = v && us && !ex;
        t.ld_enq_idx[w] = le; t.st_enq_idx[w] = se; t.next_live_store_mask_at[w] = nlsm;
        if (t.dis_ld_val[w]) le = lsu::ldq_inc(le);
        if (t.dis_st_val[w]) { nlsm |= lsu::bit(se); se = lsu::stq_inc(se); }
        if (w < CW - 1) {  // the full index after the last slot is never used (and has no early-valid port)
          const bool e = LIN(io_core_dis_uops_valid_early_0, 1, w) && !ex;
          if (e && ul) lf = lsu::ldq_inc(lf);
          if (e && us) sf = lsu::stq_inc(sf);
        }
      }
      t.ld_enq_final = le; t.st_enq_final = se; t.next_live_store_mask_final = nlsm;
    }
    o.io_core_fencei_rdy = !sq_v && DIN.io_dmem_ordered;
    o.io_dmem_force_order = in.io_core_fence_dmem || t.store_needs_order;

    // ---------- can fire ----------
    for (int w = 0; w < MW; ++w) t.exe_src[w] = w;
    for (int i = 0; i < MW; ++i)
      if (LIN(io_core_exe_0_req_bits_sfence_valid, lsu::EXE_S, i)) for (int w = 0; w < MW; ++w) t.exe_src[w] = i;
    bool mem_xcpt_valid = false; for (int w = 0; w < MW; ++w) mem_xcpt_valid |= mem_xcpt_valids[w];
    bool cf_std[MW];
    for (int w = 0; w < MW; ++w) {
      const int s = t.exe_src[w];
      cf_std[w] = LIN(io_core_exe_0_req_valid, lsu::EXE_S, s) && LIN(io_core_exe_0_req_bits_uop_ctrl_is_std, lsu::EXE_S, s) &&
                  !LIN(io_core_exe_0_req_bits_uop_ctrl_is_sta, lsu::EXE_S, s);
    }
    const LdqE& lre = ldq[ldq_retry_idx];
    const bool cf_load_retry_c = lsu::tb(lq_v & lq_av & lq_virt & ~lq_ofail & ~p1_block_load_mask & ~p2_block_load_mask, ldq_retry_idx) &&
                                 miss_rdy_r && !t.store_needs_order;
    const StqE& sre = stq[stq_retry_idx];
    const bool cf_sta_retry_c = lsu::tb(sq_v & sq_av & sq_virt, stq_retry_idx) && miss_rdy_r;
    const StqE& sce = stq[stq_execute_head];
    const uint32_t seh = stq_execute_head;
    const bool cf_store_commit_c = lsu::tb(sq_v, seh) && !sce.uop.is_fence && !mem_xcpt_valid && !sce.uop.exception &&
                                   (lsu::tb(sq_cmt, seh) || (sce.uop.is_amo && lsu::tb(sq_av & ~sq_virt & sq_dv, seh)));
    t.block_load_wakeup = MW == 1 && (block_load_wakeup_r || store_blocked_counter == 15);
    const LdqE& lwe = ldq[ldq_wakeup_idx];
    const bool cf_load_wakeup_c = lsu::tb(lq_v & lq_av & ~lq_succ & ~lq_virt & ~lq_exe & ~lq_ofail & ~p1_block_load_mask & ~p2_block_load_mask,
                                          ldq_wakeup_idx) &&
                                  !t.store_needs_order && !t.block_load_wakeup &&
                                  (!lsu::tb(lq_unc, ldq_wakeup_idx) || (in.io_core_commit_load_at_rob_head && ldq_head == ldq_wakeup_idx && lq_dep[ldq_wakeup_idx] == 0));
    t.block_load_mask = 0;
    for (int w = 0; w < MW; ++w) {
      const int s = t.exe_src[w];
      const bool last = w == MW - 1;
      const bool ev = LIN(io_core_exe_0_req_valid, lsu::EXE_S, s);
      const bool is_load = LIN(io_core_exe_0_req_bits_uop_ctrl_is_load, lsu::EXE_S, s);
      const bool is_sta = LIN(io_core_exe_0_req_bits_uop_ctrl_is_sta, lsu::EXE_S, s);
      const bool is_std = LIN(io_core_exe_0_req_bits_uop_ctrl_is_std, lsu::EXE_S, s);
      const bool cf_load_in = ev && is_load, cf_stad = ev && is_sta && is_std, cf_sta = ev && is_sta && !is_std;
      const bool cf_sfence = ev && LIN(io_core_exe_0_req_bits_sfence_valid, lsu::EXE_S, s);
      const bool cf_release = last && DIN.io_dmem_release_valid;
      const bool cf_load_retry = last && cf_load_retry_c;
      bool std_conflict = false;
      for (int i = 0; i < MW; ++i)
        if (i != w && cf_std[i] && LIN(io_core_exe_0_req_bits_uop_stq_idx, lsu::EXE_S, t.exe_src[i]) == stq_retry_idx) std_conflict = true;
      const bool cf_sta_retry = last && cf_sta_retry_c && !std_conflict;
      const bool cf_store_commit = w == 0 && cf_store_commit_c;
      t.can_fire_store_commit[w] = cf_store_commit;
      const bool cf_load_wakeup = last && cf_load_wakeup_c;
      const bool cf_hella_in = last && hella_state == 1, cf_hella_wk = last && hella_state == 5;

      bool tlb_a = true, dc_a = true, lcam_a = true, rob_a = true;
      auto sched = [&](bool cf, bool ut, bool ud, bool ul, bool ur) {
        bool wf = cf && !(ut && !tlb_a) && !(ul && !lcam_a) && !(ud && !dc_a) && !(ur && !rob_a);
        if (wf) { tlb_a = tlb_a && !ut; lcam_a = lcam_a && !ul; dc_a = dc_a && !ud; rob_a = rob_a && !ur; }
        return wf;
      };
      t.wf_load_incoming[w] = sched(cf_load_in, 1, 1, 1, 0);
      t.wf_stad[w] = sched(cf_stad, 1, 0, 1, 1);
      t.wf_sta[w] = sched(cf_sta, 1, 0, 1, 1);
      t.wf_std[w] = sched(cf_std[w], 0, 0, 0, 1);
      t.wf_sfence[w] = sched(cf_sfence, 1, 0, 0, 1);
      t.wf_release[w] = sched(cf_release, 0, 0, 1, 0);
      t.wf_hella_in[w] = sched(cf_hella_in, 1, 1, 0, 0);
      t.wf_hella_wk[w] = sched(cf_hella_wk, 0, 1, 0, 0);
      t.wf_load_retry[w] = sched(cf_load_retry, 1, 1, 1, 0);
      t.wf_sta_retry[w] = sched(cf_sta_retry, 1, 0, 1, 1);
      t.wf_load_wakeup[w] = sched(cf_load_wakeup, 0, 1, 1, 0);
      t.wf_store_commit[w] = sched(cf_store_commit, 0, 1, 0, 0);
      t.tlb_valid[w] = !tlb_a;
      if (t.wf_load_wakeup[w]) t.block_load_mask |= lsu::bit(ldq_wakeup_idx);
      else if (t.wf_load_incoming[w]) t.block_load_mask |= lsu::bit(LIN(io_core_exe_0_req_bits_uop_ldq_idx, lsu::EXE_S, s));
      else if (t.wf_load_retry[w]) t.block_load_mask |= lsu::bit(ldq_retry_idx);
    }
    {
      bool rr = false; for (int w = 0; w < MW; ++w) rr |= t.wf_release[w];
      o.io_dmem_release_ready = rr;
    }

    // ---------- TLB ----------
    t.sfence = lsu::DtlbSfence{}; t.tlb_kill = false;
    for (int w = 0; w < MW; ++w) {
      const int s = t.exe_src[w];
      const bool use_exe = t.wf_load_incoming[w] || t.wf_stad[w] || t.wf_sta[w] || t.wf_sfence[w];
      if (use_exe) fill_exe_uop(eu_s[w], s);
      t.exe_tlb_uop[w] = use_exe ? &eu_s[w] : t.wf_load_retry[w] ? &lre.uop : t.wf_sta_retry[w] ? &sre.uop : &lsu::kNullUop;
      const Uop& xtu = *t.exe_tlb_uop[w];
      t.exe_tlb_vaddr[w] = (t.wf_load_incoming[w] || t.wf_stad[w] || t.wf_sta[w]) ? LIN(io_core_exe_0_req_bits_addr, lsu::EXE_S, s)
                         : t.wf_sfence[w] ? LIN(io_core_exe_0_req_bits_sfence_bits_addr, lsu::EXE_S, s)
                         : t.wf_load_retry[w] ? lre.addr : t.wf_sta_retry[w] ? sre.addr : t.wf_hella_in[w] ? hella_req_addr : 0;
      const bool six = use_exe || t.wf_load_retry[w] || t.wf_sta_retry[w];
      lsu::DtlbReq& q = t.dreq[w];
      q.valid = t.tlb_valid[w]; q.vaddr = t.exe_tlb_vaddr[w]; q.passthrough = t.wf_hella_in[w];
      q.size = six ? xtu.mem_size : t.wf_hella_in[w] ? 3 : 0;
      q.cmd = six ? xtu.mem_cmd : 0;
      if (t.wf_sfence[w])
        t.sfence = lsu::DtlbSfence{(bool)LIN(io_core_exe_0_req_bits_sfence_valid, lsu::EXE_S, s),
                                   (bool)LIN(io_core_exe_0_req_bits_sfence_bits_rs1, lsu::EXE_S, s),
                                   (bool)LIN(io_core_exe_0_req_bits_sfence_bits_rs2, lsu::EXE_S, s)};
      if (t.wf_hella_in[w] && in.io_hellacache_s1_kill) t.tlb_kill = true;
    }
    dtlb.evaluate(PIN, t.dreq);
    for (int w = 0; w < MW; ++w) {
      const int s = t.exe_src[w];
      const lsu::DtlbResp& r = dtlb.r[w];
      const Uop& xtu = *t.exe_tlb_uop[w];
      t.exe_tlb_paddr[w] = r.paddr;
      t.exe_tlb_miss[w] = t.tlb_valid[w] && r.miss;
      t.exe_tlb_uncacheable[w] = !r.cacheable;
      const bool mx = LIN(io_core_exe_0_req_bits_mxcpt_valid, lsu::EXE_S, s);
      t.ma_ld[w] = t.wf_load_incoming[w] && mx;
      t.ma_st[w] = (t.wf_sta[w] || t.wf_stad[w]) && mx;
      t.pf_ld[w] = t.tlb_valid[w] && r.pf_ld && xtu.uses_ldq && !r.miss;
      t.pf_st[w] = t.tlb_valid[w] && r.pf_st && xtu.uses_stq && !r.miss;
      t.ae_ld[w] = t.tlb_valid[w] && r.ae_ld && xtu.uses_ldq && !r.miss;
      t.ae_st[w] = t.tlb_valid[w] && r.ae_st && xtu.uses_stq && !r.miss;
    }
    o.io_ptw_req_valid = dtlb.state == 1; o.io_ptw_req_bits_valid = !t.tlb_kill;
    o.io_ptw_req_bits_bits_addr = dtlb.r_refill_tag;
    o.io_core_perf_tlbMiss = PIN.io_ptw_req_ready && dtlb.state == 1;

    // ---------- dmem request ----------
    t.s0_executing_loads = 0;
    const bool rdy = DIN.io_dmem_req_ready;
    bool any_dvalid = false;
    for (int w = 0; w < MW; ++w) {
      const Uop* du = &lsu::kNullUop; uint64_t daddr = 0, ddata = 0; bool dvalid = false, dhella = false;
      int ex_idx = -1;
      if (t.wf_load_incoming[w] || t.wf_load_retry[w]) {
        dvalid = !t.exe_tlb_miss[w] && !t.exe_tlb_uncacheable[w]; daddr = t.exe_tlb_paddr[w]; du = t.exe_tlb_uop[w];
        ex_idx = t.wf_load_incoming[w] ? (int)LIN(io_core_exe_0_req_bits_uop_ldq_idx, lsu::EXE_S, t.exe_src[w]) : (int)ldq_retry_idx;
      } else if (t.wf_store_commit[w]) {
        dvalid = true; daddr = sce.addr; ddata = lsu::store_gen(sce.uop.mem_size, sce.data); du = &sce.uop;
      } else if (t.wf_load_wakeup[w]) {
        dvalid = true; daddr = lwe.addr; du = &lwe.uop; ex_idx = ldq_wakeup_idx;
      } else if (t.wf_hella_in[w]) {
        dvalid = !in.io_hellacache_s1_kill; daddr = t.exe_tlb_paddr[w]; du = &lsu::kHellaUop; dhella = true;
      } else if (t.wf_hella_wk[w]) {
        dvalid = true; daddr = hella_paddr; du = &lsu::kHellaUop; dhella = true;
      }
      if (ex_idx >= 0) {
        if (dvalid && rdy) t.s0_executing_loads |= lsu::bit(ex_idx); else t.s0_executing_loads &= ~lsu::bit(ex_idx);
      }
      t.dmem_req_valid[w] = dvalid; t.dmem_req_fire[w] = dvalid && rdy; t.dmem_addr[w] = daddr;
      any_dvalid |= dvalid;
      // Idle lane: with nothing to send the lane's request words are {valid 0, the null uop, addr 0, data 0, is_hella 0}.
      // dreq_null_[w] records that the output words already hold exactly these values (set after writing them, cleared
      // by any other write; nothing else writes the lane), so the ~85 stores are skipped on consecutive idle cycles.
      const bool dnull = du == &lsu::kNullUop && !dvalid && daddr == 0 && ddata == 0 && !dhella;
      if (!(dnull && dreq_null_[w])) {
        dreq_null_[w] = dnull;
        LOUT(io_dmem_req_bits_0_valid, lsu::DREQ_S, w) = dvalid;
#define F(n) LOUT(io_dmem_req_bits_0_bits_uop_##n, lsu::DREQ_S, w) = du->n;
        LSU_UOP_ALL(F)
#undef F
        LOUT(io_dmem_req_bits_0_bits_addr, lsu::DREQ_S, w) = daddr;
        LOUT(io_dmem_req_bits_0_bits_data, lsu::DREQ_S, w) = ddata;
        LOUT(io_dmem_req_bits_0_bits_is_hella, lsu::DREQ_S, w) = dhella;
      }
    }
    o.io_dmem_req_valid = any_dvalid;
    o.io_dmem_brupdate_b1_resolve_mask = in.io_core_brupdate_b1_resolve_mask;
    o.io_dmem_brupdate_b1_mispredict_mask = mpm;
    o.io_dmem_exception = in.io_core_exception;

    t.fp_stdata_ready = !t.wf_std[0] && !t.wf_stad[0];
    t.fp_stdata_fire = t.fp_stdata_ready && in.io_core_fp_stdata_valid;
    o.io_core_fp_stdata_ready = t.fp_stdata_ready;

    // ---------- clr_bsy ----------
    const bool exc_any = in.io_core_exception || exc_r1 || exc_r2;
    for (int w = 0; w < MW; ++w) {
      LOUT(io_core_clr_bsy_0_valid, lsu::CLR_S, w) = clr_bsy_valid[w] && !killed(mpm, clr_bsy_brmask[w]) && !exc_any;
    }
    LOUT(io_core_clr_bsy_0_valid, lsu::CLR_S, MW) = stdf_clr_bsy_valid && !killed(mpm, stdf_clr_bsy_brmask) && !exc_any;

    // ---------- LCAM ----------
    uint32_t lcam_mask[MW], lcam_stq_idx[MW]; QMask lcam_st_dep_mask[MW]; bool can_forward[MW]; bool s1_kill[MW];
    bool any_search = false;
    for (int w = 0; w < MW; ++w) {
      const bool st_f = fired_stad_incoming[w] || fired_sta_incoming[w] || fired_sta_retry[w];
      t.do_st_search[w] = st_f && !mem_tlb_miss[w];
      t.do_ld_search[w] = ((fired_load_incoming[w] || fired_load_retry[w]) && !mem_tlb_miss[w]) || fired_load_wakeup[w];
      any_search |= t.do_st_search[w] || t.do_ld_search[w] || fired_release[w];
      t.lcam_addr[w] = st_f ? lcam_paddr_r[w] : fired_release[w] ? release_addr_r : mem_paddr[w];
      const MemE& mle = fired_load_incoming[w] ? mem_ldq_incoming_e[w] : fired_load_retry[w] ? mem_ldq_retry_e
                      : fired_load_wakeup[w] ? mem_ldq_wakeup_e : lsu::kZeroMemE;
      const MemE& mse = (fired_stad_incoming[w] || fired_sta_incoming[w]) ? mem_stq_incoming_e[w]
                      : fired_sta_retry[w] ? mem_stq_retry_e : lsu::kZeroMemE;
      t.lcam_uop[w] = t.do_st_search[w] ? mse.uop : t.do_ld_search[w] ? mle.uop : lsu::kZeroMemE.uop;
      lcam_mask[w] = lsu::gen_byte_mask(t.lcam_addr[w], t.lcam_uop[w].mem_size);
      lcam_st_dep_mask[w] = mle.st_dep_mask;
      t.lcam_ldq_idx[w] = fired_load_incoming[w] ? (uint32_t)mem_incoming_uop[w].ldq_idx : fired_load_wakeup[w] ? ldq_wakeup_idx_r
                        : fired_load_retry[w] ? ldq_retry_idx_r : 0;
      lcam_stq_idx[w] = (fired_stad_incoming[w] || fired_sta_incoming[w]) ? (uint32_t)mem_incoming_uop[w].stq_idx
                      : fired_sta_retry[w] ? stq_retry_idx_r : 0;
      can_forward[w] = (fired_load_incoming[w] || fired_load_retry[w]) ? !mem_tlb_uncacheable[w]
                     : !lsu::tb(lq_unc, t.lcam_ldq_idx[w]);
      s1_kill[w] = false;
    }
    // nacking loads (wire, current cycle)
    t.nacking_loads = 0;
    for (int w = 0; w < MW; ++w)
      if (DLIN(io_dmem_nack_0_valid, lsu::NACK_S, w) && !DLIN(io_dmem_nack_0_bits_is_hella, lsu::NACK_S, w) &&
          DLIN(io_dmem_nack_0_bits_uop_uses_ldq, lsu::NACK_S, w))
        t.nacking_loads |= lsu::bit(DLIN(io_dmem_nack_0_bits_uop_ldq_idx, lsu::NACK_S, w));
    t.failed_loads = 0; t.observed_set = 0; t.order_fail_set = 0;
    t.s1_set_execute = s1_executing_loads;
    QMask clr_set_exec = 0;
    if (any_search)  // every match below needs one of the searches
    for (QMask lm = lq_v & lq_av; lm; lm &= lm - 1) {
      const int i = __builtin_ctzll(lm);
      const LdqE& l = ldq[i];
      const bool l_virt = lsu::tb(lq_virt, i), l_es = lsu::tb(lq_exe | lq_succ, i);
      const uint32_t l_mask = lsu::gen_byte_mask(l.addr, l.uop.mem_size);
      bool l_is_fwd = false; uint32_t fwd_or = 0;
      for (int w = 0; w < MW; ++w)
        if (wb_forward_valid[w] && wb_forward_ldq_idx[w] == (uint32_t)i) { l_is_fwd = true; fwd_or |= wb_forward_stq_idx[w]; }
      const uint32_t l_fwd_stq = l_is_fwd ? fwd_or : l.forward_stq_idx;
      for (int w = 0; w < MW; ++w) {
        const bool block_m = (t.lcam_addr[w] >> 6) == (l.addr >> 6);
        const bool dword_m = block_m && ((t.lcam_addr[w] >> 3) & 7) == ((l.addr >> 3) & 7);
        const bool overlap = (l_mask & lcam_mask[w]) != 0;
        if (fired_release[w] && block_m) {
          t.observed_set |= lsu::bit(i);
        } else if (t.do_st_search[w] && (l_es || l_is_fwd) && !l_virt &&
                   (lq_dep[i] >> lcam_stq_idx[w] & 1) && dword_m && overlap) {
          const bool fwd_older = lsu::is_older(l_fwd_stq, lcam_stq_idx[w], l.youngest_stq_idx);
          if (!lsu::tb(lq_fwdv, i) || (l_fwd_stq != lcam_stq_idx[w] && fwd_older)) {
            t.order_fail_set |= lsu::bit(i); t.failed_loads |= lsu::bit(i);
          }
        } else if (t.do_ld_search[w] && !l_virt && dword_m && overlap) {
          const bool searcher_older = lsu::is_older(t.lcam_ldq_idx[w], i, ldq_head);
          if (searcher_older) {
            if ((l_es || l_is_fwd) && !(s1_executing_loads >> i & 1) && lsu::tb(lq_obs, i)) {
              t.order_fail_set |= lsu::bit(i); t.failed_loads |= lsu::bit(i);
            }
          } else if (t.lcam_ldq_idx[w] != (uint32_t)i) {
            const bool older_nacked = (t.nacking_loads >> i & 1) || (nacking_loads_r >> i & 1);
            if (!l_es || older_nacked) {
              clr_set_exec |= lsu::bit(t.lcam_ldq_idx[w]); s1_kill[w] = true; can_forward[w] = false;
            }
          }
        }
      }
    }
    QMask addr_matches[MW], forward_matches[MW];
    for (int w = 0; w < MW; ++w) {
      addr_matches[w] = 0; forward_matches[w] = 0;
      if (!t.do_ld_search[w]) continue;
      for (QMask sm = sq_v & lcam_st_dep_mask[w]; sm; sm &= sm - 1) {
        const int i = __builtin_ctzll(sm);
        const StqE& s = stq[i];
        const bool dword = lsu::tb(sq_av & ~sq_virt, i) &&
                           ((s.addr >> 3) & ((1ull << 34) - 1)) == ((t.lcam_addr[w] >> 3) & ((1ull << 34) - 1));
        const uint32_t wm = lsu::gen_byte_mask(s.addr, s.uop.mem_size);
        if (((lcam_mask[w] & wm) == lcam_mask[w]) && !s.uop.is_fence && !s.uop.is_amo && dword && can_forward[w]) {
          addr_matches[w] |= lsu::bit(i); forward_matches[w] |= lsu::bit(i);
        } else if ((lcam_mask[w] & wm) != 0 && dword) {
          addr_matches[w] |= lsu::bit(i);
        } else if (s.uop.is_fence || s.uop.is_amo) {
          addr_matches[w] |= lsu::bit(i);
        } else continue;
        s1_kill[w] = true; clr_set_exec |= lsu::bit(t.lcam_ldq_idx[w]);
      }
    }
    t.s1_set_execute &= ~clr_set_exec;
    for (int w = 0; w < MW; ++w) {
      LOUT(io_dmem_s1_kill_0, 1, w) = s1_kill[w] && dmem_req_fire_r[w];
      // ForwardingAgeLogic: the youngest matching store older than the load's youngest_st_idx, else the youngest match
      const uint32_t ys = (uint32_t)t.lcam_uop[w].stq_idx;
      const QMask age = ys >= 64 ? ~0ull : (lsu::bit(ys) - 1);
      const QMask hi = addr_matches[w] & age;
      t.forwarding_idx[w] = hi ? (63 - __builtin_clzll(hi)) : addr_matches[w] ? (63 - __builtin_clzll(addr_matches[w])) : 0;
      t.mem_forward_valid[w] = (forward_matches[w] >> t.forwarding_idx[w] & 1) && !killed(mpm, t.lcam_uop[w].br_mask) &&
                               !in.io_core_exception && !exc_r1;
      t.mem_forward_stalled[w] = addr_matches[w] != 0 && !t.mem_forward_valid[w];
    }

    // ---------- exceptions ----------
    o.io_core_lxcpt_valid = r_xcpt_valid && !in.io_core_exception && !killed(mpm, r_xcpt_br_mask);

    // (spec ld wakeup, clr_bsy / lxcpt payloads, exe responses: registered outputs, written by latch() / init(), see eval_core_facing_state)

    // ---------- writeback ----------
    uint64_t fwd_success = 0;
    for (int w = 0; w < MW; ++w) {
      t.dmem_resp_fired[w] = false; t.wb_forward_success[w] = false;
      const bool rv = DLIN(io_dmem_resp_0_valid, lsu::RESP_S, w);
      const bool r_ul = DLIN(io_dmem_resp_0_bits_uop_uses_ldq, lsu::RESP_S, w), r_us = DLIN(io_dmem_resp_0_bits_uop_uses_stq, lsu::RESP_S, w);
      const bool r_amo = DLIN(io_dmem_resp_0_bits_uop_is_amo, lsu::RESP_S, w);
      if (rv && r_ul) t.dmem_resp_fired[w] = true;
      else if (rv && r_us && r_amo) t.dmem_resp_fired[w] = true;
      if (t.dmem_resp_fired[w] || !wb_forward_valid[w]) {
        const uint32_t li = DLIN(io_dmem_resp_0_bits_uop_ldq_idx, lsu::RESP_S, w), si = DLIN(io_dmem_resp_0_bits_uop_stq_idx, lsu::RESP_S, w);
        const Uop& lu = ldq[li].uop;
        t.ld_iresp_uop[w] = r_ul ? &lu : &stq[si].uop;
        t.ld_fresp_uop[w] = &lu;
        t.ld_iresp_valid[w] = rv && (r_ul ? lu.dst_rtype == 0 : (r_us && r_amo));
        t.ld_fresp_valid[w] = rv && r_ul && lu.dst_rtype == 1;
        t.ld_data[w] = DLIN(io_dmem_resp_0_bits_data, lsu::RESP_S, w);
      } else {
        const LdqE& fl = ldq[wb_forward_ldq_idx[w]];
        const StqE& se2 = stq[wb_forward_stq_idx[w]];
        const bool ready = lsu::tb(sq_dv, wb_forward_stq_idx[w]), live = !killed(mpm, fl.uop.br_mask);
        const uint64_t sd = lsu::store_gen(se2.uop.mem_size, se2.data);
        t.ld_iresp_uop[w] = t.ld_fresp_uop[w] = &fl.uop;
        t.ld_iresp_valid[w] = fl.uop.dst_rtype == 0 && ready && live;
        t.ld_fresp_valid[w] = fl.uop.dst_rtype == 1 && ready && live;
        t.ld_data[w] = lsu::load_gen(fl.uop.mem_size, fl.uop.mem_signed, wb_forward_ld_addr[w], sd);
        t.wb_forward_success[w] = ready && live;
      }
      fwd_success += t.wb_forward_success[w];
    }
    o.io_core_perf_stldForwardSuccess = fwd_success;


    // ld_miss
    {
      bool succ = true;
      for (int w = 0; w < MW; ++w)
        succ = succ && (!spec_succ_r[w] || (t.ld_iresp_valid[w] && t.ld_iresp_uop[w]->ldq_idx == spec_succ_idx_r[w]));
      o.io_core_ld_miss = ld_miss_r && !succ;
    }

    // perf
    o.io_core_perf_acquire = DIN.io_dmem_perf_acquire;
    o.io_core_perf_release = DIN.io_dmem_perf_release;
    o.io_core_refill_in_flight = DIN.io_dmem_refill_in_flight;
    o.io_core_perf_stldForwardStall = mem_fwd_stall_perf;
    o.io_core_perf_stldBlockLoadWakeup = t.block_load_wakeup;
    {
      uint64_t n = 0; for (int w = 0; w < MW; ++w) n += will_fire_lwk_perf[w];
      o.io_core_perf_stldForwardWakeupRetry = n;
    }
    o.io_core_perf_loadOrderingFailure = __builtin_popcountll(failed_loads_perf);
    o.io_core_perf_loadNackRetry = __builtin_popcountll(nacking_loads_perf);

    // hellacache
    eval_hellacache_outputs();
  }
  // the hellacache-side outputs (state + the dcache's current response); shared by evaluate() and eval_partial(11)
  void eval_hellacache_outputs() { eval_hellacache_state_outputs(); eval_hellacache_resp(); }
  void eval_hellacache_state_outputs() {
    auto& o = ports.out;
    o.io_hellacache_req_ready = hella_state == 0;
    o.io_hellacache_s2_nack = hella_state == 3;
    o.io_hellacache_s2_xcpt_ae_ld = hella_state == 2 && hella_xcpt_ae_ld;
  }
  void eval_hellacache_resp() {
    const auto& in = ports.in; auto& o = ports.out;
    {
      bool hv = false; uint64_t hd = DIN.io_dmem_resp_0_bits_data;
      for (int w = 0; w < MW; ++w)
        if (DLIN(io_dmem_resp_0_valid, lsu::RESP_S, w) && DLIN(io_dmem_resp_0_bits_is_hella, lsu::RESP_S, w)) {
          hv = true; hd = DLIN(io_dmem_resp_0_bits_data, lsu::RESP_S, w);
        }
      o.io_hellacache_resp_valid = hella_state == 4 && hv;
      o.io_hellacache_resp_bits_data = hd;
    }
  }

  // Partial evaluations for the owner's scheduled pass (modules/tile/model.hh kid_hook / eval_pass).  They write
  // OUTPUTS only (no state, no latch temporaries) from the current inputs, so that the core's first pass of a
  // cycle already sees the values the full evaluate() will produce.  Exactness never depends on them: the full
  // evaluate() always runs afterwards in the same cycle (it rewrites every output and temporary), and the
  // owner's end-of-pass check compares every child's inputs with those of its last full evaluation.
  //   0..2: dispatch-side outputs (ldq/stq full flags, enqueue indices) from state + the dispatch lanes <= which
  //   3:    io_core_fp_stdata_ready from the exe requests (the lane-0 scheduling of evaluate())
  //   10:   the whole evaluate() (every output from state + the current inputs)
  //   11:   the state-only PTW-facing outputs: io_ptw_req_valid/addr, io_hellacache_req_ready / s2_nack / s2_xcpt_ae_ld
  //         (not req_bits_valid, which depends on the core's exe requests and is written by the full evaluate())
  //   12:   the core-facing outputs that depend on the core's branch-kill mask / exception and on the dcache's
  //         response (clr_bsy, lxcpt, ld_miss, stldForwardSuccess) and the hellacache response: mid-pass hook 4 of the core
  //   13:   the dmem passthroughs of the core's branch-kill masks / exception (hook 4, before the dcache's evaluation)
  void eval_partial(int which) {
    if (which == 10) { eval_core_facing(); return; }
    const auto& in = ports.in; auto& o = ports.out;
    if (which == 13) {
      o.io_dmem_brupdate_b1_resolve_mask = in.io_core_brupdate_b1_resolve_mask;
      o.io_dmem_brupdate_b1_mispredict_mask = in.io_core_brupdate_b1_mispredict_mask;
      o.io_dmem_exception = in.io_core_exception;
      return;
    }
    if (which == 12) { eval_core_facing_br(); eval_hellacache_resp(); return; }
    if (which == 11) {
      o.io_ptw_req_valid = dtlb.state == 1;
      o.io_ptw_req_bits_bits_addr = dtlb.r_refill_tag;
      eval_hellacache_state_outputs();
      return;
    }
    if (which == 3) {
      int s = 0;
      for (int i = 0; i < MW; ++i) if (LIN(io_core_exe_0_req_bits_sfence_valid, lsu::EXE_S, i)) s = i;
      const bool ev = LIN(io_core_exe_0_req_valid, lsu::EXE_S, s);
      const bool is_load = LIN(io_core_exe_0_req_bits_uop_ctrl_is_load, lsu::EXE_S, s);
      const bool is_sta = LIN(io_core_exe_0_req_bits_uop_ctrl_is_sta, lsu::EXE_S, s);
      const bool is_std = LIN(io_core_exe_0_req_bits_uop_ctrl_is_std, lsu::EXE_S, s);
      const bool cf_load_in = ev && is_load, cf_stad = ev && is_sta && is_std, cf_sta = ev && is_sta && !is_std;
      const bool cf_std = ev && is_std && !is_sta;
      bool tlb_a = true, dc_a = true, lcam_a = true, rob_a = true;
      auto sched = [&](bool cf, bool ut, bool ud, bool ul, bool ur) {
        bool wf = cf && !(ut && !tlb_a) && !(ul && !lcam_a) && !(ud && !dc_a) && !(ur && !rob_a);
        if (wf) { tlb_a = tlb_a && !ut; lcam_a = lcam_a && !ul; dc_a = dc_a && !ud; rob_a = rob_a && !ur; }
        return wf;
      };
      sched(cf_load_in, 1, 1, 1, 0);
      const bool wf_stad = sched(cf_stad, 1, 0, 1, 1);
      sched(cf_sta, 1, 0, 1, 1);
      const bool wf_std = sched(cf_std, 0, 0, 0, 1);
      o.io_core_fp_stdata_ready = !wf_std && !wf_stad;
      return;
    }
    if (which < 0 || which > 2) return;
    uint32_t le = ldq_tail, se = stq_tail, lf = ldq_tail, sf = stq_tail;
    for (int w = 0; w < CW; ++w) {
      LOUT(io_core_ldq_full_0, 1, w) = lsu::ldq_inc(lf) == ldq_head;
      LOUT(io_core_dis_ldq_idx_0, 1, w) = le;
      LOUT(io_core_stq_full_0, 1, w) = lsu::stq_inc(sf) == stq_head;
      LOUT(io_core_dis_stq_idx_0, 1, w) = se;
      const bool v = LIN(io_core_dis_uops_0_valid, lsu::DIS_S, w);
      const bool ul = LIN(io_core_dis_uops_0_bits_uses_ldq, lsu::DIS_S, w);
      const bool us = LIN(io_core_dis_uops_0_bits_uses_stq, lsu::DIS_S, w);
      const bool ex = LIN(io_core_dis_uops_0_bits_exception, lsu::DIS_S, w);
      if (v && ul && !ex) le = lsu::ldq_inc(le);
      if (v && us && !ex) se = lsu::stq_inc(se);
      if (w < CW - 1) {
        const bool e = LIN(io_core_dis_uops_valid_early_0, 1, w) && !ex;
        if (e && ul) lf = lsu::ldq_inc(lf);
        if (e && us) sf = lsu::stq_inc(sf);
      }
    }
  }

  // The core-facing outputs that depend on the core's branch-kill mask / exception (and, through the dcache response,
  // on them again): clr_bsy valids, lxcpt_valid, ld_miss, perf_stldForwardSuccess, plus the registered exe responses.
  // Outputs and locals only; shared by eval_core_facing() (partial 10) and eval_partial(12).
  // The core-facing outputs that depend on the core's branch-kill mask / exception and (ld_miss, stldForwardSuccess)
  // on the dcache's response: clr_bsy valids, lxcpt_valid, ld_miss, perf_stldForwardSuccess.  Outputs and locals
  // only; mid-pass hook 4 of the core (eval_partial(12)) and eval_core_facing() (through the full owner pass) share it.
  void eval_core_facing_br() {
    const auto& in = ports.in; auto& o = ports.out;
    const uint64_t mpm = in.io_core_brupdate_b1_mispredict_mask;
    const bool exc_any = in.io_core_exception || exc_r1 || exc_r2;
    for (int w = 0; w < MW; ++w) LOUT(io_core_clr_bsy_0_valid, lsu::CLR_S, w) = clr_bsy_valid[w] && !killed(mpm, clr_bsy_brmask[w]) && !exc_any;
    LOUT(io_core_clr_bsy_0_valid, lsu::CLR_S, MW) = stdf_clr_bsy_valid && !killed(mpm, stdf_clr_bsy_brmask) && !exc_any;
    o.io_core_lxcpt_valid = r_xcpt_valid && !in.io_core_exception && !killed(mpm, r_xcpt_br_mask);
    // writeback (the parts ld_miss / perf_stldForwardSuccess depend on)
    uint64_t fwd_success = 0; bool ld_iresp_valid[MW]; const Uop* ld_iresp_uop[MW];
    for (int w = 0; w < MW; ++w) {
      bool dmem_resp_fired = false, wb_fwd_success = false;
      const bool rv = DLIN(io_dmem_resp_0_valid, lsu::RESP_S, w);
      const bool r_ul = DLIN(io_dmem_resp_0_bits_uop_uses_ldq, lsu::RESP_S, w), r_us = DLIN(io_dmem_resp_0_bits_uop_uses_stq, lsu::RESP_S, w);
      const bool r_amo = DLIN(io_dmem_resp_0_bits_uop_is_amo, lsu::RESP_S, w);
      if (rv && r_ul) dmem_resp_fired = true;
      else if (rv && r_us && r_amo) dmem_resp_fired = true;
      if (dmem_resp_fired || !wb_forward_valid[w]) {
        const uint32_t li = DLIN(io_dmem_resp_0_bits_uop_ldq_idx, lsu::RESP_S, w), si = DLIN(io_dmem_resp_0_bits_uop_stq_idx, lsu::RESP_S, w);
        const Uop& lu = ldq[li].uop;
        ld_iresp_uop[w] = r_ul ? &lu : &stq[si].uop;
        ld_iresp_valid[w] = rv && (r_ul ? lu.dst_rtype == 0 : (r_us && r_amo));
      } else {
        const LdqE& fl = ldq[wb_forward_ldq_idx[w]];
        const StqE& se2 = stq[wb_forward_stq_idx[w]];
        const bool ready = lsu::tb(sq_dv, wb_forward_stq_idx[w]), live = !killed(mpm, fl.uop.br_mask);
        ld_iresp_uop[w] = &fl.uop;
        ld_iresp_valid[w] = fl.uop.dst_rtype == 0 && ready && live;
        wb_fwd_success = ready && live;
      }
      fwd_success += wb_fwd_success;
    }
    o.io_core_perf_stldForwardSuccess = fwd_success;
    {
      bool succ = true;
      for (int w = 0; w < MW; ++w)
        succ = succ && (!spec_succ_r[w] || (ld_iresp_valid[w] && ld_iresp_uop[w]->ldq_idx == spec_succ_idx_r[w]));
      o.io_core_ld_miss = ld_miss_r && !succ;
    }
  }
  // The state-only core-facing outputs of the same blocks (clr_bsy / lxcpt payloads, spec ld wakeup, exe responses): pure
  // functions of registers that only latch() (and init()) change, so they are written once there (latch protocol rule 4 of
  // modules/tile.core/gen/vgen_sched.py) instead of in every evaluate() and partial 10; nothing else writes these words.
  void eval_core_facing_state() {
    auto& o = ports.out;
    for (int w = 0; w < MW; ++w) LOUT(io_core_clr_bsy_0_bits, lsu::CLR_S, w) = clr_bsy_rob_idx[w];
    LOUT(io_core_clr_bsy_0_bits, lsu::CLR_S, MW) = stdf_clr_bsy_rob_idx;
    o.io_core_lxcpt_bits_uop_br_mask = r_xcpt_br_mask;
    o.io_core_lxcpt_bits_uop_rob_idx = r_xcpt_rob_idx;
    o.io_core_lxcpt_bits_cause = r_xcpt_cause;
    o.io_core_lxcpt_bits_badvaddr = r_xcpt_badvaddr;
    // spec ld wakeup
    for (int w = 0; w < MW; ++w) {
      LOUT(io_core_spec_ld_wakeup_0_valid, lsu::SPEC_S, w) =
        lsu::enableFastLoadUse && fired_load_incoming[w] && !mem_incoming_uop[w].fp_val && mem_incoming_uop[w].pdst != 0;
      LOUT(io_core_spec_ld_wakeup_0_bits, lsu::SPEC_S, w) = mem_incoming_uop[w].pdst;
    }
    for (int w = 0; w < MW; ++w) {
      const lsu::RespUop& iu = iresp_uop_r[w]; const lsu::RespUop& fu = fresp_uop_r[w];
      LOUT(io_core_exe_0_iresp_valid, lsu::XRSP_S, w) = iresp_valid_r[w];
      LOUT(io_core_exe_0_iresp_bits_uop_rob_idx, lsu::XRSP_S, w) = iu.rob_idx;
      LOUT(io_core_exe_0_iresp_bits_uop_pdst, lsu::XRSP_S, w) = iu.pdst;
      LOUT(io_core_exe_0_iresp_bits_uop_is_amo, lsu::XRSP_S, w) = iu.is_amo;
      LOUT(io_core_exe_0_iresp_bits_uop_uses_stq, lsu::XRSP_S, w) = iu.uses_stq;
      LOUT(io_core_exe_0_iresp_bits_uop_dst_rtype, lsu::XRSP_S, w) = iu.dst_rtype;
      LOUT(io_core_exe_0_iresp_bits_data, lsu::XRSP_S, w) = iresp_data_r[w];
      LOUT(io_core_exe_0_fresp_valid, lsu::XRSP_S, w) = fresp_valid_r[w];
      LOUT(io_core_exe_0_fresp_bits_uop_uopc, lsu::XRSP_S, w) = fu.uopc;
      LOUT(io_core_exe_0_fresp_bits_uop_br_mask, lsu::XRSP_S, w) = fu.br_mask;
      LOUT(io_core_exe_0_fresp_bits_uop_rob_idx, lsu::XRSP_S, w) = fu.rob_idx;
      LOUT(io_core_exe_0_fresp_bits_uop_stq_idx, lsu::XRSP_S, w) = fu.stq_idx;
      LOUT(io_core_exe_0_fresp_bits_uop_pdst, lsu::XRSP_S, w) = fu.pdst;
      LOUT(io_core_exe_0_fresp_bits_uop_mem_size, lsu::XRSP_S, w) = fu.mem_size;
      LOUT(io_core_exe_0_fresp_bits_uop_is_amo, lsu::XRSP_S, w) = fu.is_amo;
      LOUT(io_core_exe_0_fresp_bits_uop_uses_stq, lsu::XRSP_S, w) = fu.uses_stq;
      LOUT(io_core_exe_0_fresp_bits_uop_dst_rtype, lsu::XRSP_S, w) = fu.dst_rtype;
      LOUT(io_core_exe_0_fresp_bits_uop_fp_val, lsu::XRSP_S, w) = fu.fp_val;
      auto& fd = LOUT(io_core_exe_0_fresp_bits_data, lsu::XRSP_S, w);
      fd[0] = fresp_data_r[w]; fd[1] = 0;
    }
  }
  // The core-facing outputs only (every LSU output the owner feeds to the core), from state + the current inputs:
  // the blocks of evaluate() that produce them, minus the TLB, the dmem request and the store search, which no
  // core-facing output depends on.  Outputs and locals only (see eval_partial).
  void eval_core_facing() {
    const auto& in = ports.in; auto& o = ports.out;
    const uint64_t mpm = in.io_core_brupdate_b1_mispredict_mask;
    eval_partial(0);   // ldq/stq full flags, enqueue indices
    eval_partial(3);   // fp_stdata_ready
    o.io_core_fencei_rdy = !sq_v && DIN.io_dmem_ordered;
    o.io_core_perf_tlbMiss = PIN.io_ptw_req_ready && dtlb.state == 1;
    // (the state-only core-facing outputs are registered: written by latch() / init(), eval_core_facing_state)
    o.io_core_perf_acquire = DIN.io_dmem_perf_acquire;
    o.io_core_perf_release = DIN.io_dmem_perf_release;
    o.io_core_refill_in_flight = DIN.io_dmem_refill_in_flight;
    o.io_core_perf_stldForwardStall = mem_fwd_stall_perf;
    o.io_core_perf_stldBlockLoadWakeup = t.block_load_wakeup;
    {
      uint64_t n = 0; for (int w = 0; w < MW; ++w) n += will_fire_lwk_perf[w];
      o.io_core_perf_stldForwardWakeupRetry = n;
    }
    o.io_core_perf_loadOrderingFailure = __builtin_popcountll(failed_loads_perf);
    o.io_core_perf_loadNackRetry = __builtin_popcountll(nacking_loads_perf);
  }

  void latch() override {
    const auto& in = ports.in;
    const uint64_t mpm = in.io_core_brupdate_b1_mispredict_mask, rsm = in.io_core_brupdate_b1_resolve_mask;
    const bool rst = in.reset, exc = in.io_core_exception;
    FE_PROF_BEGIN();
    // The queues are updated in place: everything latch() reads from the pre-latch queue state is taken first.
    LdqE* nl = ldq; StqE* ns = stq;
    const QMask old_lv = lq_v, old_sv = sq_v, old_s_cs = sq_cmt | sq_succ; uint64_t old_lbm[NLDQ], old_sbm[NSTQ];
    const QMask blk = t.block_load_mask | p1_block_load_mask;
    const QMask rin = lq_av & lq_virt & ~blk;
    const QMask win = lq_av & ~lq_exe & ~lq_succ & ~lq_virt & ~blk;
    const QMask sin = sq_av & sq_virt;
    if (rsm | mpm) {  // the pre-latch branch masks of the valid entries (only read by the branch-kill step)
      for (QMask m = old_lv; m; m &= m - 1) { const int i = __builtin_ctzll(m); old_lbm[i] = ldq[i].uop.br_mask; }
      for (QMask m = old_sv; m; m &= m - 1) { const int i = __builtin_ctzll(m); old_sbm[i] = stq[i].uop.br_mask; }
    }
    uint64_t old_resp_rt[MW];
    for (int w = 0; w < MW; ++w) old_resp_rt[w] = ldq[DLIN(io_dmem_resp_0_bits_uop_ldq_idx, lsu::RESP_S, w) % NLDQ].uop.dst_rtype;
    const bool old_head_fence = stq[stq_head].uop.is_fence;
    const bool lr_killed = killed(mpm, ldq[ldq_retry_idx].uop.br_mask), sr_killed = killed(mpm, stq[stq_retry_idx].uop.br_mask),
               lw_killed = killed(mpm, ldq[ldq_wakeup_idx].uop.br_mask);
    // r_xcpt (uses current mem_xcpt regs + failed loads)
    {
      bool mem_xcpt_valid = mem_xcpt_valids[0]; int sel = 0;
      {
        bool found = mem_xcpt_valids[0]; uint32_t oldest = mem_xcpt_uops[0].rob_idx;
        for (int w = 1; w < MW; ++w) {
          bool older = false;
          if (mem_xcpt_valids[w] && (lsu::is_older(mem_xcpt_uops[w].rob_idx, oldest, in.io_core_rob_head_idx) || !found)) {
            older = true; sel = w;
          }
          found = found || mem_xcpt_valids[w];
          mem_xcpt_valid = mem_xcpt_valid || mem_xcpt_valids[w];
          if (older) oldest = mem_xcpt_uops[w].rob_idx;
        }
      }
      const MiniUop& mxu = mem_xcpt_uops[sel];
      const QMask hi = t.failed_loads & ~(lsu::bit(ldq_head) - 1);
      const uint32_t l_idx = hi ? __builtin_ctzll(hi) : t.failed_loads ? __builtin_ctzll(t.failed_loads) : NLDQ - 1;
      const bool ldv = t.failed_loads != 0;
      const Uop& lu = ldq[l_idx].uop;
      const bool use_mem = (mem_xcpt_valid && lsu::is_older(mxu.rob_idx, lu.rob_idx, in.io_core_rob_head_idx)) || !ldv;
      const uint64_t xbm = use_mem ? mxu.br_mask : lu.br_mask, xrob = use_mem ? mxu.rob_idx : lu.rob_idx;
      const bool nv = (ldv || mem_xcpt_valid) && !exc && !killed(mpm, xbm);
      r_xcpt_br_mask = xbm & ~rsm; r_xcpt_rob_idx = xrob;
      r_xcpt_cause = use_mem ? mem_xcpt_causes[sel] : 16;
      r_xcpt_badvaddr = mem_xcpt_vaddrs[sel];
      r_xcpt_valid = rst ? false : nv;
    }
    // clr_bsy
    for (int w = 0; w < MW; ++w) {
      bool v = false; uint64_t ri = 0, bm = 0;
      const MemE& mi = mem_stq_incoming_e[w];
      if (fired_stad_incoming[w]) {
        v = mi.valid && !mem_tlb_miss[w] && !mi.uop.is_amo && !killed(mpm, mi.uop.br_mask);
        ri = mi.uop.rob_idx; bm = mi.uop.br_mask & ~rsm;
      } else if (fired_sta_incoming[w]) {
        v = mi.valid && mi.data_valid && !mem_tlb_miss[w] && !mi.uop.is_amo && !killed(mpm, mi.uop.br_mask);
        ri = mi.uop.rob_idx; bm = mi.uop.br_mask & ~rsm;
      } else if (fired_std_incoming[w]) {
        v = mi.valid && mi.addr_valid && !mi.addr_is_virtual && !mi.uop.is_amo && !killed(mpm, mi.uop.br_mask);
        ri = mi.uop.rob_idx; bm = mi.uop.br_mask & ~rsm;
      } else if (fired_sfence[w]) {
        v = w == 0; ri = mem_incoming_uop[w].rob_idx; bm = mem_incoming_uop[w].br_mask & ~rsm;
      } else if (fired_sta_retry[w]) {
        const MemE& mr = mem_stq_retry_e;
        v = mr.valid && mr.data_valid && !mem_tlb_miss[w] && !mr.uop.is_amo && !killed(mpm, mr.uop.br_mask);
        ri = mr.uop.rob_idx; bm = mr.uop.br_mask & ~rsm;
      }
      clr_bsy_valid[w] = rst ? false : v; clr_bsy_rob_idx[w] = ri; clr_bsy_brmask[w] = bm;
    }
    {
      bool sv = false; uint64_t sri = 0, sbm = 0;
      if (fired_stdf_incoming) {
        const StqE& s = stq[mem_stdf_uop_stq_idx];
        sv = lsu::tb(sq_v & sq_av & ~sq_virt, mem_stdf_uop_stq_idx) && !s.uop.is_amo && !killed(mpm, mem_stdf_uop_br_mask);
        sri = mem_stdf_uop_rob_idx; sbm = mem_stdf_uop_br_mask & ~rsm;
      }
      stdf_clr_bsy_valid = rst ? false : sv; stdf_clr_bsy_rob_idx = sri; stdf_clr_bsy_brmask = sbm;
    }

    FE_PROF_SECT(40, "lsu_pre_xcpt_clrbsy");
    auto upd_l = [&](uint32_t i) {
      const LdqE& e = ldq[i];
      MemE r{lsu::tb(lq_v, i) && !killed(mpm, e.uop.br_mask), lsu::tb(lq_av, i), lsu::tb(lq_virt, i), false, lq_dep[i], lsu::mini(e.uop)};
      r.uop.br_mask = e.uop.br_mask & ~rsm; return r;
    };
    auto upd_s = [&](uint32_t i) {
      const StqE& e = stq[i];
      MemE r{lsu::tb(sq_v, i) && !killed(mpm, e.uop.br_mask), lsu::tb(sq_av, i), lsu::tb(sq_virt, i), lsu::tb(sq_dv, i), 0, lsu::mini(e.uop)};
      r.uop.br_mask = e.uop.br_mask & ~rsm; return r;
    };
    // the exe/TLB uops (may point into the queues, which are updated in place below)
    MiniUop n_mem_xcpt_uops[MW]; bool exe_killed_tlb[MW];
    for (int w = 0; w < MW; ++w) {
      const int s = t.exe_src[w];
      n_mem_xcpt_uops[w] = lsu::mini(*t.exe_tlb_uop[w]);
      exe_killed_tlb[w] = killed(mpm, n_mem_xcpt_uops[w].br_mask);
      n_mem_xcpt_uops[w].br_mask &= ~rsm;
      mem_ldq_incoming_e[w] = upd_l(LIN(io_core_exe_0_req_bits_uop_ldq_idx, lsu::EXE_S, s) % NLDQ);
      mem_stq_incoming_e[w] = upd_s(LIN(io_core_exe_0_req_bits_uop_stq_idx, lsu::EXE_S, s) % NSTQ);
    }
    mem_ldq_wakeup_e = upd_l(ldq_wakeup_idx);
    mem_ldq_retry_e = upd_l(ldq_retry_idx);
    mem_stq_retry_e = upd_s(stq_retry_idx);
    // iresp/fresp regs
    for (int w = 0; w < MW; ++w) {
      iresp_valid_r[w] = rst ? false : t.ld_iresp_valid[w]; fresp_valid_r[w] = rst ? false : t.ld_fresp_valid[w];
      iresp_uop_r[w] = lsu::resp_uop(*t.ld_iresp_uop[w]); fresp_uop_r[w] = lsu::resp_uop(*t.ld_fresp_uop[w]);
      iresp_data_r[w] = t.ld_data[w]; fresp_data_r[w] = t.ld_data[w];
    }

    FE_PROF_SECT(41, "lsu_memE_resp");
    // 1. clear_store dep masks
    if (t.clear_store) { const QMask c = ~lsu::bit(stq_head); for (int i = 0; i < NLDQ; ++i) lq_dep[i] &= c; }
    // 2. dispatch
    for (int w = 0; w < CW; ++w) {
      if (t.dis_ld_val[w]) {
        const uint32_t i = t.ld_enq_idx[w]; const QMask b = lsu::bit(i);
        LdqE& e = nl[i];
        lq_v |= b; e.uop = dis_uop(w); e.youngest_stq_idx = t.st_enq_idx[w];
        lq_dep[i] = t.next_live_store_mask_at[w];
        lq_av &= ~b; lq_exe &= ~b; lq_succ &= ~b; lq_ofail &= ~b; lq_obs &= ~b; lq_fwdv &= ~b;
      } else if (t.dis_st_val[w]) {
        const uint32_t i = t.st_enq_idx[w]; const QMask b = lsu::bit(i);
        ns[i].uop = dis_uop(w); sq_v |= b; sq_av &= ~b; sq_dv &= ~b; sq_cmt &= ~b; sq_succ &= ~b;
      }
    }
    // 3. mem xcpt
    for (int w = 0; w < MW; ++w) {
      if (!mem_xcpt_valids[w]) continue;
      if (mem_xcpt_uops[w].uses_ldq) nl[mem_xcpt_uops[w].ldq_idx].uop.exception = 1;
      else ns[mem_xcpt_uops[w].stq_idx].uop.exception = 1;
    }
    // 4. per pipe: store commit, address and data writes
    uint32_t n_exec_head = stq_execute_head;
    for (int w = 0; w < MW; ++w) {
      const int s = t.exe_src[w];
      if (!(t.wf_load_incoming[w] || t.wf_load_retry[w]) && t.wf_store_commit[w]) {
        n_exec_head = t.dmem_req_fire[w] ? lsu::stq_inc(stq_execute_head) : stq_execute_head;
        sq_succ &= ~lsu::bit(stq_execute_head);
      }
      if (t.wf_load_incoming[w] || t.wf_load_retry[w]) {
        const uint32_t idx = t.wf_load_incoming[w] ? (uint32_t)LIN(io_core_exe_0_req_bits_uop_ldq_idx, lsu::EXE_S, s) : ldq_retry_idx;
        LdqE& e = nl[idx];
        lq_av |= lsu::bit(idx); e.addr = t.exe_tlb_miss[w] ? t.exe_tlb_vaddr[w] : t.exe_tlb_paddr[w];
        e.uop.pdst = n_mem_xcpt_uops[w].pdst; lsu::setb(lq_virt, idx, t.exe_tlb_miss[w]);
        lsu::setb(lq_unc, idx, t.exe_tlb_uncacheable[w] && !t.exe_tlb_miss[w]);
      }
      if (t.wf_sta[w] || t.wf_stad[w] || t.wf_sta_retry[w]) {
        const uint32_t idx = (t.wf_sta[w] || t.wf_stad[w]) ? (uint32_t)LIN(io_core_exe_0_req_bits_uop_stq_idx, lsu::EXE_S, s) : stq_retry_idx;
        StqE& e = ns[idx];
        lsu::setb(sq_av, idx, !t.pf_st[w]); e.addr = t.exe_tlb_miss[w] ? t.exe_tlb_vaddr[w] : t.exe_tlb_paddr[w];
        e.uop.pdst = n_mem_xcpt_uops[w].pdst; lsu::setb(sq_virt, idx, t.exe_tlb_miss[w]);
      }
      const bool stdf = w == 0 && t.fp_stdata_fire;
      if (t.wf_std[w] || t.wf_stad[w] || stdf) {
        const bool ex = t.wf_std[w] || t.wf_stad[w];
        const uint32_t sidx = ex ? (uint32_t)LIN(io_core_exe_0_req_bits_uop_stq_idx, lsu::EXE_S, s) : (uint32_t)in.io_core_fp_stdata_bits_uop_stq_idx;
        sq_dv |= lsu::bit(sidx); ns[sidx].data = ex ? LIN(io_core_exe_0_req_bits_data, lsu::EXE_S, s) : in.io_core_fp_stdata_bits_data;
      }
    }
    FE_PROF_SECT(42, "lsu_disp_pipe_wr");
    // 5. LCAM results
    lq_obs |= t.observed_set;
    lq_ofail |= t.order_fail_set;
    // 6. set executed
    lq_exe |= t.s1_set_execute;
    // 7. nacks, responses, forwards (per pipe)
    for (int w = 0; w < MW; ++w) {
      if (DLIN(io_dmem_nack_0_valid, lsu::NACK_S, w) && !DLIN(io_dmem_nack_0_bits_is_hella, lsu::NACK_S, w)) {
        if (DLIN(io_dmem_nack_0_bits_uop_uses_ldq, lsu::NACK_S, w)) lq_exe &= ~lsu::bit(DLIN(io_dmem_nack_0_bits_uop_ldq_idx, lsu::NACK_S, w));
        else {
          const uint32_t nsi = DLIN(io_dmem_nack_0_bits_uop_stq_idx, lsu::NACK_S, w);
          if (lsu::is_older(nsi, stq_execute_head, stq_head)) n_exec_head = nsi;
        }
      }
      if (DLIN(io_dmem_resp_0_valid, lsu::RESP_S, w)) {
        if (DLIN(io_dmem_resp_0_bits_uop_uses_ldq, lsu::RESP_S, w)) {
          const uint64_t rt = old_resp_rt[w];
          lsu::setb(lq_succ, DLIN(io_dmem_resp_0_bits_uop_ldq_idx, lsu::RESP_S, w), rt == 0 || rt == 1);
        } else if (DLIN(io_dmem_resp_0_bits_uop_uses_stq, lsu::RESP_S, w)) {
          sq_succ |= lsu::bit(DLIN(io_dmem_resp_0_bits_uop_stq_idx, lsu::RESP_S, w));
        }
      }
      if (!t.dmem_resp_fired[w] && wb_forward_valid[w] && t.wb_forward_success[w]) {
        const uint32_t i = wb_forward_ldq_idx[w];
        lq_succ |= lsu::bit(i); lq_fwdv |= lsu::bit(i); nl[i].forward_stq_idx = wb_forward_stq_idx[w];
      }
    }
    // 8. branch kill (nothing changes unless a branch resolves or mispredicts)
    QMask st_brkilled = 0, ld_brkilled = 0;
    if (rsm | mpm) {
    for (QMask m = old_sv; m; m &= m - 1) {
      const int i = __builtin_ctzll(m);
      ns[i].uop.br_mask = old_sbm[i] & ~rsm;
      if (killed(mpm, old_sbm[i])) st_brkilled |= lsu::bit(i);
    }
    for (QMask m = old_lv; m; m &= m - 1) {
      const int i = __builtin_ctzll(m);
      nl[i].uop.br_mask = old_lbm[i] & ~rsm;
      if (killed(mpm, old_lbm[i])) ld_brkilled |= lsu::bit(i);
    }
    sq_v &= ~st_brkilled; sq_av &= ~st_brkilled; sq_dv &= ~st_brkilled;
    lq_v &= ~ld_brkilled; lq_av &= ~ld_brkilled;
    }
    uint32_t n_ldq_tail = t.ld_enq_final, n_stq_tail = t.st_enq_final;
    if (in.io_core_brupdate_b2_mispredict && !exc) {
      n_stq_tail = in.io_core_brupdate_b2_uop_stq_idx; n_ldq_tail = in.io_core_brupdate_b2_uop_ldq_idx;
    }
    // 9. commit
    uint32_t sch = stq_commit_head, lh = ldq_head;
    for (int w = 0; w < CW; ++w) {
      const bool cv = LIN(io_core_commit_valids_0, 1, w);
      const bool cs = cv && LIN(io_core_commit_uops_0_uses_stq, lsu::CMT_S, w);
      const bool cl = cv && LIN(io_core_commit_uops_0_uses_ldq, lsu::CMT_S, w);
      if (cs) sq_cmt |= lsu::bit(sch);
      else if (cl) {
        const QMask c = ~lsu::bit(lh);
        lq_v &= c; lq_av &= c; lq_exe &= c; lq_succ &= c; lq_ofail &= c; lq_fwdv &= c;
      }
      if (cs) sch = lsu::stq_inc(sch);
      if (cl) lh = lsu::ldq_inc(lh);
    }
    uint32_t n_stq_head = stq_head;
    if (t.clear_store) {
      const QMask c = ~lsu::bit(stq_head);
      sq_v &= c; sq_av &= c; sq_dv &= c; sq_succ &= c; sq_cmt &= c;
      n_stq_head = lsu::stq_inc(stq_head);
      if (old_head_fence) n_exec_head = lsu::stq_inc(stq_execute_head);
    }
    FE_PROF_SECT(43, "lsu_nack_brkill_cmt");
    // hella state machine (pipe memWidth-1 carries the hellacache requests)
    {
      constexpr int H = MW - 1;
      uint32_t nhs = hella_state;
      switch (hella_state) {
        case 0: if (in.io_hellacache_req_valid) { nhs = 1; hella_req_addr = in.io_hellacache_req_bits_addr; } break;
        case 1: {
          const lsu::DtlbResp& r = dtlb.r[H];
          hella_xcpt_ae_ld = r.ae_ld;
          hella_xcpt_any = r.ma_ld || r.ma_st || r.pf_ld || r.pf_st || r.ae_ld || r.ae_st;
          const bool fired = t.wf_hella_in[H] && t.dmem_req_fire[H];
          if (in.io_hellacache_s1_kill) nhs = fired ? 6 : 0;
          else nhs = fired ? 2 : 3;
        } break;
        case 3: nhs = 0; break;
        case 2: nhs = hella_xcpt_any ? 6 : 4; break;
        case 4:
          for (int w = 0; w < MW; ++w) {
            if (DLIN(io_dmem_resp_0_valid, lsu::RESP_S, w) && DLIN(io_dmem_resp_0_bits_is_hella, lsu::RESP_S, w)) nhs = 0;
            else if (DLIN(io_dmem_nack_0_valid, lsu::NACK_S, w) && DLIN(io_dmem_nack_0_bits_is_hella, lsu::NACK_S, w)) nhs = 5;
          }
          break;
        case 5: if (t.wf_hella_wk[H] && t.dmem_req_fire[H]) nhs = 4; break;
        case 6:
          for (int w = 0; w < MW; ++w)
            if (DLIN(io_dmem_resp_0_valid, lsu::RESP_S, w) && DLIN(io_dmem_resp_0_bits_is_hella, lsu::RESP_S, w)) nhs = 0;
          break;
      }
      for (int w = 0; w < MW; ++w)
        if (t.wf_hella_in[w] && !(t.wf_load_incoming[w] || t.wf_load_retry[w] || t.wf_store_commit[w] || t.wf_load_wakeup[w]))
          hella_paddr = t.exe_tlb_paddr[w];
      if (rst) nhs = 0;
      hella_state = nhs;
    }
    // 10. reset / exception
    QMask st_exc_killed = 0;
    if (rst || exc) {
      lh = 0; n_ldq_tail = 0;
      if (rst) {
        n_stq_head = 0; n_stq_tail = 0; sch = 0; n_exec_head = 0;
        sq_v = sq_av = sq_dv = 0;
        for (int i = 0; i < NSTQ; ++i) ns[i].uop = lsu::null_uop();
      } else {
        n_stq_tail = stq_commit_head;
        st_exc_killed = ~old_s_cs & (NSTQ == 64 ? ~0ull : lsu::bit(NSTQ) - 1);
        sq_v &= ~st_exc_killed; sq_av &= ~st_exc_killed; sq_dv &= ~st_exc_killed;
      }
      lq_v = lq_av = lq_exe = 0;
    }

    FE_PROF_SECT(44, "lsu_hella_reset");
    // ---- pipeline registers (computed from current state) ----
    const uint32_t n_ldq_retry_idx = lsu::age_pe<NLDQ>(rin, ldq_head);
    const uint32_t n_ldq_wakeup_idx = lsu::age_pe<NLDQ>(win, ldq_head);
    const uint32_t n_stq_retry_idx = lsu::age_pe<NSTQ>(sin, stq_commit_head);

    // ld_miss
    {
      bool any = false;
      for (int w = 0; w < MW; ++w) {
        const bool sv = lsu::enableFastLoadUse && fired_load_incoming[w] && !mem_incoming_uop[w].fp_val && mem_incoming_uop[w].pdst != 0;
        any |= sv; spec_succ_r[w] = sv; spec_succ_idx_r[w] = mem_incoming_uop[w].ldq_idx;
      }
      ld_miss_r = any;
    }

    // perf
    nacking_loads_perf = rst ? 0 : t.nacking_loads;
    failed_loads_perf = rst ? 0 : t.failed_loads;
    {
      bool stall = false;
      for (int w = 0; w < MW; ++w) { will_fire_lwk_perf[w] = rst ? false : t.wf_load_wakeup[w]; stall |= t.mem_forward_stalled[w]; }
      mem_fwd_stall_perf = rst ? false : stall;
    }
    if constexpr (MW == 1) {
      block_load_wakeup_r = t.mem_forward_stalled[0];
      if (t.wf_store_commit[0] || !t.can_fire_store_commit[0]) store_blocked_counter = 0;
      else store_blocked_counter = store_blocked_counter == 15 ? 15 : store_blocked_counter + 1;
    }

    FE_PROF_SECT(45, "lsu_agepe_ldmiss_perf");
    // stage regs
    nacking_loads_r = t.nacking_loads;
    s1_executing_loads = t.s0_executing_loads;
    ldq_wakeup_idx_r = ldq_wakeup_idx; ldq_retry_idx_r = ldq_retry_idx; stq_retry_idx_r = stq_retry_idx;
    release_addr_r = DIN.io_dmem_release_bits_address;
    exc_r2 = exc_r1; exc_r1 = exc;

    for (int w = 0; w < MW; ++w) {
      const int s = t.exe_src[w];
      // wb forward
      wb_forward_valid[w] = t.mem_forward_valid[w]; wb_forward_ldq_idx[w] = t.lcam_ldq_idx[w];
      wb_forward_ld_addr[w] = t.lcam_addr[w]; wb_forward_stq_idx[w] = t.forwarding_idx[w];
      dmem_req_fire_r[w] = t.dmem_req_fire[w];
      lcam_paddr_r[w] = t.exe_tlb_paddr[w];

      const bool exe_req_killed = killed(mpm, LIN(io_core_exe_0_req_bits_uop_br_mask, lsu::EXE_S, s));
      fired_load_incoming[w] = t.wf_load_incoming[w] && !exe_req_killed;
      fired_stad_incoming[w] = t.wf_stad[w] && !exe_req_killed;
      fired_sta_incoming[w] = t.wf_sta[w] && !exe_req_killed;
      fired_std_incoming[w] = t.wf_std[w] && !exe_req_killed;
      fired_sfence[w] = t.wf_sfence[w]; fired_release[w] = t.wf_release[w];
      fired_load_retry[w] = t.wf_load_retry[w] && !lr_killed;
      fired_sta_retry[w] = t.wf_sta_retry[w] && !sr_killed;
      fired_store_commit[w] = t.wf_store_commit[w];
      fired_load_wakeup[w] = t.wf_load_wakeup[w] && !lw_killed;
      fired_hella_incoming[w] = t.wf_hella_in[w]; fired_hella_wakeup[w] = t.wf_hella_wk[w];

      MiniUop& mu = mem_incoming_uop[w];
      mu.br_mask = LIN(io_core_exe_0_req_bits_uop_br_mask, lsu::EXE_S, s) & ~rsm;
      mu.rob_idx = LIN(io_core_exe_0_req_bits_uop_rob_idx, lsu::EXE_S, s);
      mu.ldq_idx = LIN(io_core_exe_0_req_bits_uop_ldq_idx, lsu::EXE_S, s);
      mu.stq_idx = LIN(io_core_exe_0_req_bits_uop_stq_idx, lsu::EXE_S, s);
      mu.pdst = LIN(io_core_exe_0_req_bits_uop_pdst, lsu::EXE_S, s);
      mu.fp_val = LIN(io_core_exe_0_req_bits_uop_fp_val, lsu::EXE_S, s);
      mu.uses_ldq = LIN(io_core_exe_0_req_bits_uop_uses_ldq, lsu::EXE_S, s);
      mu.mem_size = LIN(io_core_exe_0_req_bits_uop_mem_size, lsu::EXE_S, s);
      mu.is_amo = LIN(io_core_exe_0_req_bits_uop_is_amo, lsu::EXE_S, s);
      mem_tlb_miss[w] = t.exe_tlb_miss[w]; mem_tlb_uncacheable[w] = t.exe_tlb_uncacheable[w]; mem_paddr[w] = t.dmem_addr[w];

      mem_xcpt_valids[w] = (t.pf_ld[w] || t.pf_st[w] || t.ae_ld[w] || t.ae_st[w] || t.ma_ld[w] || t.ma_st[w]) && !exc && !exe_killed_tlb[w];
      mem_xcpt_uops[w] = n_mem_xcpt_uops[w];
      mem_xcpt_causes[w] = t.ma_ld[w] ? 4 : t.ma_st[w] ? 6 : t.pf_ld[w] ? 13 : t.pf_st[w] ? 15 : t.ae_ld[w] ? 5 : 7;
      mem_xcpt_vaddrs[w] = t.exe_tlb_vaddr[w];
    }
    FE_PROF_SECT(46, "lsu_perpipe_regs");
    fired_stdf_incoming = t.fp_stdata_fire && !killed(mpm, in.io_core_fp_stdata_bits_uop_br_mask);
    mem_stdf_uop_br_mask = in.io_core_fp_stdata_bits_uop_br_mask & ~rsm;
    mem_stdf_uop_rob_idx = in.io_core_fp_stdata_bits_uop_rob_idx;
    mem_stdf_uop_stq_idx = in.io_core_fp_stdata_bits_uop_stq_idx;

    p2_block_load_mask = p1_block_load_mask; p1_block_load_mask = t.block_load_mask;
    ldq_retry_idx = n_ldq_retry_idx; ldq_wakeup_idx = n_ldq_wakeup_idx; stq_retry_idx = n_stq_retry_idx;
    miss_rdy_r = dtlb.state == 0;
    dtlb.latch(PIN, t.dreq, t.sfence, t.tlb_kill, rst);

    live_store_mask = rst ? 0 : (t.next_live_store_mask_final & ~st_brkilled & ~st_exc_killed);

    ldq_head = lh; ldq_tail = n_ldq_tail; stq_head = n_stq_head; stq_tail = n_stq_tail;
    stq_commit_head = sch; stq_execute_head = n_exec_head;
    eval_core_facing_state();   // registered outputs from the registers just written
    FE_PROF_SECT(47, "lsu_tail_dtlb");
  }
};

#undef LIN
#undef LOUT

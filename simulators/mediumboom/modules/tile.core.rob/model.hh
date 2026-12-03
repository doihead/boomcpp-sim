#pragma once
#include "kernel/module.hh"
#include "kernel/uop_image.hh"
#include "Rob_ports.hh"
#include "params.hh"
#include <cstddef>
#include <cstring>
#include <utility>
#include <vector>
#include <cstdio>
#include <cstdlib>
#include <immintrin.h>

// Rob (tile.core.rob) model: numRobEntries / coreWidth rows x coreWidth banks.
// PNR / rob_unsafe are not observable at this boundary and are not modelled.
struct RobModel : ::boomcpp::Module<RobPorts> {  // ::: kernel symbol (a nested boomcpp from uop_image.hh would hide it)
  static constexpr int W = rob_params::coreWidth;
  static constexpr int ROWS = rob_params::numRobEntries / W;
  static constexpr int BANK_BITS = W > 1 ? __builtin_ctz(W) : 1;  // log2Ceil(coreWidth) (1 max)
  static_assert((W & (W - 1)) == 0 && ROWS <= 64, "bank/row split assumes pow2 coreWidth, <=64 rows");
  static constexpr uint64_t BRMASK = (1ull << rob_params::maxBrCount) - 1;
  static constexpr uint64_t ROWMASK = ROWS == 64 ? ~0ull : (1ull << ROWS) - 1;
  static constexpr uint32_t BUBBLE = 0x4033;
  enum { S_RESET = 0, S_NORMAL = 1, S_ROLLBACK = 2, S_WAIT = 3 };

  // ---- lane-indexed port access (ports are uint64_t fields laid out lane after lane) ----
  using In = std::remove_reference_t<decltype(std::declval<RobPorts&>().in)>;
  using Out = std::remove_reference_t<decltype(std::declval<RobPorts&>().out)>;
  static constexpr ptrdiff_t ENQ_S = (offsetof(In, io_enq_uops_1_uopc) - offsetof(In, io_enq_uops_0_uopc)) / 8;
  static constexpr ptrdiff_t COM_S = (offsetof(Out, io_commit_uops_1_debug_inst) - offsetof(Out, io_commit_uops_0_debug_inst)) / 8;
  static constexpr ptrdiff_t CLR_S = (offsetof(In, io_lsu_clr_bsy_1_valid) - offsetof(In, io_lsu_clr_bsy_0_valid)) / 8;
  static constexpr int N_CLR = (offsetof(In, io_debug_wb_valids_0) - offsetof(In, io_lsu_clr_bsy_0_valid)) / 8 / CLR_S;
  static constexpr int N_WB = (offsetof(In, io_debug_wb_wdata_0) - offsetof(In, io_debug_wb_valids_0)) / 8;
#define ENQP(f, w) (&i.io_enq_uops_0_##f)[(w) * ENQ_S]   // the port word (no owner)
#define ENQF(f, w) (dis_img_[w]->f)   // enqueue lane w's MicroOp field, from the shared dispatch image
#define COMF(f, w) (&o.io_commit_uops_0_##f)[(w) * COM_S]
#define LANE(base, w) (&base##_0)[w]
  // writeback ports carry a `predicated` field only where the exe unit can predicate
  struct WbPort { uint64_t In::*valid, In::*idx, In::*pred; };
  static constexpr WbPort WB[] = {
    {&In::io_wb_resps_0_valid, &In::io_wb_resps_0_bits_uop_rob_idx, &In::io_wb_resps_0_bits_predicated},
    {&In::io_wb_resps_1_valid, &In::io_wb_resps_1_bits_uop_rob_idx, nullptr},
    {&In::io_wb_resps_2_valid, &In::io_wb_resps_2_bits_uop_rob_idx, nullptr},
    {&In::io_wb_resps_3_valid, &In::io_wb_resps_3_bits_uop_rob_idx, &In::io_wb_resps_3_bits_predicated},
    {&In::io_wb_resps_4_valid, &In::io_wb_resps_4_bits_uop_rob_idx, nullptr},
  };
  static_assert(sizeof(WB) / sizeof(WB[0]) == N_WB);
  struct FfPort { uint64_t In::*valid, In::*idx, In::*flags; };
  static constexpr FfPort FF[] = {
    {&In::io_fflags_0_valid, &In::io_fflags_0_bits_uop_rob_idx, &In::io_fflags_0_bits_flags},
    {&In::io_fflags_1_valid, &In::io_fflags_1_bits_uop_rob_idx, &In::io_fflags_1_bits_flags},
  };

  static int bank(uint64_t idx) { return idx & (W - 1); }
  static int row(uint64_t idx) { return (idx >> BANK_BITS) % ROWS; }
  static uint8_t winc(unsigned r) { return r + 1 == ROWS ? 0 : r + 1; }
  static uint8_t wdec(unsigned r) { return r == 0 ? ROWS - 1 : r - 1; }

  // The byte fields is_br .. debug_fsrc are laid out in the order of the io_commit_uops_<w>_* output words
  // (debug_inst, is_rvc, debug_pc, then is_br .. debug_fsrc), so evaluate() widens them with two 8-byte -> 8-word
  // vector conversions instead of a copy per field (checked by the static_asserts below).
  struct Uop {
    uint64_t debug_pc;
    uint32_t debug_inst;
    uint8_t is_rvc;
    uint8_t is_br, is_jalr, is_jal, ftq_idx, edge_inst, pc_lob, pdst, stale_pdst;
    uint8_t is_fencei, is_amo, uses_ldq, uses_stq, is_unique, ldst, ldst_val, dst_rtype;
    uint8_t fp_val, debug_fsrc;
    uint8_t uopc, is_sys_pc2epc, flush_on_commit;
  };
  static_assert(offsetof(Uop, stale_pdst) - offsetof(Uop, is_br) == 7 && offsetof(Uop, dst_rtype) - offsetof(Uop, is_fencei) == 7 &&
                offsetof(Uop, is_fencei) - offsetof(Uop, is_br) == 8 && offsetof(Uop, debug_fsrc) - offsetof(Uop, is_br) == 17, "Uop byte layout");
#define ROB_COM_CHECK(f, k) static_assert(offsetof(Out, io_commit_uops_0_##f) - offsetof(Out, io_commit_uops_0_debug_inst) == 8 * (k), "commit uop word " #f);
  ROB_COM_CHECK(is_rvc, 1) ROB_COM_CHECK(debug_pc, 2) ROB_COM_CHECK(is_br, 3) ROB_COM_CHECK(is_jalr, 4) ROB_COM_CHECK(is_jal, 5)
  ROB_COM_CHECK(ftq_idx, 6) ROB_COM_CHECK(edge_inst, 7) ROB_COM_CHECK(pc_lob, 8) ROB_COM_CHECK(pdst, 9) ROB_COM_CHECK(stale_pdst, 10)
  ROB_COM_CHECK(is_fencei, 11) ROB_COM_CHECK(is_amo, 12) ROB_COM_CHECK(uses_ldq, 13) ROB_COM_CHECK(uses_stq, 14) ROB_COM_CHECK(is_unique, 15)
  ROB_COM_CHECK(ldst, 16) ROB_COM_CHECK(ldst_val, 17) ROB_COM_CHECK(dst_rtype, 18) ROB_COM_CHECK(fp_val, 19) ROB_COM_CHECK(debug_fsrc, 20)
#undef ROB_COM_CHECK
  struct Bank {
    uint64_t valm;  // bit r = val[r]
    bool bsy[ROWS], exc[ROWS], pred[ROWS];
    uint64_t brs[rob_params::maxBrCount];  // uop br_mask, bit-sliced: bit r of brs[j] = br_mask[j] of row r
    uint8_t fflags[ROWS];
    Uop uop[ROWS];
    uint64_t dbg_wdata[ROWS];
    uint32_t dbg_inst_mem[ROWS];
  };

  // ---- state ----
  Bank b[W];
  uint8_t rob_state, rob_head, rob_head_lsb, rob_tail, rob_tail_lsb;
  bool maybe_full, r_xcpt_val, r_partial_row;
  uint32_t r_xcpt_br_mask;
  uint8_t r_xcpt_rob_idx;
  uint64_t r_xcpt_exc_cause, r_xcpt_badvaddr;
  bool e1, e2;  // RegNext(exception_thrown), RegNext(RegNext(...))
  bool com_load_reg;
  uint8_t dmem_addr_d0; bool dmem_en_d0;
  uint32_t tma_br_cnt, tma_rbk_cnt;

  // ---- evaluate temporaries ----
  bool wc[W], hv[W], any_wc, any_hv, et, rbk_row, full, empty, flush_val, mini;
  uint8_t com_idx;
  int head_w;  // PriorityMux(rob_head_vals, lanes): first valid lane, else the last
  // Memo of evaluate(): the outputs and the temporaries above are a function of the registered state (changed
  // only by latch()/init()) and of io_csr_stall, io_brupdate_b2_mispredict and io_brupdate_b2_uop_rob_idx only;
  // a repeated evaluate() within a cycle with those unchanged (the glue re-runs it when the enqueue / writeback
  // inputs change, which only latch() reads) is a no-op.
  bool memo_valid = false; uint64_t n_full_evals = 0; /* non-memo evaluations, see kernel/merged.hh */ uint64_t memo_stall = 0, memo_b2m = 0, memo_b2idx = 0;

  // Shared dispatch image (kernel/uop_image.hh; core glue DIS_SHARE in modules/tile.core/gen/vgen_sched.py): the owner points
  // lane w's MicroOp at the image the glue stores once for every dispatch consumer (*dis_base_ + dis_off_[w]: the LSU's
  // input words, or the core's output words), resolved by bind_dis() in init() (the base pointer is final once the tree is
  // built).  Without an owner (alias_dis never called) the lanes are copied from ports.in into dis_fb_ at the top of latch().
  const uint64_t* const* dis_base_ = nullptr; uint32_t dis_off_[W] = {};
  const boomcpp::UopImage* dis_img_[W] = {}; boomcpp::UopImage dis_fb_[W] = {};
  void alias_dis(int w, const uint64_t* const* base, uint32_t off) { dis_base_ = base; dis_off_[w] = off; }
  void bind_dis() { for (int w = 0; w < W; w++) dis_img_[w] = dis_base_ ? reinterpret_cast<const boomcpp::UopImage*>(*dis_base_ + dis_off_[w]) : &dis_fb_[w]; }
  void fill_dis_fb() {   // no owner: the image lanes are copies of ports.in's lanes
    auto& i = ports.in;
    for (int w = 0; w < W; ++w) { dis_fb_[w].uopc = ENQP(uopc, w); dis_fb_[w].debug_inst = ENQP(debug_inst, w); dis_fb_[w].is_rvc = ENQP(is_rvc, w); dis_fb_[w].debug_pc = ENQP(debug_pc, w); dis_fb_[w].is_br = ENQP(is_br, w); dis_fb_[w].is_jalr = ENQP(is_jalr, w); dis_fb_[w].is_jal = ENQP(is_jal, w); dis_fb_[w].br_mask = ENQP(br_mask, w); dis_fb_[w].ftq_idx = ENQP(ftq_idx, w); dis_fb_[w].edge_inst = ENQP(edge_inst, w); dis_fb_[w].pc_lob = ENQP(pc_lob, w); dis_fb_[w].rob_idx = ENQP(rob_idx, w); dis_fb_[w].pdst = ENQP(pdst, w); dis_fb_[w].stale_pdst = ENQP(stale_pdst, w); dis_fb_[w].exception = ENQP(exception, w); dis_fb_[w].exc_cause = ENQP(exc_cause, w); dis_fb_[w].is_fence = ENQP(is_fence, w); dis_fb_[w].is_fencei = ENQP(is_fencei, w); dis_fb_[w].is_amo = ENQP(is_amo, w); dis_fb_[w].uses_ldq = ENQP(uses_ldq, w); dis_fb_[w].uses_stq = ENQP(uses_stq, w); dis_fb_[w].is_sys_pc2epc = ENQP(is_sys_pc2epc, w); dis_fb_[w].is_unique = ENQP(is_unique, w); dis_fb_[w].flush_on_commit = ENQP(flush_on_commit, w); dis_fb_[w].ldst = ENQP(ldst, w); dis_fb_[w].ldst_val = ENQP(ldst_val, w); dis_fb_[w].dst_rtype = ENQP(dst_rtype, w); dis_fb_[w].fp_val = ENQP(fp_val, w); dis_fb_[w].debug_fsrc = ENQP(debug_fsrc, w); }
  }
  void init() override {
    bind_dis();
    std::memset(b, 0, sizeof(b));
    rob_state = rob_head = rob_head_lsb = rob_tail = rob_tail_lsb = 0;
    maybe_full = r_xcpt_val = r_partial_row = false;
    r_xcpt_br_mask = 0; r_xcpt_rob_idx = 0; r_xcpt_exc_cause = 0; r_xcpt_badvaddr = 0;
    e1 = e2 = false; com_load_reg = false;
    dmem_addr_d0 = 0; dmem_en_d0 = false;
    tma_br_cnt = tma_rbk_cnt = 0;
    memo_valid = false;
  }

  static bool is_older(unsigned a, unsigned c, unsigned head) {
    return ((a < c) ^ (a < head) ^ (c < head));
  }

  void evaluate() override {
    auto& i = ports.in; auto& o = ports.out;
    if (memo_valid && memo_stall == i.io_csr_stall && memo_b2m == i.io_brupdate_b2_mispredict && memo_b2idx == i.io_brupdate_b2_uop_rob_idx) return;
    ++n_full_evals;
    memo_valid = true; memo_stall = i.io_csr_stall; memo_b2m = i.io_brupdate_b2_mispredict; memo_b2idx = i.io_brupdate_b2_uop_rob_idx;
    com_idx = rob_state == S_ROLLBACK ? rob_tail : rob_head;
    bool block_commit = (rob_state != S_NORMAL && rob_state != S_WAIT) || e1 || e2;
    bool wte = false, block_xcpt = false;
    any_wc = any_hv = false; head_w = W - 1;
    for (int w = W - 1; w >= 0; --w) if ((b[w].valm >> rob_head) & 1) head_w = w;
    for (int w = 0; w < W; ++w) {
      const Bank& k = b[w];
      const bool v = (k.valm >> rob_head) & 1;
      const bool cte = v && k.exc[rob_head];
      const bool cc = v && !k.bsy[rob_head] && !i.io_csr_stall;
      hv[w] = v; any_hv |= v;
      wte = (cte && !block_commit && !block_xcpt) || wte;
      wc[w] = cc && !cte && !block_commit;
      block_commit = (v && (!cc || cte)) || block_commit;
      block_xcpt = wc[w];
      any_wc |= wc[w];
    }
    et = wte;

    full = rob_tail == rob_head && maybe_full;
    empty = rob_head == rob_tail && !any_hv;
    rbk_row = rob_state == S_ROLLBACK && !full;

    const int b2bank = bank(i.io_brupdate_b2_uop_rob_idx);
    const bool b2hit = i.io_brupdate_b2_mispredict && row(i.io_brupdate_b2_uop_rob_idx) == com_idx;

    o.io_rob_tail_idx = (rob_tail << BANK_BITS) | rob_tail_lsb;
    o.io_rob_head_idx = (rob_head << BANK_BITS) | rob_head_lsb;
    bool ffv = false; uint8_t ffb = 0;
    bool flush_commit = false;
    uint8_t fc_ftq = 0, fc_pc_lob = 0, fc_uopc = 0; bool fc_edge = false, fc_rvc = false;
    for (int w = 0; w < W; ++w) {
      const Uop& u = b[w].uop[com_idx];
      LANE(o.io_commit_valids, w) = wc[w];
      LANE(o.io_commit_arch_valids, w) = wc[w] && !b[w].pred[com_idx];
      {
        uint64_t* cw = &COMF(debug_inst, w);   // the 21 io_commit_uops_<w>_* words, in port order
        cw[0] = u.debug_inst; cw[1] = u.is_rvc; cw[2] = u.debug_pc;
#if defined(__AVX512F__)
        _mm512_storeu_si512((void*)(cw + 3), _mm512_cvtepu8_epi64(_mm_loadl_epi64((const __m128i*)&u.is_br)));        // is_br .. stale_pdst
        _mm512_storeu_si512((void*)(cw + 11), _mm512_cvtepu8_epi64(_mm_loadl_epi64((const __m128i*)&u.is_fencei)));   // is_fencei .. dst_rtype
#else
        for (int k = 0; k < 16; ++k) cw[3 + k] = (&u.is_br)[k];
#endif
        cw[19] = u.fp_val;
        cw[20] = (b2hit && b2bank == w) ? 3 : u.debug_fsrc;
      }
      if (wc[w] && u.fp_val && !u.uses_stq) { ffv = true; ffb |= b[w].fflags[rob_head]; }
      // SyncReadMem: Verilator folds the disabled-read X to the array value.
      LANE(o.io_commit_debug_insts, w) = b[w].dbg_inst_mem[dmem_addr_d0];
      LANE(o.io_commit_rbk_valids, w) = rbk_row && ((b[w].valm >> com_idx) & 1);
      LANE(o.io_commit_debug_wdata, w) = b[w].dbg_wdata[rob_head];
      if (wc[w] && u.flush_on_commit) {
        flush_commit = true;
        fc_ftq |= u.ftq_idx; fc_pc_lob |= u.pc_lob; fc_uopc |= u.uopc;
        fc_edge |= u.edge_inst; fc_rvc |= u.is_rvc;
      }
    }
    o.io_commit_fflags_valid = ffv;
    o.io_commit_fflags_bits = ffb;
    o.io_commit_rollback = rob_state == S_ROLLBACK;
    o.io_com_load_is_at_rob_head = com_load_reg;

    mini = r_xcpt_exc_cause == 16 || r_xcpt_exc_cause == 17;
    o.io_com_xcpt_valid = et && !mini;
    const Uop& cx = b[head_w].uop[com_idx];
    o.io_com_xcpt_bits_ftq_idx = cx.ftq_idx;
    o.io_com_xcpt_bits_edge_inst = cx.edge_inst;
    o.io_com_xcpt_bits_pc_lob = cx.pc_lob;
    o.io_com_xcpt_bits_cause = r_xcpt_exc_cause;
    uint64_t bv = r_xcpt_badvaddr & 0xFFFFFFFFFFull;
    if (bv >> 39) bv |= 0xFFFFFF0000000000ull;
    o.io_com_xcpt_bits_badvaddr = bv;

    flush_val = et || flush_commit;
    o.io_flush_valid = flush_val;
    if (et) {
      o.io_flush_bits_ftq_idx = cx.ftq_idx;
      o.io_flush_bits_edge_inst = cx.edge_inst;
      o.io_flush_bits_is_rvc = cx.is_rvc;
      o.io_flush_bits_pc_lob = cx.pc_lob;
    } else {
      o.io_flush_bits_ftq_idx = fc_ftq;
      o.io_flush_bits_edge_inst = fc_edge;
      o.io_flush_bits_is_rvc = fc_rvc;
      o.io_flush_bits_pc_lob = fc_pc_lob;
    }
    uint8_t fuopc = et ? cx.uopc : fc_uopc;
    bool pc2epc = any_hv && cx.is_sys_pc2epc;
    uint8_t ft = 0;
    if (flush_val) {
      if (flush_commit && fuopc == 0x6A) ft = 3;
      else if (et && !mini) ft = 1;
      else if (et || pc2epc) ft = 2;
      else ft = 4;
    }
    o.io_flush_bits_flush_typ = ft;
    o.io_empty = empty;
    o.io_ready = rob_state == S_NORMAL && !full && !r_xcpt_val;
    o.io_flush_frontend = r_xcpt_val;
    o.io_tma_killed_by_branch_count = tma_br_cnt;
    o.io_tma_killed_by_rollback_count = tma_rbk_cnt;
  }

  // Idle cycle (kernel/idle_latch.hh): in S_NORMAL with nothing enqueued, written back, cleared, flagged, excepted,
  // resolved, mispredicted, committed (any_wc, from evaluate()) or thrown (et / e1 / e2) and no reset, latch_full()
  // rewrites every register with its own value: the banks (no enqueue, no kill, no resolve, no writeback / clear / fflags
  // / debug write, no commit bubble), head (fin needs a commit; the lsb is PriorityEncoder(rob_head_vals), required
  // equal), tail (no enqueue, no rollback, no mispredict), maybe_full, the FSM (S_NORMAL without e2 / unique enqueue),
  // the exception registers (no lxcpt, no enqueued exception, no flush: nr_xcpt_val = r_xcpt_val, br_mask always stored
  // masked), e1 / e2 (both 0), com_load_reg (required equal to its next value), dmem_en_d0 (= any_wc, required 0) and the
  // tma counters (required 0).  The evaluate memo (keyed on csr_stall and the b2 mispredict) stays valid: the state is
  // unchanged.
  bool latch_idle() const {
    auto& i = ports.in;
    if (rob_state != S_NORMAL || any_wc || et || e1 || e2 || dmem_en_d0 || tma_br_cnt || tma_rbk_cnt) return false;
    if (i.reset | i.io_lxcpt_valid | i.io_brupdate_b1_resolve_mask | i.io_brupdate_b1_mispredict_mask | i.io_brupdate_b2_mispredict) return false;
    uint64_t v = 0;
    for (int w = 0; w < W; ++w) v |= LANE(i.io_enq_valids, w);
    for (const WbPort& p : WB) v |= i.*p.valid;
    for (int p = 0; p < N_CLR; ++p) v |= (&i.io_lsu_clr_bsy_0_valid)[p * CLR_S];
    for (const FfPort& p : FF) v |= i.*p.valid;
    for (int p = 0; p < N_WB; ++p) v |= LANE(i.io_debug_wb_valids, p);
    if (v) return false;
    if (rob_head_lsb != (any_hv ? head_w : 0)) return false;
    if (com_load_reg != (b[head_w].uop[rob_head].uses_ldq != 0)) return false;
    return true;
  }
  void latch() override {
    if (latch_idle()) {
#ifndef BOOMCPP_TRUST_SCHEDULE
      // check build: the full latch must leave every byte unchanged (the evaluate memo flag aside)
      if (dis_base_ == nullptr) fill_dis_fb();   // the input copy is not state
      static std::vector<unsigned char> snap;
      const unsigned char* p = reinterpret_cast<const unsigned char*>(this);
      snap.assign(p, p + sizeof(*this));
      const bool mv = memo_valid;
      latch_full();
      memo_valid = mv;
      if (std::memcmp(snap.data(), p, sizeof(*this)) != 0) { size_t off = 0; while (snap[off] == p[off]) ++off; fprintf(stderr, "rob: latch_idle() claimed an idle cycle but the full latch changed the state (byte %zu of %zu)\n", off, sizeof(*this)); abort(); }
#endif
      return;
    }
    latch_full();
  }
  void latch_full() {
    auto& i = ports.in;
    memo_valid = false;   // the state changes below
    if (__builtin_expect(dis_base_ == nullptr, 0)) fill_dis_fb();
    bool enq[W]; bool any_enq = false; int hi_enq = -1, xcpt_lane = -1; bool enq_unique = false;
    for (int w = 0; w < W; ++w) {
      enq[w] = LANE(i.io_enq_valids, w);
      any_enq |= enq[w];
      if (enq[w]) hi_enq = w;
      if (enq[w] && ENQF(exception, w) && xcpt_lane < 0) xcpt_lane = w;
      enq_unique |= enq[w] && ENQF(is_unique, w);
    }
    const uint64_t resolve = i.io_brupdate_b1_resolve_mask & BRMASK;
    const uint64_t mispred = i.io_brupdate_b1_mispredict_mask & BRMASK;
    const uint8_t old_head = rob_head, old_tail = rob_tail;

    const bool n_com_load = b[head_w].uop[old_head].uses_ldq && !any_wc;
    // SyncReadMem read port registers (old head), write at old tail
    dmem_en_d0 = any_wc;
    if (dmem_en_d0) dmem_addr_d0 = old_head;

    uint32_t new_tma_br = 0, new_tma_rbk = 0;
    uint64_t old_valms[W], kills[W];
    for (int w = 0; w < W; ++w) {
      Bank& k = b[w];
      const uint64_t old_valm = k.valm;
      const bool old_tail_val = (old_valm >> old_tail) & 1;
      // rows killed by a mispredict, from the pre-enqueue br_masks
      uint64_t kill = 0;
      for (uint64_t m = mispred; m; m &= m - 1) kill |= k.brs[__builtin_ctzll(m)];

      if (enq[w]) {
        k.dbg_inst_mem[old_tail] = (uint32_t)ENQF(debug_inst, w);
        k.valm |= 1ull << old_tail;
        Uop& u = k.uop[old_tail];
        k.bsy[old_tail] = !(ENQF(is_fence, w) || ENQF(is_fencei, w));
        k.exc[old_tail] = ENQF(exception, w);
        u.uopc = ENQF(uopc, w);
        u.debug_inst = ENQF(debug_inst, w);
        u.is_rvc = ENQF(is_rvc, w);
        u.debug_pc = ENQF(debug_pc, w);
        u.is_br = ENQF(is_br, w);
        u.is_jalr = ENQF(is_jalr, w);
        u.is_jal = ENQF(is_jal, w);
        u.ftq_idx = ENQF(ftq_idx, w);
        u.edge_inst = ENQF(edge_inst, w);
        u.pc_lob = ENQF(pc_lob, w);
        u.pdst = ENQF(pdst, w);
        u.stale_pdst = ENQF(stale_pdst, w);
        u.is_fencei = ENQF(is_fencei, w);
        u.is_amo = ENQF(is_amo, w);
        u.uses_ldq = ENQF(uses_ldq, w);
        u.uses_stq = ENQF(uses_stq, w);
        u.is_sys_pc2epc = ENQF(is_sys_pc2epc, w);
        u.is_unique = ENQF(is_unique, w);
        u.flush_on_commit = ENQF(flush_on_commit, w);
        u.ldst = ENQF(ldst, w);
        u.ldst_val = ENQF(ldst_val, w);
        u.dst_rtype = ENQF(dst_rtype, w);
        u.fp_val = ENQF(fp_val, w);
        u.debug_fsrc = ENQF(debug_fsrc, w);
        k.pred[old_tail] = false;
        k.fflags[old_tail] = 0;
      } else if (any_enq && !old_tail_val) {
        k.uop[old_tail].debug_inst = BUBBLE;
      }

      old_valms[w] = old_valm; kills[w] = kill;
    }
    // writeback / clear-busy / fflags / debug wdata: one pass over the ports (per-field order as before)
    for (const WbPort& p : WB) {
      if (i.*p.valid) {
        Bank& k = b[bank(i.*p.idx)]; int r = row(i.*p.idx);
        k.bsy[r] = false;
        k.pred[r] = p.pred ? (bool)(i.*p.pred) : false;
      }
    }
    for (int p = 0; p < N_CLR; ++p) {
      const uint64_t* c = &i.io_lsu_clr_bsy_0_valid + p * CLR_S;
      if (c[0]) b[bank(c[1])].bsy[row(c[1])] = false;
    }
    for (const FfPort& p : FF)
      if (i.*p.valid) b[bank(i.*p.idx)].fflags[row(i.*p.idx)] = i.*p.flags;
    for (int p = 0; p < N_WB; ++p)
      if (LANE(i.io_debug_wb_valids, p)) {
        const uint64_t idx = i.*WB[p].idx;
        b[bank(idx)].dbg_wdata[row(idx)] = LANE(i.io_debug_wb_wdata, p);
      }

    for (int w = 0; w < W; ++w) {
      Bank& k = b[w];
      const uint64_t old_valm = old_valms[w], kill = kills[w];
      if (i.io_lxcpt_valid && bank(i.io_lxcpt_bits_uop_rob_idx) == w)
        k.exc[row(i.io_lxcpt_bits_uop_rob_idx)] = true;

      bool rbk_kill_at = false;
      if (rbk_row) {
        k.valm &= ~(1ull << com_idx);
        rbk_kill_at = (old_valm >> com_idx) & 1;
        k.exc[com_idx] = false;
        new_tma_rbk += rbk_kill_at;
      }
      if (kill) {
        uint64_t t = kill & old_valm;
        if (rbk_kill_at) t &= ~(1ull << com_idx);
        new_tma_br += __builtin_popcountll(t);
        k.valm &= ~kill;
        for (uint64_t m = kill; m; m &= m - 1) k.uop[__builtin_ctzll(m)].debug_inst = BUBBLE;
      }
      const uint64_t upd = old_valm & ~kill;  // surviving old-valid rows: br_mask = old & ~resolve
      for (uint64_t m = resolve; m; m &= m - 1) k.brs[__builtin_ctzll(m)] &= ~upd;
      if (enq[w] && !((upd >> old_tail) & 1)) {  // a surviving old-valid tail row keeps its (resolved) old br_mask
        const uint64_t nm = ENQF(br_mask, w), tb = 1ull << old_tail;
        for (int j = 0; j < rob_params::maxBrCount; ++j) k.brs[j] &= ~tb;
        for (uint64_t m = nm & BRMASK; m; m &= m - 1) k.brs[__builtin_ctzll(m)] |= tb;
      }
      if (i.io_brupdate_b2_mispredict && bank(i.io_brupdate_b2_uop_rob_idx) == w)
        k.uop[row(i.io_brupdate_b2_uop_rob_idx)].debug_fsrc = 3;
      if (wc[w]) k.valm &= ~(1ull << old_head);
      if (wc[w]) k.uop[old_head].debug_inst = BUBBLE;
      else if (rbk_row) k.uop[old_tail].debug_inst = BUBBLE;
    }

    // ---- exception tracking ----
    uint32_t nx_br = r_xcpt_br_mask; uint8_t nx_idx = r_xcpt_rob_idx; uint64_t nx_cause = r_xcpt_exc_cause;
    bool nr_xcpt_val = r_xcpt_val;
    unsigned head_idx = (old_head << BANK_BITS) | rob_head_lsb;
    if (!(flush_val || et) && rob_state != S_ROLLBACK) {
      if (i.io_lxcpt_valid) {
        if (!r_xcpt_val || is_older(i.io_lxcpt_bits_uop_rob_idx, r_xcpt_rob_idx, head_idx)) {
          nr_xcpt_val = true;
          nx_br = i.io_lxcpt_bits_uop_br_mask;
          nx_idx = i.io_lxcpt_bits_uop_rob_idx;
          nx_cause = i.io_lxcpt_bits_cause;
          r_xcpt_badvaddr = i.io_lxcpt_bits_badvaddr;
        }
      } else if (!r_xcpt_val && xcpt_lane >= 0) {
        const int x = xcpt_lane;
        nr_xcpt_val = true;
        nx_br = ENQF(br_mask, x);
        nx_idx = ENQF(rob_idx, x);
        nx_cause = ENQF(exc_cause, x);
        r_xcpt_badvaddr = ((i.io_xcpt_fetch_pc & ~(uint64_t)(rob_params::icBlockBytes - 1)) | ENQF(pc_lob, x)) & 0xFFFFFFFFFFull;
      }
    }
    r_xcpt_rob_idx = nx_idx;
    r_xcpt_exc_cause = nx_cause;
    r_xcpt_br_mask = nx_br & ~resolve & BRMASK;
    if (flush_val || (mispred & nx_br)) nr_xcpt_val = false;

    // ---- head ----
    bool rob_deq = false;
    bool wc_eq_hv = true; for (int w = 0; w < W; ++w) wc_eq_hv &= wc[w] == hv[w];   // (std::equal became a libc memcmp call)
    bool fin = any_wc && wc_eq_hv &&
               !(r_partial_row && old_head == old_tail && !maybe_full);
    uint8_t n_head = old_head, n_head_lsb;
    if (fin) { n_head = winc(old_head); n_head_lsb = 0; rob_deq = true; }
    else n_head_lsb = any_hv ? head_w : 0;  // PriorityEncoder(rob_head_vals)
    if (any_enq) r_partial_row = i.io_enq_partial_stall;

    // ---- tail ----
    bool rob_enq = false;
    uint8_t n_tail = old_tail, n_tail_lsb = rob_tail_lsb;
    if (rob_state == S_ROLLBACK && (old_tail != old_head || maybe_full)) {
      n_tail = wdec(old_tail); n_tail_lsb = W - 1; rob_deq = true;
    } else if (rob_state == S_ROLLBACK && old_tail == old_head && !maybe_full) {
      n_tail_lsb = rob_head_lsb;
    } else if (i.io_brupdate_b2_mispredict) {
      n_tail = winc(row(i.io_brupdate_b2_uop_rob_idx)); n_tail_lsb = 0;
    } else if (any_enq && !i.io_enq_partial_stall) {
      n_tail = winc(old_tail); n_tail_lsb = 0; rob_enq = true;
    } else if (any_enq && i.io_enq_partial_stall) {
      n_tail_lsb = hi_enq + 1 < W ? hi_enq + 1 : W - 1;  // PriorityEncoder(~MaskLower(valids))
    }
    maybe_full = (!rob_deq && (rob_enq || maybe_full)) || mispred != 0;

    // ---- FSM ----
    uint8_t ns = rob_state;
    switch (rob_state) {
      case S_RESET: ns = S_NORMAL; break;
      case S_NORMAL:
        if (e2) ns = S_ROLLBACK;
        else if (enq_unique) ns = S_WAIT;
        break;
      case S_ROLLBACK: if (empty) ns = S_NORMAL; break;
      case S_WAIT:
        if (e1) ns = S_ROLLBACK;
        else if (empty) ns = S_NORMAL;
        break;
    }

    com_load_reg = n_com_load;
    e2 = e1; e1 = et;

    rob_state = ns; rob_head = n_head; rob_head_lsb = n_head_lsb;
    rob_tail = n_tail; rob_tail_lsb = n_tail_lsb;
    r_xcpt_val = nr_xcpt_val;
    tma_br_cnt = new_tma_br; tma_rbk_cnt = new_tma_rbk;

    if (i.reset) {
      rob_state = 0; rob_head = rob_head_lsb = rob_tail = rob_tail_lsb = 0;
      maybe_full = false; r_xcpt_val = false; r_partial_row = false;
      for (Bank& k : b) k.valm = 0;
      tma_br_cnt = tma_rbk_cnt = 0;
    }
  }
#undef ENQF
#undef ENQP
#undef COMF
#undef LANE
};

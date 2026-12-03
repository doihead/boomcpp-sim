#pragma once
#include <cstddef>
#include <cstring>
#include "kernel/module.hh"
#include "kernel/idle_latch.hh"
#include "RenameStage_ports.hh"
#include "params.hh"
// RenameStage (tile.core.rename_stage) model.
// Absorbs RenameMapTable, RenameFreeList and RenameBusyTable.
// Integer rename (rtype RT_FIX == 0), no maptable/busytable bypass.
//
// Latch protocol (modules/tile.core/gen/vgen_sched.py, notes of turn 39, rule 4): the ren2 uop fields that are
// pass-through copies of the decode uops (registered outputs: pure functions of the ren2 registers) are written to
// ports.out directly in latch(), where the register loads, instead of being copied into a member and then into the
// output in every evaluate().  evaluate() writes only the outputs that depend on this cycle's inputs (stalls / mask
// are state-only but cheap; br_mask, pdst, prs*, busy, stale_pdst and the TMA counters depend on dis_fire / b1 /
// kill).  The ren2 output fields that are constant zero are written once in init().

// Per-lane port access: lanes of a port vector are laid out with a uniform stride in the port struct.
#define RS_STRIDE(S, a0, a1) (offsetof(S, a1) - offsetof(S, a0))
#define RS_LANE(obj, S, f0, stride, w) (*(uint64_t*)((char*)&(obj) + offsetof(S, f0) + (size_t)(stride) * (w)))

struct RenameStageModel : boomcpp::Module<RenameStagePorts> {
  typedef unsigned __int128 u128;
  using In = decltype(RenameStagePorts::in);
  using Out = decltype(RenameStagePorts::out);
  static constexpr int W = rs_params::coreWidth, NP = rs_params::numIntPhysRegisters,
                       NL = rs_params::numLregs, NBR = rs_params::maxBrCount, NWB = rs_params::numWbPorts;
  static_assert(NP <= 128, "phys-reg bitsets are u128");
  static constexpr u128 PMASK = NP >= 128 ? ~(u128)0 : ((((u128)1) << NP) - 1);
  static constexpr uint64_t BRMASK = (1ull << NBR) - 1;
  static constexpr size_t S1_IN = RS_STRIDE(In, io_dec_fire_0, io_dec_fire_1);   // 1-bit vectors
  static constexpr size_t S1_OUT = RS_STRIDE(Out, io_ren_stalls_0, io_ren_stalls_1);
  static constexpr size_t S_DEC = RS_STRIDE(In, io_dec_uops_0_uopc, io_dec_uops_1_uopc);
  static constexpr size_t S_REN2 = RS_STRIDE(Out, io_ren2_uops_0_uopc, io_ren2_uops_1_uopc);
  static constexpr size_t S_COM = RS_STRIDE(In, io_com_uops_0_pdst, io_com_uops_1_pdst);
  static constexpr size_t S_WB = RS_STRIDE(In, io_wakeups_0_valid, io_wakeups_1_valid);
  static_assert(S1_IN == RS_STRIDE(In, io_dis_fire_0, io_dis_fire_1) && S1_IN == RS_STRIDE(In, io_com_valids_0, io_com_valids_1) &&
                S1_IN == RS_STRIDE(In, io_rbk_valids_0, io_rbk_valids_1) && S1_OUT == RS_STRIDE(Out, io_ren2_mask_0, io_ren2_mask_1),
                "uniform lane stride");
#define IN1(f, w) RS_LANE(ports.in, In, f##_0, S1_IN, w)
#define OUT1(f, w) RS_LANE(ports.out, Out, f##_0, S1_OUT, w)
#define DEC(f, w) RS_LANE(ports.in, In, io_dec_uops_0_##f, S_DEC, w)
#define REN2(f, w) RS_LANE(ports.out, Out, io_ren2_uops_0_##f, S_REN2, w)
#define COM(f, w) RS_LANE(ports.in, In, io_com_uops_0_##f, S_COM, w)
#define WB(f, i) RS_LANE(ports.in, In, io_wakeups_0_##f, S_WB, i)

  // Pass-through runs: contiguous (in the decode input AND in the ren2 output) groups of uop fields copied verbatim
  // when the ren2 registers load.  Every field of a run must sit at consecutive 8-byte words in both structs.
#define RS_RUNS(X) \
  X(uopc, fu_code, 7) \
  X(is_br, taken, 10) \
  X(imm_packed, imm_packed, 1) \
  X(exception, flush_on_commit, 14) \
  X(ldst, xcpt_ae_if, 13) \
  X(bp_debug_if, debug_fsrc, 3)
#define RS_CHECK_RUN(a, b, n) \
  static_assert(offsetof(In, io_dec_uops_0_##b) - offsetof(In, io_dec_uops_0_##a) == 8 * ((n) - 1), "dec run " #a); \
  static_assert(offsetof(Out, io_ren2_uops_0_##b) - offsetof(Out, io_ren2_uops_0_##a) == 8 * ((n) - 1), "ren2 run " #a);
  RS_RUNS(RS_CHECK_RUN)
#undef RS_CHECK_RUN
  // the fields of each run are consecutive in the port headers (generated in spec order); spot checks of the interior
  static_assert(offsetof(In, io_dec_uops_0_is_jalr) - offsetof(In, io_dec_uops_0_is_br) == 8 && offsetof(Out, io_ren2_uops_0_br_mask) - offsetof(Out, io_ren2_uops_0_is_sfb) == 8, "run interior");
  static_assert(offsetof(In, io_dec_uops_0_lrs3) - offsetof(In, io_dec_uops_0_ldst) == 24 && offsetof(Out, io_ren2_uops_0_lrs3) - offsetof(Out, io_ren2_uops_0_ldst) == 24, "run interior");
  static_assert(offsetof(In, io_dec_uops_0_is_fence) - offsetof(In, io_dec_uops_0_exception) == 48 && offsetof(Out, io_ren2_uops_0_is_fence) - offsetof(Out, io_ren2_uops_0_exception) == 48, "run interior");

  // ren2 registers that evaluate()/latch() read (the other uop fields live only in ports.out, see above)
  struct Uop {
    uint64_t is_br, is_jalr, is_sfb, br_tag, ldst, lrs1, lrs2, ldst_val, dst_rtype, lrs1_rtype, lrs2_rtype;
    uint64_t br_mask, prs1, prs2, stale_pdst;
  };

  // ren2 pipeline registers
  bool r_valid[W];
  Uop r_uop[W];
  // map table
  uint8_t map_table[NL];
  uint8_t br_snap[NBR][NL];
  // free list
  u128 free_list;
  u128 br_alloc[NBR];
  bool fl_valid[W];
  uint8_t fl_sel[W];
  // busy table
  u128 busy;

  // evaluate() temporaries
  bool reqs[W];
  uint64_t pdst[W];
  // Memo of evaluate(): outputs and reqs/pdst depend only on registered state and io_dis_fire_*,
  // io_brupdate_b1_resolve_mask, io_brupdate_b1_mispredict_mask and io_kill.
  bool memo_valid = false; uint64_t n_full_evals = 0; /* non-memo evaluations, see kernel/merged.hh */
  uint64_t memo_df[W] = {}, memo_res = 0, memo_mis = 0, memo_kill = 0;

  static inline bool bit(u128 v, uint64_t i) { return i < (uint64_t)NP && ((v >> i) & 1); }
  static inline uint8_t ctz128(u128 v) {
    const uint64_t lo = (uint64_t)v;
    return lo ? __builtin_ctzll(lo) : 64 + __builtin_ctzll((uint64_t)(v >> 64));
  }
  static inline u128 oh(uint64_t i) { return i < (uint64_t)NP ? ((u128)1) << i : 0; }

  void init() override {
    for (int w = 0; w < W; w++) { r_valid[w] = false; r_uop[w] = Uop{}; fl_valid[w] = false; fl_sel[w] = 0; }
    for (int i = 0; i < NL; i++) map_table[i] = 0;
    for (int b = 0; b < NBR; b++) { for (int i = 0; i < NL; i++) br_snap[b][i] = 0; br_alloc[b] = 0; }
    free_list = 0; busy = 0;
    memo_valid = false;
    // registered outputs: the reset value of the ren2 uop registers is all-zero (ports.out is zero-initialized, but an
    // init() after a run must restore it)
    for (int w = 0; w < W; w++) {
#define Z(f) REN2(f, w) = 0;
      Z(uopc) Z(inst) Z(debug_inst) Z(is_rvc) Z(debug_pc) Z(iq_type) Z(fu_code)
      Z(ctrl_br_type) Z(ctrl_op1_sel) Z(ctrl_op2_sel) Z(ctrl_imm_sel) Z(ctrl_op_fcn)
      Z(ctrl_fcn_dw) Z(ctrl_csr_cmd) Z(ctrl_is_load) Z(ctrl_is_sta) Z(ctrl_is_std)
      Z(iw_state) Z(iw_p1_poisoned) Z(iw_p2_poisoned)
      Z(is_br) Z(is_jalr) Z(is_jal) Z(is_sfb) Z(br_mask) Z(br_tag) Z(ftq_idx) Z(edge_inst) Z(pc_lob) Z(taken)
      Z(imm_packed) Z(csr_addr) Z(rxq_idx) Z(pdst) Z(prs1) Z(prs2) Z(prs1_busy) Z(prs2_busy) Z(stale_pdst)
      Z(exception) Z(exc_cause) Z(bypassable) Z(mem_cmd) Z(mem_size) Z(mem_signed) Z(is_fence) Z(is_fencei) Z(is_amo)
      Z(uses_ldq) Z(uses_stq) Z(is_sys_pc2epc) Z(is_unique) Z(flush_on_commit) Z(ldst_is_rs1)
      Z(ldst) Z(lrs1) Z(lrs2) Z(lrs3) Z(ldst_val) Z(dst_rtype) Z(lrs1_rtype) Z(lrs2_rtype) Z(frs3_en) Z(fp_val) Z(fp_single)
      Z(xcpt_pf_if) Z(xcpt_ae_if) Z(xcpt_ma_if) Z(bp_debug_if) Z(bp_xcpt_if) Z(debug_fsrc) Z(debug_tsrc) Z(debug_seqno)
#undef Z
    }
  }

  void evaluate() override {
    auto& in = ports.in;
    auto& o = ports.out;
    if (memo_valid && memo_res == in.io_brupdate_b1_resolve_mask && memo_mis == in.io_brupdate_b1_mispredict_mask &&
        memo_kill == in.io_kill) {
      bool same = true;
      for (int w = 0; w < W; w++) same &= memo_df[w] == IN1(io_dis_fire, w);
      if (same) return;
    }
    ++n_full_evals;
    memo_valid = true; memo_res = in.io_brupdate_b1_resolve_mask; memo_mis = in.io_brupdate_b1_mispredict_mask;
    memo_kill = in.io_kill;
    for (int w = 0; w < W; w++) {
      memo_df[w] = IN1(io_dis_fire, w);
      const Uop& u = r_uop[w];
      reqs[w] = u.ldst_val && u.dst_rtype == 0 && memo_df[w];
      pdst[w] = u.ldst != 0 ? fl_sel[w] : 0;
    }
    const uint64_t res = in.io_brupdate_b1_resolve_mask;
    const uint64_t mis = in.io_brupdate_b1_mispredict_mask;
    uint64_t n_valid = 0, n_brkill = 0;
    for (int w = 0; w < W; w++) {
      const Uop& u = r_uop[w];
      OUT1(io_ren_stalls, w) = u.dst_rtype == 0 && !fl_valid[w];
      OUT1(io_ren2_mask, w) = r_valid[w];
      n_valid += r_valid[w];
      n_brkill += r_valid[w] && (mis & u.br_mask);
      REN2(br_mask, w) = u.br_mask & ~res & BRMASK;
      REN2(pdst, w) = pdst[w];
      // BypassAllocations from older lanes (youngest older lane wins)
      uint64_t prs1 = u.prs1, prs2 = u.prs2, stale = u.stale_pdst;
      bool s1 = false, s2 = false;
      for (int j = 0; j < w; j++) {
        if (!reqs[j]) continue;
        const uint64_t ld = r_uop[j].ldst;
        if (ld == u.lrs1) { prs1 = pdst[j]; s1 = true; }
        if (ld == u.lrs2) { prs2 = pdst[j]; s2 = true; }
        if (ld == u.ldst) stale = pdst[j];
      }
      REN2(prs1, w) = prs1;
      REN2(prs2, w) = prs2;
      REN2(prs1_busy, w) = (u.lrs1_rtype == 0 && bit(busy, u.prs1)) || s1;
      REN2(prs2_busy, w) = (u.lrs2_rtype == 0 && bit(busy, u.prs2)) || s2;
      REN2(stale_pdst, w) = stale;
    }
    o.io_tma_kill_machine_clear = in.io_kill ? n_valid : 0;
    o.io_tma_kill_branch_mispredict = in.io_kill ? 0 : n_brkill;
  }

  // Partial evaluation 0 (modules/tile.core/gen/vgen_sched.py PARTIALS): the outputs that are pure functions of the ren2
  // registers and the free list (stalls, ren2 mask and the uop fields the dispatch logic reads), at the start of the
  // pass, before the dispatch-fire inputs the full evaluate() needs are final.  The declared uop fields are registered
  // outputs already written by latch(); only the stalls and the mask are computed here (same expressions as evaluate()).
  void eval_partial(int) {
    for (int w = 0; w < W; w++) {
      const Uop& u = r_uop[w];
      OUT1(io_ren_stalls, w) = u.dst_rtype == 0 && !fl_valid[w];
      OUT1(io_ren2_mask, w) = r_valid[w];
    }
  }

  // Idle cycle (kernel/idle_latch.hh): with no dispatch fire (reqs / brv are 0), no rollback / commit lane, no
  // mispredict, no resolve mask, no wakeup, no kill, dispatch not ready (gen: the ren2 registers hold, r_valid holds) and
  // every free-list lane holding a pre-selected register (fl_valid, so no selection fires), latch_full() rewrites every
  // register with its own value: the map table, the free list (always stored masked), fl_sel / fl_valid, br_alloc, the
  // busy table (always stored masked), r_uop (br_mask always stored masked) and r_valid.  The evaluate memo (keyed on
  // resolve / mispredict masks, kill and dis_fire) stays valid: the state is unchanged.
  bool latch_idle() const {
    auto& in = ports.in;
    if (in.reset | in.io_kill | in.io_dis_ready | in.io_brupdate_b2_mispredict | in.io_rollback | in.io_brupdate_b1_resolve_mask) return false;
    uint64_t v = 0;
    for (int w = 0; w < W; w++) v |= IN1(io_dis_fire, w) | IN1(io_rbk_valids, w) | IN1(io_com_valids, w);
    for (int i = 0; i < NWB; i++) v |= WB(valid, i);
    if (v) return false;
    for (int w = 0; w < W; w++) if (!fl_valid[w]) return false;
    return true;
  }
  void latch() override {
    if (boomcpp::idle_latch(*this, latch_idle(), [&] { latch_full(); }, "rename_stage")) return;
    latch_full();
  }
  void latch_full() {
    auto& in = ports.in;
    memo_valid = false;   // the state changes below
    const bool reset = in.reset;
    const bool rollback = in.io_rollback;
    const bool mispred = in.io_brupdate_b2_mispredict;
    const uint64_t b2tag = in.io_brupdate_b2_uop_br_tag;

    // ---- shared signals ----
    bool dis_fire[W], brv[W], rbk[W], com[W]; uint64_t brt[W];
    for (int w = 0; w < W; w++) {
      const Uop& u = r_uop[w];
      dis_fire[w] = IN1(io_dis_fire, w);
      brv[w] = dis_fire[w] && ((u.is_br && !u.is_sfb) || u.is_jalr);
      brt[w] = u.br_tag;
      const bool cv = COM(ldst_val, w) && COM(dst_rtype, w) == 0;
      rbk[w] = cv && IN1(io_rbk_valids, w);
      com[w] = cv && IN1(io_com_valids, w);
    }

    // ---- map table ----
    // remap request w: rollback ? com_uops(W-1-w) : ren2_uops(w)
    uint64_t rm_ldst[W], rm_pdst[W]; bool rm_val[W];
    for (int w = 0; w < W; w++) {
      const int c = W - 1 - w;
      rm_ldst[w] = rollback ? COM(ldst, c) : r_uop[w].ldst;
      rm_pdst[w] = rollback ? COM(stale_pdst, c) : pdst[w];
      rm_val[w] = reqs[w] || rbk[c];
    }
    // map lookups for the incoming uops (current table)
    uint64_t mp_prs1[W], mp_prs2[W], mp_stale[W];
    for (int w = 0; w < W; w++) {
      mp_prs1[w] = map_table[DEC(lrs1, w) & (NL - 1)];
      mp_prs2[w] = map_table[DEC(lrs2, w) & (NL - 1)];
      mp_stale[w] = map_table[DEC(ldst, w) & (NL - 1)];
    }
    // apply remaps 0..W-1 to map_table in place; a branch in lane w snapshots the table after remap w.
    // A mispredict restores the pre-edge snapshot, read before any snapshot write.
    {
      uint8_t restore[NL];
      if (mispred) __builtin_memcpy(restore, br_snap[b2tag % NBR], NL);
      for (int w = 0; w < W; w++) {
        if (rm_val[w] && rm_ldst[w] != 0 && rm_ldst[w] < (uint64_t)NL) map_table[rm_ldst[w]] = rm_pdst[w];
        if (brv[w]) __builtin_memcpy(br_snap[brt[w] % NBR], map_table, NL);
      }
      if (reset) __builtin_memset(map_table, 0, NL);
      else if (mispred) __builtin_memcpy(map_table, restore, NL);
    }

    // ---- free list ----
    u128 sels[W];
    {
      u128 m = free_list;
      for (int w = 0; w < W; w++) { sels[w] = m & (~m + 1); m &= ~sels[w]; }
    }
    bool sel_fire[W];
    u128 sel_mask = 0;
    for (int w = 0; w < W; w++) {
      sel_fire[w] = (!fl_valid[w] || reqs[w]) && sels[w] != 0;
      if (sel_fire[w]) sel_mask |= sels[w];
    }
    // alloc_masks(k) = OR of allocations of lanes k..W-1
    u128 am[W + 1];
    am[W] = 0;
    for (int w = W - 1; w >= 0; w--) am[w] = am[w + 1] | (reqs[w] ? oh(fl_sel[w]) : 0);
    const u128 br_dealloc = mispred ? br_alloc[b2tag % NBR] : 0;
    u128 dealloc = br_dealloc;
    for (int w = 0; w < W; w++)
      if (com[w] || rbk[w]) dealloc |= oh(rollback ? COM(pdst, w) : COM(stale_pdst, w));
    if (br_dealloc | am[0])
      for (int i = 0; i < NBR; i++) br_alloc[i] = (br_alloc[i] & ~br_dealloc) | am[0];
    for (int w = 0; w < W; w++) if (brv[w] && brt[w] < (uint64_t)NBR) br_alloc[brt[w]] = 0;
    for (int w = 0; w < W; w++) if (brv[w] && brt[w] < (uint64_t)NBR) br_alloc[brt[w]] |= am[w + 1];
    for (int w = 0; w < W; w++)
      if (sel_fire[w]) fl_sel[w] = ctz128(sels[w]);
    const u128 next_free = ((free_list & ~sel_mask) | dealloc) & ~(u128)1 & PMASK;
    bool next_fv[W];
    for (int w = 0; w < W; w++) next_fv[w] = (fl_valid[w] && !reqs[w]) || sels[w] != 0;

    // ---- busy table ----
    {
      u128 wb = 0;
      for (int i = 0; i < NWB; i++) if (WB(valid, i)) wb |= oh(WB(bits_uop_pdst, i));
      u128 nb = busy & ~wb;
      for (int w = 0; w < W; w++) if (reqs[w]) nb |= oh(pdst[w]);
      busy = reset ? 0 : (nb & PMASK);
    }

    // ---- ren2 pipeline registers ----
    const bool gen = in.io_kill || !in.io_dis_ready;
    const uint64_t res = in.io_brupdate_b1_resolve_mask;
    // bypass from the currently-dispatching ren2 uops (uses the old r_uop values)
    uint64_t old_ldst[W];
    for (int w = 0; w < W; w++) old_ldst[w] = r_uop[w].ldst;
    for (int w = 0; w < W; w++) {
      Uop& u = r_uop[w];
      if (!gen) {
        // registered outputs: the pass-through uop fields load straight into ports.out (rule 4 of the latch protocol)
#define RS_COPY_RUN(a, b, n) std::memcpy(&REN2(a, w), &DEC(a, w), 8 * (n));
        RS_RUNS(RS_COPY_RUN)
#undef RS_COPY_RUN
        u.is_br = DEC(is_br, w); u.is_jalr = DEC(is_jalr, w); u.is_sfb = DEC(is_sfb, w); u.br_tag = DEC(br_tag, w);
        u.ldst = DEC(ldst, w); u.lrs1 = DEC(lrs1, w); u.lrs2 = DEC(lrs2, w); u.ldst_val = DEC(ldst_val, w);
        u.dst_rtype = DEC(dst_rtype, w); u.lrs1_rtype = DEC(lrs1_rtype, w); u.lrs2_rtype = DEC(lrs2_rtype, w);
        u.br_mask = DEC(br_mask, w);
        u.prs1 = mp_prs1[w]; u.prs2 = mp_prs2[w]; u.stale_pdst = mp_stale[w];
      }
      for (int j = 0; j < W; j++) {
        if (!reqs[j]) continue;
        if (old_ldst[j] == u.lrs1) u.prs1 = pdst[j];
        if (old_ldst[j] == u.lrs2) u.prs2 = pdst[j];
        if (old_ldst[j] == u.ldst) u.stale_pdst = pdst[j];
      }
      u.br_mask &= ~res & BRMASK;
      if (reset) r_valid[w] = false;
      else r_valid[w] = !in.io_kill && (in.io_dis_ready ? (bool)IN1(io_dec_fire, w) : (r_valid[w] && !dis_fire[w]));
    }

    free_list = reset ? (~(u128)1 & PMASK) : next_free;
    for (int w = 0; w < W; w++) fl_valid[w] = reset ? false : next_fv[w];
  }
#undef IN1
#undef OUT1
#undef DEC
#undef REN2
#undef COM
#undef WB
#undef RS_RUNS
};

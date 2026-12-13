// CBP2025-style branch predictors (branch_predictor_cbp_t, cbp/branch_predictor.h, a copy of Spike's
// riscv/branch_predictor.h on the cbp-stages branch) driven by the MegaBoom surrogate: make run_soc_cbp.
//
// The predictor replaces SwBPD's direction predictor (predictor_sw.cc); the software BTB stays.  Everything here is
// an observer of the cycle-exact model except the predicted directions, which go exactly where SwBPD's
// predict_branch results go (the bank harnesses' prediction registers), so MegaBoom's timing is a function of the
// predictions only.
//
// Per cycle (tools/run_soc_main.cc): the core-side signals are captured after the cycle's evaluation (CoreFacts),
// the frontend records what its latch decided (FeFacts, modules/tile.frontend/model.hh), and after the latch
// Host::cycle() makes the predictor calls in this order, oldest first within each step:
//   1. cbp_squash     MISPREDICT: brupdate b2 mispredict (the branch keeps, with its real outcome), then that
//                     branch's cbp_execute.  First, as the branch may commit in the same cycle.
//   2. cbp_commit     ROB commit lanes (io_commit_valids), in program order; an instruction whose execute was not
//                     observed is executed first (counted as a fallback)
//   3. cbp_squash     FLUSH: ROB flush (io_flush_valid: exceptions, interrupts, fences, memory-order rollbacks):
//                     every uncommitted instruction
//   4. frontend       packets already notified that the frontend drops (F2 replay / F3 redirect / redirect clear)
//                     are squashed with FLUSH from their oldest instruction
//   5. cbp_execute    branches (conditional, jalr) at the branch unit's brinfo (deferred to step 1 if mispredicted);
//                     others at the ROB writeback that clears them (wb_resps, with the written value from the
//                     matching debug_wb port; stores at lsu_clr_bsy)
//   6. cbp_agen       LSU address requests (loads, store-address halves)
//   7. cbp_decode     fetch-buffer lanes presented to the core's decoders, the first cycle they are
//   8. (dispatch)     ROB enqueue: rob_idx -> instruction, for steps 1-6
//   9. cbp_fetch / cbp_predict / cbp_spec_update   the packet moving F1 -> F2 (where SwBPD calls predict_branch),
//                     if the I-cache hit: its instructions are predecoded from the I-cache data F2 will deliver,
//                     exactly as F3 splits them (RVC, 4-byte instructions across banks / packets), up to the first
//                     instruction F3 will redirect on (jal, jalr, or a conditional branch this predictor says taken).
//                     Unconditional branches get spec_update with the target F3 redirects to (jal: its target; ret:
//                     the RAS entry the packet's history points at, read at F1; other jalr: 0, as SwBPD's F3
//                     response carries no target).
// Sequence numbers count fetched instructions (wrong path included); a refetched instruction gets a new one.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <deque>
#include <string>
#include <vector>
#include <dlfcn.h>
#include "cbp/branch_predictor.h"

namespace cbpsim {
struct Reg { std::string name; branch_predictor_factory_t f; };
inline std::vector<Reg>& regs() { static std::vector<Reg> r; return r; }
}
// Called by a predictor library as it is loaded (the symbol is resolved from this executable: link with -rdynamic).
void register_branch_predictor_cbp(const char* name, branch_predictor_factory_t f) { cbpsim::regs().push_back({name, f}); }

namespace cbpsim {
typedef uint64_t u64; typedef uint32_t u32; typedef uint16_t u16;
constexpr int FW = 8, BW = 4, NB = 2, CW = 4, BANK_BYTES = 8;
constexpr u64 M40 = (1ull << 40) - 1;

// ---- what the frontend latch decided this cycle (written by BoomFrontendModel::latch)
struct FeFacts {
  bool valid;                  // written this cycle (not in reset)
  bool s1_go;                  // the F1 packet moves to F2
  bool s1_hit, s1_xcpt;        // ... and the I-cache hit (data below) / it carries a fetch exception or TLB miss
  u64 s1_pc; u32 s1_mask, s1_bmask; u16 hw[FW]; u64 ras_guess;
  bool s2_to_f3;               // the F2 packet entered F3
  bool f3_deq; u32 f3_mask;    // the F3 packet moved to F4, with these lanes
  bool f4_deq;                 // the F4 packet entered the fetch buffer
  bool clear;                  // F3, F4 and the fetch buffer were cleared (redirect flush / sfence)
  bool dec_ready; u32 dec_valid, dec_xcpt; u64 dec_pc[CW];   // the fetch buffer's head row presented to decode (valid lanes are a prefix; with a fetch exception)
  bool dec_deq;                // ... and dequeued (the core took the whole row)
};
inline FeFacts fe;

// ---- core-side signals of the cycle (captured after evaluation, tools/run_soc_main.cc)
struct CoreFacts {
  bool commit_v[CW]; u64 commit_pc[CW];
  bool flush;
  bool b2_misp; u32 b2_rob;
  struct Br { bool v, misp, taken; u32 rob; u64 jalr_target; bool has_jalr; } br[4];
  struct Wb { bool v, dv; u32 rob; u64 data; } wb[10];
  struct Clr { bool v; u32 rob; } clr[3];
  struct Ag { bool v, ld, sta; u32 rob, size; u64 addr; } ag[2];
  struct Enq { bool v, xcpt; u32 rob; u64 pc; } enq[CW];
};

// ---- instruction decode (same classes and register rules as Spike's execute.cc on cbp-stages)
static inline int64_t sx(u64 v, int b) { return (int64_t)(v << (64 - b)) >> (64 - b); }
struct Dec { uint8_t cls; int8_t dst, src[3]; u64 target; bool cond, jal, jalr; };
static inline Dec decode(u32 x, u64 pc) {
  Dec d; d.cls = CBP_ALU; d.dst = -1; d.src[0] = d.src[1] = d.src[2] = -1; d.target = 0; d.cond = d.jal = d.jalr = false;
  int n = 0;
  auto X = [&](u32 r) { if (r != 0 && n < 3) d.src[n++] = (int8_t)r; };
  auto F = [&](u32 r) { if (n < 3) d.src[n++] = (int8_t)(32 + r); };
  auto WX = [&](u32 r) { if (r != 0) d.dst = (int8_t)r; };
  auto WF = [&](u32 r) { d.dst = (int8_t)(32 + r); };
  auto link = [](u32 r) { return r == 1 || r == 5; };
  auto jalr_cls = [&](u32 rd, u32 rs1) -> uint8_t {
    if (link(rs1) && (!link(rd) || rd == rs1)) return CBP_RETURN;
    return link(rd) ? CBP_CALL_INDIRECT : CBP_UNCOND_INDIRECT;
  };
  if ((x & 3) == 3) {
    const u32 opc = x & 0x7f, rd = (x >> 7) & 31, f3 = (x >> 12) & 7, rs1 = (x >> 15) & 31, rs2 = (x >> 20) & 31,
              rs3 = x >> 27, f7 = x >> 25;
    switch (opc) {
      case 0x03: X(rs1); WX(rd); d.cls = CBP_LOAD; break;
      case 0x07: X(rs1); WF(rd); d.cls = CBP_LOAD; break;
      case 0x23: X(rs1); X(rs2); d.cls = CBP_STORE; break;
      case 0x27: X(rs1); F(rs2); d.cls = CBP_STORE; break;
      case 0x2f: X(rs1); X(rs2); WX(rd); d.cls = CBP_LOAD; break;
      case 0x13: case 0x1b: X(rs1); WX(rd); break;
      case 0x33: case 0x3b: X(rs1); X(rs2); WX(rd); break;
      case 0x37: case 0x17: WX(rd); break;
      case 0x63: {
        X(rs1); X(rs2); d.cls = CBP_COND_BRANCH; d.cond = true;
        u64 imm = ((x >> 8) & 0xf) << 1 | ((x >> 25) & 0x3f) << 5 | ((x >> 7) & 1) << 11 | (u64)(x >> 31) << 12;
        d.target = (pc + sx(imm, 13)) & M40;
        break;
      }
      case 0x6f: {
        WX(rd); d.cls = link(rd) ? CBP_CALL_DIRECT : CBP_UNCOND_DIRECT; d.jal = true;
        u64 imm = ((x >> 21) & 0x3ff) << 1 | ((x >> 20) & 1) << 11 | ((x >> 12) & 0xff) << 12 | (u64)(x >> 31) << 20;
        d.target = (pc + sx(imm, 21)) & M40;
        break;
      }
      case 0x67: X(rs1); WX(rd); d.cls = jalr_cls(rd, rs1); d.jalr = true; break;
      case 0x43: case 0x47: case 0x4b: case 0x4f: F(rs1); F(rs2); F(rs3); WF(rd); d.cls = CBP_FP; break;
      case 0x53: {
        const u32 g = f7 >> 2;
        if (g == 0x1a || g == 0x1e) X(rs1);           // fcvt.*.w/l, fmv.*.x
        else { F(rs1); if (g <= 5 || g == 0x14) F(rs2); }
        if (g == 0x14 || g == 0x18 || g == 0x1c) WX(rd);   // compares, fcvt.w/l.*, fmv.x.* / fclass
        else WF(rd);
        d.cls = CBP_FP;
        break;
      }
      case 0x73: if (f3 >= 1 && f3 <= 3) X(rs1); if (f3 != 0) WX(rd); break;
      default: break;
    }
    return d;
  }
  // RVC (RV64)
  const u32 q = x & 3, f3 = (x >> 13) & 7, r1 = (x >> 7) & 31, r2 = (x >> 2) & 31, r1s = 8 + ((x >> 7) & 7), r2s = 8 + ((x >> 2) & 7);
  if (q == 0) {
    switch (f3) {
      case 0: X(2); WX(r2s); break;
      case 1: X(r1s); WF(r2s); d.cls = CBP_LOAD; break;
      case 2: case 3: X(r1s); WX(r2s); d.cls = CBP_LOAD; break;
      case 5: X(r1s); F(r2s); d.cls = CBP_STORE; break;
      case 6: case 7: X(r1s); X(r2s); d.cls = CBP_STORE; break;
    }
  } else if (q == 1) {
    switch (f3) {
      case 0: case 1: X(r1); WX(r1); break;
      case 2: WX(r1); break;
      case 3: if (r1 == 2) X(2); WX(r1); break;
      case 4: X(r1s); if (((x >> 10) & 3) == 3) X(r2s); WX(r1s); break;
      case 5: {
        d.cls = CBP_UNCOND_DIRECT; d.jal = true;
        u64 imm = ((x >> 3) & 7) << 1 | ((x >> 11) & 1) << 4 | ((x >> 2) & 1) << 5 | ((x >> 7) & 1) << 6 |
                  ((x >> 6) & 1) << 7 | ((x >> 9) & 3) << 8 | ((x >> 8) & 1) << 10 | ((x >> 12) & 1) << 11;
        d.target = (pc + sx(imm, 12)) & M40;
        break;
      }
      case 6: case 7: {
        X(r1s); d.cls = CBP_COND_BRANCH; d.cond = true;
        u64 imm = ((x >> 3) & 3) << 1 | ((x >> 10) & 3) << 3 | ((x >> 2) & 1) << 5 | ((x >> 5) & 3) << 6 | ((x >> 12) & 1) << 8;
        d.target = (pc + sx(imm, 9)) & M40;
        break;
      }
    }
  } else if (q == 2) {
    switch (f3) {
      case 0: X(r1); WX(r1); break;
      case 1: X(2); WF(r1); d.cls = CBP_LOAD; break;
      case 2: case 3: X(2); WX(r1); d.cls = CBP_LOAD; break;
      case 4:
        if (r2 == 0) {
          if (r1 != 0) {   // c.jr / c.jalr (c.ebreak: r1 == 0)
            X(r1); d.jalr = true;
            if ((x >> 12) & 1) { d.dst = 1; d.cls = jalr_cls(1, r1); } else d.cls = jalr_cls(0, r1);
          }
        } else { if ((x >> 12) & 1) X(r1); X(r2); WX(r1); }
        break;
      case 5: X(2); F(r2); d.cls = CBP_STORE; break;
      case 6: case 7: X(2); X(r2); d.cls = CBP_STORE; break;
    }
  }
  return d;
}

// ---- what a stage may know of an instruction (as Spike's bp_model.cc)
static inline cbp_insn_t view_fetch(const cbp_insn_t& in) {
  cbp_insn_t v = {};
  v.seq = in.seq; v.pc = in.pc; v.len = in.len; v.cls = CBP_UNDEF;
  v.dst_reg = v.src_reg[0] = v.src_reg[1] = v.src_reg[2] = -1;
  return v;
}
static inline cbp_insn_t view_decode(const cbp_insn_t& in) {
  cbp_insn_t v = in;
  v.taken = false; v.next_pc = 0; v.dst_value = 0; v.mem_va = 0; v.mem_sz = 0;
  if (in.cls == CBP_UNCOND_INDIRECT || in.cls == CBP_CALL_INDIRECT || in.cls == CBP_RETURN) v.target = 0;
  return v;
}

struct Host {
  enum Stage : uint8_t { FE, FB, DEC, DIS };
  struct Inst {
    cbp_insn_t in;             // fields completed as they become known
    Stage st;
    bool pred, executed, agen_done, pend_misp, br_seen, br_taken, link_seen;
    u64 br_target, link_value;
    int rob;
  };
  struct Half { bool is_half; u16 half; };
  struct Slot { bool v; u64 first, end; u32 lanes; Half in; };

  branch_predictor_cbp_t* bp = nullptr;
  bool check = false;
  bool debug = getenv("CBP_DEBUG") != nullptr;   // with --cbp-check: print the first bookkeeping surprises
  std::deque<Inst> q;            // every in-flight instruction from fetch to commit, by seq
  u64 next_seq = 0;              // next seq to assign (seqs in q increase; squashed ones leave gaps)
  Slot s2{}, f3{}, f4{};         // notified packets in F2, F3, F4
  Half half{false, 0};           // F3's "previous packet ended in the first half of a 4-byte instruction", as of the last notified packet
  u64 rob_map[256] = {};         // rob_idx -> seq + 1
  // q holds, oldest first, n_dis dispatched, then n_dec decoded, then n_fb fetch-buffer, then frontend instructions
  size_t n_dis = 0, n_dec = 0, n_fb = 0;
  int row_seen = 0;              // lanes of the fetch buffer's head row already decoded (presented before)
  bool await_clear = false;      // a core squash happened; the frontend has not cleared yet (its lanes are dead)
  // results for run_soc_main: predicted directions of the notified packet's lanes
  int n_pred = 0; int pred_lane[FW]; bool pred_val[FW]; u64 pred_pc = 0;
  // stats
  u64 st_fetched = 0, st_commits = 0, st_untracked_commits = 0, st_cond = 0, st_cond_misp = 0, st_squash_misp = 0,
      st_squash_flush_rob = 0, st_squash_flush_fe = 0, st_killed = 0, st_exec_fallback = 0, st_br_exec_fallback = 0,
      st_commit_mismatch = 0, st_lost = 0, st_untracked_dispatch = 0, st_untracked_decode = 0, st_f3_mask_mismatch = 0,
      st_stale = 0, st_ret_target_diff = 0, st_cycles = 0, st_uncond_misp = 0;

  size_t idx(u64 seq) const {   // index of the first instruction with seq >= this one
    size_t lo = 0, hi = q.size();
    while (lo < hi) { size_t m = (lo + hi) / 2; if (q[m].in.seq < seq) lo = m + 1; else hi = m; }
    return lo;
  }
  Inst* at(u64 seq) { size_t k = idx(seq); return k < q.size() && q[k].in.seq == seq ? &q[k] : nullptr; }
  Inst* by_rob(u32 r) {
    u64 m = rob_map[r & 255];
    if (!m) return nullptr;
    Inst* i = at(m - 1);
    return i && i->rob == (int)(r & 255) ? i : nullptr;
  }

  void truncate(u64 seq) {   // drop seq and everything younger
    const size_t n = idx(seq);
    if (n >= q.size()) return;
    st_killed += q.size() - n;
    q.resize(n);
    n_dis = std::min(n_dis, n); n_dec = std::min(n_dec, n - n_dis); n_fb = std::min(n_fb, n - n_dis - n_dec);
    for (Slot* s : {&s2, &f3, &f4}) if (s->v) { if (s->first >= seq) s->v = false; else if (s->end > seq) s->end = seq; }
  }
  // the oldest frontend packet (F2/F3/F4) the truncation at seq removes: restore F3's half state to its incoming one
  void restore_half(u64 seq) {
    const Slot* o = nullptr;
    for (const Slot* s : {&f4, &f3, &s2}) if (s->v && s->first >= seq) { o = s; break; }
    if (o) half = o->in;
  }
  void flush_from(u64 seq) {
    Inst* i = at(seq);
    if (!i) return;
    restore_half(seq);
    cbp_insn_t v = view_fetch(i->in);
    bp->cbp_squash(v, CBP_SQUASH_FLUSH);
    truncate(seq);
  }
  void execute(Inst& i) {
    if (i.executed) return;
    i.executed = true;
    bp->cbp_execute(i.in, i.pred);
  }
  // a branch's real outcome from the branch unit
  void resolve(Inst& i) {
    if (i.in.cls == CBP_COND_BRANCH) {
      i.in.taken = i.br_taken;
      i.in.next_pc = i.br_taken ? i.in.target : (i.in.pc + i.in.len) & M40;
    } else {
      i.in.taken = true;
      if (i.in.cls == CBP_UNCOND_DIRECT || i.in.cls == CBP_CALL_DIRECT) i.in.next_pc = i.in.target;
      else { i.in.next_pc = i.br_target; i.in.target = i.br_target; }
    }
    if (i.link_seen && i.in.dst_reg >= 0) i.in.dst_value = i.link_value;
  }

  // --cbp-check: the bookkeeping invariants
  void inv(const char* where) {
    if (!check) return;
    bool ok = n_dis + n_dec + n_fb <= q.size() && (q.empty() || q.back().in.seq < next_seq);
    for (size_t k = 0; ok && k < q.size(); k++) {
      const Stage want = k < n_dis ? DIS : k < n_dis + n_dec ? DEC : k < n_dis + n_dec + n_fb ? FB : FE;
      ok = q[k].st == want && (k == 0 || q[k].in.seq > q[k - 1].in.seq);
    }
    for (const Slot* sl : {&s2, &f3, &f4})
      if (sl->v) ok = ok && sl->first < sl->end && idx(sl->first) >= n_dis + n_dec + n_fb && at(sl->first) && at(sl->end - 1) &&
                      idx(sl->end - 1) - idx(sl->first) == sl->end - 1 - sl->first;
    if (ok) return;
    fprintf(stderr, "cbp-check: invariant broken after %s at cycle %llu: base=%llu size=%zu next=%llu dis=%zu dec=%zu fb=%zu"
                    " s2=%d[%llu,%llu) f3=%d[%llu,%llu) f4=%d[%llu,%llu)\n", where, (unsigned long long)st_cycles,
            (unsigned long long)(q.empty() ? 0 : q.front().in.seq), q.size(), (unsigned long long)next_seq, n_dis, n_dec, n_fb,
            s2.v, (unsigned long long)s2.first, (unsigned long long)s2.end, f3.v, (unsigned long long)f3.first, (unsigned long long)f3.end,
            f4.v, (unsigned long long)f4.first, (unsigned long long)f4.end);
    abort();
  }

  uint64_t trace_from = getenv("CBP_TRACE") ? strtoull(getenv("CBP_TRACE"), nullptr, 0) : ~0ull, trace_n = 40;
  void cycle(const CoreFacts& c) {
    st_cycles++;
    if (st_cycles >= trace_from && st_cycles < trace_from + trace_n && fe.valid)
      fprintf(stderr, "cbp-trace %llu: go=%d hit=%d x=%d pc=%llx s2f3=%d f3deq=%d(%x) f4deq=%d clr=%d dec=%x rdy=%d pc0=%llx | s2=%d f3=%d f4=%d fb=%zu fe=%zu b2=%d fl=%d\n",
              (unsigned long long)st_cycles, fe.s1_go, fe.s1_hit, fe.s1_xcpt, (unsigned long long)fe.s1_pc, fe.s2_to_f3, fe.f3_deq, fe.f3_mask,
              fe.f4_deq, fe.clear, fe.dec_valid, fe.dec_ready, (unsigned long long)fe.dec_pc[0], s2.v, f3.v, f4.v, n_fb,
              q.size() - n_dis - n_dec - n_fb, c.b2_misp, c.flush);
    n_pred = 0;
    // 1. a mispredicted branch (it may commit in this same cycle, after its squash)
    if (c.b2_misp) {
      if (Inst* i = by_rob(c.b2_rob)) {
        if (!i->br_seen) { i->br_seen = true; i->br_taken = !i->pred; }
        resolve(*i);
        st_squash_misp++;
        if (i->in.cls != CBP_COND_BRANCH) st_uncond_misp++;
        const u64 s = i->in.seq;
        restore_half(s + 1);
        bp->cbp_squash(i->in, CBP_SQUASH_MISPREDICT);
        await_clear = true;
        truncate(s + 1);
        i = at(s);
        i->pend_misp = false;
        execute(*i);
      } else st_stale++;
    }
    inv("mispredict");
    // 2. commits
    for (int k = 0; k < CW; k++) {
      if (!c.commit_v[k]) continue;
      st_commits++;
      const u64 pc = c.commit_pc[k] & M40;
      size_t j = 0;
      while (j < n_dis && j < 8 && (q[j].in.pc & M40) != pc) j++;
      if (j >= n_dis || j >= 8) { st_untracked_commits++; continue; }
      if (j > 0) { st_lost += j; st_commit_mismatch++; for (size_t m = 0; m < j; m++) { q.pop_front(); n_dis--; } }
      Inst& i = q.front();
      if (!i.executed) {
        if (i.in.cls == CBP_COND_BRANCH || i.in.cls == CBP_UNCOND_INDIRECT || i.in.cls == CBP_CALL_INDIRECT || i.in.cls == CBP_RETURN) {
          st_br_exec_fallback++;
          if (!i.br_seen) {   // outcome from the next committed pc, if this lane shows it; else as predicted
            i.br_taken = i.pred; i.br_target = i.in.next_pc;
            for (int m = k + 1; m < CW; m++) if (c.commit_v[m]) {
              u64 npc = c.commit_pc[m] & M40;
              i.br_taken = npc != ((i.in.pc + i.in.len) & M40); i.br_target = npc; break;
            }
          }
          resolve(i);
        } else {
          st_exec_fallback++;
          if (cbp_is_branch(i.in.cls)) resolve(i);
        }
        execute(i);
      }
      if (i.in.cls == CBP_COND_BRANCH) { st_cond++; if (i.pred != i.in.taken) st_cond_misp++; }
      bp->cbp_commit(i.in, i.pred);
      q.pop_front(); n_dis--;
    }
    inv("commits");
    // 3. ROB flush: every uncommitted instruction
    if (c.flush) { await_clear = true; if (!q.empty()) { st_squash_flush_rob++; flush_from(q.front().in.seq); } }
    inv("rob flush");
    // 4. frontend
    if (fe.valid) {
      // decode (events in step 7, after the executes): the first cycle a lane of the fetch buffer's head row is presented
      // to the decoders (the core may take a row in parts and see it again; it leaves the buffer once taken whole)
      {
        const int nv = __builtin_popcount(fe.dec_valid);
        for (int k = row_seen; k < nv; k++) dec_lane(fe.dec_pc[k] & M40, (fe.dec_xcpt >> k) & 1);
        row_seen = fe.dec_deq ? 0 : std::max(row_seen, nv);
      }
      if (fe.clear) {
        await_clear = false; row_seen = 0;
        if (n_dis + n_dec < q.size()) { st_squash_flush_fe++; flush_from(q[n_dis + n_dec].in.seq); }
        s2.v = f3.v = f4.v = false;
        half = {false, 0};
      } else {
        if (fe.f4_deq) {
          if (f4.v) { for (u64 s = f4.first; s < f4.end; s++) at(s)->st = FB; n_fb += f4.end - f4.first; }
          f4.v = false;
        }
        if (fe.f3_deq) {
          if (check && f3.v && f3.lanes != fe.f3_mask) st_f3_mask_mismatch++;
          f4 = f3; f3.v = false;
        }
        if (s2.v) {
          if (fe.s2_to_f3) f3 = s2;
          else { st_squash_flush_fe++; flush_from(s2.first); }
          s2.v = false;
        } else if (fe.s2_to_f3) f3.v = false;
      }
    }
    inv("frontend");
    // 5. executes
    for (const auto& b : c.br) {
      if (!b.v) continue;
      Inst* i = by_rob(b.rob);
      if (!i) { st_stale++; continue; }
      if (i->executed) continue;
      i->br_seen = true; i->br_taken = b.taken;
      if (b.has_jalr) i->br_target = b.jalr_target & M40;
      if (b.misp) { i->pend_misp = true; continue; }
      if (i->in.cls == CBP_COND_BRANCH || i->in.cls == CBP_UNCOND_INDIRECT || i->in.cls == CBP_CALL_INDIRECT || i->in.cls == CBP_RETURN) {
        resolve(*i);
        if (i->in.cls == CBP_RETURN && i->in.next_pc != i->br_target) st_ret_target_diff++;
        execute(*i);
      }
    }
    for (const auto& w : c.wb) {
      if (!w.v) continue;
      Inst* i = by_rob(w.rob);
      if (!i) { st_stale++; continue; }
      if (i->executed) continue;
      const bool waits_br = i->in.cls == CBP_COND_BRANCH || i->in.cls == CBP_UNCOND_INDIRECT ||
                            i->in.cls == CBP_CALL_INDIRECT || i->in.cls == CBP_RETURN;
      if (w.dv) { i->link_seen = true; i->link_value = w.data; }
      if (waits_br) continue;
      if (i->in.dst_reg >= 0 && w.dv) i->in.dst_value = w.data;
      if (cbp_is_branch(i->in.cls)) resolve(*i);
      execute(*i);
    }
    for (const auto& l : c.clr) {
      if (!l.v) continue;
      Inst* i = by_rob(l.rob);
      if (!i) { st_stale++; continue; }
      execute(*i);
    }
    // 6. agen
    for (const auto& a : c.ag) {
      if (!a.v || !(a.ld || a.sta)) continue;
      Inst* i = by_rob(a.rob);
      if (!i) { st_stale++; continue; }
      if (i->agen_done) continue;
      i->agen_done = true;
      i->in.mem_va = a.addr; i->in.mem_sz = (uint8_t)(1u << a.size);
      cbp_insn_t v = view_decode(i->in);
      v.mem_va = i->in.mem_va; v.mem_sz = i->in.mem_sz;
      bp->cbp_agen(v);
    }
    // 7. decode events
    for (u64 s : dec_now) if (Inst* i = at(s)) bp->cbp_decode(view_decode(i->in));
    dec_now.clear();
    // 8. dispatch
    for (const auto& e : c.enq) {
      if (!e.v) continue;
      Inst* i = n_dec ? &q[n_dis] : nullptr;
      if (!i || (i->in.pc & M40) != (e.pc & M40)) {
        if (check && debug && st_untracked_dispatch < 10)
          fprintf(stderr, "cbp-debug: cycle %llu dispatch pc %llx rob %u, expected %llx (dec=%zu)\n", (unsigned long long)st_cycles,
                  (unsigned long long)e.pc, e.rob, i ? (unsigned long long)i->in.pc : 0ull, n_dec);
        if (!await_clear && !e.xcpt) st_untracked_dispatch++;
        continue;
      }
      i->st = DIS; i->rob = (int)(e.rob & 255); n_dis++; n_dec--;
      rob_map[i->rob] = i->in.seq + 1;
    }
    inv("dispatch");
    // 9. fetch
    if (fe.valid && !fe.clear && fe.s1_go && fe.s1_hit && !fe.s1_xcpt) notify();
    inv("fetch");
    fe.valid = false;
  }

  std::vector<u64> dec_now;
  void dec_lane(u64 pc, bool xcpt) {
    if (xcpt) return;   // fetch-exception packets are never notified
    const size_t f = n_dis + n_dec;   // first fetch-buffer instruction
    if (n_fb && (q[f].in.pc & M40) == pc) { q[f].st = DEC; dec_now.push_back(q[f].in.seq); n_dec++; n_fb--; return; }
    if (await_clear) return;          // dead lanes after a core squash, before the frontend clears
    if (check && debug && st_untracked_decode < 12)
      fprintf(stderr, "cbp-debug: cycle %llu untracked decode lane pc %llx; fb=%zu head pc %llx, fe=%zu s2=%d f3=%d f4=%d\n",
              (unsigned long long)st_cycles, (unsigned long long)pc, n_fb, n_fb ? (unsigned long long)q[f].in.pc : 0ull,
              q.size() - f - n_fb, s2.v, f3.v, f4.v);
    st_untracked_decode++;
  }

  void notify() {
    auto isRVC = [](u32 x) { return (x & 3) != 3; };
    auto hw = [&](int k) -> u32 { return k < FW ? fe.hw[k] : 0; };
    const u64 apc = fe.s1_pc & ~(u64)(BANK_BYTES - 1);
    Slot sl{true, next_seq, next_seq, 0, half};
    bool bpih = half.is_half; u32 bph = half.half, last_inst = 0;
    bool found = false, any_redir = false;
    u32 inst[FW] = {}; bool msk[FW] = {};
    pred_pc = fe.s1_pc;
    for (int b = 0; b < NB; b++) {
      for (int w = 0; w < BW; w++) {
        const int i = b * BW + w;
        u32 x; u64 ipc = (apc + 2 * i) & M40; bool vld;
        if (w == 0) {
          if (bpih) {
            u32 lo = (b > 0 && ((fe.s1_bmask >> (b - 1)) & 1)) ? last_inst : (half.half & 0xFFFF);
            x = (hw(i) << 16) | lo; ipc = (ipc - 2) & M40;
          } else x = hw(i) | (hw(i + 1) << 16);
          vld = true;
        } else {
          x = w == BW - 1 ? hw(i) : (hw(i) | (hw(i + 1) << 16));
          bool prev32 = msk[i - 1] && !isRVC(inst[i - 1]);
          if (w == 1) vld = bpih || !prev32;
          else if (w == BW - 1) vld = !(prev32 || !isRVC(x));
          else vld = !prev32;
        }
        inst[i] = x;
        msk[i] = ((fe.s1_mask >> i) & 1) && vld && !found;
        if (msk[i]) {
          const u32 bits = isRVC(x) ? (x & 0xFFFF) : x;
          const Dec d = decode(bits, ipc);
          Inst n{};
          n.in.seq = next_seq++; n.in.pc = ipc; n.in.len = isRVC(x) ? 2 : 4; n.in.cls = d.cls;
          n.in.dst_reg = d.dst; for (int k = 0; k < 3; k++) n.in.src_reg[k] = d.src[k];
          n.in.target = d.target; n.st = FE; n.rob = -1;
          q.push_back(n);
          Inst& r = q.back();
          st_fetched++;
          bp->cbp_fetch(view_fetch(r.in));
          bool redir = false;
          if (d.cond) {
            r.pred = bp->cbp_predict(r.in.seq, r.in.pc);
            cbp_insn_t v = view_decode(r.in);
            v.taken = r.pred; v.next_pc = r.pred ? r.in.target : (r.in.pc + r.in.len) & M40;
            bp->cbp_spec_update(v, r.pred);
            redir = r.pred;
            pred_lane[n_pred] = i; pred_val[n_pred] = r.pred; n_pred++;
          } else if (d.jal || d.jalr) {
            cbp_insn_t v = view_decode(r.in);
            v.taken = true;
            v.next_pc = d.jal ? d.target : (d.cls == CBP_RETURN ? (fe.ras_guess & M40) : 0);
            v.target = v.next_pc;
            r.in.next_pc = v.next_pc;   // the fetch-time target until the branch resolves
            bp->cbp_spec_update(v, true);
            r.pred = true;
            redir = true;
          }
          sl.lanes |= 1u << i;
          found = found || redir;
          any_redir = any_redir || redir;
        }
      }
      last_inst = inst[b * BW + BW - 1] & 0xFFFF;
      if ((fe.s1_bmask >> b) & 1) {
        bpih = !(msk[b * BW + BW - 2] && !isRVC(inst[b * BW + BW - 2])) && !isRVC(last_inst);
        bph = last_inst;
      }
    }
    sl.end = next_seq;
    half = {!any_redir && bpih, (u16)bph};
    s2 = sl.end > sl.first ? sl : Slot{};
    if (s2.v) s2.in = sl.in;
  }

  void print(FILE* f) const {
    const double kinst = st_commits / 1000.0;
    fprintf(f, "cbp: committed=%llu cond_branches=%llu cond_mispredicts=%llu (%.3f MPKI)  fetched=%llu killed=%llu"
               " squashes: mispredict=%llu (uncond %llu) rob_flush=%llu frontend=%llu\n",
            (unsigned long long)st_commits, (unsigned long long)st_cond, (unsigned long long)st_cond_misp,
            kinst > 0 ? st_cond_misp / kinst : 0.0, (unsigned long long)st_fetched, (unsigned long long)st_killed,
            (unsigned long long)st_squash_misp, (unsigned long long)st_uncond_misp, (unsigned long long)st_squash_flush_rob,
            (unsigned long long)st_squash_flush_fe);
    fprintf(f, "cbp-check: untracked_commits=%llu commit_mismatch=%llu lost=%llu untracked_dispatch=%llu untracked_decode=%llu"
               " f3_mask_mismatch=%llu stale_events=%llu exec_fallback=%llu br_exec_fallback=%llu ret_target_diff=%llu in_flight=%zu\n",
            (unsigned long long)st_untracked_commits, (unsigned long long)st_commit_mismatch, (unsigned long long)st_lost,
            (unsigned long long)st_untracked_dispatch, (unsigned long long)st_untracked_decode,
            (unsigned long long)st_f3_mask_mismatch, (unsigned long long)st_stale, (unsigned long long)st_exec_fallback,
            (unsigned long long)st_br_exec_fallback, (unsigned long long)st_ret_target_diff, q.size());
  }
};
inline Host host;

// Load the predictor library and make the predictor (name: the one it registers, or "" for the first).
inline branch_predictor_cbp_t* load(const std::string& lib, const std::string& name) {
  void* h = dlopen(lib.c_str(), RTLD_NOW | RTLD_LOCAL);
  if (!h) { fprintf(stderr, "run_soc_cbp: %s\n", dlerror()); exit(2); }
  for (auto& r : regs())
    if (name.empty() || r.name == name) {
      branch_predictor_t* p = r.f();
      fprintf(stderr, "run_soc_cbp: predictor %s from %s\n", r.name.c_str(), lib.c_str());
      return static_cast<branch_predictor_cbp_t*>(p);
    }
  fprintf(stderr, "run_soc_cbp: %s registers no CBP predictor%s%s\n", lib.c_str(), name.empty() ? "" : " named ", name.c_str());
  exit(2);
}
}  // namespace cbpsim

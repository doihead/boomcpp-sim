#pragma once
#include "kernel/module.hh"
#include "IssueUnitCollapsing_2_ports.hh"
#include "params.hh"
#include "kernel/uop_image.hh"
#include "kernel/idle_latch.hh"
#include "kernel/simd512.hh"   // portable 512-bit ops (AVX-512 or scalar fallback)
#include <algorithm>
// IssueUnitCollapsing_2 (tile.core.int_issue_unit): collapsing int issue queue; sizes in params.hh.

// MicroOp fields carried from dispatch (names identical in dis/iss ports).
#define IQ2_DIS_FIELDS(X, A) \
  X(A, uopc) X(A, inst) X(A, debug_inst) X(A, is_rvc) X(A, debug_pc) X(A, iq_type) X(A, fu_code) \
  X(A, is_br) X(A, is_jalr) X(A, is_jal) X(A, is_sfb) X(A, br_mask) X(A, br_tag) X(A, ftq_idx) \
  X(A, edge_inst) X(A, pc_lob) X(A, taken) X(A, imm_packed) X(A, csr_addr) X(A, rob_idx) \
  X(A, ldq_idx) X(A, stq_idx) X(A, rxq_idx) X(A, pdst) X(A, prs1) X(A, prs2) X(A, prs3) \
  X(A, prs1_busy) X(A, prs2_busy) X(A, stale_pdst) X(A, exception) X(A, exc_cause) \
  X(A, bypassable) X(A, mem_cmd) X(A, mem_size) X(A, mem_signed) X(A, is_fence) X(A, is_fencei) \
  X(A, is_amo) X(A, uses_ldq) X(A, uses_stq) X(A, is_sys_pc2epc) X(A, is_unique) \
  X(A, flush_on_commit) X(A, ldst_is_rs1) X(A, ldst) X(A, lrs1) X(A, lrs2) X(A, lrs3) \
  X(A, ldst_val) X(A, dst_rtype) X(A, lrs1_rtype) X(A, lrs2_rtype) X(A, frs3_en) X(A, fp_val) \
  X(A, fp_single) X(A, xcpt_pf_if) X(A, xcpt_ae_if) X(A, xcpt_ma_if) X(A, bp_debug_if) \
  X(A, bp_xcpt_if) X(A, debug_fsrc) X(A, debug_tsrc) X(A, debug_seqno)
#define IQ2_EXTRA_FIELDS(X, A) \
  X(A, iw_state) X(A, iw_p1_poisoned) X(A, iw_p2_poisoned) X(A, ppred) X(A, prs3_busy) X(A, ppred_busy)
#define IQ2_ISS1_FIELDS(X, A) \
  X(A, uopc) X(A, is_rvc) X(A, fu_code) X(A, iw_p1_poisoned) X(A, iw_p2_poisoned) X(A, is_br) \
  X(A, is_jalr) X(A, is_jal) X(A, is_sfb) X(A, br_mask) X(A, br_tag) X(A, ftq_idx) X(A, edge_inst) \
  X(A, pc_lob) X(A, taken) X(A, imm_packed) X(A, rob_idx) X(A, ldq_idx) X(A, stq_idx) X(A, pdst) \
  X(A, prs1) X(A, prs2) X(A, bypassable) X(A, mem_cmd) X(A, is_amo) X(A, uses_stq) X(A, ldst_val) \
  X(A, dst_rtype) X(A, lrs1_rtype) X(A, lrs2_rtype) X(A, debug_fsrc)

struct IssueUnitCollapsing_2Model : boomcpp::Module<IssueUnitCollapsing_2Ports> {
  static constexpr int N = iq2::numIssueSlots, DW = iq2::dispatchWidth, IW = iq2::issueWidth;
  static constexpr int NW = iq2::numWakeupPorts, MW = iq2::memWidth, MS = iq2::maxShift, NS = N + DW;
  static_assert(NS <= 64, "slot+dispatch masks are uint64_t");
  static constexpr uint64_t RT_FIX = 0, RT_X = 2, uopSTA = 2, uopSTD = 3, uopAMO_AG = 67;
  static constexpr uint64_t ALLN = (N == 64) ? ~0ull : ((1ull << N) - 1);

  // Compact storage: the narrowest unsigned type holding each field's port width.
  struct Uop {
    uint64_t debug_pc = 0, exc_cause = 0, debug_seqno = 0;
    uint32_t inst = 0, debug_inst = 0, imm_packed = 0, br_mask = 0;
    uint16_t fu_code = 0, csr_addr = 0;
    uint8_t uopc = 0, is_rvc = 0, iq_type = 0, is_br = 0, is_jalr = 0, is_jal = 0, is_sfb = 0, br_tag = 0, ftq_idx = 0, edge_inst = 0, pc_lob = 0, taken = 0, rob_idx = 0, ldq_idx = 0, stq_idx = 0, rxq_idx = 0, pdst = 0, prs1 = 0, prs2 = 0, prs3 = 0, prs1_busy = 0, prs2_busy = 0, stale_pdst = 0, exception = 0, bypassable = 0, mem_cmd = 0, mem_size = 0, mem_signed = 0, is_fence = 0, is_fencei = 0, is_amo = 0, uses_ldq = 0, uses_stq = 0, is_sys_pc2epc = 0, is_unique = 0, flush_on_commit = 0, ldst_is_rs1 = 0, ldst = 0, lrs1 = 0, lrs2 = 0, lrs3 = 0, ldst_val = 0, dst_rtype = 0, lrs1_rtype = 0, lrs2_rtype = 0, frs3_en = 0, fp_val = 0, fp_single = 0, xcpt_pf_if = 0, xcpt_ae_if = 0, xcpt_ma_if = 0, bp_debug_if = 0, bp_xcpt_if = 0, debug_fsrc = 0, debug_tsrc = 0, iw_state = 0, iw_p1_poisoned = 0, iw_p2_poisoned = 0, ppred = 0, prs3_busy = 0, ppred_busy = 0;
  };
  // Slot flags live in bitmasks over the slot index (occ, st2, p1..pz2 below); the slot's MicroOp lives in pool[ix[k]]
  // so a collapse shift moves a byte, not the uop, and the hot per-slot fields (prs1/2/3, br_mask, fu_code) are kept
  // in slot-indexed arrays (SoA) so the wakeup matching is a vector compare instead of a scan of the slots.

  // Port lane tables (bound in init()): lanes are indexed, not copy-pasted.
  struct DisLane { const uint64_t* valid; };   // (the lane's MicroOp fields are read from the shared dispatch image, dis_img_)
#define PF(A, n) uint64_t* n;
  struct IssLane { uint64_t* valid; IQ2_ISS1_FIELDS(PF, _) };
#undef PF
  DisLane dl[DW];
  IssLane il[IW];
#define PF(A, n) uint64_t* n;
  struct IssLane0 { IQ2_DIS_FIELDS(PF, _) IQ2_EXTRA_FIELDS(PF, _) };   // lane 0 carries the full MicroOp
#undef PF
  IssLane0 il0;
  // Output forwarding (core glue, vgen_sched.py KID_FORWARD): the owner redirects an issue-uop output word's pointer to the
  // consumer's input word (iregister_read.in.io_iss_uops_*), so the word is written there directly and the glue's copy
  // disappears; ports.out's own word is left unwritten.  pre_snapshot() (kernel/merged.hh LeafNode::snapshot, check build
  // only) copies the forwarded words back into ports.out, so the trace record is unchanged.  The pairs are recorded at
  // construction and applied by bind() (init() rebinds the tables).
  struct FwdPair { uint64_t* from; uint64_t* to; };
  std::vector<FwdPair> fwd_pairs;
  void fwd_out(uint64_t* from, uint64_t* to) { fwd_pairs.push_back({from, to}); }
  void apply_fwd() {
    for (const auto& p : fwd_pairs) {
      bool hit = false;
#define PF(A, n) if (il0.n == p.from) { il0.n = p.to; hit = true; }
      IQ2_DIS_FIELDS(PF, _) IQ2_EXTRA_FIELDS(PF, _)
#undef PF
      for (int w = 0; w < IW; w++) {
#define PF(A, n) if (il[w].n == p.from) { il[w].n = p.to; hit = true; }
        IQ2_ISS1_FIELDS(PF, _)
#undef PF
      }
      if (!hit) { fprintf(stderr, "IssueUnitCollapsing_2: fwd_out of a word no lane table drives\n"); abort(); }
    }
  }
  void pre_snapshot() { for (const auto& p : fwd_pairs) *p.from = *p.to; }
  uint64_t* dis_ready[DW];
  const uint64_t* fu_ptr[IW];
  const uint64_t* wk_valid[NW]; const uint64_t* wk_pdst[NW];
  const uint64_t* sp_valid[MW]; const uint64_t* sp_bits[MW];

  // Shared dispatch image (kernel/uop_image.hh; core glue DIS_SHARE in modules/tile.core/gen/vgen_sched.py): the owner points
  // lane w's MicroOp at the image the glue stores once for every dispatch consumer (*dis_base_ + dis_off_[w]: the LSU's
  // input words, or the core's output words), resolved by bind_dis() in init() (the base pointer is final once the tree is
  // built).  Without an owner (alias_dis never called) the lanes are copied from ports.in into dis_fb_ at the top of latch().
  const uint64_t* const* dis_base_ = nullptr; uint32_t dis_off_[DW] = {};
  const boomcpp::UopImage* dis_img_[DW] = {}; boomcpp::UopImage dis_fb_[DW] = {};
  void alias_dis(int w, const uint64_t* const* base, uint32_t off) { dis_base_ = base; dis_off_[w] = off; }
  void bind_dis() { for (int w = 0; w < DW; w++) dis_img_[w] = dis_base_ ? reinterpret_cast<const boomcpp::UopImage*>(*dis_base_ + dis_off_[w]) : &dis_fb_[w]; }
  void fill_dis_fb() {   // no owner: the image lanes are copies of ports.in's lanes
    auto& i = ports.in;
#define DIS(L, n) dis_fb_[L].n = i.io_dis_uops_##L##_bits_##n;
#define LANE(L) IQ2_DIS_FIELDS(DIS, L)
    IQ2_DIS_LANES(LANE)
#undef LANE
#undef DIS
  }
  void bind() {
    auto& i = ports.in; auto& o = ports.out;
    int c;
#define LANE(L) { static_assert(L < DW); dl[L].valid = &i.io_dis_uops_##L##_valid; dis_ready[L] = &o.io_dis_uops_##L##_ready; ++c; }
    c = 0; IQ2_DIS_LANES(LANE) if (c != DW) __builtin_trap();
#undef LANE
#define PF(L, n) il[L].n = &o.io_iss_uops_##L##_##n;
#define LANE(L) { static_assert(L < IW); il[L].valid = &o.io_iss_valids_##L; IQ2_ISS1_FIELDS(PF, L) ++c; }
    c = 0; IQ2_ISS_LANES(LANE) if (c != IW) __builtin_trap();
#undef LANE
#undef PF
#define PF(A, n) il0.n = &o.io_iss_uops_0_##n;
    IQ2_DIS_FIELDS(PF, _) IQ2_EXTRA_FIELDS(PF, _)
#undef PF
    apply_fwd();
    for (int w = 0; w < IW; w++) fu_ptr[w] = &iq2::fuTypeConst[w];
#define LANE(L) { static_assert(L < IW && !iq2::fuTypeIsConst[L]); fu_ptr[L] = &i.io_fu_types_##L; }
    IQ2_FU_LANES(LANE)
#undef LANE
#define LANE(L) { static_assert(L < NW); wk_valid[L] = &i.io_wakeup_ports_##L##_valid; wk_pdst[L] = &i.io_wakeup_ports_##L##_bits_pdst; ++c; }
    c = 0; IQ2_WAKEUP_LANES(LANE) if (c != NW) __builtin_trap();
#undef LANE
#define LANE(L) { static_assert(L < MW); sp_valid[L] = &i.io_spec_ld_wakeup_##L##_valid; sp_bits[L] = &i.io_spec_ld_wakeup_##L##_bits; ++c; }
    c = 0; IQ2_SPEC_LANES(LANE) if (c != MW) __builtin_trap();
#undef LANE
  }

  // ---- state ----
  // Slot flags as bitmasks over the slot index (bit k == slot k):
  //   occ   slot valid (state != 0)            st2  state == 2 (store with both halves pending; st1 = occ & ~st2)
  //   p1/p2/p3/pp  operands / predicate ready   pz1/pz2  p1/p2 came from a speculative load wakeup (poisoned)
  //   fix1/fix2    the uop's lrs1_rtype / lrs2_rtype == RT_FIX (spec wakeups only poison fixed-point operands)
  //   lp1/lp2/lp3/lpp/lst2  the uop register's prs1_busy/prs2_busy/prs3_busy/ppred_busy (inverted) and iw_state == 2:
  //         the RTL writes those uop fields only when the uop enters a slot (dispatch, or a collapse shift: the source
  //         slot's out_uop carries its pre-edge flags and next state), so they lag the live flags; kept here as masks
  //         instead of rewriting the pool uop at every shift, and read at issue.
  // Every mask is a subset of occ (dead slots carry zero bits).  The pool uop's uopc / lrs*_rtype are rewritten on the
  // half-issue of a state-2 store (as the RTL does); its br_mask / prs*_busy / ppred_busy / iw_state / iw_p*_poisoned
  // fields are not kept (brm[] and the masks above are the registers; iw_p*_poisoned at issue are the live flags).
  uint64_t occ = 0, st2 = 0, p1 = 0, p2 = 0, p3 = 0, pp = 0, pz1 = 0, pz2 = 0, fix1 = 0, fix2 = 0;
  uint64_t lp1 = 0, lp2 = 0, lp3 = 0, lpp = 0, lst2 = 0;
  uint64_t req = 0;    // bit k == slot k requests issue (a function of the masks, kept by latch())
  uint64_t pfree = 0;  // pool entries not owned by a live slot
  Uop pool[N];
  alignas(64) uint8_t ix[64] = {};     // slot k's uop is pool[ix[k]] (live slots own distinct entries; dead entries are junk)
  alignas(64) uint8_t prs1[64] = {}, prs2[64] = {}, prs3[64] = {};   // slot k's prs1/2/3 (7-bit values); [N, 64) stay 0
  alignas(64) uint32_t brm[64] = {};   // slot k's br_mask register
  alignas(64) uint16_t fuc[64] = {};   // slot k's fu_code
  bool ready_reg[DW] = {};

  // evaluate() temporaries consumed by latch()
  uint64_t grant = 0;
  // Memo of the output computation (outputs depend on state, io_flush_pipeline and io_fu_types only).
  bool out_idle[IW] = {};
  bool memo_valid = false; uint64_t n_full_evals = 0; uint64_t memo_kill = 0, memo_fut[IW] = {};

  void clear_masks() { occ = st2 = p1 = p2 = p3 = pp = pz1 = pz2 = fix1 = fix2 = lp1 = lp2 = lp3 = lpp = lst2 = req = 0; pfree = ALLN; }
  void init() override {
    bind(); bind_dis();
    for (auto& x : pool) x = Uop{};
    for (int k = 0; k < 64; k++) ix[k] = (uint8_t)(k < N ? k : 0);
    for (int d = 0; d < DW; d++) ready_reg[d] = false;
    clear_masks();
    std::memset(prs1, 0, sizeof prs1); std::memset(prs2, 0, sizeof prs2); std::memset(prs3, 0, sizeof prs3);
    std::memset(brm, 0, sizeof brm); std::memset(fuc, 0, sizeof fuc);
    memo_valid = false;
    for (int w = 0; w < IW; w++) out_idle[w] = false;
  }

  // Copy dispatch lane w's MicroOp fields from the shared dispatch image (fixed offsets off one lane pointer).
  void build_dis(int w, Uop& u) {
    const boomcpp::UopImage& m = *dis_img_[w];
#define DIS(A, n) u.n = m.n;
    IQ2_DIS_FIELDS(DIS, _)
#undef DIS
    u.iw_p1_poisoned = 0; u.iw_p2_poisoned = 0; u.ppred = 0; u.ppred_busy = 0;
    u.iw_state = 1;
    uint64_t uopc = u.uopc, l2 = u.lrs2_rtype;
    if ((uopc == uopSTA && l2 == RT_FIX) || uopc == uopAMO_AG) {
      u.iw_state = 2;
    } else if (uopc == uopSTA && l2 != RT_FIX) {
      u.lrs2_rtype = RT_X;
      u.prs2_busy = 0;
    }
    u.prs3_busy = 0;
  }

  void evaluate() override {
    auto& i = ports.in;
    auto& o = ports.out;
    const bool kill = i.io_flush_pipeline;
    uint64_t fut[IW];
    bool same = memo_valid && memo_kill == i.io_flush_pipeline;
    for (int w = 0; w < IW; w++) { fut[w] = *fu_ptr[w]; same = same && memo_fut[w] == fut[w]; }
    if (same) return;
    ++n_full_evals;
    memo_valid = true; memo_kill = i.io_flush_pipeline;
    for (int w = 0; w < IW; w++) memo_fut[w] = fut[w];

    // issue select: oldest-first; a requesting slot takes the first free port its fu_code matches.
    constexpr uint32_t ALLP = (1u << IW) - 1;
    uint32_t port_issued = 0;
    int iss_slot[IW];
    for (int w = 0; w < IW; w++) iss_slot[w] = -1;
    const bool any = occ != 0;
    grant = 0;
    for (uint64_t todo = kill ? 0 : req; todo; todo &= todo - 1) {
      const int k = __builtin_ctzll(todo);
      const uint64_t fc = fuc[k];
      for (int w = 0; w < IW; w++) {
        if (!((port_issued >> w) & 1) && (fc & fut[w]) != 0) {
          grant |= 1ull << k; iss_slot[w] = k; port_issued |= 1u << w;
          break;
        }
      }
      if (port_issued == ALLP) break;
    }

    for (int d = 0; d < DW; d++) *dis_ready[d] = ready_reg[d];
    for (int w = 0; w < IW; w++) {
      *il[w].valid = iss_slot[w] >= 0;
      const bool wr = iss_slot[w] >= 0 || !out_idle[w];
      out_idle[w] = iss_slot[w] < 0;
      if (!wr) continue;   // ports.out still hold the idle values written on an earlier cycle
      Uop u;
      if (iss_slot[w] < 0) {
        u.dst_rtype = RT_X; u.lrs1_rtype = RT_X; u.lrs2_rtype = RT_X;
      } else {
        const int k = iss_slot[w];
        const uint64_t b = 1ull << k;
        u = pool[ix[k]];
        u.br_mask = brm[k];
        u.iw_state = (lst2 & b) ? 2 : 1;
        u.prs1_busy = !(lp1 & b); u.prs2_busy = !(lp2 & b); u.prs3_busy = !(lp3 & b); u.ppred_busy = !(lpp & b);
        u.iw_p1_poisoned = (pz1 & b) != 0; u.iw_p2_poisoned = (pz2 & b) != 0;
        if (st2 & b) {
          const bool q1 = (p1 & b) != 0, q2 = (p2 & b) != 0, qp = (pp & b) != 0;
          if (q1 && q2 && qp) {
          } else if (q1 && qp) {
            u.lrs2_rtype = RT_X;
          } else if (q2 && qp) {
            u.uopc = uopSTD; u.lrs1_rtype = RT_X;
          }
        }
      }
      if (w == 0) {   // lane 0 carries the full MicroOp (the other lanes are pruned to IQ2_ISS1_FIELDS)
#define O0(A, n) *il0.n = u.n;
        IQ2_DIS_FIELDS(O0, _) IQ2_EXTRA_FIELDS(O0, _)
#undef O0
      } else {
        const IssLane& L = il[w];
#define O1(A, n) *L.n = u.n;
        IQ2_ISS1_FIELDS(O1, _)
#undef O1
      }
    }
    o.io_event_empty = !any;
  }

  // Idle cycle (kernel/idle_latch.hh): latch() leaves every register unchanged when there is no reset and no valid
  // dispatch lane, ready_reg already holds (#vacant slots > d), and either the queue is empty (nothing to shift, grant,
  // wake or kill; a flush only rewrites the already-zero masks) or the occupied slots form a prefix of the queue and
  // nothing is flushed, granted, resolved, mispredicted, woken or speculatively woken and no occupied slot is poisoned.
  // Proof (latch_full below): without dispatch W = V (gone = 0 without a grant), the first vacancy is the slot above
  // the prefix, so srcs = 0, IV = 0 (no permute, no pool change), no occupied slot is in C and num_avail = #vacant
  // slots; every occupied slot keeps its state (no grant, no mispredict), its br_mask (& ~0), its p bits (no wakeup
  // port, no spec port, no ld_miss effect without a poisoned flag) and its poisoned flags (rewritten with 0, which they
  // already are), so every mask and req are recomputed with their own values.  The evaluate memo stays valid: the
  // outputs are a function of the unchanged state, io_flush_pipeline and io_fu_types (the memo key), and `grant` is
  // the same function of them.
  bool latch_idle() const {
    auto& i = ports.in;
    if (i.reset) return false;
    uint64_t v = 0;
    for (int d = 0; d < DW; d++) v |= *dl[d].valid;
    if (v) return false;
    const int n_vac = N - __builtin_popcountll(occ);
    for (int d = 0; d < DW; d++) if (ready_reg[d] != (n_vac > d)) return false;
    if (!occ) return true;
    if (i.io_flush_pipeline | i.io_brupdate_b1_resolve_mask | i.io_brupdate_b1_mispredict_mask | grant | pz1 | pz2) return false;
    if (occ & (occ + 1)) return false;
    for (int p = 0; p < NW; p++) v |= *wk_valid[p];
    for (int p = 0; p < MW; p++) v |= *sp_valid[p];
    return v == 0;
  }
  void latch() override {
    if (boomcpp::idle_latch(*this, latch_idle(), [&] { latch_full(); }, "int_issue_unit")) return;
    latch_full();
  }

  // Slots whose prs1/2/3 equals some valid port value: one 64-byte compare per port and array (values are 7 bits, so a
  // byte compare is exact; a port value >= 128 (never produced) matches no slot).
  struct Match { uint64_t m1 = 0, m2 = 0, m3 = 0; };
  Match match_ports(const uint64_t* const* pv, const uint64_t* const* pb, int n, bool three) const {
    Match r;
    const bc::v512 v1 = bc::load512(prs1), v2 = bc::load512(prs2);
    const bc::v512 v3 = three ? bc::load512(prs3) : bc::setzero512();
    for (int p = 0; p < n; p++) {
      if (!*pv[p]) continue;
      const uint64_t x = *pb[p];
      if (x >= 128) continue;
      const bc::v512 c = bc::set1_epi8((char)x);
      r.m1 |= bc::cmpeq_epi8_mask(v1, c);
      r.m2 |= bc::cmpeq_epi8_mask(v2, c);
      if (three) r.m3 |= bc::cmpeq_epi8_mask(v3, c);
    }
    return r;
  }
  // bitmap of the valid port values (for the few dispatched uops, matched by value)
  static void port_bitmap(const uint64_t* const* pv, const uint64_t* const* pb, int n, uint64_t& b0, uint64_t& b1) {
    b0 = b1 = 0;
    for (int p = 0; p < n; p++) if (*pv[p]) { const uint64_t x = *pb[p]; if (x < 64) b0 |= 1ull << x; else if (x < 128) b1 |= 1ull << (x - 64); }
  }
  static bool bhit(uint64_t b0, uint64_t b1, uint64_t r) { return r < 64 ? (b0 >> r) & 1 : r < 128 ? (b1 >> (r - 64)) & 1 : false; }

  void latch_full() {
    auto& i = ports.in;
    const bool reset = i.reset, kill = i.io_flush_pipeline, ldmiss = i.io_ld_miss;
    memo_valid = false;
    if (__builtin_expect(dis_base_ == nullptr, 0)) fill_dis_fb();
    // Bit masks over slots (bits 0..N-1) and dispatch lanes (bits N..N+DW-1): V occupied, W will_be_valid.
    const uint64_t V = occ;
    uint64_t W = 0, vac = ~V & ALLN;
    for (int d = 0; d < DW; d++) {
      const bool dvalid = *dl[d].valid;
      if (dvalid && !(dis_img_[d]->exception || dis_img_[d]->is_fence || dis_img_[d]->is_fencei)) W |= 1ull << (N + d);
      if (!dvalid) vac |= 1ull << (N + d);
    }
    const uint64_t Wdis = W;   // the dispatch lanes that enter
    // Granted slots that leave the queue this cycle; every other occupied slot will_be_valid.  A granted state-2 slot
    // with only one operand ready issues that half and stays as a state-1 slot for the other (gmod).
    const uint64_t gV = grant & V;
    const uint64_t squash = ldmiss ? gV & (pz1 | pz2) : 0;
    const uint64_t ready2 = p1 & p2 & pp;
    const uint64_t gone = (gV & ~squash) & (~st2 | ready2);
    const uint64_t gmod = (gV & ~squash) & st2 & ~ready2;
    W |= V & ~gone;

    // collapse: shamt[p] = min(maxShift, #vacancies in [0, p-1]); slot k takes uops(k+j) for the
    // largest j in 1..maxShift with shamt[k+j] == j; clear = shamt[k] != 0.
    // With b_1..b_MS the lowest MS vacancy bits, shamt == j exactly on the positions above b_j up to b_{j+1}
    // (S[j]), and p - shamt[p] is nondecreasing, so p is the largest source of its slot unless p+1 maps to the
    // same slot, i.e. unless p is one of b_2..b_MS.
    static_assert(NS < 64, "above() shifts by one past the top position");
    constexpr uint64_t ALLNS = (1ull << NS) - 1;
    auto above = [](uint64_t b) -> uint64_t { return b ? ~((b << 1) - 1) & ALLNS : 0; };
    uint64_t bj[MS + 2], ab[MS + 2];
    {
      uint64_t m = vac;
      for (int j = 1; j <= MS; j++) { bj[j] = m & (0 - m); m ^= bj[j]; ab[j] = above(bj[j]); }
      ab[MS + 1] = 0;
    }
    uint64_t notwin = 0;
    for (int j = 2; j <= MS; j++) notwin |= bj[j];
    const uint64_t srcs = ab[1] & ~notwin & W;
    uint64_t IVj[MS + 1], IV = 0;
    for (int j = 1; j <= MS; j++) { IVj[j] = ((srcs & ab[j] & ~ab[j + 1]) >> j) & ALLN; IV |= IVj[j]; }
    const uint64_t C = ab[1] & ALLN;
    const uint64_t avail = ((~W & ALLN) | C) & ~IV;
    const int num_avail = __builtin_popcountll(avail);
    for (int d = 0; d < DW; d++) ready_reg[d] = num_avail > d;
    // Flush or reset leaves every slot invalid. An invalid slot's uop and array entries are dead: they are only
    // read again after the slot is refilled (moved into or dispatched into), which rewrites all of them.
    if (kill || reset) { clear_masks(); return; }

    const uint64_t resolve = i.io_brupdate_b1_resolve_mask, misp = i.io_brupdate_b1_mispredict_mask;
    // ---- per-slot next values on the pre-shift layout (position independent) ----
    // mispredict kill (the pre-resolve br_mask), then br_mask &= ~resolve on every slot register
    uint64_t killm = 0;
    if (misp) {
      const bc::v512 mv = bc::set1_epi32((int)misp);
      killm = (uint64_t)bc::test_epi32_mask(bc::load512(brm), mv)
            | (uint64_t)bc::test_epi32_mask(bc::load512(brm + 16), mv) << 16
            | (uint64_t)bc::test_epi32_mask(bc::load512(brm + 32), mv) << 32;
      killm &= V;
    }
    if (resolve && V) {   // (an empty queue has no live br_mask register; the dead entries are left untouched)
      const bc::v512 rv = bc::set1_epi32((int)~resolve);
      bc::store512(brm, bc::and512(bc::load512(brm), rv));
      bc::store512(brm + 16, bc::and512(bc::load512(brm + 16), rv));
      bc::store512(brm + 32, bc::and512(bc::load512(brm + 32), rv));
    }
    // wakeups: a slot's operand becomes ready when a valid wakeup port carries its prs; a speculative load wakeup
    // readies (and poisons) a fixed-point operand.  Matched on the pre-shift arrays, placed with the slots below.
    const Match wk = match_ports(wk_valid, wk_pdst, NW, true);
    const Match sp = match_ports(sp_valid, sp_bits, MW, false);
    // the half-issued state-2 stores: the uop becomes the other half (pre-wakeup p1 decides which), lrs rtype RT_X
    uint64_t bfix1 = fix1, bfix2 = fix2;   // the rtype flags after the half-issue
    for (uint64_t todo = gmod; todo; todo &= todo - 1) {
      const int k = __builtin_ctzll(todo);
      Uop& u = pool[ix[k]];
      if ((p1 >> k) & 1) { u.uopc = uopSTD; u.lrs1_rtype = RT_X; bfix1 &= ~(1ull << k); } else { u.lrs2_rtype = RT_X; bfix2 &= ~(1ull << k); }
    }
    // pool entries of the slots that leave (issued, or killed by the mispredict) are free again
    for (uint64_t todo = gone | killm; todo; todo &= todo - 1) pfree |= 1ull << ix[__builtin_ctzll(todo)];
    const uint64_t keep = V & ~C & ~gone;   // slots that stay in place (shifted slots use the post-half-issue rtype flags
                                            // for the spec check: the RTL reads them from the shifted-in uop)
    const uint64_t sfix1 = (fix1 & keep) | (bfix1 & ~keep), sfix2 = (fix2 & keep) | (bfix2 & ~keep);
    const uint64_t a_pz1 = sp.m1 & sfix1, a_pz2 = sp.m2 & sfix2;
    const uint64_t a_p1 = ((p1 & ~(ldmiss ? pz1 : 0)) | wk.m1 | a_pz1) & V;
    const uint64_t a_p2 = ((p2 & ~(ldmiss ? pz2 : 0)) | wk.m2 | a_pz2) & V;
    const uint64_t a_p3 = (p3 | wk.m3) & V;
    const uint64_t a_st2 = st2 & ~gmod;
    const uint64_t a_occ = V & ~killm;
    // ---- dispatched uops: flags by value (at most DW of them); d_l* are the uop register fields (pre-wakeup) ----
    uint64_t d_occ = 0, d_st2 = 0, d_p1 = 0, d_p2 = 0, d_pz1 = 0, d_pz2 = 0, d_fix1 = 0, d_fix2 = 0, d_lp1 = 0, d_lp2 = 0;
    if (Wdis) {
      uint64_t wb0, wb1, sb0, sb1;
      port_bitmap(wk_valid, wk_pdst, NW, wb0, wb1);
      port_bitmap(sp_valid, sp_bits, MW, sb0, sb1);
      for (uint64_t todo = Wdis; todo; todo &= todo - 1) {
        const int d = __builtin_ctzll(todo) - N;
        const uint64_t b = 1ull << (N + d);
        const boomcpp::UopImage& m = *dis_img_[d];
        const uint64_t uopc = m.uopc, l2 = m.lrs2_rtype;
        const bool sta_x = uopc == uopSTA && l2 != RT_FIX;
        const bool s2 = (uopc == uopSTA && l2 == RT_FIX) || uopc == uopAMO_AG;
        const bool f1 = m.lrs1_rtype == RT_FIX, f2 = !sta_x && l2 == RT_FIX;
        const uint64_t r1 = m.prs1, r2 = m.prs2;
        const bool z1 = f1 && bhit(sb0, sb1, r1), z2 = f2 && bhit(sb0, sb1, r2);
        const bool l1 = !m.prs1_busy, lq2 = sta_x || !m.prs2_busy;
        const bool q1 = l1 || bhit(wb0, wb1, r1) || z1;
        const bool q2 = lq2 || bhit(wb0, wb1, r2) || z2;
        // p3 / ppred (prs3_busy = ppred_busy = 0 at dispatch) are ready
        d_occ |= b;
        if (s2) d_st2 |= b;
        if (q1) d_p1 |= b;
        if (q2) d_p2 |= b;
        if (z1) d_pz1 |= b;
        if (z2) d_pz2 |= b;
        if (f1) d_fix1 |= b;
        if (f2) d_fix2 |= b;
        if (l1) d_lp1 |= b;
        if (lq2) d_lp2 |= b;
      }
    }
    // ---- placement: slot k takes position k (keep) or k+j (IVj[j]), dispatch lane d sits at position N+d ----
    auto shift = [&](uint64_t e) -> uint64_t {
      uint64_t r = 0;
      for (int j = 1; j <= MS; j++) r |= (e >> j) & IVj[j];
      return r;
    };
    auto place = [&](uint64_t m, uint64_t dm) -> uint64_t { return (m & keep) | shift(m | dm); };
    const uint64_t n_occ = place(a_occ, d_occ);
    const uint64_t n_st2 = place(a_st2, d_st2) & n_occ;
    const uint64_t n_p1 = place(a_p1, d_p1) & n_occ, n_p2 = place(a_p2, d_p2) & n_occ;
    const uint64_t n_p3 = place(a_p3, d_occ) & n_occ, n_pp = place(pp, d_occ) & n_occ;
    const uint64_t n_pz1 = place(a_pz1, d_pz1) & n_occ, n_pz2 = place(a_pz2, d_pz2) & n_occ;
    const uint64_t n_fix1 = place(bfix1, d_fix1) & n_occ, n_fix2 = place(bfix2, d_fix2) & n_occ;
    // the uop register fields: a moved uop takes the source slot's pre-edge flags and next state, a staying one keeps
    const uint64_t n_lp1 = ((lp1 & keep) | shift(p1 | d_lp1)) & n_occ, n_lp2 = ((lp2 & keep) | shift(p2 | d_lp2)) & n_occ;
    const uint64_t n_lp3 = ((lp3 & keep) | shift(p3 | d_occ)) & n_occ, n_lpp = ((lpp & keep) | shift(pp | d_occ)) & n_occ;
    const uint64_t n_lst2 = ((lst2 & keep) | shift(a_st2 | d_st2)) & n_occ;
    if (IV) {
      // the slot arrays and the pool index follow the shift: entry k <- entry k + j (dead entries keep junk)
      bc::v512 idx = bc::iota_epi8();
      for (int j = 1; j <= MS; j++) idx = bc::mask_add_epi8(idx, (bc::mask64)IVj[j], idx, bc::set1_epi8((char)j));
      bc::store512(ix, bc::permutexvar_epi8(idx, bc::load512(ix)));
      bc::store512(prs1, bc::permutexvar_epi8(idx, bc::load512(prs1)));
      bc::store512(prs2, bc::permutexvar_epi8(idx, bc::load512(prs2)));
      bc::store512(prs3, bc::permutexvar_epi8(idx, bc::load512(prs3)));
      {   // fu_code (16-bit): two output halves, each a two-table permute over the 64 entries
        const bc::v512 f0 = bc::load512(fuc), f1 = bc::load512(fuc + 32);
        const bc::v512 i0 = bc::cvtepu8_epi16(bc::cast512_256(idx)), i1 = bc::cvtepu8_epi16(bc::extract_hi256(idx));
        bc::store512(fuc, bc::permutex2var_epi16(f0, i0, f1));
        bc::store512(fuc + 32, bc::permutex2var_epi16(f0, i1, f1));
      }
      {   // br_mask (32-bit): three output quarters (entries < 48), sources from the four quarters
        const bc::v512 b0 = bc::load512(brm), b1 = bc::load512(brm + 16), b2 = bc::load512(brm + 32), b3 = bc::load512(brm + 48);
        const bc::v512 hi = bc::set1_epi32(32);
        auto quarter = [&](bc::v128 i16, uint32_t* dst) {
          const bc::v512 iq = bc::cvtepu8_epi32(i16);
          const bc::v512 lo = bc::permutex2var_epi32(b0, iq, b1), up = bc::permutex2var_epi32(b2, iq, b3);
          bc::store512(dst, bc::mask_blend_epi32(bc::test_epi32_mask(iq, hi), lo, up));
        };
        quarter(bc::cast512_128(idx), brm);
        quarter(bc::extract128<1>(idx), brm + 16);
        quarter(bc::extract128<2>(idx), brm + 32);
      }
      // dispatched uops: lane d lands at N + d - shamt (shamt = min(MS, #vacancies below it); 0 = not accepted)
      for (uint64_t todo = Wdis; todo; todo &= todo - 1) {
        const int d = __builtin_ctzll(todo) - N;
        const int j = std::min(MS, __builtin_popcountll(vac & ((1ull << (N + d)) - 1)));
        if (!j) continue;
        const int k = N + d - j;
        const int pi = __builtin_ctzll(pfree); pfree &= ~(1ull << pi);
        ix[k] = (uint8_t)pi;
        Uop& u = pool[pi];
        build_dis(d, u);
        prs1[k] = u.prs1; prs2[k] = u.prs2; prs3[k] = u.prs3; brm[k] = u.br_mask; fuc[k] = u.fu_code;
      }
    }
    occ = n_occ; st2 = n_st2; p1 = n_p1; p2 = n_p2; p3 = n_p3; pp = n_pp; pz1 = n_pz1; pz2 = n_pz2; fix1 = n_fix1; fix2 = n_fix2;
    lp1 = n_lp1; lp2 = n_lp2; lp3 = n_lp3; lpp = n_lpp; lst2 = n_lst2;
    req = n_occ & ((~n_st2 & n_p1 & n_p2 & n_p3 & n_pp) | (n_st2 & (n_p1 | n_p2) & n_pp));
  }
};

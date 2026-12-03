#pragma once
#include <cstddef>
#include "kernel/module.hh"
#include "idle_latch_local.hh"
#include "kernel/uop_image.hh"
#include "kernel/simd512.hh"   // portable 512-bit ops (AVX-512 or scalar fallback)
#include <algorithm>
#include "IssueUnitCollapsing_1_ports.hh"
#include "params.hh"
// IssueUnitCollapsing_1 (tile.core.mem_issue_unit): collapsing mem issue queue.
// Sizes come from params.hh.  The never-modified MicroOp fields live in a small
// payload pool; slots carry a pool index plus the fields the slot logic rewrites,
// so collapsing shifts move a few words instead of the whole uop.
// Port lanes (io_dis_uops_<w>, io_iss_uops_<w>, ...) are accessed by offset from
// lane 0 with the generated per-lane stride.

// MicroOp fields carried unchanged from dispatch to issue.
#define IUC1_PASS_FIELDS(X) \
  X(inst) X(debug_inst) X(is_rvc) X(debug_pc) X(iq_type) X(fu_code) X(is_br) X(is_jalr) \
  X(is_jal) X(is_sfb) X(br_tag) X(ftq_idx) X(edge_inst) X(pc_lob) X(taken) X(imm_packed) \
  X(csr_addr) X(rob_idx) X(ldq_idx) X(stq_idx) X(rxq_idx) X(pdst) X(prs1) X(prs2) X(prs3) \
  X(stale_pdst) X(exception) X(exc_cause) X(bypassable) X(mem_cmd) X(mem_size) X(mem_signed) \
  X(is_fence) X(is_fencei) X(is_amo) X(uses_ldq) X(uses_stq) X(is_sys_pc2epc) X(is_unique) \
  X(flush_on_commit) X(ldst_is_rs1) X(ldst) X(lrs1) X(lrs2) X(lrs3) X(ldst_val) X(dst_rtype) \
  X(frs3_en) X(fp_val) X(fp_single) X(xcpt_pf_if) X(xcpt_ae_if) X(xcpt_ma_if) X(bp_debug_if) \
  X(bp_xcpt_if) X(debug_fsrc) X(debug_tsrc) X(debug_seqno)

namespace iuc1 {
// Lane-1 members exist only when the lane count is > 1; the lookups are dependent on T so a missing member is not named.
#define IUC1_STRIDE(name, m0, m1) \
template <class T = IssueUnitCollapsing_1Ports> static constexpr size_t name##_f() { \
    if constexpr (requires(T t) { t.m1; }) return offsetof(T, m1) / sizeof(uint64_t) - offsetof(T, m0) / sizeof(uint64_t); \
    else return 0; }
IUC1_STRIDE(dis, in.io_dis_uops_0_valid, in.io_dis_uops_1_valid)
IUC1_STRIDE(dis_seq, in.io_dis_uops_0_bits_debug_seqno, in.io_dis_uops_1_bits_debug_seqno)
IUC1_STRIDE(iss, out.io_iss_uops_0_uopc, out.io_iss_uops_1_uopc)
IUC1_STRIDE(iss_seq, out.io_iss_uops_0_debug_seqno, out.io_iss_uops_1_debug_seqno)
IUC1_STRIDE(wk, in.io_wakeup_ports_0_valid, in.io_wakeup_ports_1_valid)
IUC1_STRIDE(spec, in.io_spec_ld_wakeup_0_valid, in.io_spec_ld_wakeup_1_valid)
#undef IUC1_STRIDE
}

struct IssueUnitCollapsing_1Model : ::boomcpp::Module<IssueUnitCollapsing_1Ports> {
  using P = IssueUnitCollapsing_1Ports;
  static constexpr int N = iuc1::numEntries, DW = iuc1::dispatchWidth, IW = iuc1::issueWidth;
  static constexpr int NWK = iuc1::numWakeupPorts, MW = iuc1::memWidth;
  static constexpr int MS = DW, NS = N + DW;   // max collapse shift; slot + dispatch positions
  static_assert(NS < 64, "slot + dispatch masks are u64");
  static constexpr uint64_t ALLN = (1ull << N) - 1;
  static constexpr uint8_t S_INV = 0, S_V1 = 1, S_V2 = 2;
  static constexpr uint8_t RT_FIX = 0, RT_X = 2, UOP_STA = 2, UOP_STD = 3, UOP_AMO_AG = 0x43;

  // Lane strides (in uint64 words) of the generated port struct.
#define IUC1_OFF(m) (offsetof(P, m) / sizeof(uint64_t))
  static constexpr size_t DIS_STRIDE = iuc1::dis_f(), ISS_STRIDE = iuc1::iss_f(), WK_STRIDE = iuc1::wk_f(), SPEC_STRIDE = iuc1::spec_f();
  static_assert(DIS_STRIDE == iuc1::dis_seq_f() && ISS_STRIDE == iuc1::iss_seq_f());
  static_assert((DW > 1) == (DIS_STRIDE != 0) && (IW > 1) == (ISS_STRIDE != 0) && (NWK > 1) == (WK_STRIDE != 0) && (MW > 1) == (SPEC_STRIDE != 0), "params.hh lane counts vs ports");
  const uint64_t* inw() const { return reinterpret_cast<const uint64_t*>(&ports.in); }
  uint64_t* outw() { return reinterpret_cast<uint64_t*>(&ports.out); }
#define DIN_PORT(w, f) (inw()[IUC1_OFF(in.io_dis_uops_0_bits_##f) - IUC1_OFF(in) + (w) * DIS_STRIDE])   // the port word (no owner)
#define DIN(w, f) (dis_img_[w]->f)   // lane w's MicroOp field, from the shared dispatch image
#define DVALID(w) (inw()[IUC1_OFF(in.io_dis_uops_0_valid) - IUC1_OFF(in) + (w) * DIS_STRIDE])
#define IOUT_W(w, f) (outw()[IUC1_OFF(out.io_iss_uops_0_##f) - IUC1_OFF(out) + (w) * ISS_STRIDE])   // the port word itself
#define IOUT(w, f) (*ip[w].f)   // the word drive_iss writes: the port word, or the consumer's input word it is forwarded to
  // every issue-uop output field drive_iss writes
#define IUC1_ISS_ALL(X) IUC1_PASS_FIELDS(X) X(uopc) X(lrs1_rtype) X(lrs2_rtype) X(br_mask) X(iw_state) X(iw_p1_poisoned) \
  X(iw_p2_poisoned) X(ppred) X(prs1_busy) X(prs2_busy) X(prs3_busy) X(ppred_busy)
#define PF(f) uint64_t* f;
  struct IssPtr { IUC1_ISS_ALL(PF) };
#undef PF
  IssPtr ip[IW];
  // Output forwarding (core glue, vgen_sched.py KID_FORWARD): the owner redirects an issue-uop output word's pointer to the
  // consumer's input word (iregister_read.in.io_iss_uops_*), so drive_iss writes it there directly and the glue's copy
  // disappears; ports.out's own word is left unwritten.  pre_snapshot() (kernel/merged.hh LeafNode::snapshot, check build
  // only) copies the forwarded words back into ports.out, so the trace record is unchanged.  Pairs are recorded at
  // construction and applied by bind_iss() (init() rebinds the tables).
  struct FwdPair { uint64_t* from; uint64_t* to; };
  std::vector<FwdPair> fwd_pairs;
  void fwd_out(uint64_t* from, uint64_t* to) { fwd_pairs.push_back({from, to}); }
  void bind_iss() {
    for (int w = 0; w < IW; ++w) {
#define PF(f) ip[w].f = &IOUT_W(w, f);
      IUC1_ISS_ALL(PF)
#undef PF
    }
    for (const auto& p : fwd_pairs) {
      bool hit = false;
      for (int w = 0; w < IW; ++w) {
#define PF(f) if (ip[w].f == p.from) { ip[w].f = p.to; hit = true; }
        IUC1_ISS_ALL(PF)
#undef PF
      }
      if (!hit) { fprintf(stderr, "IssueUnitCollapsing_1: fwd_out of a word drive_iss does not write\n"); abort(); }
    }
  }
  void pre_snapshot() { for (const auto& p : fwd_pairs) *p.from = *p.to; }
#define LANE_IN(m0, k, stride) (inw()[IUC1_OFF(in.m0) - IUC1_OFF(in) + (k) * (stride)])
#define LANE_OUT(m0, k) (outw()[IUC1_OFF(out.m0) - IUC1_OFF(out) + (k)])

  // The never-rewritten MicroOp fields plus uopc / lrs rtypes (rewritten on the half-issue of a state-2 store, as the
  // RTL does): one pool entry per live slot, found through ix[].
  struct Payload {
#define X(f) uint64_t f;
    IUC1_PASS_FIELDS(X)
#undef X
    uint64_t uopc, lrs1_rtype, lrs2_rtype;
  };
  // ---- state ----
  // Slot flags as bitmasks over the slot index (bit k == slot k), as the int issue unit (modules/tile.core.int_issue_unit):
  //   occ   slot valid (state != 0)            st2  state == 2 (store with both halves pending; st1 = occ & ~st2)
  //   p1/p2/p3/pp  operands / predicate ready   pz1/pz2  p1/p2 came from a speculative load wakeup (poisoned)
  //   fix1/fix2    the uop's lrs1_rtype / lrs2_rtype == RT_FIX (spec wakeups only poison fixed-point operands)
  //   lp1/lp2/lp3/lpp/lst2  the uop register's prs1_busy/prs2_busy/prs3_busy/ppred_busy (inverted) and iw_state == 2:
  //         the RTL writes those uop fields only when the uop enters a slot (dispatch, or a collapse shift: the source
  //         slot's out_uop carries its pre-edge flags and next state), so they lag the live flags; read at issue.
  // Every mask is a subset of occ (dead slots carry zero bits).  brm[] is the slot's br_mask register, prs1/2/3[] and
  // fuc[] copies of the payload's fields in slot order (the wakeup match is a vector compare over them).
  uint64_t occ = 0, st2 = 0, p1 = 0, p2 = 0, p3 = 0, pp = 0, pz1 = 0, pz2 = 0, fix1 = 0, fix2 = 0;
  uint64_t lp1 = 0, lp2 = 0, lp3 = 0, lpp = 0, lst2 = 0;
  uint64_t req = 0;    // bit k == slot k requests issue (a function of the masks, kept by latch())
  uint64_t pfree = 0;  // pool entries not owned by a live slot
  Payload pool[N];
  alignas(64) uint8_t ix[64] = {};     // slot k's payload is pool[ix[k]] (live slots own distinct entries; dead entries are junk)
  alignas(64) uint8_t prs1[64] = {}, prs2[64] = {}, prs3[64] = {};   // slot k's prs1/2/3 (7-bit values); [N, 64) stay 0
  alignas(64) uint32_t brm[64] = {};   // slot k's br_mask register
  alignas(64) uint16_t fuc[64] = {};   // slot k's fu_code
  uint64_t ready_reg[DW];

  // evaluate temporaries consumed by latch(): the granted slots
  uint64_t grant = 0;
  bool out_idle[IW] = {};   // ports.out lane w holds the idle (null uop) values written on an earlier cycle (drive_iss)
  // Memo of evaluate(): outputs depend on registered state plus io_flush_pipeline and io_fu_types only.
  bool memo_valid = false; uint64_t memo_kill = 0, memo_fut[IW] = {}, n_full_evals = 0;

  // Shared dispatch image (kernel/uop_image.hh; core glue DIS_SHARE in modules/tile.core/gen/vgen_sched.py): the owner points
  // lane w's MicroOp at the image the glue stores once for every dispatch consumer (*dis_base_ + dis_off_[w]: the LSU's
  // input words, or the core's output words), resolved by bind_dis() in init() (the base pointer is final once the tree is
  // built).  Without an owner (alias_dis never called) the lanes are copied from ports.in into dis_fb_ at the top of latch().
  const uint64_t* const* dis_base_ = nullptr; uint32_t dis_off_[DW] = {};
  const boomcpp::UopImage* dis_img_[DW] = {}; boomcpp::UopImage dis_fb_[DW] = {};
  void alias_dis(int w, const uint64_t* const* base, uint32_t off) { dis_base_ = base; dis_off_[w] = off; }
  void bind_dis() { for (int w = 0; w < DW; w++) dis_img_[w] = dis_base_ ? reinterpret_cast<const boomcpp::UopImage*>(*dis_base_ + dis_off_[w]) : &dis_fb_[w]; }
  void fill_dis_fb() {   // no owner: the image lanes are copies of ports.in's lanes
    for (int w = 0; w < DW; ++w) {
#define X(f) dis_fb_[w].f = DIN_PORT(w, f);
      IUC1_PASS_FIELDS(X) X(uopc) X(lrs1_rtype) X(lrs2_rtype) X(br_mask) X(prs1_busy) X(prs2_busy)
#undef X
    }
  }
  void clear_masks() { occ = st2 = p1 = p2 = p3 = pp = pz1 = pz2 = fix1 = fix2 = lp1 = lp2 = lp3 = lpp = lst2 = req = 0; pfree = ALLN; }
  void init() override {
    bind_iss(); bind_dis();
    for (int w = 0; w < IW; ++w) out_idle[w] = false;
    for (auto& p : pool) p = Payload{};
    for (int k = 0; k < 64; k++) ix[k] = (uint8_t)(k < N ? k : 0);
    std::memset(prs1, 0, sizeof prs1); std::memset(prs2, 0, sizeof prs2); std::memset(prs3, 0, sizeof prs3);
    std::memset(brm, 0, sizeof brm); std::memset(fuc, 0, sizeof fuc);
    for (auto& r : ready_reg) r = 0;
    clear_masks();
    memo_valid = false;
  }

  void evaluate() override {
    auto& in = ports.in;
    auto& o = ports.out;
    uint64_t fut[IW];
    for (int w = 0; w < IW; ++w) fut[w] = LANE_IN(io_fu_types_0, w, 1);
    if (memo_valid && memo_kill == in.io_flush_pipeline) {
      bool same = true;
      for (int w = 0; w < IW; ++w) same &= memo_fut[w] == fut[w];
      if (same) return;
    }
    memo_valid = true; memo_kill = in.io_flush_pipeline; ++n_full_evals;
    for (int w = 0; w < IW; ++w) memo_fut[w] = fut[w];
    // issue select: oldest-first; a requesting slot takes the first free port its fu_code matches.
    constexpr unsigned ALLP = (1u << IW) - 1;
    unsigned port_issued = 0;
    int iss_slot[IW];
    for (int w = 0; w < IW; ++w) iss_slot[w] = -1;
    grant = 0;
    for (uint64_t todo = in.io_flush_pipeline ? 0 : req; todo; todo &= todo - 1) {
      const int k = __builtin_ctzll(todo);
      const uint64_t fc = fuc[k];
      for (int w = 0; w < IW; ++w) {
        if (!((port_issued >> w) & 1) && (fc & fut[w]) != 0) {
          grant |= 1ull << k; iss_slot[w] = k; port_issued |= 1u << w;
          break;
        }
      }
      if (port_issued == ALLP) break;
    }
    for (int w = 0; w < DW; ++w) LANE_OUT(io_dis_uops_0_ready, w) = ready_reg[w];
    o.io_event_empty = occ == 0;
    for (int w = 0; w < IW; ++w) drive_iss(w, iss_slot[w]);
  }

  void drive_iss(int w, int k) {
    if (k < 0) {
      // idle port: the null-uop words below are the same on every idle cycle, and nothing else writes the lane's output
      // words, so a lane that was idle at its previous evaluation already holds them (out_idle, as the int issue unit)
      if (out_idle[w]) return;
      out_idle[w] = true;
      LANE_OUT(io_iss_valids_0, w) = 0;
#define X(f) IOUT(w, f) = 0;
      IUC1_PASS_FIELDS(X)
#undef X
      IOUT(w, uopc) = 0; IOUT(w, br_mask) = 0; IOUT(w, iw_state) = 0;
      IOUT(w, iw_p1_poisoned) = 0; IOUT(w, iw_p2_poisoned) = 0; IOUT(w, ppred) = 0;
      IOUT(w, prs1_busy) = 0; IOUT(w, prs2_busy) = 0; IOUT(w, prs3_busy) = 0;
      IOUT(w, ppred_busy) = 0;
      IOUT(w, dst_rtype) = RT_X; IOUT(w, lrs1_rtype) = RT_X; IOUT(w, lrs2_rtype) = RT_X;
      return;
    }
    out_idle[w] = false;
    const uint64_t b = 1ull << k;
    const Payload& p = pool[ix[k]];
    LANE_OUT(io_iss_valids_0, w) = 1;
#define X(f) IOUT(w, f) = p.f;
    IUC1_PASS_FIELDS(X)
#undef X
    IOUT(w, uopc) = p.uopc;
    IOUT(w, lrs1_rtype) = p.lrs1_rtype;
    IOUT(w, lrs2_rtype) = p.lrs2_rtype;
    IOUT(w, br_mask) = brm[k];
    IOUT(w, iw_state) = (lst2 & b) ? S_V2 : S_V1;
    IOUT(w, iw_p1_poisoned) = (pz1 & b) != 0;
    IOUT(w, iw_p2_poisoned) = (pz2 & b) != 0;
    IOUT(w, ppred) = 0;
    IOUT(w, prs1_busy) = !(lp1 & b);
    IOUT(w, prs2_busy) = !(lp2 & b);
    IOUT(w, prs3_busy) = !(lp3 & b);
    IOUT(w, ppred_busy) = !(lpp & b);
    if (st2 & b) {
      const bool q1 = (p1 & b) != 0, q2 = (p2 & b) != 0, qp = (pp & b) != 0;
      if (q1 && q2 && qp) {
      } else if (q1 && qp) {
        IOUT(w, lrs2_rtype) = RT_X;
      } else if (q2 && qp) {
        IOUT(w, uopc) = UOP_STD;
        IOUT(w, lrs1_rtype) = RT_X;
      }
    }
  }

  // dispatch lane w's MicroOp into a pool entry (the flag fields live in the masks)
  void dis_uop(int w, Payload& p) const {
#define X(f) p.f = DIN(w, f);
    IUC1_PASS_FIELDS(X)
#undef X
    p.uopc = DIN(w, uopc);
    p.lrs1_rtype = DIN(w, lrs1_rtype);
    p.lrs2_rtype = DIN(w, lrs2_rtype);
    if (p.uopc == UOP_STA && p.lrs2_rtype != RT_FIX) p.lrs2_rtype = RT_X;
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
    auto& in = ports.in;
    if (in.reset) return false;
    uint64_t v = 0;
    for (int w = 0; w < DW; ++w) v |= DVALID(w);
    if (v) return false;
    const int n_vac = N - __builtin_popcountll(occ);
    for (int w = 0; w < DW; ++w) if (ready_reg[w] != (uint64_t)(n_vac > w)) return false;
    if (!occ) return true;
    if (in.io_flush_pipeline | in.io_brupdate_b1_resolve_mask | in.io_brupdate_b1_mispredict_mask | grant | pz1 | pz2) return false;
    if (occ & (occ + 1)) return false;
    for (int k = 0; k < NWK; ++k) v |= LANE_IN(io_wakeup_ports_0_valid, k, WK_STRIDE);
    for (int k = 0; k < MW; ++k) v |= LANE_IN(io_spec_ld_wakeup_0_valid, k, SPEC_STRIDE);
    return v == 0;
  }
  void latch() override {
    // no owner: refresh the dispatch image copy first (scratch, not state), so the idle check build sees it unchanged
    if (__builtin_expect(dis_base_ == nullptr, 0)) fill_dis_fb();
    if (iuc1::idle_latch(*this, latch_idle(), [&] { latch_full(); }, "mem_issue_unit")) return;
    latch_full();
  }

  // Slots whose prs1/2/3 equals some valid port value: one 64-byte compare per port and array (values are 7 bits, so a
  // byte compare is exact; a port value >= 128 (never produced) matches no slot).
  struct Match { uint64_t m1 = 0, m2 = 0, m3 = 0; };
  Match match_wakeups() const {
    Match r;
    const bc::v512 v1 = bc::load512(prs1), v2 = bc::load512(prs2), v3 = bc::load512(prs3);
    for (int k = 0; k < NWK; ++k) {
      if (!LANE_IN(io_wakeup_ports_0_valid, k, WK_STRIDE)) continue;
      const uint64_t x = LANE_IN(io_wakeup_ports_0_bits_pdst, k, WK_STRIDE);
      if (x >= 128) continue;
      const bc::v512 c = bc::set1_epi8((char)x);
      r.m1 |= bc::cmpeq_epi8_mask(v1, c); r.m2 |= bc::cmpeq_epi8_mask(v2, c); r.m3 |= bc::cmpeq_epi8_mask(v3, c);
    }
    return r;
  }
  Match match_spec() const {
    Match r;
    const bc::v512 v1 = bc::load512(prs1), v2 = bc::load512(prs2);
    for (int k = 0; k < MW; ++k) {
      if (!LANE_IN(io_spec_ld_wakeup_0_valid, k, SPEC_STRIDE)) continue;
      const uint64_t x = LANE_IN(io_spec_ld_wakeup_0_bits, k, SPEC_STRIDE);
      if (x >= 128) continue;
      const bc::v512 c = bc::set1_epi8((char)x);
      r.m1 |= bc::cmpeq_epi8_mask(v1, c); r.m2 |= bc::cmpeq_epi8_mask(v2, c);
    }
    return r;
  }
  static bool bhit(uint64_t b0, uint64_t b1, uint64_t r) { return r < 64 ? (b0 >> r) & 1 : r < 128 ? (b1 >> (r - 64)) & 1 : false; }

  void latch_full() {
    auto& in = ports.in;
    const bool reset = in.reset, kill = in.io_flush_pipeline, ldmiss = in.io_ld_miss;
    memo_valid = false;   // the state changes below
    // Bit masks over slots (bits 0..N-1) and dispatch lanes (bits N..N+DW-1): V occupied, W will_be_valid.
    const uint64_t V = occ;
    uint64_t W = 0, vac = ~V & ALLN;
    for (int d = 0; d < DW; d++) {
      const bool dvalid = DVALID(d);
      if (dvalid && !(DIN(d, exception) || DIN(d, is_fence) || DIN(d, is_fencei))) W |= 1ull << (N + d);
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
    // Flush or reset leaves every slot invalid. An invalid slot's payload and array entries are dead: they are only
    // read again after the slot is refilled (moved into or dispatched into), which rewrites all of them.
    if (kill || reset) { clear_masks(); return; }

    const uint64_t resolve = in.io_brupdate_b1_resolve_mask, misp = in.io_brupdate_b1_mispredict_mask;
    // ---- per-slot next values on the pre-shift layout (position independent) ----
    // mispredict kill (the pre-resolve br_mask), then br_mask &= ~resolve on every slot register
    uint64_t killm = 0;
    if (misp) {
      const bc::v512 mv = bc::set1_epi32((int)misp);
      killm = (uint64_t)bc::test_epi32_mask(bc::load512(brm), mv)
            | (uint64_t)bc::test_epi32_mask(bc::load512(brm + 16), mv) << 16;
      killm &= V;
    }
    if (resolve && V) {   // (an empty queue has no live br_mask register; the dead entries are left untouched)
      const bc::v512 rv = bc::set1_epi32((int)~resolve);
      bc::store512(brm, bc::and512(bc::load512(brm), rv));
      bc::store512(brm + 16, bc::and512(bc::load512(brm + 16), rv));
    }
    // wakeups: a slot's operand becomes ready when a valid wakeup port carries its prs; a speculative load wakeup
    // readies (and poisons) a fixed-point operand.  Matched on the pre-shift arrays, placed with the slots below.
    const Match wk = match_wakeups();
    const Match sp = match_spec();
    // the half-issued state-2 stores: the uop becomes the other half (pre-wakeup p1 decides which), lrs rtype RT_X
    uint64_t bfix1 = fix1, bfix2 = fix2;   // the rtype flags after the half-issue
    for (uint64_t todo = gmod; todo; todo &= todo - 1) {
      const int k = __builtin_ctzll(todo);
      Payload& u = pool[ix[k]];
      if ((p1 >> k) & 1) { u.uopc = UOP_STD; u.lrs1_rtype = RT_X; bfix1 &= ~(1ull << k); } else { u.lrs2_rtype = RT_X; bfix2 &= ~(1ull << k); }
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
      uint64_t wb0 = 0, wb1 = 0, sb0 = 0, sb1 = 0;
      for (int k = 0; k < NWK; ++k) if (LANE_IN(io_wakeup_ports_0_valid, k, WK_STRIDE)) { const uint64_t x = LANE_IN(io_wakeup_ports_0_bits_pdst, k, WK_STRIDE); if (x < 64) wb0 |= 1ull << x; else if (x < 128) wb1 |= 1ull << (x - 64); }
      for (int k = 0; k < MW; ++k) if (LANE_IN(io_spec_ld_wakeup_0_valid, k, SPEC_STRIDE)) { const uint64_t x = LANE_IN(io_spec_ld_wakeup_0_bits, k, SPEC_STRIDE); if (x < 64) sb0 |= 1ull << x; else if (x < 128) sb1 |= 1ull << (x - 64); }
      for (uint64_t todo = Wdis; todo; todo &= todo - 1) {
        const int d = __builtin_ctzll(todo) - N;
        const uint64_t b = 1ull << (N + d);
        const uint64_t uopc = DIN(d, uopc), l2 = DIN(d, lrs2_rtype);
        const bool sta_x = uopc == UOP_STA && l2 != RT_FIX;
        const bool s2 = (uopc == UOP_STA && l2 == RT_FIX) || uopc == UOP_AMO_AG;
        const bool f1 = DIN(d, lrs1_rtype) == RT_FIX, f2 = !sta_x && l2 == RT_FIX;
        const uint64_t r1 = DIN(d, prs1), r2 = DIN(d, prs2);
        const bool z1 = f1 && bhit(sb0, sb1, r1), z2 = f2 && bhit(sb0, sb1, r2);
        const bool l1 = !DIN(d, prs1_busy), lq2 = sta_x || !DIN(d, prs2_busy);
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
      {   // fu_code (16-bit, entries < 32): one two-table permute over the first 64 entries
        const bc::v512 f0 = bc::load512(fuc), f1 = bc::load512(fuc + 32);
        const bc::v512 i0 = bc::cvtepu8_epi16(bc::cast512_256(idx));
        bc::store512(fuc, bc::permutex2var_epi16(f0, i0, f1));
      }
      {   // br_mask (32-bit, entries < 32): two output quarters, sources from the first two quarters (indices < 28)
        const bc::v512 b0 = bc::load512(brm), b1 = bc::load512(brm + 16);
        bc::store512(brm, bc::permutex2var_epi32(b0, bc::cvtepu8_epi32(bc::cast512_128(idx)), b1));
        bc::store512(brm + 16, bc::permutex2var_epi32(b0, bc::cvtepu8_epi32(bc::extract128<1>(idx)), b1));
      }
      // dispatched uops: lane d lands at N + d - shamt (shamt = min(MS, #vacancies below it); 0 = not accepted)
      for (uint64_t todo = Wdis; todo; todo &= todo - 1) {
        const int d = __builtin_ctzll(todo) - N;
        const int j = std::min(MS, __builtin_popcountll(vac & ((1ull << (N + d)) - 1)));
        if (!j) continue;
        const int k = N + d - j;
        const int pi = __builtin_ctzll(pfree); pfree &= ~(1ull << pi);
        ix[k] = (uint8_t)pi;
        Payload& u = pool[pi];
        dis_uop(d, u);
        prs1[k] = (uint8_t)u.prs1; prs2[k] = (uint8_t)u.prs2; prs3[k] = (uint8_t)u.prs3; brm[k] = (uint32_t)DIN(d, br_mask); fuc[k] = (uint16_t)u.fu_code;
      }
    }
    occ = n_occ; st2 = n_st2; p1 = n_p1; p2 = n_p2; p3 = n_p3; pp = n_pp; pz1 = n_pz1; pz2 = n_pz2; fix1 = n_fix1; fix2 = n_fix2;
    lp1 = n_lp1; lp2 = n_lp2; lp3 = n_lp3; lpp = n_lpp; lst2 = n_lst2;
    req = n_occ & ((~n_st2 & n_p1 & n_p2 & n_p3 & n_pp) | (n_st2 & (n_p1 | n_p2) & n_pp));
  }
#undef DIN
#undef DVALID
#undef IOUT
#undef LANE_IN
#undef LANE_OUT
};

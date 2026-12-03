#pragma once
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "kernel/module.hh"
#include "RenameStage_1_ports.hh"
#include "params.hh"

// FP rename stage (RenameStage_1). Map table, free list and busy table are absorbed.
// Sizes come from params.hh.
struct RenameStage_1Model : boomcpp::Module<RenameStage_1Ports> {
  static constexpr int W = fp_rename_params::plWidth;
  static constexpr int NPREGS = fp_rename_params::numPregs;
  static constexpr int NLREGS = fp_rename_params::numLregs;
  static constexpr int NBR = fp_rename_params::maxBrCount;
  static constexpr int NTAGS = fp_rename_params::nBrTags;
  static constexpr unsigned PREG_MASK = (1u << fp_rename_params::pregSz) - 1;
  static constexpr unsigned TAG_MASK = NTAGS - 1;
  using mask_t = unsigned __int128;
  static constexpr mask_t ALL = NPREGS == 128 ? ~(mask_t)0 : (((mask_t)1 << NPREGS) - 1);
  static constexpr mask_t bit(unsigned p) { return (mask_t)1 << p; }

  struct Uop {
    uint8_t is_br, is_jalr, is_sfb, br_tag;
    uint8_t prs1, prs2, prs3, stale_pdst;
    uint8_t ldst, lrs1, lrs2, lrs3, ldst_val, dst_rtype, lrs1_rtype, lrs2_rtype, frs3_en;
  };
  Uop r[W];
  // map table
  uint8_t map_table[NLREGS];
  uint8_t br_snap[NTAGS][NLREGS];
  // free list
  mask_t free_list;
  mask_t br_alloc[NTAGS];
  uint8_t fl_r_valid[W];
  uint8_t fl_r_sel[W];
  // busy table
  mask_t busy_table;

  // Per-lane port access: lane fields are laid out with a uniform stride in the port struct.
#define LANE(s, pre, suf, w) ((&(s).pre##0##suf)[(w) * (&(s).pre##1##suf - &(s).pre##0##suf)])

  void init() override {
    std::memset(r, 0, sizeof(r));
    std::memset(map_table, 0, sizeof(map_table));
    std::memset(br_snap, 0, sizeof(br_snap));
    free_list = 0;
    std::memset(br_alloc, 0, sizeof(br_alloc));
    std::memset(fl_r_valid, 0, sizeof(fl_r_valid));
    std::memset(fl_r_sel, 0, sizeof(fl_r_sel));
    busy_table = 0;
    memo_valid = false;
  }

  bool fire(int w) const { return LANE(ports.in, io_dis_fire_, , w); }
  bool req(int w) const { return r[w].ldst_val && r[w].dst_rtype == 1 && fire(w); }
  bool busy(uint8_t p) const { return p < NPREGS && ((busy_table >> p) & 1); }

  // Memo of evaluate(): outputs depend on registered state and io_dis_fire_0..W-2 only.
  bool memo_valid = false; uint64_t n_full_evals = 0; /* non-memo evaluations, see kernel/merged.hh */ uint64_t memo_df = 0;
  void evaluate() override {
    auto &o = ports.out;
    uint64_t df = 0;
    for (int w = 0; w < W - 1; w++) df |= (uint64_t)fire(w) << w;
    if (memo_valid && memo_df == df) return;
    ++n_full_evals;
    memo_valid = true; memo_df = df;
    bool rq[W];
    for (int w = 0; w < W; w++) rq[w] = req(w);
    for (int w = 0; w < W; w++) {
      const Uop &u = r[w];
      LANE(o, io_ren_stalls_, , w) = u.dst_rtype == 1 && !fl_r_valid[w];
      LANE(o, io_ren2_uops_, _pdst, w) = fl_r_sel[w];
      // bypass from older lanes: youngest older lane wins
      int h1 = -1, h2 = -1, h3 = -1, hd = -1;
      for (int k = 0; k < w; k++) {
        if (!rq[k]) continue;
        uint8_t l = r[k].ldst;
        if (l == u.lrs1) h1 = k;
        if (l == u.lrs2) h2 = k;
        if (l == u.lrs3) h3 = k;
        if (l == u.ldst) hd = k;
      }
      LANE(o, io_ren2_uops_, _prs1, w) = h1 >= 0 ? fl_r_sel[h1] : u.prs1;
      LANE(o, io_ren2_uops_, _prs2, w) = h2 >= 0 ? fl_r_sel[h2] : u.prs2;
      LANE(o, io_ren2_uops_, _prs3, w) = h3 >= 0 ? fl_r_sel[h3] : u.prs3;
      LANE(o, io_ren2_uops_, _prs1_busy, w) = (u.lrs1_rtype == 1 && busy(u.prs1)) || h1 >= 0;
      LANE(o, io_ren2_uops_, _prs2_busy, w) = (u.lrs2_rtype == 1 && busy(u.prs2)) || h2 >= 0;
      LANE(o, io_ren2_uops_, _prs3_busy, w) = (u.frs3_en && busy(u.prs3)) || h3 >= 0;
      LANE(o, io_ren2_uops_, _stale_pdst, w) = hd >= 0 ? fl_r_sel[hd] : u.stale_pdst;
    }
  }

  static mask_t lowbit(mask_t x) { return x & (~x + 1); }
  static int ctz(mask_t x) {
    uint64_t lo = (uint64_t)x;
    return lo ? __builtin_ctzll(lo) : 64 + __builtin_ctzll((uint64_t)(x >> 64));
  }

  // Partial evaluation 0 (modules/tile.core/gen/vgen_sched.py PARTIALS): the stalls are a function of the ren2 registers and
  // the free list only; written at the start of the pass, before the dispatch-fire inputs are final.
  void eval_partial(int) {
    auto &o = ports.out;
    for (int w = 0; w < W; w++) LANE(o, io_ren_stalls_, , w) = r[w].dst_rtype == 1 && !fl_r_valid[w];
  }

  // Idle cycle (kernel/idle_latch.hh): with no dispatch fire (so no allocation request and no branch snapshot), no
  // rollback / commit lane, no mispredict, no wakeup, no reset, every free-list lane holding a pre-selected register
  // (fl_r_valid, so no selection fires) and the pipeline registers held (io_kill || !io_dis_ready), latch_full() rewrites
  // every register with its own value: the map table (no remap, no snapshot, no restore), the free list (no select, no
  // dealloc; always stored masked), fl_r_sel / fl_r_valid, br_alloc (no alloc, no dealloc), the busy table (no wakeup,
  // no alloc) and r (hold, no bypass).  The evaluate memo (keyed on dis_fire) stays valid: the state is unchanged.
  bool latch_idle() const {
    const auto &in = ports.in;
    if (in.reset | in.io_brupdate_b2_mispredict | in.io_rollback) return false;
    if (!(in.io_kill || !in.io_dis_ready)) return false;
    uint64_t v = 0;
    for (int w = 0; w < W; w++) v |= LANE(in, io_dis_fire_, , w) | LANE(in, io_rbk_valids_, , w) | LANE(in, io_com_valids_, , w) | LANE(in, io_wakeups_, _valid, w);
    if (v) return false;
    for (int w = 0; w < W; w++) if (!fl_r_valid[w]) return false;
    return true;
  }
  // Quiet cycle (the common case outside FP code): no reset, no rollback, no wakeup, no lane allocating an FP register
  // (req), no commit / rollback lane with an FP destination (so nothing is deallocated or remapped) and every free-list
  // lane holding a pre-selected register (so no selection fires).  Dispatch fires, branch snapshots, mispredicts and the
  // pipeline-register load are allowed: latch_quiet() performs exactly the state writes latch_full() makes under these
  // conditions (see the comments there); the check build runs both and aborts if the resulting state differs.
  bool quiet_cond() const {
    const auto &in = ports.in;
    if (in.reset | in.io_rollback) return false;
    uint64_t v = 0;
    for (int w = 0; w < W; w++) {
      v |= LANE(in, io_wakeups_, _valid, w) | (uint64_t)req(w) | (uint64_t)!fl_r_valid[w];
      v |= LANE(in, io_com_uops_, _ldst_val, w) & (uint64_t)(LANE(in, io_com_uops_, _dst_rtype, w) == 1) &
           (LANE(in, io_rbk_valids_, , w) | LANE(in, io_com_valids_, , w));
    }
    return v == 0;
  }
  void latch_quiet() {
    const auto &in = ports.in;
    memo_valid = false;
    const bool mispred = in.io_brupdate_b2_mispredict;
    const unsigned b2tag = in.io_brupdate_b2_uop_br_tag & TAG_MASK;
    // mispredict reads see the pre-update snapshot / alloc list
    uint8_t snap_b2[NLREGS];
    std::memcpy(snap_b2, br_snap[b2tag], NLREGS);
    const mask_t br_alloc_b2 = br_alloc[b2tag];
    const bool hold = in.io_kill || !in.io_dis_ready;
    // branch lanes (pre-edge pipeline registers): map-table snapshot and allocation-list reset
    uint64_t brm = 0; uint8_t brt[W];
    for (int w = 0; w < W; w++) {
      brt[w] = r[w].br_tag;
      if (fire(w) && ((r[w].is_br && !r[w].is_sfb) || r[w].is_jalr) && brt[w] < NBR) brm |= 1ull << w;
    }
    // map table: no remap (rm_valid all false), so the snapshots copy the current table; then the mispredict restore
    for (int w = 0; w < W; w++) if ((brm >> w) & 1) std::memcpy(br_snap[brt[w]], map_table, NLREGS);
    // pipeline registers: with no allocation no bypass can hit; the map-table reads are of the pre-restore table
    if (!hold) {
      for (int w = 0; w < W; w++) {
        Uop &u = r[w];
        u.is_br = LANE(in, io_dec_uops_, _is_br, w);
        u.is_jalr = LANE(in, io_dec_uops_, _is_jalr, w);
        u.is_sfb = LANE(in, io_dec_uops_, _is_sfb, w);
        u.br_tag = LANE(in, io_dec_uops_, _br_tag, w);
        u.ldst = LANE(in, io_dec_uops_, _ldst, w);
        u.lrs1 = LANE(in, io_dec_uops_, _lrs1, w);
        u.lrs2 = LANE(in, io_dec_uops_, _lrs2, w);
        u.lrs3 = LANE(in, io_dec_uops_, _lrs3, w);
        u.ldst_val = LANE(in, io_dec_uops_, _ldst_val, w);
        u.dst_rtype = LANE(in, io_dec_uops_, _dst_rtype, w);
        u.lrs1_rtype = LANE(in, io_dec_uops_, _lrs1_rtype, w);
        u.lrs2_rtype = LANE(in, io_dec_uops_, _lrs2_rtype, w);
        u.frs3_en = LANE(in, io_dec_uops_, _frs3_en, w);
        u.prs1 = map_table[u.lrs1 & (NLREGS - 1)];
        u.prs2 = map_table[u.lrs2 & (NLREGS - 1)];
        u.prs3 = map_table[u.lrs3 & (NLREGS - 1)];
        u.stale_pdst = map_table[u.ldst & (NLREGS - 1)];
      }
    }
    if (mispred) std::memcpy(map_table, snap_b2, NLREGS);
    // free list: no selection fires (every lane valid, no request), no allocation (am == 0), dealloc = the mispredicted
    // branch's allocation list only; a branch lane's list is reset (and ORed with am == 0)
    const mask_t br_deallocs = mispred ? br_alloc_b2 : 0;
    if (br_deallocs) for (int i = 0; i < NBR; i++) br_alloc[i] &= ~br_deallocs;
    for (int w = 0; w < W; w++) if ((brm >> w) & 1) br_alloc[brt[w]] = 0;
    free_list = (free_list | br_deallocs) & ALL & ~(mask_t)1;
    // fl_r_sel / fl_r_valid (all valid, no request, no selection) and the busy table (no wakeup, no allocation): unchanged
  }
  // Check build (no BOOMCPP_TRUST_SCHEDULE): a fast path runs, then latch_full() runs from the same state, and the two
  // resulting states must be byte-identical (the evaluate memo flag excepted).
  template <class F>
  void checked_fast(F&& fast, const char* what) {
#ifdef BOOMCPP_TRUST_SCHEDULE
    fast();
#else
    static std::vector<unsigned char> before, full;
    unsigned char* p = reinterpret_cast<unsigned char*>(this);
    before.assign(p, p + sizeof(*this));
    latch_full();
    const bool mv = memo_valid;
    full.assign(p, p + sizeof(*this));
    std::memcpy(p, before.data(), sizeof(*this));
    fast();
    memo_valid = mv;
    if (std::memcmp(full.data(), p, sizeof(*this)) != 0) {
      size_t off = 0; while (off < sizeof(*this) && full[off] == p[off]) ++off;
      fprintf(stderr, "fp_rename_stage: %s differs from latch_full() (first byte %zu of %zu)\n", what, off, sizeof(*this)); abort();
    }
#endif
  }
  void latch() override {
    if (latch_idle()) return checked_fast([] {}, "idle latch");   // state (and the evaluate memo) unchanged
    if (quiet_cond()) return checked_fast([&] { latch_quiet(); }, "latch_quiet()");
    latch_full();
  }
  void latch_full() {
    const auto &in = ports.in;
    memo_valid = false;   // the state changes below
    const bool rst = in.reset;
    bool reqs[W], brv[W], rbk[W];
    uint8_t alloc[W], brt[W];
    for (int w = 0; w < W; w++) {
      reqs[w] = req(w);
      alloc[w] = fl_r_sel[w];
      brv[w] = fire(w) && ((r[w].is_br && !r[w].is_sfb) || r[w].is_jalr);
      brt[w] = r[w].br_tag;
      rbk[w] = LANE(in, io_com_uops_, _ldst_val, w) && LANE(in, io_com_uops_, _dst_rtype, w) == 1 &&
               LANE(in, io_rbk_valids_, , w);
    }
    const bool mispred = in.io_brupdate_b2_mispredict;
    const unsigned b2tag = in.io_brupdate_b2_uop_br_tag & TAG_MASK;
    const bool rollback = in.io_rollback;
    // mispredict reads see the pre-update snapshot / alloc list
    uint8_t snap_b2[NLREGS];
    std::memcpy(snap_b2, br_snap[b2tag], NLREGS);
    const mask_t br_alloc_b2 = br_alloc[b2tag];

    // ---------------- map table ----------------
    uint8_t resp[W][4];
    for (int w = 0; w < W; w++) {
      const uint64_t lr[4] = {LANE(in, io_dec_uops_, _lrs1, w), LANE(in, io_dec_uops_, _lrs2, w),
                              LANE(in, io_dec_uops_, _lrs3, w), LANE(in, io_dec_uops_, _ldst, w)};
      for (int k = 0; k < 4; k++) resp[w][k] = map_table[lr[k] & (NLREGS - 1)];
    }
    // remap requests: during rollback lane w takes com_uops[W-1-w] (reverse order)
    uint8_t rm_ldst[W], rm_pdst[W];
    bool rm_valid[W];
    for (int w = 0; w < W; w++) {
      const int c = W - 1 - w;
      rm_ldst[w] = rollback ? (uint8_t)LANE(in, io_com_uops_, _ldst, c) : r[w].ldst;
      rm_pdst[w] = rollback ? (uint8_t)(LANE(in, io_com_uops_, _stale_pdst, c) & PREG_MASK) : alloc[w];
      rm_valid[w] = reqs[w] || rbk[c];
    }
    uint8_t cur[NLREGS];
    std::memcpy(cur, map_table, NLREGS);
    for (int w = 0; w < W; w++) {
      if (rm_valid[w] && rm_ldst[w] < NLREGS) cur[rm_ldst[w]] = rm_pdst[w];
      if (brv[w] && brt[w] < NBR) std::memcpy(br_snap[brt[w]], cur, NLREGS);
    }
    std::memcpy(map_table, cur, NLREGS);
    if (rst) std::memset(map_table, 0, NLREGS);
    else if (mispred) std::memcpy(map_table, snap_b2, NLREGS);

    // ---------------- free list ----------------
    mask_t sels[W];
    {
      mask_t fl = free_list;
      for (int w = 0; w < W; w++) { sels[w] = lowbit(fl); fl &= ~sels[w]; }
    }
    bool sel_fire[W];
    mask_t sel_mask = 0;
    for (int w = 0; w < W; w++) {
      sel_fire[w] = (!fl_r_valid[w] || reqs[w]) && sels[w] != 0;
      if (sel_fire[w]) sel_mask |= sels[w];
    }
    mask_t am[W + 1];
    am[W] = 0;
    for (int w = W - 1; w >= 0; w--) am[w] = am[w + 1] | (reqs[w] ? bit(alloc[w]) : 0);
    const mask_t br_deallocs = mispred ? br_alloc_b2 : 0;
    mask_t dealloc = br_deallocs;
    for (int w = 0; w < W; w++) {
      bool dv = (LANE(in, io_com_uops_, _ldst_val, w) && LANE(in, io_com_uops_, _dst_rtype, w) == 1 &&
                 LANE(in, io_com_valids_, , w)) || rbk[w];
      unsigned db = (rollback ? LANE(in, io_com_uops_, _pdst, w) : LANE(in, io_com_uops_, _stale_pdst, w)) & PREG_MASK;
      if (dv) dealloc |= bit(db);
    }
    // br_alloc[i] = (a branch in some lane w has tag i) ? OR of am[w + 1] over those lanes : (br_alloc[i] & ~dealloc) | am[0].
    // The read-modify-write of every tag is the identity when nothing is deallocated or allocated; the tags with a
    // branch are then reset and ORed directly (a tag >= NBR matches no entry, as in the per-tag scan).
    if (br_deallocs | am[0])
      for (int i = 0; i < NBR; i++) br_alloc[i] = (br_alloc[i] & ~br_deallocs) | am[0];
    for (int w = 0; w < W; w++) if (brv[w] && brt[w] < NBR) br_alloc[brt[w]] = 0;
    for (int w = 0; w < W; w++) if (brv[w] && brt[w] < NBR) br_alloc[brt[w]] |= am[w + 1];
    free_list = rst ? (ALL & ~(mask_t)1) : ((free_list & ~sel_mask) | dealloc) & ALL & ~(mask_t)1;
    for (int w = 0; w < W; w++) {
      if (sel_fire[w]) fl_r_sel[w] = (uint8_t)ctz(sels[w]);
      fl_r_valid[w] = rst ? 0 : ((fl_r_valid[w] && !reqs[w]) || sels[w] != 0);
    }

    // ---------------- busy table ----------------
    if (rst) busy_table = 0;
    else {
      mask_t wb = 0;
      for (int w = 0; w < W; w++)
        if (LANE(in, io_wakeups_, _valid, w)) wb |= bit(LANE(in, io_wakeups_, _bits_uop_pdst, w) & PREG_MASK);
      mask_t nb = busy_table & ~wb;
      for (int w = 0; w < W; w++) if (reqs[w]) nb |= bit(alloc[w]);
      busy_table = nb;
    }

    // ---------------- r_uop pipeline regs ----------------
    const bool hold = in.io_kill || !in.io_dis_ready;
    uint8_t old_ldst[W]; bool any_req = false;
    for (int w = 0; w < W; w++) { old_ldst[w] = r[w].ldst; any_req |= reqs[w]; }
    for (int w = 0; w < W; w++) {
      Uop &u = r[w];
      Uop nx = u;
      if (!hold) {
        nx.is_br = LANE(in, io_dec_uops_, _is_br, w);
        nx.is_jalr = LANE(in, io_dec_uops_, _is_jalr, w);
        nx.is_sfb = LANE(in, io_dec_uops_, _is_sfb, w);
        nx.br_tag = LANE(in, io_dec_uops_, _br_tag, w);
        nx.ldst = LANE(in, io_dec_uops_, _ldst, w);
        nx.lrs1 = LANE(in, io_dec_uops_, _lrs1, w);
        nx.lrs2 = LANE(in, io_dec_uops_, _lrs2, w);
        nx.lrs3 = LANE(in, io_dec_uops_, _lrs3, w);
        nx.ldst_val = LANE(in, io_dec_uops_, _ldst_val, w);
        nx.dst_rtype = LANE(in, io_dec_uops_, _dst_rtype, w);
        nx.lrs1_rtype = LANE(in, io_dec_uops_, _lrs1_rtype, w);
        nx.lrs2_rtype = LANE(in, io_dec_uops_, _lrs2_rtype, w);
        nx.frs3_en = LANE(in, io_dec_uops_, _frs3_en, w);
      }
      const uint8_t nl[4] = {nx.lrs1, nx.lrs2, nx.lrs3, nx.ldst};
      uint8_t *dst[4] = {&nx.prs1, &nx.prs2, &nx.prs3, &nx.stale_pdst};
      if (!any_req) {   // no lane allocates this cycle (the common case outside FP code): no bypass can hit
        if (!hold) for (int k = 0; k < 4; k++) *dst[k] = resp[w][k];
      } else {
        for (int k = 0; k < 4; k++) {
          int h = -1;
          for (int j = 0; j < W; j++)
            if (reqs[j] && old_ldst[j] == nl[k]) h = j;  // youngest lane wins
          if (h >= 0) *dst[k] = alloc[h];
          else if (!hold) *dst[k] = resp[w][k];
        }
      }
      u = nx;
    }
  }
#undef LANE
};

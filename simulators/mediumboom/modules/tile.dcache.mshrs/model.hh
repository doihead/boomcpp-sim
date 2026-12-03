#pragma once
#include <array>
#include <cstring>
#include "kernel/module.hh"
#include "BoomMSHRFile_ports.hh"
#include "params.hh"

// BoomMSHRFile: nMSHRs BoomMSHRs (each with an nRPQ-entry RPQ), one BoomIOMSHR,
// nRespQ-entry respq, nSDQ-entry SDQ, nLBEntries*cacheDataBeats line buffer,
// arbiters, and (enablePrefetching) an NLPrefetcher.
namespace mshrfile_detail {
using namespace mshrfile_params;

#define MSHR_UOP_FIELDS(X) \
  X(uopc) X(inst) X(debug_inst) X(is_rvc) X(debug_pc) X(iq_type) X(fu_code) \
  X(ctrl_br_type) X(ctrl_op1_sel) X(ctrl_op2_sel) X(ctrl_imm_sel) X(ctrl_op_fcn) \
  X(ctrl_fcn_dw) X(ctrl_csr_cmd) X(ctrl_is_load) X(ctrl_is_sta) X(ctrl_is_std) \
  X(iw_state) X(iw_p1_poisoned) X(iw_p2_poisoned) X(is_br) X(is_jalr) X(is_jal) \
  X(is_sfb) X(br_mask) X(br_tag) X(ftq_idx) X(edge_inst) X(pc_lob) X(taken) \
  X(imm_packed) X(csr_addr) X(rob_idx) X(ldq_idx) X(stq_idx) X(rxq_idx) X(pdst) \
  X(prs1) X(prs2) X(prs3) X(ppred) X(prs1_busy) X(prs2_busy) X(prs3_busy) \
  X(ppred_busy) X(stale_pdst) X(exception) X(exc_cause) X(bypassable) X(mem_cmd) \
  X(mem_size) X(mem_signed) X(is_fence) X(is_fencei) X(is_amo) X(uses_ldq) \
  X(uses_stq) X(is_sys_pc2epc) X(is_unique) X(flush_on_commit) X(ldst_is_rs1) \
  X(ldst) X(lrs1) X(lrs2) X(lrs3) X(ldst_val) X(dst_rtype) X(lrs1_rtype) \
  X(lrs2_rtype) X(frs3_en) X(fp_val) X(fp_single) X(xcpt_pf_if) X(xcpt_ae_if) \
  X(xcpt_ma_if) X(bp_debug_if) X(bp_xcpt_if) X(debug_fsrc) X(debug_tsrc) X(debug_seqno)
// same list, X(a, field)
#define MSHR_UOP_FIELDS_A(X, a) \
  X(a, uopc) X(a, inst) X(a, debug_inst) X(a, is_rvc) X(a, debug_pc) X(a, iq_type) X(a, fu_code) \
  X(a, ctrl_br_type) X(a, ctrl_op1_sel) X(a, ctrl_op2_sel) X(a, ctrl_imm_sel) X(a, ctrl_op_fcn) \
  X(a, ctrl_fcn_dw) X(a, ctrl_csr_cmd) X(a, ctrl_is_load) X(a, ctrl_is_sta) X(a, ctrl_is_std) \
  X(a, iw_state) X(a, iw_p1_poisoned) X(a, iw_p2_poisoned) X(a, is_br) X(a, is_jalr) X(a, is_jal) \
  X(a, is_sfb) X(a, br_mask) X(a, br_tag) X(a, ftq_idx) X(a, edge_inst) X(a, pc_lob) X(a, taken) \
  X(a, imm_packed) X(a, csr_addr) X(a, rob_idx) X(a, ldq_idx) X(a, stq_idx) X(a, rxq_idx) X(a, pdst) \
  X(a, prs1) X(a, prs2) X(a, prs3) X(a, ppred) X(a, prs1_busy) X(a, prs2_busy) X(a, prs3_busy) \
  X(a, ppred_busy) X(a, stale_pdst) X(a, exception) X(a, exc_cause) X(a, bypassable) X(a, mem_cmd) \
  X(a, mem_size) X(a, mem_signed) X(a, is_fence) X(a, is_fencei) X(a, is_amo) X(a, uses_ldq) \
  X(a, uses_stq) X(a, is_sys_pc2epc) X(a, is_unique) X(a, flush_on_commit) X(a, ldst_is_rs1) \
  X(a, ldst) X(a, lrs1) X(a, lrs2) X(a, lrs3) X(a, ldst_val) X(a, dst_rtype) X(a, lrs1_rtype) \
  X(a, lrs2_rtype) X(a, frs3_en) X(a, fp_val) X(a, fp_single) X(a, xcpt_pf_if) X(a, xcpt_ae_if) \
  X(a, xcpt_ma_if) X(a, bp_debug_if) X(a, bp_xcpt_if) X(a, debug_fsrc) X(a, debug_tsrc) X(a, debug_seqno)

enum {
#define X(f) U_##f,
  MSHR_UOP_FIELDS(X)
#undef X
  U_N
};

struct Req {
  uint64_t u[U_N];
  uint64_t addr, data;
  uint8_t is_hella, tag_match, old_coh, way_en, sdq_id;
  uint32_t old_tag;
};

static inline bool isAMO(uint64_t c) { return c == 4 || (c >= 8 && c <= 15); }
static inline bool isRead(uint64_t c) { return c == 0 || c == 6 || c == 7 || isAMO(c); }
static inline bool isWrite(uint64_t c) { return c == 1 || c == 0x11 || c == 7 || isAMO(c); }
static inline bool isWriteIntent(uint64_t c) { return isWrite(c) || c == 3 || c == 6; }
static inline bool isPrefetch(uint64_t c) { return c == 2 || c == 3; }
static inline int categorize(uint64_t c) { return (isWrite(c) ? 2 : 0) | (isWriteIntent(c) ? 1 : 0); }

// ClientMetadata.growStarter: returns hit, writes next state / grow param into *v
static inline bool growStarter(uint64_t cmd, unsigned st, unsigned* v) {
  int c = categorize(cmd);
  if (c == 0) {
    if (st == 3) { *v = 3; return true; }
    if (st == 2) { *v = 2; return true; }
    if (st == 1) { *v = 1; return true; }
    *v = 0; return false;
  } else if (c == 1) {
    if (st == 3) { *v = 3; return true; }
    if (st == 2) { *v = 2; return true; }
    if (st == 1) { *v = 2; return false; }
    *v = 1; return false;
  } else if (c == 3) {
    if (st == 3 || st == 2) { *v = 3; return true; }
    if (st == 1) { *v = 2; return false; }
    *v = 1; return false;
  }
  *v = 0; return false;
}
static inline unsigned growFinisher(uint64_t cmd, unsigned param) {
  int c = categorize(cmd);
  if (c == 0 && param == 1) return 1;
  if (c == 0 && param == 0) return 2;
  if (c == 1 && param == 0) return 2;
  if (c == 3 && param == 0) return 3;
  return 0;
}
static inline unsigned shrinkParamToN(unsigned st) {
  return st == 3 ? 1 : st == 2 ? 1 : st == 1 ? 2 : 5;
}

static inline uint64_t loadgen(unsigned size, bool sgn, uint64_t addr, uint64_t dat) {
  uint64_t res = dat;
  for (int i = 2; i >= 0; --i) {
    int pos = 8 << i;
    uint64_t m = (1ull << pos) - 1;
    uint64_t sh = ((addr >> i) & 1) ? (res >> pos) & m : res & m;
    uint64_t upper;
    if (size == (unsigned)i) upper = (sgn && ((sh >> (pos - 1)) & 1)) ? ~0ull : 0;
    else upper = res >> pos;
    res = (upper << pos) | sh;
  }
  return res;
}

// BranchKillableQueue, flow=false, flush_fn = uses_ldq
template <int N>
struct BKQ {
  Req ram[N];
  bool valids[N];
  unsigned enq_ptr, deq_ptr;
  bool maybe_full;
  void reset_regs() {
    for (int i = 0; i < N; i++) valids[i] = false;
    enq_ptr = deq_ptr = 0; maybe_full = false;
  }
  bool empty() const { return enq_ptr == deq_ptr && !maybe_full; }
  bool full() const { return enq_ptr == deq_ptr && maybe_full; }
  bool deq_valid(uint64_t mispredict, bool flush) const {
    const Req& r = ram[deq_ptr];
    return !empty() && valids[deq_ptr] && !(r.u[U_br_mask] & mispredict) && !(flush && r.u[U_uses_ldq]);
  }
  const Req& head() const { return ram[deq_ptr]; }
  void latch(bool enq_fire, const Req* enq, bool deq_ready, uint64_t resolve, uint64_t mispredict, bool flush) {
    bool do_deq = (deq_ready || !valids[deq_ptr]) && !empty();
    for (int i = 0; i < N; i++) {
      if (valids[i]) {
        uint64_t m = ram[i].u[U_br_mask];
        valids[i] = !(m & mispredict) && !(flush && ram[i].u[U_uses_ldq]);
        ram[i].u[U_br_mask] = m & ~resolve;
      }
    }
    if (enq_fire) {
      ram[enq_ptr] = *enq;
      ram[enq_ptr].u[U_br_mask] = enq->u[U_br_mask] & ~resolve;
      valids[enq_ptr] = true;
    }
    if (do_deq) { valids[deq_ptr] = false; deq_ptr = (deq_ptr + 1) % N; }
    if (enq_fire) enq_ptr = (enq_ptr + 1) % N;
    if (enq_fire != do_deq) maybe_full = enq_fire;
  }
};

enum {
  s_invalid, s_refill_req, s_refill_resp, s_drain_rpq_loads, s_meta_read, s_meta_resp_1,
  s_meta_resp_2, s_meta_clear, s_wb_meta_read, s_wb_req, s_wb_resp, s_commit_line,
  s_drain_rpq, s_meta_write_req, s_mem_finish_1, s_mem_finish_2, s_prefetched, s_prefetch
};

using Row = std::array<uint64_t, rowWords>;

// edge.manager.supportsAcquireB* for this address map
static inline bool addrCacheable(uint64_t a) {
  auto b = [&](int hi, int lo) { return (a >> lo) & ((1ull << (hi - lo + 1)) - 1); };
  return ((b(36, 31) << 3) | ((b(27, 26) ^ 2) << 1) | b(16, 16)) == 0 ||
         ((b(36, 32) << 1) | (b(31, 31) ^ 1)) == 0 ||
         ((b(36, 33) << 1) | (b(32, 32) ^ 1)) == 0 ||
         ((b(36, 34) << 1) | (b(33, 33) ^ 1)) == 0 ||
         ((b(36, 35) << 1) | (b(34, 34) ^ 1)) == 0 ||
         ((b(36, 36) << 1) | (b(35, 35) ^ 1)) == 0 ||
         b(36, 31) == 0x20;
}

struct Mshr {
  // regs
  unsigned state;
  Req req;
  bool req_needs_wb;
  unsigned new_coh;
  bool grantack_valid; unsigned grantack_sink;
  unsigned refill_ctr;
  bool commit_line, grant_had_data, finish_to_prefetch, has_demand;
  unsigned meta_hazard;
  unsigned gcounter;  // edge.addr_inc counter
  BKQ<nRPQ> rpq;

  // comb temporaries
  bool pri_rdy, sec_val, sec_rdy, pri_val, pri_fire, sec_fire, enq_valid, clear_prefetch;
  bool hit_again; unsigned dirtier_coh; uint64_t dirtier_cmd;
  bool deq_valid;
  bool acq_valid, acq_ready;
  bool grant_valid, grant_ready, grant_fire, grant_hasdata, refill_done;
  bool lbw_valid; unsigned lbw_off;
  bool lbr_valid, lbr_ready, lbr_fire; unsigned lbr_off;
  bool drain_load, resp_valid, resp_ready, deq_ready;
  bool refill_valid, refill_ready;
  bool mr_valid, mr_ready, mw_valid, mw_ready, wb_valid, wb_ready, rp_valid, rp_ready;
  bool fin_valid, fin_ready;
  unsigned grow_param, gbeats1;

  unsigned idx() const { return (req.addr >> blockOffBits) & (nSets - 1); }
  uint64_t tag() const { return req.addr >> untagBits; }
};

struct IoMshr {
  unsigned state;
  Req req;
  uint64_t grant_word;
};

static inline uint64_t data_word(uint64_t p, int) { return p; }
template <size_t K> static inline uint64_t data_word(const uint64_t (&p)[K], int k) { return p[k]; }
static inline void data_fill(uint64_t& p, uint64_t v) { p = v; }
template <size_t K> static inline void data_fill(uint64_t (&p)[K], uint64_t v) { for (auto& d : p) d = v; }
template <size_t R> static inline void data_set(uint64_t& p, const std::array<uint64_t, R>& r) { p = r[0]; }
template <size_t K, size_t R> static inline void data_set(uint64_t (&p)[K], const std::array<uint64_t, R>& r) { for (size_t k = 0; k < K; k++) p[k] = r[k]; }

struct LaneLite { bool valid, is_probe; uint64_t addr, way_en, cmd; };

}  // namespace mshrfile_detail

struct BoomMSHRFileModel : boomcpp::Module<BoomMSHRFilePorts> {
  using Req = mshrfile_detail::Req;
  using Mshr = mshrfile_detail::Mshr;
  using Row = mshrfile_detail::Row;
  static constexpr int N = mshrfile_params::nMSHRs;
  static constexpr int W = mshrfile_params::memWidth;
  static constexpr uint32_t SDQ_MASK = (1u << mshrfile_params::nSDQ) - 1;
  static_assert(mshrfile_params::nIOMSHRs == 1, "single IOMSHR modelled");

  Mshr m[N];
  mshrfile_detail::IoMshr io;
  mshrfile_detail::BKQ<mshrfile_params::nRespQ> respq;
  uint64_t sdq[mshrfile_params::nSDQ];
  Row lb[mshrfile_params::nLBEntries * mshrfile_params::cacheDataBeats];
  uint32_t sdq_val;
  unsigned mshr_head, alloc_idx;
  unsigned beatsLeft; bool aState[N + 1]; bool fBeats; bool fState[N];
  // prefetcher
  bool pf_avail_r, pf_reqval_r; uint64_t pf_addr_r; unsigned pf_coh_r;
  bool pf_valid; uint64_t pf_addr; unsigned pf_cmd;

  // comb temporaries
  mshrfile_detail::LaneLite lane[W];
  unsigned req_idx;
  Req inreq;
  bool rvalid, cacheable, sdq_rdy, sdq_enq;
  unsigned sdq_alloc_id;
  bool pri_rdy, pri_val;
  bool idx_m[W][N], idx_match[W], tag_match[W], way_match[W];
  bool lane_ready[W];
  bool mmio_fire, mmio_acq_ready, mmio_resp_valid, mmio_resp_ready;
  bool lbw_out_valid; unsigned lbw_addr;
  bool lbr_out_valid; Row lb_read_data;
  bool resp_arb_valid; Req resp_arb_bits;
  bool acq_idle; bool muxState[N + 1]; bool acq_out_valid; bool acq_out_fire;
  bool fin_mux[N]; bool fin_out_valid;
  unsigned rp_sdq_id; bool replay_valid;
  bool aw[N + 1]; unsigned initBeats; bool free_sdq; bool fwin[N];

  void init() override {
    std::memset(m, 0, sizeof(m));
    std::memset(&io, 0, sizeof(io));
    std::memset(&respq, 0, sizeof(respq));
    std::memset(sdq, 0, sizeof(sdq));
    std::memset(lb, 0, sizeof(lb));
    sdq_val = 0; mshr_head = 0; alloc_idx = 0;
    beatsLeft = 0; for (auto& s : aState) s = false;
    fBeats = false; for (auto& s : fState) s = false;
    pf_avail_r = pf_reqval_r = false; pf_addr_r = 0; pf_coh_r = 0;
    pf_valid = false; pf_addr = 0; pf_cmd = 0;
  }

  void evaluate() override {
    using namespace mshrfile_detail;
    auto& I = ports.in;
    auto& O = ports.out;
    const uint64_t resolve = I.io_brupdate_b1_resolve_mask, mispred = I.io_brupdate_b1_mispredict_mask;
    const bool flush = I.io_exception;

#define X(w) lane[w] = {(bool)I.io_req_##w##_valid, (bool)I.io_req_is_probe_##w, I.io_req_##w##_bits_addr, \
                        I.io_req_##w##_bits_way_en, I.io_req_##w##_bits_uop_mem_cmd};
    MSHR_FOR_LANES(X)
#undef X
    req_idx = 0;  // OHToUInt(io.req.map(_.valid))
    for (int w = 0; w < W; w++) if (lane[w].valid) req_idx |= w;
    const LaneLite& R = lane[req_idx];
    rvalid = R.valid;
    cacheable = addrCacheable(R.addr);

    sdq_alloc_id = nSDQ - 1;
    for (int i = 0; i < nSDQ - 1; i++) if (!((sdq_val >> i) & 1)) { sdq_alloc_id = i; break; }
    sdq_rdy = sdq_val != SDQ_MASK;

    for (int w = 0; w < W; w++) {
      const unsigned ridx = (lane[w].addr >> blockOffBits) & (nSets - 1);
      const uint64_t rtag = lane[w].addr >> untagBits;
      bool im = false, tm = false, wm = false;
      for (int i = 0; i < N; i++) {
        const Mshr& s = m[i];
        bool v = s.state != s_invalid;
        idx_m[w][i] = v && s.idx() == ridx;
        if (idx_m[w][i] && s.tag() == rtag) tm = true;
        if (idx_m[w][i] && s.state != s_prefetch && s.req.way_en == lane[w].way_en) wm = true;
        im |= idx_m[w][i];
      }
      idx_match[w] = im; tag_match[w] = tm; way_match[w] = wm;
    }

    const uint64_t rcmd = R.cmd;
    const bool probe0 = lane[0].is_probe;
    pri_val = rvalid && sdq_rdy && cacheable && !idx_match[req_idx];
    bool sec_any = false;
    for (int i = 0; i < N; i++) {
      Mshr& s = m[i];
      s.pri_rdy = s.state == s_invalid || s.state == s_prefetch;
      unsigned v;
      bool r1 = growStarter(s.req.u[U_mem_cmd], s.new_coh, &v);
      unsigned v1 = v;
      s.grow_param = v1;
      bool r2 = growStarter(rcmd, s.new_coh, &v);
      unsigned v2 = v;
      bool cmd_req_2nd = isWriteIntent(rcmd) && !isWriteIntent(s.req.u[U_mem_cmd]);
      s.hit_again = r1 && r2;
      bool dirties = categorize(rcmd) == 3;
      s.dirtier_coh = dirties ? v2 : v1;
      s.dirtier_cmd = dirties ? rcmd : s.req.u[U_mem_cmd];
      bool sec_rdy_raw = !cmd_req_2nd && !probe0 &&
                      !(s.state == s_invalid || s.state == s_meta_write_req || s.state == s_mem_finish_1 || s.state == s_mem_finish_2);
      s.sec_rdy = sec_rdy_raw && !s.rpq.full();
      const bool im = idx_m[req_idx][i];
      s.sec_val = rvalid && sdq_rdy && tag_match[req_idx] && im && cacheable;
      s.pri_val = (alloc_idx == (unsigned)i) && pri_val;
      s.pri_fire = s.pri_val && s.pri_rdy;
      s.sec_fire = s.sec_val && s.sec_rdy;
      if (s.sec_fire) sec_any = true;
      s.enq_valid = (s.pri_fire || s.sec_fire) && !isPrefetch(rcmd);
      s.deq_valid = s.rpq.deq_valid(mispred, flush);
      s.clear_prefetch = (I.io_clear_all && !rvalid) || (rvalid && im && cacheable && !tag_match[req_idx]) ||
                         (probe0 && im);
    }
    pri_rdy = m[alloc_idx].pri_rdy;
    const bool mmio_rdy = io.state == 0;
    for (int w = 0; w < W; w++)
      lane_ready[w] = (unsigned)w == req_idx &&
                      (cacheable ? (sdq_rdy && (idx_match[w] ? (tag_match[w] && sec_any) : pri_rdy)) : mmio_rdy);
    sdq_enq = rvalid && lane_ready[req_idx] && cacheable && isWrite(rcmd);
    mmio_fire = rvalid && !cacheable && mmio_rdy;

#define X(w) O.io_req_##w##_ready = lane_ready[w]; \
             O.io_secondary_miss_##w = idx_match[w] && way_match[w] && !tag_match[w]; \
             O.io_block_hit_##w = idx_match[w] && tag_match[w];
    MSHR_FOR_LANES(X)
#undef X

    // --- TL A arbiter (lowest index wins): MSHRs 0..N-1, then the IOMSHR
    bool avalid[N + 1];
    for (int i = 0; i < N; i++) avalid[i] = m[i].acq_valid = m[i].state == s_refill_req;
    avalid[N] = io.state == 1;
    {
      bool any = false;
      for (int i = 0; i <= N; i++) { aw[i] = !any && avalid[i]; any |= avalid[i]; }
      acq_idle = beatsLeft == 0;
      bool v = false;
      for (int i = 0; i <= N; i++) {
        muxState[i] = acq_idle ? aw[i] : aState[i];
        v |= acq_idle ? avalid[i] : (aState[i] && avalid[i]);
      }
      acq_out_valid = v;
    }
    const bool aready = I.io_mem_acquire_ready;
    acq_out_fire = aready && acq_out_valid;
    for (int i = 0; i < N; i++) m[i].acq_ready = aready && muxState[i];
    mmio_acq_ready = aready && muxState[N];
    {
      const Req& q = io.req;
      uint64_t cmd = q.u[U_mem_cmd];
      unsigned size = q.u[U_mem_size];
      unsigned opcode = 0, param = 0;
      if (isAMO(cmd)) {
        switch (cmd) {
          case 4: opcode = 3; param = 3; break;
          case 9: opcode = 3; param = 0; break;
          case 10: opcode = 3; param = 1; break;
          case 11: opcode = 3; param = 2; break;
          case 8: opcode = 2; param = 4; break;
          case 12: opcode = 2; param = 0; break;
          case 13: opcode = 2; param = 1; break;
          case 14: opcode = 2; param = 2; break;
          case 15: opcode = 2; param = 3; break;
        }
      } else if (isRead(cmd)) opcode = 4;
      else opcode = 0;
      const unsigned fullMask = (1u << beatBytes) - 1;
      unsigned mask;
      if ((1u << size) >= (unsigned)beatBytes) mask = fullMask;
      else {
        unsigned nb = 1u << size;
        unsigned off = (q.addr & (beatBytes - 1)) & ~(nb - 1);
        mask = ((1u << nb) - 1) << off;
      }
      int sel = -1;
      for (int i = 0; i <= N; i++) if (muxState[i]) { sel = i; break; }
      O.io_mem_acquire_valid = acq_out_valid;
      const uint64_t AMASK = (1ull << paddrBits) - 1;
      if (sel < 0) {
        O.io_mem_acquire_bits_opcode = 0; O.io_mem_acquire_bits_param = 0; O.io_mem_acquire_bits_size = 0;
        O.io_mem_acquire_bits_source = 0; O.io_mem_acquire_bits_address = 0; O.io_mem_acquire_bits_mask = 0;
        data_fill(O.io_mem_acquire_bits_data, 0);
      } else if (sel < N) {
        O.io_mem_acquire_bits_opcode = 6;
        O.io_mem_acquire_bits_param = m[sel].grow_param;
        O.io_mem_acquire_bits_size = blockOffBits;
        O.io_mem_acquire_bits_source = sel;
        O.io_mem_acquire_bits_address = (m[sel].req.addr & ~(uint64_t)(cacheBlockBytes - 1)) & AMASK;
        O.io_mem_acquire_bits_mask = fullMask;
        data_fill(O.io_mem_acquire_bits_data, 0);
      } else {
        O.io_mem_acquire_bits_opcode = opcode;
        O.io_mem_acquire_bits_param = param;
        O.io_mem_acquire_bits_size = size;
        O.io_mem_acquire_bits_source = mmioSource;
        O.io_mem_acquire_bits_address = q.addr & AMASK;
        O.io_mem_acquire_bits_mask = mask;
        data_fill(O.io_mem_acquire_bits_data, q.data);  // Fill(beatWords, data)
      }
      initBeats = (aw[N] && !(opcode & 4)) ? ((~((((1ull << lgMaxTransferBits()) - 1) << size) >> rowOffBits)) & beatCtrMask) : 0;
    }

    // --- grant routing
    const unsigned gsrc = I.io_mem_grant_bits_source;
    const bool ghas = I.io_mem_grant_bits_opcode & 1;
    bool lbw_taken = false;
    for (int i = 0; i < N; i++) {
      Mshr& s = m[i];
      s.grant_valid = I.io_mem_grant_valid && gsrc == (unsigned)i;
      s.grant_hasdata = ghas;
      s.lbw_valid = false; s.grant_ready = false;
      if (s.state == s_refill_resp) {
        if (ghas) { s.lbw_valid = s.grant_valid; s.grant_ready = !lbw_taken; }
        else s.grant_ready = true;
      }
      lbw_taken |= s.lbw_valid;
      s.grant_fire = s.grant_valid && s.grant_ready;
      unsigned beats1 = ghas ? ((((1u << (I.io_mem_grant_bits_size & 15)) - 1) & ((1u << lgMaxTransferBits()) - 1)) >> rowOffBits) : 0;
      bool last = s.gcounter == 1 || beats1 == 0;
      s.refill_done = last && s.grant_fire;
      s.lbw_off = (beats1 & ~(s.gcounter - 1)) & (cacheDataBeats - 1);
      s.gbeats1 = beats1;
    }
    lbw_out_valid = lbw_taken;
    {
      int wi = N - 1;
      for (int i = 0; i < N; i++) if (m[i].lbw_valid) { wi = i; break; }
      lbw_addr = wi * cacheDataBeats + m[wi].lbw_off;
    }

    // --- lb_read arbiter + resp arbiter + MSHR drain
    const bool lbr_out_ready = !lbw_out_valid;
    const bool respq_enq_ready = !respq.full();
    {
      bool any = false;
      int ri = N - 1;
      for (int i = 0; i < N; i++) {
        Mshr& s = m[i];
        s.lbr_valid = false; s.lbr_off = 0; s.drain_load = false;
        const Req& h = s.rpq.head();
        uint64_t hcmd = h.u[U_mem_cmd];
        if (s.state == s_drain_rpq_loads) {
          s.drain_load = isRead(hcmd) && !isWrite(hcmd) && hcmd != 6;
          s.lbr_valid = s.deq_valid && s.drain_load;
          s.lbr_off = (h.addr >> rowOffBits) & (cacheDataBeats - 1);
        } else if (s.state == s_commit_line) {
          s.lbr_valid = true;
          s.lbr_off = s.refill_ctr;
        }
        s.lbr_ready = lbr_out_ready && !any;
        if (s.lbr_valid && !any) ri = i;
        any |= s.lbr_valid;
      }
      lbr_out_valid = any;
      unsigned addr = ri * cacheDataBeats + m[ri].lbr_off;
      if (lbw_out_valid || !lbr_out_valid) lb_read_data.fill(0);
      else lb_read_data = lb[addr];
    }
    {
      bool any = false;
      for (int i = 0; i < N; i++) {
        Mshr& s = m[i];
        s.lbr_fire = s.lbr_valid && s.lbr_ready;
        s.resp_valid = (s.state == s_drain_rpq_loads) && s.deq_valid && s.lbr_fire && s.drain_load;
        s.resp_ready = respq_enq_ready && !any;
        any |= s.resp_valid;
      }
      mmio_resp_valid = io.state == 3 && isRead(io.req.u[U_mem_cmd]);
      mmio_resp_ready = respq_enq_ready && !any;
      resp_arb_valid = any || mmio_resp_valid;
      if (resp_arb_valid) {
        if (any) {
          int si = 0;
          while (!m[si].resp_valid) si++;
          const Req& h = m[si].rpq.head();
          resp_arb_bits = h;
          resp_arb_bits.u[U_br_mask] = h.u[U_br_mask] & ~resolve;
          uint64_t word = lb_read_data[(h.addr >> 3) & (rowWords - 1)];
          resp_arb_bits.data = loadgen(h.u[U_mem_size], h.u[U_mem_signed], h.addr, word);
        } else {
          resp_arb_bits = io.req;
          resp_arb_bits.data = loadgen(io.req.u[U_mem_size], io.req.u[U_mem_signed], io.req.addr, io.grant_word);
        }
      }
    }
    for (int i = 0; i < N; i++) {
      Mshr& s = m[i];
      s.deq_ready = false;
      if (s.state == s_drain_rpq_loads) s.deq_ready = s.resp_ready && s.lbr_ready && s.drain_load;
    }

    // --- refill arbiter
    {
      bool any = false; int si = N - 1;
      for (int i = 0; i < N; i++) {
        Mshr& s = m[i];
        s.refill_valid = s.state == s_commit_line && s.lbr_fire;
        s.refill_ready = I.io_refill_ready && !any;
        if (s.refill_valid && !any) si = i;
        any |= s.refill_valid;
      }
      const Mshr& s = m[si];
      O.io_refill_valid = any;
      O.io_refill_bits_way_en = s.req.way_en;
      O.io_refill_bits_addr = ((s.req.addr & ~(uint64_t)(cacheBlockBytes - 1)) | (s.refill_ctr << rowOffBits)) &
                              ((1u << untagBits) - 1);
      data_set(O.io_refill_bits_data, lb_read_data);
    }

    // --- meta read
    {
      bool any = false; int si = N - 1;
      for (int i = 0; i < N; i++) {
        Mshr& s = m[i];
        s.mr_valid = s.state == s_meta_read &&
                     (!I.io_prober_state_valid || !s.grantack_valid ||
                      ((I.io_prober_state_bits >> blockOffBits) & (nSets - 1)) != s.idx());
        s.mr_ready = I.io_meta_read_ready && !any;
        if (s.mr_valid && !any) si = i;
        any |= s.mr_valid;
      }
      const Mshr& s = m[si];
      O.io_meta_read_valid = any;
      O.io_meta_read_bits_idx = s.idx();
      O.io_meta_read_bits_way_en = s.req.way_en;
      O.io_meta_read_bits_tag = s.tag() & ((1ull << tagBits) - 1);
    }
    // --- meta write
    {
      bool any = false; int si = N - 1;
      for (int i = 0; i < N; i++) {
        Mshr& s = m[i];
        s.mw_valid = s.state == s_meta_clear || s.state == s_meta_write_req;
        s.mw_ready = I.io_meta_write_ready && !any;
        if (s.mw_valid && !any) si = i;
        any |= s.mw_valid;
      }
      const Mshr& s = m[si];
      O.io_meta_write_valid = any;
      O.io_meta_write_bits_idx = s.idx();
      O.io_meta_write_bits_way_en = s.req.way_en;
      O.io_meta_write_bits_data_coh_state = s.state == s_meta_clear ? 0 : s.new_coh;
      O.io_meta_write_bits_data_tag = s.tag() & ((1ull << tagBits) - 1);
    }
    // --- wb req
    {
      bool any = false; int si = N - 1;
      for (int i = 0; i < N; i++) {
        Mshr& s = m[i];
        s.wb_valid = s.state == s_wb_req;
        s.wb_ready = I.io_wb_req_ready && !any;
        if (s.wb_valid && !any) si = i;
        any |= s.wb_valid;
      }
      const Mshr& s = m[si];
      O.io_wb_req_valid = any;
      O.io_wb_req_bits_tag = s.req.old_tag;
      O.io_wb_req_bits_idx = s.idx();
      O.io_wb_req_bits_param = shrinkParamToN(s.req.old_coh);
      O.io_wb_req_bits_way_en = s.req.way_en;
      O.io_wb_req_bits_voluntary = 1;  // every wb arbiter input drives voluntary = true
    }
    // --- replay
    {
      bool any = false; int si = N - 1;
      for (int i = 0; i < N; i++) {
        Mshr& s = m[i];
        s.rp_valid = s.state == s_drain_rpq && s.deq_valid;
        s.rp_ready = I.io_replay_ready && !any;
        if (s.state == s_drain_rpq) s.deq_ready = s.rp_ready;
        if (s.rp_valid && !any) si = i;
        any |= s.rp_valid;
      }
      const Mshr& s = m[si];
      const Req& h = s.rpq.head();
      replay_valid = any;
      O.io_replay_valid = replay_valid;
#define X(f) O.io_replay_bits_uop_##f = h.u[U_##f];
      MSHR_UOP_FIELDS(X)
#undef X
      O.io_replay_bits_uop_br_mask = h.u[U_br_mask] & ~resolve;
      O.io_replay_bits_addr = (s.req.addr & ~(uint64_t)(cacheBlockBytes - 1)) | (h.addr & (cacheBlockBytes - 1));
      O.io_replay_bits_is_hella = h.is_hella;
      O.io_replay_bits_way_en = s.req.way_en;
      rp_sdq_id = h.sdq_id;
      O.io_replay_bits_data = rp_sdq_id < (unsigned)nSDQ ? sdq[rp_sdq_id] : 0;
      free_sdq = I.io_replay_ready && replay_valid && isWrite(h.u[U_mem_cmd]);
    }

    // --- mem finish arbiter (TLArbiter.lowest)
    {
      bool any = false, v = false;
      unsigned sink = 0;
      for (int i = 0; i < N; i++) {
        Mshr& s = m[i];
        s.fin_valid = s.state == s_mem_finish_1 && s.grantack_valid;
        fwin[i] = !any && s.fin_valid;
        any |= s.fin_valid;
      }
      for (int i = 0; i < N; i++) {
        fin_mux[i] = fBeats ? fState[i] : fwin[i];
        if (fBeats) v |= fState[i] && m[i].fin_valid;
        m[i].fin_ready = I.io_mem_finish_ready && fin_mux[i];
        if (fin_mux[i]) sink |= m[i].grantack_sink;
      }
      fin_out_valid = fBeats ? v : any;
      O.io_mem_finish_valid = fin_out_valid;
      O.io_mem_finish_bits_sink = sink;
    }

    O.io_mem_grant_ready = gsrc == mmioSource || (gsrc < (unsigned)N && m[gsrc].grant_ready);

    // --- respq output
    {
      const Req& h = respq.head();
      O.io_resp_valid = respq.deq_valid(mispred, flush);
      O.io_resp_bits_uop_br_mask = h.u[U_br_mask] & ~resolve;
      O.io_resp_bits_uop_ldq_idx = h.u[U_ldq_idx];
      O.io_resp_bits_uop_stq_idx = h.u[U_stq_idx];
      O.io_resp_bits_uop_is_amo = h.u[U_is_amo];
      O.io_resp_bits_uop_uses_ldq = h.u[U_uses_ldq];
      O.io_resp_bits_uop_uses_stq = h.u[U_uses_stq];
      O.io_resp_bits_data = h.data;
      O.io_resp_bits_is_hella = h.is_hella;
    }

    // --- prefetcher
#if MSHR_ENABLE_PREFETCHING
    O.io_prefetch_valid = pf_valid && pf_avail_r;
    O.io_prefetch_bits_addr = pf_addr;
    O.io_prefetch_bits_uop_mem_cmd = pf_cmd;
#endif

    {
      bool fence = mmio_rdy, probe = true, rif = false;
      for (int i = 0; i < N; i++) {
        fence &= m[i].pri_rdy;
        rif |= refill_active(m[i]);
        if (!probe_rdy(m[i]))
          for (int w = 0; w < W; w++) if (idx_m[w][i] && lane[w].is_probe) probe = false;
      }
      O.io_fence_rdy = fence;
      O.io_probe_rdy = probe;
      O.io_refill_in_flight = rif;
    }
  }

  static constexpr int lgMaxTransferBits() { return mshrfile_params::log2c(mshrfile_params::maxTransferBytes); }

  static bool probe_rdy(const Mshr& s) {
    using namespace mshrfile_detail;
    return s.meta_hazard == 0 &&
           (s.state == s_invalid || s.state == s_refill_req || s.state == s_refill_resp || s.state == s_drain_rpq_loads ||
            (s.state == s_meta_read && s.grantack_valid));
  }
  static bool refill_active(const Mshr& s) {
    using namespace mshrfile_detail;
    return !(s.state == s_invalid || s.state == s_prefetch || s.state == s_prefetched) && s.has_demand;
  }

  void fill_inreq() {
    using namespace mshrfile_detail;
    auto& I = ports.in;
    switch (req_idx) {
#define F(w, f) inreq.u[U_##f] = I.io_req_##w##_bits_uop_##f;
#define X(w) case w: \
      MSHR_UOP_FIELDS_A(F, w) \
      inreq.addr = I.io_req_##w##_bits_addr; inreq.data = I.io_req_##w##_bits_data; \
      inreq.is_hella = I.io_req_##w##_bits_is_hella; inreq.tag_match = I.io_req_##w##_bits_tag_match; \
      inreq.old_coh = I.io_req_##w##_bits_old_meta_coh_state; inreq.old_tag = I.io_req_##w##_bits_old_meta_tag; \
      inreq.way_en = I.io_req_##w##_bits_way_en; break;
      MSHR_FOR_LANES(X)
#undef X
#undef F
    }
    inreq.sdq_id = sdq_alloc_id;
  }

  void handle_pri_req(Mshr& s, unsigned& ns, unsigned& ncoh, Req& nreq, bool& nwb) {
    using namespace mshrfile_detail;
    s.grantack_valid = false;
    s.refill_ctr = 0;
    nreq = inreq;
    unsigned oc = inreq.old_coh;
    nwb = oc == 3;
    if (inreq.tag_match) {
      unsigned v;
      bool hit = growStarter(inreq.u[U_mem_cmd], oc, &v);
      if (hit) { ncoh = v; ns = s_drain_rpq; }
      else { ncoh = oc; ns = s_refill_req; }
    } else { ncoh = 0; ns = s_refill_req; }
  }

  void latch() override {
    using namespace mshrfile_detail;
    auto& I = ports.in;
    const bool rst = I.reset;
    const uint64_t resolve = I.io_brupdate_b1_resolve_mask, mispred = I.io_brupdate_b1_mispredict_mask;
    const bool flush = I.io_exception;

    bool any_fire = mmio_fire;
    for (int i = 0; i < N; i++) any_fire |= m[i].pri_fire || m[i].sec_fire;
    if (any_fire || sdq_enq) fill_inreq();
    if (sdq_enq) sdq[sdq_alloc_id] = inreq.data;
    if (lbw_out_valid) {
      const auto& gd = I.io_mem_grant_bits_data;
      for (int k = 0; k < rowWords; k++) lb[lbw_addr][k] = data_word(gd, k);
    }

    // AgePriorityEncoder(pri_rdy, mshr_head)
    unsigned new_alloc = N - 1;
    {
      bool found = false;
      for (int i = mshr_head; i < N && !found; i++) if (m[i].pri_rdy) { new_alloc = i; found = true; }
      for (int i = 0; i < N && !found; i++) if (m[i].pri_rdy) { new_alloc = i; found = true; }
    }

    // prefetcher commit inputs (RegNext of Mux1H(commit_vals, ...))
    bool commit_any = false; uint64_t commit_addr = 0; unsigned commit_coh = 0;

    for (int i = 0; i < N; i++) {
      Mshr& s = m[i];
      const Req& h = s.rpq.head();
      const bool enq_fire = s.enq_valid && !s.rpq.full();
      const bool mw_fire = s.mw_valid && s.mw_ready;
      unsigned ns = s.state;
      bool hd = s.has_demand;
      if (s.state == s_invalid || s.state == s_prefetch) hd = false;
      if (enq_fire) hd = true;
      unsigned mh = s.meta_hazard;
      if (mh != 0) mh = (mh + 1) & 3;
      if (mw_fire) mh = 1;
      unsigned ncoh = s.new_coh;
      Req nreq = s.req;
      bool nwb = s.req_needs_wb;
      if (s.sec_fire) {
        nreq.u[U_mem_cmd] = s.dirtier_cmd;
        if (s.hit_again) ncoh = s.dirtier_coh;
      }
      const bool deq_fire = s.deq_ready && s.deq_valid;
      switch (s.state) {
        case s_invalid:
          s.grant_had_data = false;
          if (s.pri_fire) handle_pri_req(s, ns, ncoh, nreq, nwb);
          break;
        case s_refill_req:
          if (s.acq_valid && s.acq_ready) ns = s_refill_resp;
          break;
        case s_refill_resp: {
          bool ghd_old = s.grant_had_data;
          if (s.grant_fire) s.grant_had_data = s.grant_hasdata;
          if (s.refill_done) {
            unsigned gop = I.io_mem_grant_bits_opcode;
            s.grantack_valid = gop == 4 || gop == 5;
            s.grantack_sink = I.io_mem_grant_bits_sink;
            ns = ghd_old ? s_drain_rpq_loads : s_drain_rpq;
            s.commit_line = false;
            ncoh = growFinisher(s.req.u[U_mem_cmd], I.io_mem_grant_bits_param);
          }
          break;
        }
        case s_drain_rpq_loads:
          if (deq_fire) s.commit_line = true;
          else if (s.rpq.empty() && !s.commit_line) {
            if (!enq_fire) { ns = s_mem_finish_1; s.finish_to_prefetch = enablePrefetching; }
          } else if (s.rpq.empty() || (s.deq_valid && !s.drain_load)) {
            ns = s_meta_read;
            commit_any = true;
            commit_addr |= s.req.addr;
            commit_coh |= growFinisher(s.req.u[U_mem_cmd], I.io_mem_grant_bits_param);
          }
          break;
        case s_meta_read:
          if (s.mr_valid && s.mr_ready) ns = s_meta_resp_1;
          break;
        case s_meta_resp_1: ns = s_meta_resp_2; break;
        case s_meta_resp_2:
          ns = !I.io_meta_resp_valid ? s_meta_read : (I.io_meta_resp_bits_coh_state == 3 ? s_meta_clear : s_commit_line);
          break;
        case s_meta_clear:
          if (mw_fire) ns = s_wb_req;
          break;
        case s_wb_req:
          if (s.wb_valid && s.wb_ready) ns = s_wb_resp;
          break;
        case s_wb_resp:
          if (I.io_wb_resp) ns = s_commit_line;
          break;
        case s_commit_line:
          if (s.refill_valid && s.refill_ready) {
            if (s.refill_ctr == (unsigned)cacheDataBeats - 1) ns = s_drain_rpq;
            s.refill_ctr = (s.refill_ctr + 1) & (cacheDataBeats - 1);
          }
          break;
        case s_drain_rpq:
          if (s.rp_valid && s.rp_ready && isWrite(h.u[U_mem_cmd])) {
            unsigned v;
            growStarter(h.u[U_mem_cmd], s.new_coh, &v);
            ncoh = v;
          }
          if (s.rpq.empty() && !s.enq_valid) ns = s_meta_write_req;
          break;
        case s_meta_write_req:
          if (mw_fire) { ns = s_mem_finish_1; s.finish_to_prefetch = false; }
          break;
        case s_mem_finish_1:
          if ((s.fin_valid && s.fin_ready) || !s.grantack_valid) { s.grantack_valid = false; ns = s_mem_finish_2; }
          break;
        case s_mem_finish_2:
          ns = s.finish_to_prefetch ? s_prefetch : s_invalid;
          break;
        case s_prefetch:
          if ((s.sec_val && !s.sec_rdy) || s.clear_prefetch) ns = s_invalid;
          else if (s.sec_fire) {
            unsigned v;
            if (growStarter(inreq.u[U_mem_cmd], s.new_coh, &v)) { ncoh = v; ns = s_meta_read; }
            else { ncoh = 0; ns = s_refill_req; }
          } else if (s.pri_fire) {
            s.grant_had_data = false;
            handle_pri_req(s, ns, ncoh, nreq, nwb);
          }
          break;
        default: break;
      }
      unsigned gc = s.gcounter;
      if (s.grant_fire) gc = (gc == 0) ? s.gbeats1 : ((gc - 1) & beatCtrMask);

      s.rpq.latch(enq_fire, &inreq, s.deq_ready, resolve, mispred, flush);

      s.req = nreq;
      s.state = ns; s.has_demand = hd; s.meta_hazard = mh; s.new_coh = ncoh; s.req_needs_wb = nwb; s.gcounter = gc;
      if (rst) {
        s.state = 0; s.req_needs_wb = false; s.new_coh = 0; s.has_demand = false; s.meta_hazard = 0; s.gcounter = 0;
        s.rpq.reset_regs();
      }
    }

    // IOMSHR
    {
      unsigned ns = io.state;
      if (mmio_fire) { io.req = inreq; ns = 1; }
      if (io.state == 1 && mmio_acq_ready) ns = 2;
      if (io.state == 2 && I.io_mem_grant_valid && I.io_mem_grant_bits_source == mmioSource) {
        ns = 3;
        if (isRead(io.req.u[U_mem_cmd]))
          io.grant_word = data_word(I.io_mem_grant_bits_data, (io.req.addr >> 3) & (rowWords - 1));
      }
      if (io.state == 3) {
        bool send = isRead(io.req.u[U_mem_cmd]);
        if (!send || (mmio_resp_valid && mmio_resp_ready)) ns = 0;
      }
      io.state = rst ? 0 : ns;
    }

    respq.latch(resp_arb_valid && !respq.full(), &resp_arb_bits, I.io_resp_ready, resolve, mispred, flush);
    if (rst) respq.reset_regs();

    if (replay_valid || sdq_enq) {
      uint32_t clr = (rp_sdq_id < (unsigned)nSDQ ? (1u << rp_sdq_id) : 0) & (free_sdq ? SDQ_MASK : 0);
      uint32_t inv = ~sdq_val & SDQ_MASK;
      uint32_t set = sdq_enq ? (inv & (~inv + 1)) : 0;
      sdq_val = ((sdq_val & ~clr) | set) & SDQ_MASK;
    }
    if (pri_rdy && pri_val) mshr_head = (mshr_head + 1) % N;
    alloc_idx = new_alloc;

    // NLPrefetcher
    if (enablePrefetching) {
      const uint64_t naddr = (pf_addr_r + cacheBlockBytes) & ((1ull << coreMaxAddrBits) - 1);
      if (pf_reqval_r && addrCacheable(naddr)) {
        pf_valid = true; pf_addr = naddr; pf_cmd = pf_coh_r >= 2 ? 3 : 2;  // M_PFW : M_PFR
      }
#if MSHR_ENABLE_PREFETCHING
      else if (pf_valid && pf_avail_r && I.io_prefetch_ready) {
        pf_valid = false;
      }
#endif
      if (rst) pf_valid = false;
    }
    pf_avail_r = pri_rdy;
    pf_reqval_r = commit_any;
    pf_addr_r = commit_addr;
    pf_coh_r = commit_coh;

    {
      unsigned nb = (acq_idle && I.io_mem_acquire_ready) ? initBeats : ((beatsLeft - (acq_out_fire ? 1 : 0)) & beatCtrMask);
      if (acq_idle) for (int i = 0; i <= N; i++) aState[i] = aw[i];
      beatsLeft = nb;
      bool fr = I.io_mem_finish_ready;
      bool ffire = fr && fin_out_valid;
      bool nfb = (!(!fBeats && fr)) && (((fBeats ? 1 : 0) - (ffire ? 1 : 0)) & 1);
      if (!fBeats) for (int i = 0; i < N; i++) fState[i] = fwin[i];
      fBeats = nfb;
    }
    if (rst) {
      sdq_val = 0; mshr_head = 0; beatsLeft = 0;
      for (auto& s : aState) s = false;
      fBeats = false;
      for (auto& s : fState) s = false;
    }
  }
};

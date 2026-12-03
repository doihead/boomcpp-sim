#pragma once
#pragma GCC optimize ("O3")
#include "kernel/module.hh"
#include "BoomNonBlockingDCache_ports.hh"
#include "params.hh"
#include "dc_util.hh"
#include <cstring>
#include <type_traits>

namespace dcm {
using namespace dcu;
using namespace dcp;
static const u64 MADDR = (1ull << paddrBits) - 1;                         // TL address
static const u64 MCORE = (1ull << coreMaxAddrBits) - 1;                   // core address
static const u64 MTAG = (1ull << tagBits) - 1;                            // metadata tag
static const u64 MRTAG = (1ull << (coreMaxAddrBits - untagBits)) - 1;     // req.addr >> untagBits
static const u64 MLINE = (1ull << (coreMaxAddrBits - blockOffBits)) - 1;  // lrsc_addr
static const u64 MUNTAG = (1ull << untagBits) - 1;
static inline u64 idxOf(u64 a) { return (a >> blockOffBits) & (nSets - 1); }

struct Row { u64 w[rowWords]; };
// TileLink data ports are a scalar for 64-bit beats and a word array for wider ones
template <size_t N> static inline uint64_t& dword(uint64_t (&a)[N], u64 k) { return a[k]; }
template <size_t N> static inline const uint64_t& dword(const uint64_t (&a)[N], u64 k) { return a[k]; }
static inline uint64_t& dword(uint64_t& a, u64) { return a; }
static inline const uint64_t& dword(const uint64_t& a, u64) { return a; }
template <class D> static inline Row rowFromBeat(const D& d) { Row r; for (int k = 0; k < rowWords; k++) r.w[k] = dword(d, k); return r; }

struct Uop {
  uint32_t br_mask = 0; uint8_t ldq_idx = 0, stq_idx = 0, mem_cmd = 0, mem_size = 0;
  bool mem_signed = 0, is_amo = 0, uses_ldq = 0, uses_stq = 0;
};
struct Req {
  Uop uop; u64 addr = 0, data = 0; bool is_hella = 0;
};
struct ReqI : Req {
  bool tag_match = 0; uint8_t old_coh = 0, sdq_id = 0; uint32_t way_en = 0; uint32_t old_tag = 0;
};
struct Resp { Uop uop; u64 data = 0; bool is_hella = 0; };

// Branch killable queue (flow = false, flush_fn = uses_ldq); entry valids kept as a bitmask
template <class T, int N>
struct BKQ {
  T ram[N]; u64 bm[N]; uint32_t vmask = 0;
  u64 enq_ptr = 0, deq_ptr = 0; bool maybe_full = 0;
  void init() { for (int i = 0; i < N; i++) { ram[i] = T(); bm[i] = 0; } vmask = 0; enq_ptr = deq_ptr = 0; maybe_full = 0; nvalid = 0; }
  bool valid(u64 i) const { return (vmask >> i) & 1; }
  bool empty() const { return enq_ptr == deq_ptr && !maybe_full; }
  bool full() const { return enq_ptr == deq_ptr && maybe_full; }
  bool deq_valid(u64 misp, bool flush) const {
    const T &e = ram[deq_ptr];
    return !empty() && valid(deq_ptr) && !(misp & bm[deq_ptr]) && !(flush && e.uop.uses_ldq);
  }
  T deq_bits(u64 resolve) const { T e = ram[deq_ptr]; e.uop.br_mask = bm[deq_ptr] & ~resolve; return e; }
  int nvalid = 0;
  void latch(bool rst, bool do_enq, const T &eb, bool deq_ready, u64 misp, u64 resolve, bool flush) {
    bool emp = empty();
    bool do_deq = !rst && (deq_ready || !valid(deq_ptr)) && !emp;
    if (vmask) {
      uint32_t keep = vmask;
      for (uint32_t t = vmask; t; t &= t - 1) {
        int i = __builtin_ctz(t);
        bool k = (misp & bm[i]) || (flush && ram[i].uop.uses_ldq);
        bm[i] &= ~resolve;
        if (k) keep &= ~(1u << i);
      }
      vmask = keep;
    }
    if (do_enq) { ram[enq_ptr] = eb; vmask |= 1u << enq_ptr; bm[enq_ptr] = eb.uop.br_mask & ~resolve; }
    if (do_deq) vmask &= ~(1u << deq_ptr);
    if (rst) { vmask = 0; nvalid = 0; enq_ptr = deq_ptr = 0; maybe_full = 0; return; }
    nvalid = __builtin_popcount(vmask);
    if (do_enq) enq_ptr = (enq_ptr + 1) % N;
    if (do_deq) deq_ptr = (deq_ptr + 1) % N;
    if (do_enq != do_deq) maybe_full = do_enq;
  }
};

enum { S_INV = 0, S_REFILL_REQ, S_REFILL_RESP, S_DRAIN_LOADS, S_META_READ, S_META_RESP1, S_META_RESP2,
       S_META_CLEAR, S_WB_META_READ, S_WB_REQ, S_WB_RESP, S_COMMIT, S_DRAIN_RPQ, S_META_WRITE,
       S_FIN1, S_FIN2, S_PREFETCHED, S_PREFETCH };
enum { T_REPLAY = 0, T_PROBE, T_WB, T_MSHR_META_READ, T_LSU, T_PREFETCH };

struct MSHR {
  // state
  u64 state = 0; ReqI req; bool req_needs_wb = 0; u64 new_coh = 0;
  bool ga_valid = 0; u64 ga_sink = 0; u64 refill_ctr = 0; bool commit_line = 0, grant_had_data = 0, finish_to_prefetch = 0;
  bool has_demand = 0; u64 meta_hazard = 0; u64 dcnt = 0;
  BKQ<ReqI, nRPQ> rpq;
  // comb outputs
  bool idx_v, way_v; u64 idx_b, tag_b, way_b;
  bool pri_rdy, sec_rdy_full, probe_rdy, refill_active;
  bool mw_v; u64 mw_idx, mw_way, mw_coh, mw_tag;
  bool mr_v; u64 mr_idx, mr_way, mr_tag;
  bool wbr_v; u64 wbr_tag, wbr_idx, wbr_param, wbr_way;
  bool acq_v; u64 acq_param, acq_addr;
  bool fin_v;
  bool rep_v; ReqI rep_b;
  bool lbr_v; u64 lbr_off;
  bool resp_v; Resp resp_b;
  bool refill_v; u64 refill_addr;
  bool drain_load; bool deq_v; ReqI deq_b;
  bool cmd_req_2nd, hit_again; u64 dirtier_coh, dirtier_cmd;
  // idle-output memo (see BoomNonBlockingDCacheModel::mshr_state_outputs): true while the comb outputs of an idle
  // MSHR (state S_INV, empty rpq) are current; cleared by latch_mshr() whenever it writes anything but the hazard counter
  bool ofresh = false;
  bool enq_v, deq_ready, clear_prefetch;
  void init() { state = 0; req = ReqI(); req_needs_wb = 0; new_coh = 0; ga_valid = 0; ga_sink = 0; refill_ctr = 0; ofresh = false;
    commit_line = grant_had_data = finish_to_prefetch = 0; has_demand = 0; meta_hazard = 0; dcnt = 0; rpq.init(); }
  u64 ridx() const { return idxOf(req.addr); }
  u64 rtag() const { return (req.addr >> untagBits) & MRTAG; }
};

struct IOMSHR {
  u64 state = 0; Req req; u64 grant_word = 0;
  void init() { state = 0; req = Req(); grant_word = 0; }
};

struct Meta { u64 tag = 0, coh = 0; };

// per-lane LSU port fields
struct LaneIn {
  const uint64_t *valid, *br_mask, *ldq_idx, *stq_idx, *mem_cmd, *mem_size, *mem_signed, *is_amo, *uses_ldq, *uses_stq,
                 *addr, *data, *is_hella, *s1_kill;
};
struct LaneOut {
  uint64_t *r_valid, *r_ldq, *r_stq, *r_amo, *r_uldq, *r_ustq, *r_data, *r_hella;
  uint64_t *n_valid, *n_ldq, *n_stq, *n_uldq, *n_ustq, *n_hella;
};

// edge.manager.supportsAcquireBSafe(addr, lgCacheBlockBytes): exact address sets of the cacheable managers
static inline bool acquireBSafe(u64 a) {
  return (a >= 0x08000000ull && a < 0x08010000ull) || (a >= 0x80000000ull && a < 0x1080000000ull);
}
// edge.manager.supportsAcquireBFast(addr, lgCacheBlockBytes)
static inline bool acquireBFast(u64 a) {
  return (((a >> 31) & 0x3F) == 0 && ((((a >> 26) & 3) ^ 2) == 0) && ((a >> 16) & 1) == 0)
      || ((((a >> 32) & 0x1F) == 0) && ((a >> 31) & 1))
      || ((((a >> 33) & 0xF) == 0) && ((a >> 32) & 1))
      || ((((a >> 34) & 0x7) == 0) && ((a >> 33) & 1))
      || ((((a >> 35) & 0x3) == 0) && ((a >> 34) & 1))
      || ((((a >> 36) & 0x1) == 0) && ((a >> 35) & 1))
      || (((a >> 31) & 0x3F) == 0x20);
}
}

#define DC_LANE_IN(n) dcm::LaneIn{&lsu_src_->io_lsu_req_bits_##n##_valid, &lsu_src_->io_lsu_req_bits_##n##_bits_uop_br_mask, \
  &lsu_src_->io_lsu_req_bits_##n##_bits_uop_ldq_idx, &lsu_src_->io_lsu_req_bits_##n##_bits_uop_stq_idx, \
  &lsu_src_->io_lsu_req_bits_##n##_bits_uop_mem_cmd, &lsu_src_->io_lsu_req_bits_##n##_bits_uop_mem_size, \
  &lsu_src_->io_lsu_req_bits_##n##_bits_uop_mem_signed, &lsu_src_->io_lsu_req_bits_##n##_bits_uop_is_amo, \
  &lsu_src_->io_lsu_req_bits_##n##_bits_uop_uses_ldq, &lsu_src_->io_lsu_req_bits_##n##_bits_uop_uses_stq, \
  &lsu_src_->io_lsu_req_bits_##n##_bits_addr, &lsu_src_->io_lsu_req_bits_##n##_bits_data, \
  &lsu_src_->io_lsu_req_bits_##n##_bits_is_hella, &lsu_src_->io_lsu_s1_kill_##n}
#define DC_LANE_OUT(n) dcm::LaneOut{&ports.out.io_lsu_resp_##n##_valid, &ports.out.io_lsu_resp_##n##_bits_uop_ldq_idx, \
  &ports.out.io_lsu_resp_##n##_bits_uop_stq_idx, &ports.out.io_lsu_resp_##n##_bits_uop_is_amo, \
  &ports.out.io_lsu_resp_##n##_bits_uop_uses_ldq, &ports.out.io_lsu_resp_##n##_bits_uop_uses_stq, \
  &ports.out.io_lsu_resp_##n##_bits_data, &ports.out.io_lsu_resp_##n##_bits_is_hella, \
  &ports.out.io_lsu_nack_##n##_valid, &ports.out.io_lsu_nack_##n##_bits_uop_ldq_idx, \
  &ports.out.io_lsu_nack_##n##_bits_uop_stq_idx, &ports.out.io_lsu_nack_##n##_bits_uop_uses_ldq, \
  &ports.out.io_lsu_nack_##n##_bits_uop_uses_stq, &ports.out.io_lsu_nack_##n##_bits_is_hella}

struct BoomNonBlockingDCacheModel : boomcpp::Module<BoomNonBlockingDCachePorts> {
  typedef dcm::u64 u64;
  typedef dcm::Req Req; typedef dcm::ReqI ReqI; typedef dcm::Uop Uop; typedef dcm::Resp Resp; typedef dcm::Row Row;
  static constexpr int L = dcp::memWidth, NW = dcp::nWays, NM = dcp::nMSHRs;
  static constexpr int RC = dcp::refillCycles, NB = dcp::cacheDataBeats;
  // Input aliasing (modules/tile/gen/split_wiring.py ALIAS, iteration 49): the LSU-fed input range (io_lsu_req_valid ..
  // io_lsu_force_order, bytes [136, 1544) of ports.in) is read through lsu_src_, which the tile points at the LSU's output
  // struct shifted so that the same offsets land on its io_dmem_* words; the tile's copy of the range disappears.  Nothing
  // in this model writes the range; pre_snapshot() refreshes ports.in from the alias before a record is packed.
  using In = decltype(BoomNonBlockingDCachePorts::in);
  static constexpr size_t LSU_RNG_OFF = offsetof(BoomNonBlockingDCachePorts, in.io_lsu_req_valid) - offsetof(BoomNonBlockingDCachePorts, in);
  static constexpr size_t LSU_RNG_LEN = offsetof(BoomNonBlockingDCachePorts, in.io_lsu_force_order) + 8 - offsetof(BoomNonBlockingDCachePorts, in.io_lsu_req_valid);
  const In* lsu_src_ = &ports.in;
#define LI (*lsu_src_)
  void alias_in_lsu(const void* base, size_t doff, size_t n) {
    if (doff != LSU_RNG_OFF || n != LSU_RNG_LEN) { fprintf(stderr, "dcache alias_in_lsu: range mismatch (%zu, %zu)\n", doff, n); abort(); }
    lsu_src_ = static_cast<const In*>(base);
  }
  void pre_snapshot() {
    if (lsu_src_ != &ports.in) std::memcpy(reinterpret_cast<char*>(&ports.in) + LSU_RNG_OFF, reinterpret_cast<const char*>(lsu_src_) + LSU_RNG_OFF, LSU_RNG_LEN);
  }
  dcm::LaneIn lin[L]; dcm::LaneOut lout[L];
  // ---------------- state ----------------
  dcm::Meta meta[dcp::nSets][NW];
  Row data[NW][dcp::nSets * RC];
  u64 meta_rst_cnt;
  // s1 view of meta read: meta[mresp_row[w]][k] if mresp_v else 0 (meta is only written in latch() before this is set)
  bool mresp_v; uint16_t mresp_row[L];
  const dcm::Meta &meta_resp_at(int w, int k) const { static const dcm::Meta z{}; return mresp_v ? meta[mresp_row[w]][k] : z; }
  uint16_t ra[L][NW]; Row d2m[L];   // data SRAM latched read row; d2m = OR of data.io.resp over the s2 tag-match ways
  u64 lfsr;
  // pipeline
  Req s1_req[L]; bool s1_valid[L], s1_send[L]; u64 s1_type, s1_mshr_way, s1_replay_way, s1_wb_way;
  Req s2_req[L]; u64 s2_type; bool s2_valid[L]; u64 s2_tmw[L]; u64 s2_hs[L]; dcm::Meta s2_rm[L]; bool s2_wb_idx_match[L];
  // s2_hs: OR of coh over the s2_tmw ways, s2_rm: meta of the s2_repl_way (both from the s1 meta read)
  u64 lrsc_count, lrsc_addr; u64 s2_repl_way;
  bool s2_nack_hit[L], s2_send_REG[L];
  u64 s3_addr, s3_data; bool s3_valid; u64 s4_addr, s4_data; bool s4_valid; u64 s5_addr, s5_data; bool s5_valid; u64 s3_way;
  u64 c_beatsLeft; bool c_state0, c_state1; u64 rel_counter;
  // wb unit
  u64 wb_state; u64 wb_tag, wb_idx, wb_param, wb_way; bool wb_vol; bool wb_r1f, wb_r2f; u64 wb_r1c, wb_r2c, wb_cnt; Row wb_buf[RC]; bool wb_acked;
  // prober
  u64 pr_state; u64 pr_param, pr_size, pr_source, pr_addr; u64 pr_way; u64 pr_old_coh;
  // mshr file
  dcm::MSHR m[NM]; dcm::IOMSHR io;
  u64 sdq_val; u64 sdq[1 << dcp::log2c(dcp::nSDQ)]; Row lb[dcp::nLBEntries * NB]; u64 mshr_head, alloc_idx;
  dcm::BKQ<Resp, dcp::nRespQ> respq;
  // NL prefetcher
  bool pf_valid; u64 pf_addr, pf_cmd;
  bool pf_avail_REG, pf_req_val_REG; u64 pf_req_addr_REG, pf_req_coh_REG;

  // ---------------- comb temporaries ----------------
  bool rst_meta, mw_valid; u64 mw_idx, mw_way, mw_coh, mw_tag;
  bool mr_ready, replay_fire, prober_fire, wb_fire, mshr_mr_fire, lsu_fire, pf_fire, mr_valid; u64 mr_idx[L];
  bool rep_valid; ReqI rep_bits; int rep_sel; u64 rep_data;
  bool mmr_valid; u64 mmr_idx, mmr_way, mmr_tag; int mmr_sel;
  bool pr_wb_rdy, mshr_probe_rdy;
  // s2
  u64 hit_state[L]; bool s2_hit[L], s2_nack[L], s2_send_resp[L], s2_send_nack[L], s2_tag_perm[L], s2_lrsc_match[L];
  bool s2_store_failed, s2_sc, s2_lr, s2_sc_fail;
  bool mreq_valid[L], mreq_ready[L], mreq_fire[L]; ReqI mreq[L]; int req_idx; bool req_is_probe[L]; bool cache_resp_valid[L]; u64 amo_lhs;
  bool cacheable, sdq_rdy, sec_rdy_any, pri_val, sdq_enq, any_fire;
  bool tagm[L], idx_match[L];
  // per-MSHR bitmasks (bit i = MSHR i), iteration 62: act_m = MSHRs that are not idle (state != S_INV or a non-empty
  // rpq; exactly the MSHRs whose comb outputs mshr_state_outputs() derives from a non-idle state), idxm_m[w] = index
  // matches of lane w (idx_v is false for idle MSHRs), secv_m = sec_val, priv_m = pri_v, enqv_m = enq_v
  uint32_t act_m, idxm_m[L], secv_m, priv_m, enqv_m;
  bool sec_val(int i) const { return (secv_m >> i) & 1; }
  bool pri_v(int i) const { return (priv_m >> i) & 1; }
  template <class F> static void for_act(uint32_t mk, F&& f) { for (uint32_t t = mk; t; t &= t - 1) f(__builtin_ctz(t)); }
  u64 sdq_alloc_id;
  bool block_hit[L], secondary_miss[L];
  // mshr file misc
  bool lbw_valid; int lbw_sel; u64 lbw_addr; bool lbr_fire; Row lb_rdata; int lbr_sel;
  bool resp_arb_valid; Resp resp_arb_bits; bool respq_enq_ready; bool mresp_valid; Resp mresp_bits;
  bool a_valid; int a_sel; bool e_valid;
  int gfire_i;   // the MSHR whose grant fires this cycle (g_fire), -1 if none
  bool mmio_req_fire;
  bool wbreq_valid; int wbreq_sel; bool wb_req_fire; u64 wbq_tag, wbq_idx, wbq_param, wbq_way; bool wbq_vol;
  bool replay_ready;
  bool d_ready, wb_grant;
  bool wb_rel_v, pr_rep_v, c_valid, ms0, ms1, c_fire, idle; bool wb_rel_ready, pr_rep_ready;
  bool lrel_wb_fire, lrel_pr_fire;
  bool refill_valid; int refill_sel; u64 refill_addr, refill_way; bool refill_ready;
  bool dw_valid, dw_refill; u64 dw_addr, dw_way; Row dw_data;
  bool dr_valid[L]; u64 dr_addr[L], dr_way[L];
  bool pr_is_dirty; u64 pr_report, pr_newcoh;
  bool mshr_meta_write_fire[NM];
  Row s2dm0_; u64 c_beats1; bool pr_mw_fire_, wb_mr_v_; u64 pr_idx_; bool lrsc_valid_, wb_req_ready_; u64 wb_way_old_;
  bool meta_resp_valid_; u64 meta_resp_coh_; bool wb_resp_flag = false;

  void init() override {
    const dcm::LaneIn ti[] = {DC_LANE_IN(0)
#if DCP_MEM_WIDTH > 1
      , DC_LANE_IN(1)
#endif
    };
    const dcm::LaneOut to[] = {DC_LANE_OUT(0)
#if DCP_MEM_WIDTH > 1
      , DC_LANE_OUT(1)
#endif
    };
    static_assert(std::extent<decltype(ti)>::value == L && std::extent<decltype(to)>::value == L, "lane port tables");
    for (int w = 0; w < L; w++) { lin[w] = ti[w]; lout[w] = to[w]; }
    memset(meta, 0, sizeof(meta)); memset(data, 0, sizeof(data)); meta_rst_cnt = 0;
    mresp_v = false; memset(mresp_row, 0, sizeof(mresp_row)); memset(ra, 0, sizeof(ra)); memset(d2m, 0, sizeof(d2m));
    lfsr = 0;
    for (int w = 0; w < L; w++) {
      s1_req[w] = Req(); s1_valid[w] = s1_send[w] = 0; s2_req[w] = Req(); s2_valid[w] = 0; s2_tmw[w] = 0;
      s2_wb_idx_match[w] = 0; s2_nack_hit[w] = s2_send_REG[w] = 0;
    }
    s1_type = s1_mshr_way = s1_replay_way = s1_wb_way = 0; s2_type = 0;
    memset(s2_hs, 0, sizeof(s2_hs)); memset(s2_rm, 0, sizeof(s2_rm));
    lrsc_count = lrsc_addr = 0; s2_repl_way = 0;
    s3_addr = s3_data = 0; s3_valid = 0; s4_addr = s4_data = 0; s4_valid = 0; s5_addr = s5_data = 0; s5_valid = 0; s3_way = 0;
    c_beatsLeft = 0; c_state0 = c_state1 = 0; rel_counter = 0;
    wb_state = 0; wb_tag = wb_idx = wb_param = wb_way = 0; wb_vol = 0; wb_r1f = wb_r2f = 0; wb_r1c = wb_r2c = wb_cnt = 0;
    memset(wb_buf, 0, sizeof(wb_buf)); wb_acked = 0;
    pr_state = 0; pr_param = pr_size = pr_source = pr_addr = 0; pr_way = 0; pr_old_coh = 0;
    for (int i = 0; i < NM; i++) m[i].init();
    io.init();
    sdq_val = 0; memset(sdq, 0, sizeof(sdq)); memset(lb, 0, sizeof(lb)); mshr_head = alloc_idx = 0;
    respq.init();
    pf_valid = 0; pf_addr = pf_cmd = 0; pf_avail_REG = pf_req_val_REG = 0; pf_req_addr_REG = pf_req_coh_REG = 0;
  }

  static bool killed(u64 misp, u64 bm) { return (misp & bm) != 0; }
  static u64 grantBeats1(u64 sz, bool hd) {
    return hd ? ((sz >= (u64)dcp::log2c(dcp::beatBytes) ? ((1ull << sz) >> dcp::log2c(dcp::beatBytes)) - 1 : 0) & 0x1FF) : 0;
  }

  void mshr_req_side(dcm::MSHR &x, const ReqI &rq) {
    using namespace dcu;
    u64 s = x.state;
    if (s == dcm::S_INV || s == dcm::S_META_WRITE || s == dcm::S_FIN1 || s == dcm::S_FIN2 || req_is_probe[0]) { x.sec_rdy_full = false; return; }
    u64 v1, v2;
    bool r1 = growStarter(x.req.uop.mem_cmd, x.new_coh, v1);
    bool r2 = growStarter(rq.uop.mem_cmd, x.new_coh, v2);
    x.cmd_req_2nd = isWriteIntent(rq.uop.mem_cmd) && !isWriteIntent(x.req.uop.mem_cmd);
    x.hit_again = r1 && r2;
    bool dirties = categorize(rq.uop.mem_cmd) == 3;
    x.dirtier_coh = dirties ? v2 : v1;
    x.dirtier_cmd = dirties ? rq.uop.mem_cmd : x.req.uop.mem_cmd;
    x.sec_rdy_full = !x.cmd_req_2nd && !x.rpq.full();
  }

#ifndef BOOMCPP_TRUST_SCHEDULE
  struct IdleOut {
    u64 w[16]; u64 r[2][10];
    bool operator==(const IdleOut& o) const { return memcmp(w, o.w, sizeof w) == 0 && memcmp(r, o.r, sizeof r) == 0; }
  };
  static void pack_reqi(const ReqI& q, u64* r) {
    r[0] = q.uop.br_mask; r[1] = q.uop.ldq_idx | ((u64)q.uop.stq_idx << 8) | ((u64)q.uop.mem_cmd << 16) | ((u64)q.uop.mem_size << 24);
    r[2] = q.uop.mem_signed | ((u64)q.uop.is_amo << 1) | ((u64)q.uop.uses_ldq << 2) | ((u64)q.uop.uses_stq << 3);
    r[3] = q.addr; r[4] = q.data; r[5] = q.is_hella; r[6] = q.tag_match; r[7] = q.old_coh | ((u64)q.sdq_id << 8); r[8] = q.way_en; r[9] = q.old_tag;
  }
  static IdleOut idle_out(const dcm::MSHR& x) {
    IdleOut o{};
    o.w[0] = x.idx_v; o.w[1] = x.way_v; o.w[2] = x.idx_b; o.w[3] = x.tag_b; o.w[4] = x.way_b; o.w[5] = x.pri_rdy; o.w[6] = x.refill_active;
    o.w[7] = x.probe_rdy; o.w[8] = x.mw_v | ((u64)x.mr_v << 1) | ((u64)x.wbr_v << 2) | ((u64)x.acq_v << 3) | ((u64)x.fin_v << 4);
    o.w[9] = x.mr_idx; o.w[10] = x.mr_way; o.w[11] = x.mr_tag; o.w[12] = x.deq_v | ((u64)x.rep_v << 1) | ((u64)x.lbr_v << 2);
    o.w[13] = x.resp_v | ((u64)x.refill_v << 1) | ((u64)x.deq_ready << 2);
    pack_reqi(x.deq_b, o.r[0]); pack_reqi(x.rep_b, o.r[1]);
    return o;
  }
#endif
  void mshr_state_outputs(dcm::MSHR &x, int id, u64 misp, u64 resolve, bool exc) {
    using namespace dcu;
    u64 s = x.state;
    bool last = id == NM - 1;
    if (s == dcm::S_INV && x.rpq.empty()) {
      // idle fast path: every payload below is only consumed under its (false) valid, except the replay bits of the
      // last arbiter input and the meta-read way/idx/tag.  Everything written here is a function of the MSHR's state
      // (req, rpq, meta_hazard) only, except the branch mask of the last MSHR's replay bits (resolve mask): the state
      // is only written by latch_mshr(), which clears ofresh when it changes anything but the hazard counter (the
      // early return there clears it when the counter moves), so with ofresh set the fields already hold these values.
      if (last) { const uint32_t bm = (uint32_t)(x.rpq.bm[x.rpq.deq_ptr] & ~resolve); x.deq_b.uop.br_mask = bm; x.rep_b.uop.br_mask = bm; }
#ifndef BOOMCPP_TRUST_SCHEDULE
      IdleOut before; const bool fresh = x.ofresh; if (fresh) before = idle_out(x);
#else
      if (x.ofresh) return;
#endif
      x.idx_v = false; x.way_v = false; x.idx_b = x.ridx(); x.tag_b = x.rtag(); x.way_b = x.req.way_en;
      x.pri_rdy = true; x.refill_active = false; x.probe_rdy = x.meta_hazard == 0;
      x.mw_v = false; x.mr_v = false; x.wbr_v = false; x.acq_v = false; x.fin_v = false;
      x.mr_idx = x.ridx(); x.mr_way = x.req.way_en; x.mr_tag = x.rtag() & dcm::MTAG;
      x.deq_v = false; x.rep_v = false; x.lbr_v = false;
      // the per-cycle arbitration loops of evaluate() only visit active MSHRs (act_m): the fields they write are false here
      x.resp_v = false; x.refill_v = false; x.deq_ready = false;
      if (last) {
        x.deq_b = x.rpq.deq_bits(resolve);
        x.rep_b = x.deq_b; x.rep_b.way_en = x.req.way_en;
        x.rep_b.addr = ((x.rtag() << dcp::untagBits) | (x.ridx() << dcp::blockOffBits) | (x.deq_b.addr & (dcp::cacheBlockBytes - 1)));
      }
#ifndef BOOMCPP_TRUST_SCHEDULE
      if (fresh && !(before == idle_out(x))) { fprintf(stderr, "dcache: idle MSHR %d output memo stale\n", id); abort(); }
#endif
      x.ofresh = true;
      return;
    }
    x.idx_v = s != dcm::S_INV; x.way_v = !(s == dcm::S_INV || s == dcm::S_PREFETCH);
    x.idx_b = x.ridx(); x.tag_b = x.rtag(); x.way_b = x.req.way_en;
    x.pri_rdy = (s == dcm::S_INV || s == dcm::S_PREFETCH);
    x.refill_active = !(s == dcm::S_INV || s == dcm::S_PREFETCH || s == dcm::S_PREFETCHED) && x.has_demand;
    x.probe_rdy = x.meta_hazard == 0 && (s == dcm::S_INV || s == dcm::S_REFILL_REQ || s == dcm::S_REFILL_RESP || s == dcm::S_DRAIN_LOADS || (s == dcm::S_META_READ && x.ga_valid));
    x.mw_v = (s == dcm::S_META_CLEAR || s == dcm::S_META_WRITE);
    x.mw_idx = x.ridx(); x.mw_way = x.req.way_en; x.mw_tag = x.rtag() & dcm::MTAG;
    if (s == dcm::S_META_CLEAR || s == dcm::S_WB_REQ) { u64 rp, nx; shrink(2, x.req.old_coh, rp, nx); x.mw_coh = (s == dcm::S_META_CLEAR) ? nx : x.new_coh; x.wbr_param = rp; }
    else x.mw_coh = x.new_coh;
    bool pv = pr_state != 0;
    x.mr_v = s == dcm::S_META_READ && (!pv || !x.ga_valid || dcm::idxOf(pr_addr) != x.ridx());
    x.mr_idx = x.ridx(); x.mr_way = x.req.way_en; x.mr_tag = x.rtag() & dcm::MTAG;
    x.wbr_v = s == dcm::S_WB_REQ; x.wbr_tag = x.req.old_tag; x.wbr_idx = x.ridx(); x.wbr_way = x.req.way_en;
    x.acq_v = s == dcm::S_REFILL_REQ;
    if (x.acq_v) { u64 gp; growStarter(x.req.uop.mem_cmd, x.new_coh, gp); x.acq_param = gp; }
    x.acq_addr = (x.req.addr & ~(u64)(dcp::cacheBlockBytes - 1)) & dcm::MADDR;
    x.fin_v = s == dcm::S_FIN1 && x.ga_valid;
    bool dq = s == dcm::S_DRAIN_LOADS || s == dcm::S_DRAIN_RPQ;
    if (dq) {
      x.deq_v = x.rpq.deq_valid(misp, exc);
      x.deq_b = x.rpq.deq_bits(resolve);
      u64 dc = x.deq_b.uop.mem_cmd;
      x.drain_load = isRead(dc) && !isWrite(dc) && dc != 6;
    } else {
      x.deq_v = false;
      if (last) x.deq_b = x.rpq.deq_bits(resolve);
    }
    x.rep_v = s == dcm::S_DRAIN_RPQ && x.deq_v;
    if (dq || last) {
      x.rep_b = x.deq_b; x.rep_b.way_en = x.req.way_en;
      x.rep_b.addr = ((x.rtag() << dcp::untagBits) | (x.ridx() << dcp::blockOffBits) | (x.deq_b.addr & (dcp::cacheBlockBytes - 1)));
    }
    x.lbr_v = (s == dcm::S_COMMIT) || (s == dcm::S_DRAIN_LOADS && x.deq_v && x.drain_load);
    x.lbr_off = (s == dcm::S_COMMIT) ? x.refill_ctr : ((x.deq_b.addr >> dcp::rowOffBits) & (NB - 1));
    x.refill_addr = (((x.req.addr >> dcp::blockOffBits) << dcp::blockOffBits) | (x.refill_ctr << dcp::rowOffBits)) & dcm::MUNTAG;
  }

  // A-channel outputs for arbiter choice `sel` (-1 none, NM the MMIO unit, else the MSHR index); shared by evaluate()
  // and eval_partial(0)
  void write_a_channel(int sel, u64 param, u64 addr) {
    auto& O = ports.out;
    using namespace dcu;
    O.auto_out_a_valid = sel >= 0;
    if (sel >= 0 && sel < NM) {
      O.auto_out_a_bits_opcode = 6; O.auto_out_a_bits_param = param; O.auto_out_a_bits_size = dcp::blockOffBits;
      O.auto_out_a_bits_source = sel; O.auto_out_a_bits_address = addr;
      O.auto_out_a_bits_mask = tlmaskN(0, dcp::blockOffBits, dcp::beatBytes);
      for (int k = 0; k < dcp::beatBits / 64; k++) dcm::dword(O.auto_out_a_bits_data, k) = 0;
    } else if (sel == NM) {
      u64 c = io.req.uop.mem_cmd; u64 op, pa = 0;
      if (isAMO(c)) {
        switch (c) {
          case 4: op = 3; pa = 3; break; case 9: op = 3; pa = 0; break; case 0xA: op = 3; pa = 1; break;
          case 0xB: op = 3; pa = 2; break; case 8: op = 2; pa = 4; break; case 0xC: op = 2; pa = 0; break;
          case 0xD: op = 2; pa = 1; break; case 0xE: op = 2; pa = 2; break; default: op = 2; pa = 3; break;
        }
      } else if (isRead(c)) op = 4; else op = 0;
      O.auto_out_a_bits_opcode = op; O.auto_out_a_bits_param = pa; O.auto_out_a_bits_size = io.req.uop.mem_size;
      O.auto_out_a_bits_source = dcp::mmioSource; O.auto_out_a_bits_address = io.req.addr & dcm::MADDR;
      O.auto_out_a_bits_mask = tlmaskN(io.req.addr, io.req.uop.mem_size, dcp::beatBytes);
      for (int k = 0; k < dcp::beatBits / 64; k++) dcm::dword(O.auto_out_a_bits_data, k) = io.req.data;
    } else {
      O.auto_out_a_bits_opcode = 0; O.auto_out_a_bits_param = 0; O.auto_out_a_bits_size = 0; O.auto_out_a_bits_source = 0;
      O.auto_out_a_bits_address = 0; O.auto_out_a_bits_mask = 0;
      for (int k = 0; k < dcp::beatBits / 64; k++) dcm::dword(O.auto_out_a_bits_data, k) = 0;
    }
  }
  // Partial evaluation for the owner's scheduled pass (modules/tile/model.hh eval_pass): the A-channel outputs the
  // tile glue's xbar arbiter reads (a_valid decides the icache's a_ready), as pure functions of this module's state:
  // the MSHR acquire request (state S_REFILL_REQ, the same terms mshr_state_outputs() derives) and the MMIO unit.
  // Outputs only; evaluate() runs later in the same cycle and rewrites every output (see the LSU's eval_partial).
  //   0: A request (a_valid decides the icache's a_ready in the xbar arbiter), io_lsu_ordered, io_lsu_refill_in_flight
  //   1: io_lsu_perf_acquire / io_lsu_perf_release (from a_ready / c_ready, i.e. after the glue wires)
  //   3: the LSU-request side of evaluate() (eval_request_side), after a full evaluate() with a stale request
  void eval_partial(int which) {
    using namespace dcu;
    const auto& I = ports.in; auto& O = ports.out;
    if (which == 3) { eval_request_side(); return; }
    if (which == 0) {
      int sel = -1; u64 param = 0, addr = 0;
      for (int i = 0; i < NM; i++) if (m[i].state == dcm::S_REFILL_REQ) {
        sel = i; u64 gp; growStarter(m[i].req.uop.mem_cmd, m[i].new_coh, gp); param = gp;
        addr = (m[i].req.addr & ~(u64)(dcp::cacheBlockBytes - 1)) & dcm::MADDR; break;
      }
      if (sel < 0 && io.state == 1) sel = NM;
      a_valid = sel >= 0;
      write_a_channel(sel, param, addr);
      // ordered / refill_in_flight: the terms of evaluate() (pri_rdy / refill_active as mshr_state_outputs derives them)
      bool fence_rdy = io.state == 0;
      for (int i = 0; i < NM; i++) fence_rdy = fence_rdy && (m[i].state == dcm::S_INV || m[i].state == dcm::S_PREFETCH);
      bool any_s12 = false;
      for (int w = 0; w < L; w++) any_s12 = any_s12 || s1_valid[w] || s2_valid[w];
      O.io_lsu_ordered = fence_rdy && !any_s12;
      bool rif = false;
      for (int i = 0; i < NM; i++) rif = rif || (!(m[i].state == dcm::S_INV || m[i].state == dcm::S_PREFETCH || m[i].state == dcm::S_PREFETCHED) && m[i].has_demand);
      O.io_lsu_refill_in_flight = rif;
    } else if (which == 1) {
      O.io_lsu_perf_acquire = I.auto_out_a_ready && a_valid;   // a_valid: set by partial 0 (and by evaluate())
      const bool idle_ = c_beatsLeft == 0;
      const bool wbrv = wb_state == 3 && wb_cnt < (u64)RC, prrv = pr_state == 6;
      const bool m0 = idle_ ? wbrv : c_state0, m1 = idle_ ? (!wbrv && prrv) : c_state1;
      const bool cv = idle_ ? (wbrv || prrv) : ((c_state0 && wbrv) || (c_state1 && prrv));
      const u64 op = (m0 ? (wb_vol ? 7 : 5) : 0) | (m1 ? 4 : 0);
      const u64 cb1 = (op & 1) ? (u64)(dcp::cacheDataBeats - 1) : 0;
      O.io_lsu_perf_release = (rel_counter == 1 || cb1 == 0) && (I.auto_out_c_ready && cv);
    }
  }

  // ---- the LSU-request side of evaluate(): the statements that read the request (io_lsu_req_*), io_lsu_force_order
  // and io_lsu_release_ready.  No output depends on them and only latch() consumes the temporaries they write, so after
  // a full evaluate() with a stale request the owner re-runs just this part with the final one (eval_partial(3)) instead
  // of the whole evaluate(); rs_* are the evaluate() values it needs.
  bool rs_in4r, rs_lsu_ready, rs_pr_mr_v, rs_wb_mr_v, rs_pf_out_v, rs_reqv, rs_wb_lrel_v, rs_pr_lrel_v; u64 rs_pr_idx, rs_wb_daddr;
  void eval_request_side() {
    // (the LSU-fed inputs are read through LI, the alias of the LSU's outputs)
    const bool lsu_v = LI.io_lsu_req_valid;
    const bool in5r = rs_in4r && !lsu_v;
    lsu_fire = rs_lsu_ready && lsu_v;
    pf_fire = in5r && rs_pf_out_v;
    mr_valid = rep_valid || rs_pr_mr_v || rs_wb_mr_v || mmr_valid || lsu_v || rs_pf_out_v;
    mr_idx[0] = rep_valid ? dcm::idxOf(rep_bits.addr) : rs_pr_mr_v ? rs_pr_idx : rs_wb_mr_v ? wb_idx : mmr_valid ? mmr_idx :
                lsu_v ? dcm::idxOf(*lin[0].addr) : dcm::idxOf(pf_addr);
    for (int w = 1; w < L; w++) mr_idx[w] = dcm::idxOf(*lin[w].addr);
    // ---- data read arb (0 replay, 1 wb, 2 lsu); internal requests use lane 0 only
    for (int w = 0; w < L; w++) { dr_valid[w] = false; dr_addr[w] = 0; dr_way[w] = 0; }
    if (rep_valid) { dr_valid[0] = true; dr_addr[0] = rep_bits.addr & dcm::MUNTAG; dr_way[0] = rep_bits.way_en; }
    else if (rs_wb_mr_v) { dr_valid[0] = true; dr_addr[0] = rs_wb_daddr; dr_way[0] = wb_way; }
    else if (lsu_v) for (int w = 0; w < L; w++) { dr_valid[w] = *lin[w].valid; dr_addr[w] = *lin[w].addr & dcm::MUNTAG; dr_way[w] = (1u << NW) - 1; }
    {
      const bool all = LI.io_lsu_force_order && !rs_reqv;
      const uint32_t ixm = idxm_m[req_idx];
      for (uint32_t t = act_m; t; t &= t - 1) {   // clear_prefetch is only read in S_PREFETCH (an active state)
        const int i = __builtin_ctz(t); const bool im = (ixm >> i) & 1;
        m[i].clear_prefetch = all || (rs_reqv && im && cacheable && !tagm[req_idx]) || (req_is_probe[0] && im);
      }
    }
    lrel_wb_fire = rs_wb_lrel_v && LI.io_lsu_release_ready;
    lrel_pr_fire = !rs_wb_lrel_v && rs_pr_lrel_v && LI.io_lsu_release_ready;
  }

  void evaluate() override {
    using namespace dcu;
    auto &I = ports.in; auto &O = ports.out;
    u64 misp = LI.io_lsu_brupdate_b1_mispredict_mask, resolve = LI.io_lsu_brupdate_b1_resolve_mask;
    bool exc = LI.io_lsu_exception;
    // ---- prober state outputs
    {
      bool tm = pr_way != 0;
      u64 rc = tm ? pr_old_coh : 0;
      pr_is_dirty = shrink(pr_param, rc, pr_report, pr_newcoh);
    }
    bool pr_req_ready = pr_state == 0;
    bool pr_mr_v = pr_state == 1;
    bool pr_mw_v = pr_state == 9;
    bool pr_wbq_v = pr_state == 7;
    pr_rep_v = pr_state == 6;
    bool pr_lrel_v = pr_state == 5;
    bool pr_mshr_wb_rdy = !(pr_state == 6 || pr_state == 7 || pr_state == 8 || pr_state == 9 || pr_state == 10);
    u64 pr_idx = dcm::idxOf(pr_addr), pr_tag = (pr_addr >> dcp::untagBits) & dcm::MTAG;
    // ---- wb unit state outputs
    bool wb_idx_v = wb_state != 0;
    bool wb_req_ready = wb_state == 0;
    bool wb_mr_v = wb_state == 1 && wb_cnt < (u64)RC;
    wb_rel_v = wb_state == 3 && wb_cnt < (u64)RC;
    bool wb_lrel_v = wb_state == 2;
    u64 wb_raddr = ((wb_tag << dcp::untagBits) | (wb_idx << dcp::blockOffBits)) & dcm::MADDR;
    u64 wb_daddr = wb_daddr_();
    // ---- mshr state outputs
    act_m = 0;
    for (int i = 0; i < NM; i++) if (!(m[i].state == dcm::S_INV && m[i].rpq.empty())) act_m |= 1u << i;
    for (int i = 0; i < NM; i++) mshr_state_outputs(m[i], i, misp, resolve, exc);
    // ---- meta write arb (0: mshrs, 1: prober)
    rst_meta = meta_rst_cnt < (u64)dcp::nSets;
    for (int i = 0; i < NM; i++) mshr_meta_write_fire[i] = false;
    bool mshr_mw_v = false;
    {
      int ms = NM - 1;
      for (uint32_t t = act_m; t; t &= t - 1) { const int i = __builtin_ctz(t); if (m[i].mw_v) { ms = i; mshr_mw_v = true; break; } }
      mw_valid = mshr_mw_v || pr_mw_v;
      if (mshr_mw_v) { mw_idx = m[ms].mw_idx; mw_way = m[ms].mw_way; mw_coh = m[ms].mw_coh; mw_tag = m[ms].mw_tag; }
      else { mw_idx = pr_idx; mw_way = pr_way; mw_coh = pr_newcoh; mw_tag = pr_tag; }
      if (!rst_meta && mshr_mw_v) mshr_meta_write_fire[ms] = true;
    }
    bool pr_mw_fire = !rst_meta && !mshr_mw_v && pr_mw_v;
    mr_ready = !rst_meta && !(mw_valid && !rst_meta);
    // ---- replay arb (mshr file)
    rep_valid = false; rep_sel = NM - 1;
    for (uint32_t t = act_m; t; t &= t - 1) { const int i = __builtin_ctz(t); if (m[i].rep_v) { rep_valid = true; rep_sel = i; break; } }
    rep_bits = m[rep_sel].rep_b;
    rep_data = sdq[rep_bits.sdq_id & ((1 << dcp::log2c(dcp::nSDQ)) - 1)];
    replay_ready = mr_ready;
    // ---- mshr meta read arb
    mmr_valid = false; mmr_sel = NM - 1;
    for (uint32_t t = act_m; t; t &= t - 1) { const int i = __builtin_ctz(t); if (m[i].mr_v) { mmr_valid = true; mmr_sel = i; break; } }
    mmr_idx = m[mmr_sel].mr_idx; mmr_way = m[mmr_sel].mr_way; mmr_tag = m[mmr_sel].mr_tag;
    // ---- prefetcher output
    bool pf_out_v = pf_valid && pf_avail_REG;
    // ---- meta read arb (0 replay, 1 prober, 2 wb, 3 mshr meta read, 4 lsu, 5 prefetch)
    bool in1r = mr_ready && !rep_valid;
    bool in2r = in1r && !pr_mr_v;
    bool in3r = in2r && !wb_mr_v;
    bool in4r = in3r && !mmr_valid;
    bool d2r = !rep_valid && !wb_mr_v;
    replay_fire = mr_ready && rep_valid;
    prober_fire = in1r && pr_mr_v;
    wb_fire = in2r && wb_mr_v;
    mshr_mr_fire = in3r && mmr_valid;
    bool lsu_ready = in4r && d2r;
    // the LSU-request side (lsu_fire, pf_fire, meta / data read arbitration) is computed by eval_request_side() at the
    // end of evaluate(): it is the only part of evaluate() that reads the request, and only latch() consumes it
    rs_in4r = in4r; rs_lsu_ready = lsu_ready; rs_pr_mr_v = pr_mr_v; rs_wb_mr_v = wb_mr_v; rs_pf_out_v = pf_out_v; rs_pr_idx = pr_idx; rs_wb_daddr = wb_daddr;
    // ---- s2 stage
    req_is_probe[0] = false;
    u64 nhs[L];
    for (int w = 0; w < L; w++) {
      u64 hs = s2_hs[w];
      hit_state[w] = hs;
      bool has_perm = growStarter(s2_req[w].uop.mem_cmd, hs, nhs[w]);
      bool tmatch = s2_tmw[w] != 0;
      s2_tag_perm[w] = tmatch && has_perm;
      ReqI &q = mreq[w];
      q.uop = s2_req[w].uop; q.uop.br_mask = s2_req[w].uop.br_mask & ~resolve;
      q.addr = s2_req[w].addr; q.data = s2_req[w].data; q.is_hella = s2_req[w].is_hella;
      q.tag_match = tmatch;
      const dcm::Meta &rm = s2_rm[w];
      q.old_coh = tmatch ? hs : rm.coh; q.old_tag = rm.tag;
      q.way_en = tmatch ? s2_tmw[w] : (1u << s2_repl_way);
      req_is_probe[w] = s2_type == dcm::T_PROBE && s2_valid[w];
    }
    // mshr file matches
    sdq_rdy = sdq_val != (1ull << dcp::nSDQ) - 1;
    {
      u64 nv = ~sdq_val & ((1ull << (dcp::nSDQ - 1)) - 1); sdq_alloc_id = nv ? (u64)__builtin_ctzll(nv) : dcp::nSDQ - 1;
    }
    for (int w = 0; w < L; w++) {
      mreq[w].sdq_id = sdq_alloc_id;
      u64 ai = dcm::idxOf(mreq[w].addr), at = (mreq[w].addr >> dcp::untagBits) & dcm::MRTAG;
      bool tm = false, wm = false; uint32_t ixm = 0;
      for (uint32_t t = act_m; t; t &= t - 1) {
        const int i = __builtin_ctz(t);
        if (m[i].idx_v && m[i].idx_b == ai) {
          ixm |= 1u << i;
          tm |= m[i].tag_b == at;
          wm |= m[i].way_v && m[i].way_b == mreq[w].way_en;
        }
      }
      idxm_m[w] = ixm;
      const bool im = ixm != 0;
      tagm[w] = tm; idx_match[w] = im;
      secondary_miss[w] = im && wm && !tm;
      block_hit[w] = im && tm;
      s2_hit[w] = (s2_tag_perm[w] && hit_state[w] == nhs[w] && !block_hit[w]) || s2_type == dcm::T_REPLAY || s2_type == dcm::T_WB;
    }
    u64 cmd0 = s2_req[0].uop.mem_cmd;
    s2_lr = cmd0 == 6 && (!s2_nack_hit[0] || s2_type == dcm::T_REPLAY);
    s2_sc = cmd0 == 7 && (!s2_nack_hit[0] || s2_type == dcm::T_REPLAY);
    bool lrsc_valid = lrsc_count > (u64)dcp::lrscBackoff;
    bool nack_victim[L], nack_wb[L];
    req_idx = 0;
    for (int w = 0; w < L; w++) {
      s2_lrsc_match[w] = lrsc_valid && lrsc_addr == ((s2_req[w].addr >> dcp::blockOffBits) & dcm::MLINE);
      nack_victim[w] = s2_valid[w] && s2_hit[w] && secondary_miss[w];
      nack_wb[w] = s2_valid[w] && !s2_hit[w] && s2_wb_idx_match[w];
      u64 c = s2_req[w].uop.mem_cmd;
      mreq_valid[w] = s2_valid[w] && !s2_hit[w] && !s2_nack_hit[w] && !nack_victim[w] && !nack_wb[w]
                   && (s2_type == dcm::T_LSU || s2_type == dcm::T_PREFETCH)
                   && !killed(misp, s2_req[w].uop.br_mask) && !(exc && s2_req[w].uop.uses_ldq) && (isPrefetch(c) || isRead(c) || isWrite(c));
      if (mreq_valid[w]) req_idx |= w;   // OHToUInt
    }
    s2_sc_fail = s2_sc && !s2_lrsc_match[0];
    const ReqI &rq = mreq[req_idx];
    bool reqv = mreq_valid[req_idx];
    u64 rcmd = rq.uop.mem_cmd;
    cacheable = dcm::acquireBFast(rq.addr);
    bool mmio_ready = io.state == 0;
    // the secondary-miss logic (sec_rdy_full and the mshr_req_side fields) is only consumed under sec_val(i)
    secv_m = (reqv && sdq_rdy && tagm[req_idx] && cacheable) ? idxm_m[req_idx] : 0;
    sec_rdy_any = false;
    for (uint32_t t = secv_m; t; t &= t - 1) { const int i = __builtin_ctz(t); mshr_req_side(m[i], rq); sec_rdy_any |= m[i].sec_rdy_full; }
    pri_val = reqv && sdq_rdy && cacheable && !idx_match[req_idx];
    bool pri_rdy = m[alloc_idx].pri_rdy;
    priv_m = pri_val ? 1u << alloc_idx : 0;
    any_fire = false;
    for (int w = 0; w < L; w++) {
      mreq_ready[w] = w == req_idx && (cacheable ? (sdq_rdy && (idx_match[w] ? (tagm[w] && sec_rdy_any) : pri_rdy)) : mmio_ready);
      mreq_fire[w] = mreq_ready[w] && mreq_valid[w];
      any_fire |= mreq_fire[w];
    }
    sdq_enq = mreq_fire[req_idx] && cacheable && isWrite(rcmd);
    for (int w = 0; w < L; w++) {
      u64 c = s2_req[w].uop.mem_cmd;
      bool nack_miss = s2_valid[w] && !s2_hit[w] && !mreq_ready[w];
      s2_nack[w] = (nack_miss || s2_nack_hit[w] || nack_victim[w] || nack_wb[w]) && s2_type != dcm::T_REPLAY;
      s2_send_resp[w] = s2_send_REG[w] && !s2_nack[w] && (s2_hit[w] || (mreq_fire[w] && isWrite(c) && !isRead(c)));
      s2_send_nack[w] = s2_send_REG[w] && s2_nack[w];
      cache_resp_valid[w] = s2_valid[w] && s2_send_resp[w];
    }
    s2_store_failed = s2_valid[0] && s2_nack[0] && s2_send_nack[0] && s2_req[0].uop.uses_stq;
    mmio_req_fire = mmio_ready && reqv && !cacheable;
    rs_reqv = reqv;   // m[i].clear_prefetch (reads io_lsu_force_order): eval_request_side()
    {
      uint32_t em = 0;
      if (pri_val && pri_rdy) em |= priv_m;
      for (uint32_t t = secv_m; t; t &= t - 1) { const int i = __builtin_ctz(t); if (m[i].sec_rdy_full) em |= 1u << i; }
      enqv_m = isPrefetch(rcmd) ? 0 : em;
    }
    // ---- prober wb rdy / mshr probe rdy
    pr_wb_rdy = (pr_idx != wb_idx) || !wb_idx_v;
    mshr_probe_rdy = true;
    for (int w = 0; w < L; w++) if (req_is_probe[w]) for_act(idxm_m[w], [&](int i) { if (!m[i].probe_rdy) mshr_probe_rdy = false; });
    // ---- D channel
    u64 dsrc = I.auto_out_d_bits_source;
    bool d_has_data = I.auto_out_d_bits_opcode & 1;
    // At most one MSHR (gi = the D source, if valid) has its grant valid (gv), so only it can write the line buffer
    // (lbw_v) and no lower MSHR does: grant_ready(i) = state == S_REFILL_RESP && (!d_has_data || no lower lbw_v) is
    // state == S_REFILL_RESP for every i <= gi and for every i when the grant is invalid; it is only read for i == dsrc.
    {
      const int gi = (I.auto_out_d_valid && dsrc < (u64)NM) ? (int)dsrc : -1;
      lbw_valid = gi >= 0 && m[gi].state == dcm::S_REFILL_RESP && d_has_data;
      lbw_sel = lbw_valid ? gi : NM - 1;
      gfire_i = (gi >= 0 && m[gi].state == dcm::S_REFILL_RESP) ? gi : -1;
    }
    {
      u64 beats1 = grantBeats1(I.auto_out_d_bits_size, d_has_data);
      u64 cnt = beats1 & ~((m[lbw_sel].dcnt - 1) & 0x1FF);
      lbw_addr = (u64)lbw_sel * NB + (cnt & (NB - 1));
    }
    bool mshr_grant_ready = (dsrc == (u64)dcp::mmioSource) || (dsrc < (u64)NM && m[dsrc].state == dcm::S_REFILL_RESP);
    wb_grant = dsrc == (u64)dcp::wbSource;
    d_ready = wb_grant || mshr_grant_ready;
    // ---- lb read arb
    {
      bool any = false; lbr_sel = NM - 1;
      for (uint32_t t = act_m; t; t &= t - 1) { const int i = __builtin_ctz(t); if (m[i].lbr_v) { any = true; lbr_sel = i; break; } }
      lbr_fire = !lbw_valid && any;
      if (lbr_fire) lb_rdata = lb[lbr_sel * NB + m[lbr_sel].lbr_off]; else memset(&lb_rdata, 0, sizeof(lb_rdata));
    }
    // ---- resp arb & respq
    respq_enq_ready = !respq.full();
    bool any_mshr_resp = false;
    {
      bool lower_resp = false, lower_lbr = false;
      for (uint32_t t = act_m; t; t &= t - 1) {   // idle MSHRs: resp_v / refill_v / deq_ready false (mshr_state_outputs)
        const int i = __builtin_ctz(t);
        dcm::MSHR &x = m[i];
        bool resp_ready = respq_enq_ready && !lower_resp;
        bool lbr_ready = !lbw_valid && !lower_lbr;
        bool lbfire = x.lbr_v && lbr_ready;
        x.resp_v = x.state == dcm::S_DRAIN_LOADS && x.deq_v && lbfire && x.drain_load;
        if (x.resp_v) {
          x.resp_b.uop = x.deq_b.uop; x.resp_b.is_hella = x.deq_b.is_hella;
          u64 rpa = (x.rtag() << dcp::untagBits) | (x.ridx() << dcp::blockOffBits) | (x.deq_b.addr & (dcp::cacheBlockBytes - 1));
          x.resp_b.data = loadgen(x.deq_b.uop.mem_size, x.deq_b.uop.mem_signed, rpa, lb_rdata.w[(rpa >> dcp::wordOffBits) & (dcp::rowWords - 1)], false);
        }
        bool dr;
        if (x.state == dcm::S_DRAIN_LOADS) dr = resp_ready && lbr_ready && x.drain_load;
        else if (x.state == dcm::S_DRAIN_RPQ) dr = replay_ready && (!rep_valid || i <= rep_sel);
        else dr = false;
        x.refill_v = x.state == dcm::S_COMMIT && lbfire;
        x.deq_ready = dr;
        lower_resp = lower_resp || x.resp_v;
        lower_lbr = lower_lbr || x.lbr_v;
      }
      any_mshr_resp = lower_resp;
      bool io_resp_v = io.state == 3 && isRead(io.req.uop.mem_cmd);
      resp_arb_valid = any_mshr_resp || io_resp_v;
      if (any_mshr_resp) { for (uint32_t t = act_m; t; t &= t - 1) { const int i = __builtin_ctz(t); if (m[i].resp_v) { resp_arb_bits = m[i].resp_b; break; } } }
      else if (io_resp_v) { resp_arb_bits.uop = io.req.uop; resp_arb_bits.is_hella = io.req.is_hella;
             resp_arb_bits.data = loadgen(io.req.uop.mem_size, io.req.uop.mem_signed, io.req.addr, io.grant_word, false); }
    }
    mresp_valid = respq.deq_valid(misp, exc);
    mresp_bits = respq.deq_bits(resolve);
    // ---- refill arb & data write arb
    refill_valid = false; refill_sel = NM - 1;
    for (uint32_t t = act_m; t; t &= t - 1) { const int i = __builtin_ctz(t); if (m[i].refill_v) { refill_valid = true; refill_sel = i; break; } }
    refill_addr = m[refill_sel].refill_addr; refill_way = m[refill_sel].req.way_en;
    refill_ready = !s3_valid;
    dw_valid = s3_valid || refill_valid;
    dw_refill = !s3_valid;
    if (s3_valid) { dw_addr = s3_addr & dcm::MUNTAG; dw_way = s3_way; }
    else { dw_addr = refill_addr; dw_way = refill_way; dw_data = lb_rdata; }
    // ---- wb req arb (0 prober, 1 mshrs)
    {
      bool mv = false; int ms = NM - 1;
      for (uint32_t t = act_m; t; t &= t - 1) { const int i = __builtin_ctz(t); if (m[i].wbr_v) { mv = true; ms = i; break; } }
      wbreq_valid = pr_wbq_v || mv;
      if (pr_wbq_v) { wbq_tag = pr_tag; wbq_idx = pr_idx; wbq_param = pr_report; wbq_way = pr_way; wbq_vol = false; wbreq_sel = -1; }
      else { wbq_tag = m[ms].wbr_tag; wbq_idx = m[ms].wbr_idx; wbq_param = m[ms].wbr_param; wbq_way = m[ms].wbr_way; wbq_vol = true; wbreq_sel = ms; }
      wb_req_fire = wbreq_valid && wb_req_ready;
    }
    // ---- A channel arb (single-beat messages only)
    a_sel = -1;
    for (uint32_t t = act_m; t; t &= t - 1) { const int i = __builtin_ctz(t); if (m[i].acq_v) { a_sel = i; break; } }
    if (a_sel < 0 && io.state == 1) a_sel = NM;
    a_valid = a_sel >= 0;
    write_a_channel(a_sel, a_sel >= 0 && a_sel < NM ? m[a_sel].acq_param : 0, a_sel >= 0 && a_sel < NM ? m[a_sel].acq_addr : 0);
    // ---- E channel
    e_valid = false; O.auto_out_e_bits_sink = 0;
    for (uint32_t t = act_m; t; t &= t - 1) { const int i = __builtin_ctz(t); if (m[i].fin_v) { e_valid = true; O.auto_out_e_bits_sink = m[i].ga_sink; break; } }
    O.auto_out_e_valid = e_valid;
    // ---- C channel
    idle = c_beatsLeft == 0;
    ms0 = idle ? wb_rel_v : c_state0;
    ms1 = idle ? (!wb_rel_v && pr_rep_v) : c_state1;
    c_valid = idle ? (wb_rel_v || pr_rep_v) : ((c_state0 && wb_rel_v) || (c_state1 && pr_rep_v));
    u64 wb_op = wb_vol ? 7 : 5;
    O.auto_out_c_valid = c_valid;
    O.auto_out_c_bits_opcode = (ms0 ? wb_op : 0) | (ms1 ? 4 : 0);
    O.auto_out_c_bits_param = (ms0 ? wb_param : 0) | (ms1 ? pr_report : 0);
    O.auto_out_c_bits_size = (ms0 ? dcp::blockOffBits : 0) | (ms1 ? pr_size : 0);
    O.auto_out_c_bits_source = (ms0 ? dcp::wbSource : 0) | (ms1 ? pr_source : 0);
    O.auto_out_c_bits_address = (ms0 ? wb_raddr : 0) | (ms1 ? pr_addr : 0);
    for (int k = 0; k < dcp::rowWords; k++) dcm::dword(O.auto_out_c_bits_data, k) = ms0 ? wb_buf[wb_cnt & (RC - 1)].w[k] : 0;
    c_fire = I.auto_out_c_ready && c_valid;
    wb_rel_ready = I.auto_out_c_ready && (idle || c_state0);
    pr_rep_ready = I.auto_out_c_ready && (idle ? !wb_rel_v : c_state1);
    // ---- lsu release arb
    O.io_lsu_release_valid = wb_lrel_v || pr_lrel_v;
    O.io_lsu_release_bits_address = wb_lrel_v ? wb_raddr : pr_addr;
    rs_wb_lrel_v = wb_lrel_v; rs_pr_lrel_v = pr_lrel_v;   // lrel_*_fire (read io_lsu_release_ready): eval_request_side()
    // ---- B / D / req ready
    O.auto_out_b_ready = pr_req_ready && !lrsc_valid;
    O.auto_out_d_ready = d_ready;
    O.io_lsu_req_ready = lsu_ready;
    // ---- load data, bypass, responses
    bool responding = false;
    for (int w = 0; w < L; w++) {
      const Row &dm = d2m[w];
      const Req &q = s2_req[w];
      u64 ah = q.addr >> dcp::wordOffBits;
      u64 word = (s3_valid && ah == (s3_addr >> dcp::wordOffBits)) ? s3_data : (s4_valid && ah == (s4_addr >> dcp::wordOffBits)) ? s4_data :
                 (s5_valid && ah == (s5_addr >> dcp::wordOffBits)) ? s5_data : dm.w[ah & (dcp::rowWords - 1)];
      if (w == 0) { amo_lhs = word; s2dm0_ = dm; }
      const dcm::LaneOut &lo = lout[w];
      if (!cache_resp_valid[w] && !responding) {
        responding = true;
        bool uldq = mresp_bits.uop.uses_ldq;
        *lo.r_valid = mresp_valid && !(exc && uldq) && !killed(misp, mresp_bits.uop.br_mask);
        *lo.r_ldq = mresp_bits.uop.ldq_idx; *lo.r_stq = mresp_bits.uop.stq_idx;
        *lo.r_amo = mresp_bits.uop.is_amo; *lo.r_uldq = uldq; *lo.r_ustq = mresp_bits.uop.uses_stq;
        *lo.r_data = mresp_bits.data; *lo.r_hella = mresp_bits.is_hella;
      } else {
        bool uldq = q.uop.uses_ldq;
        *lo.r_valid = cache_resp_valid[w] && !(exc && uldq) && !killed(misp, q.uop.br_mask);
        *lo.r_ldq = q.uop.ldq_idx; *lo.r_stq = q.uop.stq_idx;
        *lo.r_amo = q.uop.is_amo; *lo.r_uldq = uldq; *lo.r_ustq = q.uop.uses_stq;
        *lo.r_data = loadgen(q.uop.mem_size, q.uop.mem_signed, q.addr, word, s2_sc && w == 0) | (u64)s2_sc_fail;
        *lo.r_hella = q.is_hella;
      }
      *lo.n_valid = s2_valid[w] && s2_send_nack[w] && !(exc && q.uop.uses_ldq) && !killed(misp, q.uop.br_mask);
      *lo.n_ldq = q.uop.ldq_idx; *lo.n_stq = q.uop.stq_idx;
      *lo.n_uldq = q.uop.uses_ldq; *lo.n_ustq = q.uop.uses_stq; *lo.n_hella = q.is_hella;
    }
    bool fence_rdy = io.state == 0;
    for (uint32_t t = act_m; t; t &= t - 1) fence_rdy = fence_rdy && m[__builtin_ctz(t)].pri_rdy;   // idle MSHRs: pri_rdy
    bool any_s12 = false;
    for (int w = 0; w < L; w++) any_s12 = any_s12 || s1_valid[w] || s2_valid[w];
    O.io_lsu_ordered = fence_rdy && !any_s12;
    O.io_lsu_perf_acquire = I.auto_out_a_ready && a_valid;
    {
      u64 op = (ms0 ? wb_op : 0) | (ms1 ? 4 : 0);
      c_beats1 = (op & 1) ? (u64)(dcp::cacheDataBeats - 1) : 0;
      O.io_lsu_perf_release = (rel_counter == 1 || c_beats1 == 0) && c_fire;
    }
    bool rif = false;
    for (uint32_t t = act_m; t; t &= t - 1) rif = rif || m[__builtin_ctz(t)].refill_active;   // idle MSHRs: !refill_active
    O.io_lsu_refill_in_flight = rif;
    // keep a few for latch
    pr_mw_fire_ = pr_mw_fire; wb_mr_v_ = wb_mr_v; pr_idx_ = pr_idx;
    lrsc_valid_ = lrsc_valid; wb_req_ready_ = wb_req_ready; wb_way_old_ = wb_way;
    wb_resp_flag = wb_state == 1 && wb_r2f && wb_r2c == (u64)(RC - 1);
    meta_resp_valid_ = !s2_nack_hit[0] || pr_mshr_wb_rdy;
    meta_resp_coh_ = hit_state[0];
    eval_request_side();
  }

  void latch() override {
    using namespace dcu;
    auto &I = ports.in;
    bool rst = I.reset;
    u64 misp = LI.io_lsu_brupdate_b1_mispredict_mask, resolve = LI.io_lsu_brupdate_b1_resolve_mask;
    bool exc = LI.io_lsu_exception;
    // ================= phase 1: compute pipeline next values (reads old state only)
    Req s0[L]; bool s0_valid[L], s0_send[L]; u64 s0_type;
    if (lsu_fire) {
      for (int w = 0; w < L; w++) {
        const dcm::LaneIn &li = lin[w]; Req &r = s0[w];
        r.uop.br_mask = *li.br_mask; r.uop.ldq_idx = *li.ldq_idx; r.uop.stq_idx = *li.stq_idx;
        r.uop.mem_cmd = *li.mem_cmd; r.uop.mem_size = *li.mem_size; r.uop.mem_signed = *li.mem_signed;
        r.uop.is_amo = *li.is_amo; r.uop.uses_ldq = *li.uses_ldq; r.uop.uses_stq = *li.uses_stq;
        r.addr = *li.addr; r.data = *li.data; r.is_hella = *li.is_hella;
        s0_valid[w] = *li.valid; s0_send[w] = *li.valid;
      }
      s0_type = dcm::T_LSU;
    } else {
      for (int w = 0; w < L; w++) { s0[w] = Req(); s0_valid[w] = s0_send[w] = false; }
      if (wb_fire) { s0[0].addr = (wb_tag << dcp::untagBits) | wb_daddr_(); s0_type = dcm::T_WB; }
      else if (prober_fire) { s0[0].addr = (((pr_addr >> dcp::untagBits) & dcm::MTAG) << dcp::untagBits) | (pr_idx_ << dcp::blockOffBits); s0_type = dcm::T_PROBE; }
      else if (pf_fire) { s0[0].addr = pf_addr; s0[0].uop.mem_cmd = pf_cmd; s0_type = dcm::T_PREFETCH; }
      else if (mshr_mr_fire) { s0[0].addr = (mmr_tag << dcp::untagBits) | (mmr_idx << dcp::blockOffBits); s0_type = dcm::T_MSHR_META_READ; }
      else { s0[0].uop = rep_bits.uop; s0[0].addr = rep_bits.addr; s0[0].data = rep_data; s0[0].is_hella = rep_bits.is_hella; s0_type = dcm::T_REPLAY; }
      s0_valid[0] = replay_fire || wb_fire || prober_fire || pf_fire || mshr_mr_fire;
      s0_send[0] = replay_fire && isRead(rep_bits.uop.mem_cmd);
    }
    bool n_s1_valid[L], n_s2_valid[L], n_s2_wbm[L], s1_nack[L]; u64 n_tmw[L];
    for (int w = 0; w < L; w++) {
      n_s1_valid[w] = s0_valid[w] && !killed(misp, s0[w].uop.br_mask) && !(exc && s0[w].uop.uses_ldq) && !(s2_store_failed && lsu_fire && s0[w].uop.uses_stq);
      u64 s1_tag = (s1_req[w].addr >> dcp::untagBits) & dcm::MRTAG;
      u64 tmw = 0;
      if (mresp_v) { const dcm::Meta *mr = meta[mresp_row[w]]; for (int k = 0; k < NW; k++) if (mr[k].tag == s1_tag && mr[k].coh != 0) tmw |= 1ull << k; }
      n_tmw[w] = s1_type == dcm::T_REPLAY ? s1_replay_way : s1_type == dcm::T_WB ? s1_wb_way : s1_type == dcm::T_MSHR_META_READ ? s1_mshr_way : tmw;
      u64 s1i = dcm::idxOf(s1_req[w].addr);
      s1_nack[w] = s1i == pr_idx_ && pr_state != 0;
      n_s2_valid[w] = s1_valid[w] && !*lin[w].s1_kill && !killed(misp, s1_req[w].uop.br_mask) && !(exc && s1_req[w].uop.uses_ldq)
                      && !(s2_store_failed && s1_type == dcm::T_LSU && s1_req[w].uop.uses_stq);
      n_s2_wbm[w] = s1i == wb_idx && wb_state != 0;
    }
    bool gen1 = s2_valid[0] && ((s2_type == dcm::T_LSU && s2_hit[0] && !s2_nack[0]) || (s2_type == dcm::T_REPLAY && s2_req[0].uop.mem_cmd != 5));
    bool n_s3_valid = s2_valid[0] && s2_hit[0] && isWrite(s2_req[0].uop.mem_cmd) && !s2_sc_fail && !(s2_send_nack[0] && s2_nack[0]);

    // ================= phase 2: units (read old pipeline regs / evaluate temps)
    // ---------- writeback unit
    {
      if (rst) { wb_state = 0; wb_r1f = wb_r2f = 0; wb_cnt = 0; wb_acked = 0; }
      else if (wb_state == 0) {
        if (wb_req_fire) { wb_state = 1; wb_cnt = 0; wb_tag = wbq_tag; wb_idx = wbq_idx; wb_param = wbq_param; wb_way = wbq_way; wb_vol = wbq_vol; wb_acked = 0; }
      } else if (wb_state == 1) {
        bool r1f = false; u64 r1c = 0; bool r2f = wb_r1f; u64 r2c = wb_r1c;
        u64 ncnt = wb_cnt;
        if (wb_fire) { r1f = true; r1c = wb_cnt; ncnt = wb_cnt + 1; }
        if (wb_r2f) {
          wb_buf[wb_r2c & (RC - 1)] = s2dm0_;
          if (wb_r2c == (u64)(RC - 1)) { wb_state = 2; ncnt = 0; }
        }
        wb_r1f = r1f; wb_r1c = r1c; wb_r2f = r2f; wb_r2c = r2c; wb_cnt = ncnt;
      } else if (wb_state == 2) {
        if (lrel_wb_fire) wb_state = 3;
      } else if (wb_state == 3) {
        bool rf = wb_rel_v && wb_rel_ready;
        if (I.auto_out_d_valid && wb_grant) wb_acked = true;
        u64 oc = wb_cnt;
        if (rf) wb_cnt = wb_cnt + 1;
        if (oc == (u64)(RC - 1) && rf) wb_state = wb_vol ? 4 : 0;
      } else if (wb_state == 4) {
        bool oa = wb_acked;
        if (I.auto_out_d_valid && wb_grant) wb_acked = true;
        if (oa) wb_state = 0;
      }
    }
    // ---------- prober
    {
      if (rst) pr_state = 0;
      else switch (pr_state) {
        case 0: if (I.auto_out_b_valid && !lrsc_valid_) { pr_state = 1; pr_param = I.auto_out_b_bits_param; pr_size = I.auto_out_b_bits_size;
                  pr_source = I.auto_out_b_bits_source; pr_addr = I.auto_out_b_bits_address; } break;
        case 1: if (prober_fire) pr_state = 2; break;
        case 2: pr_state = 3; break;
        case 3: pr_old_coh = hit_state[0]; pr_way = s2_tmw[0]; pr_state = (mshr_probe_rdy && pr_wb_rdy) ? 4 : 1; break;
        case 4: pr_state = (pr_way != 0 && pr_is_dirty) ? 7 : 5; break;
        case 5: if (lrel_pr_fire) pr_state = 6; break;
        case 6: if (pr_rep_ready) pr_state = (pr_way != 0) ? 9 : 0; break;
        case 7: if (wb_req_fire && wbreq_sel == -1) pr_state = 8; break;
        case 8: if (wb_req_ready_) pr_state = 9; break;
        case 9: if (pr_mw_fire_) pr_state = 10; break;
        case 10: pr_state = 0; break;
      }
    }
    // ---------- MSHR file
    {
      const ReqI &rq = mreq[req_idx];
      bool free_sdq = replay_fire && isWrite(rep_bits.uop.mem_cmd);
      if (sdq_enq) sdq[sdq_alloc_id] = rq.data;
      const u64 sdq_all = (1ull << dcp::nSDQ) - 1;
      if (rst) sdq_val = 0;
      else if (rep_valid || sdq_enq) {
        u64 nv = sdq_val & ~(free_sdq ? (1ull << rep_bits.sdq_id) : 0) & sdq_all;
        if (sdq_enq) { u64 inv = ~sdq_val & sdq_all; nv |= inv & (~inv + 1); }
        sdq_val = nv;
      }
      bool pri_rdy = m[alloc_idx].pri_rdy;
      u64 oh = mshr_head;
      if (rst) mshr_head = 0; else if (pri_rdy && pri_val) mshr_head = (mshr_head + 1) % NM;
      {
        // AgePriorityEncoder(pri_rdys, head)
        int sel = -1;
        uint32_t rdy = ~act_m & ((1u << NM) - 1);   // idle MSHRs are pri_rdy
        for (uint32_t t = act_m; t; t &= t - 1) { const int i = __builtin_ctz(t); if (m[i].pri_rdy) rdy |= 1u << i; }
        const uint32_t hi = rdy & ~((1u << oh) - 1);
        if (hi) sel = __builtin_ctz(hi); else if (rdy) sel = __builtin_ctz(rdy);
        alloc_idx = sel < 0 ? NM - 1 : sel;
      }
      // prefetcher inputs (RegNext of commit info), computed from the pre-latch MSHR state
      bool cv_any = false; u64 cv_addr = 0, cv_coh = 0;
      for (uint32_t t = act_m; t; t &= t - 1) {
        dcm::MSHR &x = m[__builtin_ctz(t)];
        if (x.state != dcm::S_DRAIN_LOADS) continue;
        bool deq_fire = x.deq_ready && x.deq_v;
        bool emp = x.rpq.empty();
        bool cv = !deq_fire && !(emp && !x.commit_line) && (emp || (x.deq_v && !x.drain_load));
        if (cv) { cv_any = true; cv_addr |= x.req.addr; cv_coh |= onGrant(x.req.uop.mem_cmd, I.auto_out_d_bits_param); }
      }
      if (lbw_valid) lb[lbw_addr] = dcm::rowFromBeat(I.auto_out_d_bits_data);
      bool rq_enq = resp_arb_valid && respq_enq_ready;
      bool all_cache_resp = true;
      for (int w = 0; w < L; w++) all_cache_resp = all_cache_resp && cache_resp_valid[w];
      respq.latch(rst, rq_enq, resp_arb_bits, !all_cache_resp, misp, resolve, exc);
      if (rst) io.state = 0;
      else {
        u64 os = io.state;
        if (mmio_req_fire) { io.req = rq; io.state = 1; }
        if (os == 1 && I.auto_out_a_ready && a_sel == NM) io.state = 2;
        bool ack = I.auto_out_d_valid && I.auto_out_d_bits_source == (u64)dcp::mmioSource;
        if (os == 2 && ack) { io.state = 3; if (isRead(io.req.uop.mem_cmd)) io.grant_word = dcm::dword(I.auto_out_d_bits_data, (io.req.addr >> dcp::wordOffBits) & (dcp::beatBytes / dcp::wordBytes - 1)); }
        if (os == 3) {
          bool send = isRead(io.req.uop.mem_cmd);
          bool rfire = send && respq_enq_ready && !any_mshr_resp_();
          if (!send || rfire) io.state = 0;
        }
      }
      for (int i = 0; i < NM; i++) latch_mshr(m[i], i, rst, misp, resolve, exc);
      // NL prefetcher
      if (rst) pf_valid = false;
      else {
        u64 na = (pf_req_addr_REG + dcp::cacheBlockBytes) & dcm::MCORE;
        if (dcp::enablePrefetching && pf_req_val_REG && dcm::acquireBSafe(na)) { pf_valid = true; pf_addr = na; pf_cmd = pf_req_coh_REG >= 2 ? 3 : 2; }
        else if (pf_fire) pf_valid = false;
      }
      pf_avail_REG = pri_rdy; pf_req_val_REG = cv_any; pf_req_addr_REG = cv_addr; pf_req_coh_REG = cv_coh;
    }

    // ================= phase 3: pipeline regs, arrays, misc
    if (gen1 && s2_lr) lrsc_addr = (s2_req[0].addr >> dcp::blockOffBits) & dcm::MLINE;
    bool lrsc_clr = false;
    for (int w = 0; w < L; w++)
      if (s2_valid[w] && s2_type == dcm::T_LSU && !s2_hit[w] && !s2_tag_perm[w] && s2_lrsc_match[w] && !s2_nack[w]) lrsc_clr = true;
    if (rst) lrsc_count = 0;
    else if (lrsc_clr) lrsc_count = 0;
    else if (gen1) { if (lrsc_count) lrsc_count = 0; else if (s2_lr) lrsc_count = dcp::lrscCycles - 1; }
    else if (lrsc_count) lrsc_count--;
    const u64 s3_data_old = s3_data;
    s5_addr = s4_addr; s5_data = s4_data; s5_valid = s4_valid;
    s4_addr = s3_addr; s4_data = s3_data; s4_valid = s3_valid;
    // s3_data is only read under s3/s4/s5_valid, so the AMO ALU only runs when s3 becomes valid
    if (n_s3_valid) s3_data = amoalu(storemask(s2_req[0].uop.mem_size, s2_req[0].addr), s2_req[0].uop.mem_cmd, amo_lhs, s2_req[0].data);
    s3_addr = s2_req[0].addr; s3_valid = n_s3_valid; s3_way = s2_tmw[0];
    for (int w = 0; w < L; w++) {
      s2_req[w] = s1_req[w]; s2_req[w].uop.br_mask = s1_req[w].uop.br_mask & ~resolve;
      s2_valid[w] = n_s2_valid[w]; s2_tmw[w] = n_tmw[w];
      { u64 hs = 0; for (u64 t = n_tmw[w]; t; t &= t - 1) hs |= meta_resp_at(w, __builtin_ctzll(t)).coh; s2_hs[w] = hs; }
      s2_rm[w] = meta_resp_at(w, lfsr & (NW - 1));
      s2_wb_idx_match[w] = n_s2_wbm[w]; s2_nack_hit[w] = s1_nack[w]; s2_send_REG[w] = s1_send[w];
      s1_req[w] = s0[w]; s1_req[w].uop.br_mask = s0[w].uop.br_mask & ~resolve;
      s1_valid[w] = rst ? false : n_s1_valid[w];
      s1_send[w] = s0_send[w];
    }
    s2_type = s1_type;
    s2_repl_way = lfsr & (NW - 1);
    s1_type = s0_type;
    s1_mshr_way = mmr_way; s1_replay_way = rep_bits.way_en; s1_wb_way = wb_way_old_;
    // lfsr (random replacement)
    if (rst) lfsr = 1;
    else if (any_fire) {
      // MaxPeriodFibonacciLFSR(16): taps (16,14,13,11)
      u64 fb = ((lfsr >> 15) ^ (lfsr >> 13) ^ (lfsr >> 12) ^ (lfsr >> 10)) & 1;
      lfsr = ((lfsr << 1) | fb) & 0xFFFF;
    }
    // data array (SRAM macro: read address latched while enabled, output = Mem[latched addr], data.io.resp = RegNext(output))
    for (int w = 0; w < L; w++) {
      Row dm{}; for (u64 t = n_tmw[w]; t; t &= t - 1) { int k = __builtin_ctzll(t); const Row &r = data[k][ra[w][k]]; for (int j = 0; j < dcp::rowWords; j++) dm.w[j] |= r.w[j]; }
      d2m[w] = dm;
    }
    if (dw_valid) {
      u64 row = dw_addr >> dcp::rowOffBits;
      for (int k = 0; k < NW; k++) if ((dw_way >> k) & 1) {
        if (dw_refill) data[k][row] = dw_data;
        else data[k][row].w[(dw_addr >> dcp::wordOffBits) & (dcp::rowWords - 1)] = s3_data_old;
      }
    }
    for (int w = 0; w < L; w++) if (dr_valid[w])
      for (int k = 0; k < NW; k++) if ((dr_way[w] >> k) & 1) ra[w][k] = dr_addr[w] >> dcp::rowOffBits;
    // meta array
    bool mfire = mr_valid && mr_ready;
    if (rst_meta) { for (int k = 0; k < NW; k++) meta[meta_rst_cnt & (dcp::nSets - 1)][k] = dcm::Meta(); }
    else if (mw_valid) { for (int k = 0; k < NW; k++) if ((mw_way >> k) & 1) { meta[mw_idx][k].tag = mw_tag; meta[mw_idx][k].coh = mw_coh; } }
    mresp_v = mfire; for (int w = 0; w < L; w++) mresp_row[w] = mfire ? (uint16_t)mr_idx[w] : 0;
    if (rst) meta_rst_cnt = 0; else if (rst_meta) meta_rst_cnt++;
    // C channel arbiter & perf counters
    if (rst) { c_beatsLeft = 0; c_state0 = c_state1 = 0; rel_counter = 0; }
    else {
      if (idle && I.auto_out_c_ready) c_beatsLeft = wb_rel_v ? (u64)(dcp::cacheDataBeats - 1) : 0;  // wb releases always carry a full block
      else c_beatsLeft = (c_beatsLeft - (c_fire ? 1 : 0)) & 0x1FF;
      if (idle) { c_state0 = wb_rel_v; c_state1 = !wb_rel_v && pr_rep_v; }
      if (c_fire) rel_counter = rel_counter == 0 ? c_beats1 : rel_counter - 1;
    }
  }
  bool any_mshr_resp_() const { for (uint32_t t = act_m; t; t &= t - 1) if (m[__builtin_ctz(t)].resp_v) return true; return false; }
  u64 wb_daddr_() const { return ((wb_idx << dcp::log2c(RC)) | (wb_cnt & (RC - 1))) << dcp::rowOffBits; }

  void latch_mshr(dcm::MSHR &x, int i, bool rst, u64 misp, u64 resolve, bool exc) {
    using namespace dcu;
    auto &I = ports.in;
    const ReqI &rq = mreq[req_idx];
    u64 cmd = rq.uop.mem_cmd;
    bool pf = pri_v(i) && x.pri_rdy, sf = sec_val(i) && x.sec_rdy_full;
    const bool enq_v = (enqv_m >> i) & 1;
    bool enq_fire = enq_v && !x.rpq.full();
    bool deq_ready = x.deq_ready;
    bool deq_fire = deq_ready && x.deq_v;
    bool rpq_empty = x.rpq.empty();
    u64 s = x.state;
    if (!rst && s == dcm::S_INV && !pf && rpq_empty && x.rpq.nvalid == 0) {
      // idle fast path: no enq/deq/grant/meta-write can fire; only the hazard counter moves (probe_rdy: memo stale)
      x.grant_had_data = false; x.has_demand = false;
      if (x.meta_hazard != 0) { x.meta_hazard = (x.meta_hazard + 1) & 3; x.ofresh = false; }
      return;
    }
    x.ofresh = false;   // the state may change below: the idle-output memo is stale
    bool mwf = mshr_meta_write_fire[i];
    bool nhd = x.has_demand;
    if (s == dcm::S_INV || s == dcm::S_PREFETCH) nhd = false;
    if (enq_fire) nhd = true;
    u64 nmh = x.meta_hazard;
    if (nmh != 0) nmh = (nmh + 1) & 3;
    if (mwf) nmh = 1;
    const u64 old_coh_reg = x.new_coh;
    if (sf) { x.req.uop.mem_cmd = x.dirtier_cmd; if (x.hit_again) x.new_coh = x.dirtier_coh; }
    u64 ns = s;
    auto handle_pri = [&]() {
      x.ga_valid = false; x.refill_ctr = 0;
      x.req = rq;
      x.req_needs_wb = rq.old_coh == 3;
      if (rq.tag_match) {
        u64 v; bool h = growStarter(cmd, rq.old_coh, v);
        if (h) { x.new_coh = v; ns = dcm::S_DRAIN_RPQ; }
        else { x.new_coh = rq.old_coh; ns = dcm::S_REFILL_REQ; }
      } else { x.new_coh = 0; ns = dcm::S_REFILL_REQ; }
    };
    switch (s) {
      case dcm::S_INV:
        x.grant_had_data = false;
        if (pf) handle_pri();
        break;
      case dcm::S_REFILL_REQ: if (x.acq_v && I.auto_out_a_ready && a_sel == i) ns = dcm::S_REFILL_RESP; break;
      case dcm::S_REFILL_RESP: {
        bool gfire = gfire_i == i;
        bool hd = I.auto_out_d_bits_opcode & 1;
        u64 beats1 = grantBeats1(I.auto_out_d_bits_size, hd);
        bool lastb = x.dcnt == 1 || beats1 == 0;
        bool refill_done = lastb && gfire;
        bool ghd = x.grant_had_data;
        if (gfire) x.grant_had_data = hd;
        if (refill_done) {
          u64 op = I.auto_out_d_bits_opcode;
          x.ga_valid = (op == 4 || op == 5); x.ga_sink = I.auto_out_d_bits_sink;
          ns = ghd ? dcm::S_DRAIN_LOADS : dcm::S_DRAIN_RPQ;
          x.commit_line = false;
          x.new_coh = onGrant(x.req.uop.mem_cmd, I.auto_out_d_bits_param);
        }
        if (gfire) {
          bool first = x.dcnt == 0;
          x.dcnt = first ? beats1 : ((x.dcnt - 1) & 0x1FF);
        }
        break;
      }
      case dcm::S_DRAIN_LOADS:
        if (deq_fire) x.commit_line = true;
        else if (rpq_empty && !x.commit_line) { if (!enq_fire) { ns = dcm::S_FIN1; x.finish_to_prefetch = dcp::enablePrefetching; } }
        else if (rpq_empty || (x.deq_v && !x.drain_load)) ns = dcm::S_META_READ;
        break;
      case dcm::S_META_READ: if (mshr_mr_fire && mmr_sel == i) ns = dcm::S_META_RESP1; break;
      case dcm::S_META_RESP1: ns = dcm::S_META_RESP2; break;
      case dcm::S_META_RESP2: {
        bool mrv = meta_resp_valid_; u64 coh = meta_resp_coh_;
        ns = !mrv ? dcm::S_META_READ : (coh == 3 ? dcm::S_META_CLEAR : dcm::S_COMMIT);
        break;
      }
      case dcm::S_META_CLEAR: if (mwf) ns = dcm::S_WB_REQ; break;
      case dcm::S_WB_REQ: if (wb_req_fire && wbreq_sel == i) ns = dcm::S_WB_RESP; break;
      case dcm::S_WB_RESP: if (wb_resp_flag) ns = dcm::S_COMMIT; break;
      case dcm::S_COMMIT:
        if (x.refill_v && refill_ready && refill_sel == i) { u64 oc = x.refill_ctr; x.refill_ctr = (x.refill_ctr + 1) & (NB - 1); if (oc == (u64)(NB - 1)) ns = dcm::S_DRAIN_RPQ; }
        break;
      case dcm::S_DRAIN_RPQ:
        if (replay_fire && rep_sel == i && isWrite(x.deq_b.uop.mem_cmd)) { u64 v; growStarter(x.deq_b.uop.mem_cmd, old_coh_reg, v); x.new_coh = v; }
        if (rpq_empty && !enq_v) ns = dcm::S_META_WRITE;
        break;
      case dcm::S_META_WRITE: if (mwf) { ns = dcm::S_FIN1; x.finish_to_prefetch = false; } break;
      case dcm::S_FIN1: {
        bool lower_fin = false;
        for (int j = 0; j < i; j++) lower_fin = lower_fin || m[j].fin_v;
        if ((x.fin_v && I.auto_out_e_ready && !lower_fin) || !x.ga_valid) { x.ga_valid = false; ns = dcm::S_FIN2; }
        break;
      }
      case dcm::S_FIN2: ns = x.finish_to_prefetch ? dcm::S_PREFETCH : dcm::S_INV; break;
      case dcm::S_PREFETCH:
        if ((sec_val(i) && !x.sec_rdy_full) || x.clear_prefetch) ns = dcm::S_INV;
        else if (sf) {
          u64 v; bool h = growStarter(cmd, old_coh_reg, v);
          if (h) { x.new_coh = v; ns = dcm::S_META_READ; }
          else { x.new_coh = 0; ns = dcm::S_REFILL_REQ; }
        } else if (pf) { x.grant_had_data = false; handle_pri(); }
        break;
      default: break;
    }
    x.rpq.latch(rst, enq_fire, rq, deq_ready, misp, resolve, exc);
    if (rst) { x.state = 0; x.req_needs_wb = 0; x.new_coh = 0; x.has_demand = 0; x.meta_hazard = 0; x.dcnt = 0; }
    else { x.state = ns; x.has_demand = nhd; x.meta_hazard = nmh; }
  }
};

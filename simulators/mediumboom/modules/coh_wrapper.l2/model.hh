#pragma once
// Cycle model of the SiFive InclusiveCache (chipyard fork with L2 perf counters)
// (1 bank).  All configuration constants live in the params block below; MSHR count, list-buffer
// sizes, beat counts and the BankedStore geometry are derived from them as InclusiveCacheParameters /
// BankedStore do.  innerBuf = fullC (C: Queue(2)), outerBuf = full (A,D,E: Queue(2); SourceC drives
// out_c straight from its (outerBeats+4)-entry queue).  Directory victim = rocket LFSR16
// (right shift, taps 0/2/3/5, seed 1), way = lfsr[9:7].
// Perf counters (fitted to traces): 4/8 demand alloc dir miss/hit (fresh allocs only),
// 9 queued (secondary) requests, 10/11 dirty/clean Release scheduled, 13 sum of valid abc MSHRs,
// 14 cycles with all abc MSHRs valid, 16 any BankedStore port valid&&!ready,
// 17 any demand MSHR with acquire sent and no grant yet.  0-3,5-7,12,15 never seen nonzero.
#include "kernel/module.hh"
#include "kernel/copy.hh"
#include "InclusiveCache_ports.hh"
#include <cstdint>
#include <cstring>
#include <vector>

namespace l2m {

static inline uint64_t lowbit(uint64_t x) { return x & (~x + 1); }
static inline unsigned ohToUInt(uint64_t x) {
  if (!x) return 0;
  if (!(x & (x - 1))) return (unsigned)__builtin_ctzll(x);
  unsigned r = 0; while (x) { r |= (unsigned)__builtin_ctzll(x); x &= x - 1; } return r;
}

enum { INVALID = 0, BRANCH = 1, TRUNK = 2, TIP = 3 };
enum { PutFullData = 0, PutPartialData = 1, ArithmeticData = 2, LogicalData = 3, Get = 4, Hint = 5, AcquireBlock = 6, AcquirePerm = 7 };
enum { AccessAck = 0, AccessAckData = 1, HintAck = 2, Grant = 4, GrantData = 5, ReleaseAck = 6 };
enum { ProbeAck = 4, ProbeAckData = 5, Release = 6, ReleaseData = 7 };
enum { NtoB = 0, NtoT = 1, BtoT = 2 };
enum { toT = 0, toB = 1, toN = 2 };
enum { TtoB = 0, TtoN = 1, BtoN = 2, TtoT = 3, BtoB = 4, NtoN = 5 };

// ======================= configuration (the only place to edit) =======================
constexpr int cacheWays      = 8;      // InclusiveCacheParams.ways
constexpr int cacheSets      = 1024;   // capacityKB*1024 / (blockBytes*ways*nBanks)
constexpr int blockBytes     = 64;     // CacheBlockBytes
constexpr int innerBeatBytes = 8;      // systemBusWidthBits/8 (inner TL beatBytes)
constexpr int outerBeatBytes = 8;      // memory-side TL beatBytes
constexpr int writeBytes     = 8;      // InclusiveCacheMicroParameters.writeBytes (XLen/8)
constexpr int memCycles      = 40;     // outerLatencyCycles
constexpr int portFactor     = 4;      // subBankingFactor
constexpr int addrBits       = 37;     // inner/outer address width
constexpr int dcacheNMSHRs   = 2;      // dcache.nMSHRs: the L1D (only caching client) owns sources
constexpr int clientSourceBase = 32;   //   [clientSourceBase, clientSourceBase + nMSHRs + 1) (MSHRs + writeback)
// =======================================================================================

constexpr int clog2(long x) { int r = 0; while ((1L << r) < x) r++; return r; }
constexpr int cmax(int a, int b) { return a > b ? a : b; }
constexpr int innerBeats = blockBytes / innerBeatBytes, outerBeats = blockBytes / outerBeatBytes;
constexpr int innerBeatShift = clog2(innerBeatBytes), outerBeatShift = clog2(outerBeatBytes);
constexpr int innerBeatBits = clog2(innerBeats), outerBeatBits = clog2(outerBeats);
constexpr unsigned innerBeatMask = innerBeats - 1, outerBeatMask = outerBeats - 1;
constexpr int blockBeats = innerBeats;                     // CacheParameters.beatBytes = inner beatBytes
constexpr int NM = 2 + cmax(2, (memCycles + blockBeats - 1) / blockBeats);   // all_mshrs
constexpr uint32_t NM_MASK = (1u << NM) - 1;
constexpr int secondary = cmax(NM, memCycles - NM);
constexpr int putLists = memCycles, putBeats = cmax(2 * blockBeats, memCycles);
constexpr int relLists = 2, relBeats = relLists * blockBeats;
constexpr int offsetBits = clog2(blockBytes), setBits = clog2(cacheSets);
constexpr int tagBits = addrBits - offsetBits - setBits;
constexpr int SETS = cacheSets, WAYS = cacheWays;
constexpr uint32_t SETMASK = (1u << setBits) - 1;
constexpr uint32_t TAGMASK = (1u << tagBits) - 1;
constexpr int IW = innerBeatBytes / writeBytes;            // write words per inner beat
constexpr uint32_t innerByteMask = (innerBeatBytes >= 32) ? ~0u : ((1u << innerBeatBytes) - 1);
constexpr uint32_t innerWordMask = (1u << IW) - 1;
// BankedStore geometry
constexpr int rowBytes = portFactor * cmax(innerBeatBytes, outerBeatBytes);
constexpr int numBanks = rowBytes / writeBytes;
constexpr int rowEntries = cacheSets * cacheWays * blockBytes / rowBytes;
static_assert(outerBeatBytes == writeBytes, "outer data path is modelled as one 64-bit word");
static_assert(NM <= 16 && 3 * NM <= 64 && putLists <= 64, "bitmask widths");

struct IBeat { uint64_t w[IW]; };
// inner data ports are a scalar uint64_t when IW == 1, an array of words otherwise
static inline uint64_t& portWord(uint64_t& p, int) { return p; }
template <size_t N> static inline uint64_t& portWord(uint64_t (&p)[N], int k) { return p[k]; }
static inline uint64_t portWord(const uint64_t& p, int) { return p; }
template <size_t N> static inline uint64_t portWord(const uint64_t (&p)[N], int k) { return p[k]; }
// MaskGen(offset, size, innerBeatBytes, writeBytes): which write words of the inner beat are touched
static inline uint32_t maskGen(unsigned offset, unsigned size) {
  if ((1u << size) >= (unsigned)innerBeatBytes) return innerWordMask;
  unsigned n = (1u << size) / writeBytes; if (n == 0) n = 1;
  unsigned first = (offset % innerBeatBytes) / writeBytes;
  first &= ~(n - 1);
  return ((1u << n) - 1) << first;
}

static inline bool clientBit(unsigned src) { return src >= (unsigned)clientSourceBase && src < (unsigned)(clientSourceBase + dcacheNMSHRs + 1); }
static inline bool needT(unsigned op, unsigned param) {
  return !(op & 4) || (op == Hint && param == 1) || ((op == AcquireBlock || op == AcquirePerm) && param != NtoB);
}
static inline bool skipProbeN(unsigned op) { return op == AcquireBlock || op == AcquirePerm || op == Get; }
static inline bool isToN(unsigned p) { return p == TtoN || p == BtoN || p == NtoN; }
static inline bool isToB(unsigned p) { return p == TtoB || p == BtoB; }

struct Req {
  uint8_t prio = 0; bool control = false; uint8_t opcode = 0, param = 0, size = 0, source = 0;
  uint32_t tag = 0; uint8_t offset = 0, put = 0; uint16_t set = 0;
};
struct DReq : Req { uint8_t sink = 0, way = 0; bool bad = false; };
struct DirEntry { bool dirty = false; uint8_t state = 0, clients = 0; uint32_t tag = 0; };
struct DirResult : DirEntry { bool hit = false; uint8_t way = 0; };

template <class T, int N>
struct Queue {
  T ram[N]; int enq_ptr = 0, deq_ptr = 0; bool maybe_full = false;
  bool full() const { return enq_ptr == deq_ptr && maybe_full; }
  bool empty() const { return enq_ptr == deq_ptr && !maybe_full; }
  int count() const { int d = enq_ptr - deq_ptr; if (d < 0) d += N; return (d == 0 && maybe_full) ? N : d; }
  const T& head() const { return ram[deq_ptr]; }
  void step(bool reset, bool do_enq, const T& bits, bool do_deq) {
    if (do_enq) { ram[enq_ptr] = bits; enq_ptr = (enq_ptr + 1 == N) ? 0 : enq_ptr + 1; }
    if (do_deq) deq_ptr = (deq_ptr + 1 == N) ? 0 : deq_ptr + 1;
    if (do_enq != do_deq) maybe_full = do_enq;
    if (reset) { enq_ptr = deq_ptr = 0; maybe_full = false; }
  }
};

template <class T, int Q, int E>
struct ListBuffer {
  uint64_t valid = 0, used = 0;
  uint8_t head[Q], tail[Q], next[E];
  T data[E];
  static constexpr uint64_t EMASK = (E == 64) ? ~0ull : ((1ull << E) - 1);
  bool push_ready() const { return (used & EMASK) != EMASK; }
  unsigned freeIdx() const { return ohToUInt(lowbit(~used & EMASK)); }
  const T& peek(unsigned idx) const { unsigned h = (idx < Q) ? head[idx] : 0; return data[h < E ? h : 0]; }
  bool isvalid(unsigned idx) const { return idx < 64 && ((valid >> idx) & 1); }
  void step(bool reset, bool push, unsigned pidx, const T& pdata, bool pop, unsigned qidx) {
    if (!push && !pop) { if (reset) { valid = 0; used = 0; } return; }
    uint64_t valid_set = 0, valid_clr = 0, used_set = 0, used_clr = 0;
    unsigned fi = freeIdx();
    unsigned push_tail = (pidx < Q) ? tail[pidx] : 0;
    bool push_valid = isvalid(pidx);
    unsigned pop_head = (qidx < Q) ? head[qidx] : 0;
    unsigned pop_tail = (qidx < Q) ? tail[qidx] : 0;
    unsigned pop_next = (pop_head < E) ? next[pop_head] : 0;
    if (push) {
      valid_set = 1ull << pidx; used_set = 1ull << fi;
      data[fi] = pdata;
      if (push_valid) next[push_tail] = fi; else head[pidx] = fi;
      tail[pidx] = fi;
    }
    if (pop) {
      used_clr = 1ull << pop_head;
      if (pop_head == pop_tail) valid_clr = 1ull << qidx;
      head[qidx] = (push && push_valid && push_tail == pop_head) ? fi : pop_next;
    }
    used = (used & ~used_clr) | used_set;
    valid = (valid & ~valid_clr) | valid_set;
    if (reset) { valid = 0; used = 0; }
  }
};

struct PutA { IBeat data{}; uint32_t mask = 0; bool corrupt = false; };
struct PutC { IBeat data{}; bool corrupt = false; };

struct OutA { uint8_t opcode = 0, param = 0, size = 0, source = 0; uint64_t address = 0; uint8_t mask = 0; uint64_t data = 0; bool corrupt = false; };
struct OutC { uint8_t opcode = 0, param = 0, size = 0, source = 0; uint64_t address = 0; uint64_t data = 0; bool corrupt = false; };
struct InC { uint8_t opcode = 0, param = 0, size = 0, source = 0; uint64_t address = 0; IBeat data{}; bool corrupt = false; };
struct InD { uint8_t opcode = 0, param = 0, size = 0, source = 0, sink = 0; bool denied = false; uint64_t data = 0; bool corrupt = false; };
struct BsAdr { bool noop = false; uint8_t way = 0; uint16_t set = 0; uint8_t beat = 0; uint8_t mask = 0; };
struct DirWrite { uint16_t set = 0; uint8_t way = 0; DirEntry data; };
struct SrcCReq { uint8_t opcode = 0, param = 0, source = 0; uint32_t tag = 0; uint16_t set = 0; uint8_t way = 0; bool dirty = false; };

struct Sched {
  bool a_valid = false, b_valid = false, c_valid = false, d_valid = false, e_valid = false, x_valid = false, dir_valid = false, reload = false;
  uint32_t a_tag = 0; uint16_t a_set = 0; uint8_t a_param = 0; bool a_block = false;
  uint8_t b_param = 0; uint32_t b_tag = 0; uint16_t b_set = 0; uint8_t b_clients = 0;
  SrcCReq c;
  DReq d;
  uint8_t e_sink = 0;
  uint16_t dir_set = 0; uint8_t dir_way = 0; DirEntry dir_data;
};

struct MSHR {
  bool request_valid = false; Req request; bool meta_valid = false; DirResult meta;
  bool s_rprobe = 0, w_rprobeackfirst = 0, w_rprobeacklast = 0, s_release = 0, w_releaseack = 0, s_pprobe = 0,
       s_acquire = 0, s_flush = 0, w_grantfirst = 0, w_grantlast = 0, w_grant = 0, w_pprobeackfirst = 0,
       w_pprobeacklast = 0, w_pprobeack = 0, s_probeack = 0, s_grantack = 0, s_execute = 0, w_grantack = 0, s_writeback = 0;
  uint8_t sink = 0; bool gotT = false, bad_grant = false; uint8_t probes_done = 0, probes_toN = 0; bool probes_noT = false;
};

struct MshrOut {
  bool valid; uint16_t set; uint32_t tag; uint8_t way; bool blockB, nestB, blockC, nestC;
  bool sched_valid; Sched s; DirResult fmw; uint8_t excluded;
};

static inline uint64_t expandAddress(uint32_t tag, uint16_t set) { return ((uint64_t)tag << (setBits + offsetBits)) | ((uint64_t)set << offsetBits); }

} // namespace l2m

struct InclusiveCacheModel : ::boomcpp::Module<InclusiveCachePorts> {
  using Req = l2m::Req; using DReq = l2m::DReq; using DirEntry = l2m::DirEntry; using DirResult = l2m::DirResult;
  static constexpr int NM = l2m::NM;

  // ---------------- state ----------------
  l2m::MSHR mshr[NM];
  uint32_t robin_filter;
  uint32_t directoryFanout; bool dirFanoutAlloc;
  // directory
  std::vector<DirEntry> dir;    // [set*8+way]
  uint16_t wipeCount; bool wipeOff; bool ren1;
  DirEntry dir_regout[8]; uint32_t dir_tag; uint16_t dir_set; uint16_t lfsr;
  l2m::Queue<l2m::DirWrite, 1> dirq;
  // requests list buffer
  l2m::ListBuffer<Req, 3 * l2m::NM, l2m::secondary> requests;
  // sinkA
  l2m::ListBuffer<l2m::PutA, l2m::putLists, l2m::putBeats> pbA;
  uint64_t listsA; uint8_t a_counter; uint8_t a_put_reg;
  // sinkC
  l2m::Queue<l2m::InC, 2> inCq;
  l2m::ListBuffer<l2m::PutC, l2m::relLists, l2m::relBeats> pbC;
  uint8_t listsC; uint8_t c_counter; uint8_t c_put_reg; bool c_resp_reg; uint16_t c_set_reg; uint8_t c_beat_reg;
  l2m::Queue<l2m::BsAdr, 1> sinkC_bsq; l2m::IBeat sinkC_dat;
  // sinkD
  l2m::Queue<l2m::InD, 2> outDq;
  uint8_t d_counter; uint8_t d_source_reg; uint8_t d_beat_reg;
  // sourceA / E / X
  l2m::Queue<l2m::OutA, 2> outAq;
  l2m::Queue<uint8_t, 2> outEq;
  l2m::Queue<uint8_t, 1> srcXq;
  // sourceB
  uint8_t b_remain; uint32_t b_tag_reg; uint16_t b_set_reg; uint8_t b_param_reg;
  // sourceC
  uint8_t sc_busy, sc_beat; l2m::SrcCReq sc_req_reg;
  bool sc_s2_valid, sc_s3_valid; l2m::SrcCReq sc_s2_req, sc_s3_req;
  l2m::Queue<l2m::OutC, l2m::outerBeats + 4> scq;
  l2m::Queue<l2m::OutC, 2> outCq;
  // sourceD
  bool sd_busy, s1_block_r; uint8_t s1_counter; DReq s1_req_reg; bool s1_latch_bypass; uint8_t s1_bypass_reg;
  l2m::Queue<l2m::IBeat, 3> sdq; bool sdq_enq_d1, sdq_enq_d2;
  bool s2_full, s2_valid_pb; uint8_t s2_beat; uint8_t s2_bypass; DReq s2_req; bool s2_last, s2_need_r, s2_need_pb, s2_retires, s2_need_d;
  l2m::PutA s2_pdata_reg;
  bool s3_full, s3_valid_d; uint8_t s3_beat; uint8_t s3_bypass; DReq s3_req; bool s3_last; l2m::PutA s3_pdata; bool s3_need_pb, s3_retires, s3_need_r;
  bool s4_full; uint8_t s4_beat; bool s4_need_r, s4_need_bs, s4_need_pb; DReq s4_req; uint8_t s4_adjusted_opcode; l2m::PutA s4_pdata; l2m::IBeat s4_rdata;
  DReq s5_req, s6_req; uint8_t s5_beat, s6_beat; l2m::IBeat s5_dat, s6_dat, s7_dat;
  uint8_t r_pre_s3_4_bypass; l2m::IBeat r_s3_bypass_inner;
  // banked store
  std::vector<uint64_t> bank[l2m::numBanks];
  uint64_t bs_sram_out[l2m::numBanks]; bool bs_ren_d[l2m::numBanks]; uint64_t bs_regout[l2m::numBanks];
  uint32_t regselC_d1, regselC_d2, regselD_d1, regselD_d2;
  // perf counters
  uint64_t perf[18];

  // ---------------- wires (evaluate -> latch) ----------------
  l2m::MshrOut mo[NM]; bool mdirty[NM];
  struct W {
    uint32_t selOH; uint8_t sel; unsigned mshr_request; l2m::Sched sch;
    bool srcA_ready, srcB_ready, srcC_ready, srcD_ready, srcE_ready, srcX_ready, dirw_ready;
    // request
    bool req_valid, req_ready; Req req; bool reqFromC, reqFromA;
    uint32_t setMatches; bool alloc, blockB, blockC, nestB, nestC, queue;
    uint32_t lowerMatches1, prioFilter;
    bool bypass_any, will_reload, will_pop; unsigned pop_index;
    bool mshr_uses_directory, alloc_uses_directory, mshr_uses_directory_for_lb;
    bool push_valid; unsigned push_index; uint32_t mshr_insertOH;
    bool alloc_valid[NM]; Req alloc_bits[NM]; bool alloc_repeat[NM];
    bool dir_read_valid; uint16_t dir_read_set; uint32_t dir_read_tag; uint32_t dirFanoutNext;
    l2m::DirResult dir_result;
    // nested wb
    uint16_t nwb_set; uint32_t nwb_tag; bool b_toN, b_toB, b_clr_dirty, c_set_dirty;
    // sinkA
    bool a_first, a_hasData, a_fire, a_req_valid, a_push_valid, a_lists_set; uint64_t a_freeOH; uint8_t a_freeIdx, a_put; uint8_t a_beats1;
    bool pbA_pop; unsigned pbA_idx; bool pbA_last;
    // sinkC
    bool c_valid; l2m::InC cb; bool c_first, c_last, c_hasData; uint8_t c_beat, c_beats1; bool c_raw_resp, c_resp; uint16_t c_set, c_ioset;
    bool c_bs_valid, c_bs_ready; l2m::BsAdr c_bs; bool c_resp_valid; bool c_ready, c_req_valid, c_push_valid, c_lists_set;
    uint8_t c_freeOH, c_freeIdx, c_put; uint8_t c_way;
    bool pbC_pop; unsigned pbC_idx; bool pbC_last;
    // sinkD
    bool d_valid; l2m::InD db; bool d_first, d_last, d_hasData; uint8_t d_beat, d_beats1; uint8_t d_source; uint8_t d_way; uint16_t d_set;
    bool grant_safe, evict_safe; bool d_bs_ready; bool d_ready, d_bs_valid, d_resp_valid; l2m::BsAdr d_bs;
    // sourceB
    bool b_valid, b_fire, b_req_fire; uint8_t b_next;
    // sourceC
    l2m::SrcCReq sc_req; bool sc_want_data, sc_bs_valid, sc_bs_ready, sc_s2_latch, sc_req_fire;
    bool scq_enq, scq_deq; l2m::OutC scq_enq_bits; bool outCq_deq;
    // sourceA/E
    bool outA_enq; l2m::OutA outA_bits; bool outE_enq; bool outA_deq, outE_deq, outD_enq, outD_deq;
    // sourceD
    DReq s1_req; uint8_t s1_x_bypass, s1_bypass, s1_mask; bool s1_grant, s1_need_r, s1_valid_r, s1_need_pb, s1_single, s1_retires;
    uint8_t s1_beats1, s1_beat; bool s1_last, s1_first, s1_valid, s2_ready, s3_ready, s4_ready, s2_valid, s3_valid;
    bool s2_latch, s3_latch, s4_latch, retire, pb_ready; l2m::PutA s2_pdata; l2m::IBeat s3_rdata, s3_bypass_data;
    bool radr_ready, wadr_ready; l2m::IBeat atomics_out; uint8_t s3_adjusted_opcode;
    bool sdq_deq_valid; l2m::IBeat sdq_deq_bits; bool sdq_deq_ready; bool sdq_do_enq, sdq_do_deq;
    uint8_t pre_s3_4_bypass; l2m::IBeat s3_bypass_inner_next; bool d_ready_in; bool radr_fire;
    uint8_t wmask; bool bank_conflict;
    // banked store
    uint32_t bankEnC, bankEnD;
    bool b_rd[l2m::numBanks], b_wr[l2m::numBanks]; uint32_t b_idx[l2m::numBanks]; uint64_t b_wdata[l2m::numBanks];
    uint64_t sourceC_dat; l2m::IBeat sourceD_rdat;
    // perf
    uint64_t perf_inc[18];
  } w;

  // ---------------- fixed-point memo (not model state) ----------------
  // If a full latch() left every state byte except the perf counters unchanged, then evaluate()/latch() on the same
  // inputs are deterministic: the outputs are cached_out_ with the counter words refreshed from perf[], the state stays
  // and the counters advance by the same increments (inc_cached_) every cycle.  State = members mshr..perf (contiguous,
  // declaration order; the counters end it) plus the dir/bank arrays (tracked by mem_written_).
  //   Why the increments repeat: perf_latch() computes them from the MSHRs, the scheduler registers, wipeCount and the
  //   evaluate() wires w / mo, i.e. from the non-counter state and the inputs alone (perf[] is read only into the output
  //   words), and latch_full() is deterministic in the same values; so a cycle whose latch changed nothing but the
  //   counters is followed, on the same inputs, by cycles that do exactly the same (iteration 64: before, a cycle with a
  //   valid MSHR was never a fixed point because its occupancy counters tick; during a memory wait that is most cycles).
  //   The check build (no BOOMCPP_TRUST_SCHEDULE) runs the full evaluate() and latch() on every fast cycle and aborts
  //   if an output word, a non-counter state byte or a counter increment differs from what the fast path produced.
  using InT = decltype(ports.in); using OutT = decltype(ports.out);
  static constexpr size_t SNAP_MAX = 8192;
  bool fix_ = false, fast_ = false, mem_written_ = false, prev_valid_ = false;
  // out_cached_: ports.out holds cached_out_ (set when latch() caches the outputs and by the fast path; cleared by a full
  // evaluation), so the fast path restores the cached outputs only when a full evaluation with other inputs overwrote them.
  // n_full_evals counts the evaluations that may change the outputs (kernel/merged.hh LeafNode::evaluate_report).
  bool out_cached_ = false, inc_any_ = false; uint64_t n_full_evals = 0;   // inc_any_: some cached counter increment is nonzero
  InT key_in_{}, prev_in_{};
  OutT cached_out_{};
  alignas(64) unsigned char snap_[SNAP_MAX];
  // the counter increments of the fixed point live in the tail of snap_ (the state snapshot uses its head; the layout of
  // the model object, and thereby of everything the tree places after it, is unchanged from before iteration 64)
  static constexpr size_t INC_OFF = SNAP_MAX - 18 * sizeof(uint64_t);
  uint64_t* inc_cached_() { return reinterpret_cast<uint64_t*>(snap_ + INC_OFF); }
  unsigned char* state_begin() { return reinterpret_cast<unsigned char*>(&mshr[0]); }
  size_t state_size() { return (size_t)(reinterpret_cast<unsigned char*>(perf + 18) - state_begin()); }
  size_t state_noperf_size() { return (size_t)(reinterpret_cast<unsigned char*>(&perf[0]) - state_begin()); }
  static_assert(offsetof(OutT, l2PerfCounters_17) == offsetof(OutT, l2PerfCounters_0) + 17 * 8, "perf counter output words contiguous");
  void store_perf_out_() {   // the counter output words (and the cached copy they must stay equal to) <- perf[]
    uint64_t* o = &ports.out.l2PerfCounters_0; uint64_t* c = &cached_out_.l2PerfCounters_0;
    for (int i = 0; i < 18; i++) { o[i] = perf[i]; c[i] = perf[i]; }
  }
  void fast_eval_() {   // fix_ holds and ports.in == key_in_
    if (!out_cached_) { ports.out = cached_out_; out_cached_ = true; ++n_full_evals; }
    if (inc_any_) { store_perf_out_(); ++n_full_evals; }   // the counters advanced: the outputs changed
    fast_ = true;
#ifndef BOOMCPP_TRUST_SCHEDULE
    { const OutT want = ports.out; evaluate_full();   // check build: the full evaluation must reproduce the fast path's outputs
      if (std::memcmp(&want, &ports.out, sizeof(OutT)) != 0) { fprintf(stderr, "InclusiveCache fixed-point fast path: outputs differ from a full evaluation\n"); abort(); } }
#endif
  }

  static constexpr int SETS_ALL = l2m::SETS * l2m::WAYS;

  void init() override {
    fix_ = fast_ = prev_valid_ = out_cached_ = inc_any_ = false; std::memset(inc_cached_(), 0, 18 * sizeof(uint64_t));
    for (auto& m : mshr) m = l2m::MSHR();
    for (auto& d : mdirty) d = true;
    robin_filter = 0; directoryFanout = 0; dirFanoutAlloc = false;
    dir.assign(SETS_ALL, DirEntry());
    wipeCount = 0; wipeOff = false; ren1 = false;
    for (auto& e : dir_regout) e = DirEntry();
    dir_tag = 0; dir_set = 0; lfsr = 0;
    dirq = decltype(dirq)();
    requests = decltype(requests)();
    pbA = decltype(pbA)(); listsA = 0; a_counter = 0; a_put_reg = 0;
    inCq = decltype(inCq)(); pbC = decltype(pbC)(); listsC = 0; c_counter = 0; c_put_reg = 0; c_resp_reg = false; c_set_reg = 0; c_beat_reg = 0;
    sinkC_bsq = decltype(sinkC_bsq)(); sinkC_dat = l2m::IBeat{};
    outDq = decltype(outDq)(); d_counter = 0; d_source_reg = 0; d_beat_reg = 0;
    outAq = decltype(outAq)(); outEq = decltype(outEq)(); srcXq = decltype(srcXq)();
    for (auto& x : outEq.ram) x = 0; for (auto& x : srcXq.ram) x = 0;
    b_remain = 0; b_tag_reg = 0; b_set_reg = 0; b_param_reg = 0;
    sc_busy = 0; sc_beat = 0; sc_req_reg = l2m::SrcCReq(); sc_s2_valid = sc_s3_valid = false; sc_s2_req = sc_s3_req = l2m::SrcCReq();
    scq = decltype(scq)(); outCq = decltype(outCq)();
    sd_busy = s1_block_r = false; s1_counter = 0; s1_req_reg = DReq(); s1_latch_bypass = false; s1_bypass_reg = 0;
    sdq = decltype(sdq)(); for (auto& x : sdq.ram) x = l2m::IBeat{}; sdq_enq_d1 = sdq_enq_d2 = false;
    s2_full = s2_valid_pb = false; s2_beat = 0; s2_bypass = false; s2_req = DReq(); s2_last = s2_need_r = s2_need_pb = s2_retires = s2_need_d = false; s2_pdata_reg = l2m::PutA();
    s3_full = s3_valid_d = false; s3_beat = 0; s3_bypass = false; s3_req = DReq(); s3_last = false; s3_pdata = l2m::PutA(); s3_need_pb = s3_retires = s3_need_r = false;
    s4_full = false; s4_beat = 0; s4_need_r = s4_need_bs = s4_need_pb = false; s4_req = DReq(); s4_adjusted_opcode = 0; s4_pdata = l2m::PutA(); s4_rdata = l2m::IBeat{};
    s5_req = s6_req = DReq(); s5_beat = s6_beat = 0; s5_dat = s6_dat = s7_dat = l2m::IBeat{};
    r_pre_s3_4_bypass = 0; r_s3_bypass_inner = l2m::IBeat{};
    for (int i = 0; i < l2m::numBanks; i++) { bank[i].assign(l2m::rowEntries, 0); bs_sram_out[i] = 0; bs_ren_d[i] = false; bs_regout[i] = 0; }
    regselC_d1 = regselC_d2 = regselD_d1 = regselD_d2 = 0;
    for (auto& p : perf) p = 0;
  }

  // ---------------- MSHR combinational ----------------
  void mshr_comb(int idx) {
    using namespace l2m;
    const MSHR& m = mshr[idx]; MshrOut& o = mo[idx];
    const Req& r = m.request; const DirResult& meta = m.meta;
    o.valid = m.request_valid; o.set = r.set; o.tag = r.tag; o.way = meta.way;
    o.blockB = !m.meta_valid || ((!m.w_releaseack || !m.w_rprobeacklast || !m.w_pprobeacklast) && !m.w_grantfirst);
    o.nestB = m.meta_valid && m.w_releaseack && m.w_rprobeacklast && m.w_pprobeacklast && !m.w_grantfirst;
    o.blockC = !m.meta_valid;
    o.nestC = m.meta_valid && (!m.w_rprobeackfirst || !m.w_pprobeackfirst || !m.w_grantfirst);
    bool no_wait = m.w_rprobeacklast && m.w_releaseack && m.w_grantlast && m.w_pprobeacklast && m.w_grantack;
    Sched& s = o.s;
    s.a_valid = !m.s_acquire && m.s_release && m.s_pprobe;
    s.b_valid = !m.s_rprobe || !m.s_pprobe;
    s.c_valid = (!m.s_release && m.w_rprobeackfirst) || (!m.s_probeack && m.w_pprobeackfirst);
    s.d_valid = !m.s_execute && m.w_pprobeack && m.w_grant;
    s.e_valid = !m.s_grantack && m.w_grantfirst;
    s.x_valid = !m.s_flush && m.w_releaseack;
    s.dir_valid = (!m.s_release && m.w_rprobeackfirst) || (!m.s_writeback && no_wait);
    s.reload = no_wait;
    o.sched_valid = s.a_valid || s.b_valid || s.c_valid || s.d_valid || s.e_valid || s.x_valid || s.dir_valid;

    bool req_clientBit = clientBit(r.source);
    bool req_needT = needT(r.opcode, r.param);
    bool req_acquire = r.opcode == AcquireBlock || r.opcode == AcquirePerm;
    bool meta_no_clients = !meta.clients;
    bool req_promoteT = req_acquire && (meta.hit ? (meta_no_clients && meta.state == TIP) : m.gotT);
    DirResult f = meta;
    if (r.prio & 4) {
      f.dirty = meta.dirty || (r.opcode & 1);
      f.state = (r.param != TtoT && meta.state == TRUNK) ? TIP : meta.state;
      f.clients = meta.clients & ~(isToN(r.param) ? (uint8_t)req_clientBit : 0) & 1;
      f.hit = true;
    } else if (r.control) {
      if (meta.hit) { f.dirty = false; f.state = INVALID; f.clients = meta.clients & ~m.probes_toN & 1; }
      f.hit = false;
    } else {
      f.dirty = (meta.hit && meta.dirty) || !(r.opcode & 4);
      uint8_t st;
      if (req_needT) st = req_acquire ? TRUNK : TIP;
      else if (!meta.hit) st = m.gotT ? (req_acquire ? TRUNK : TIP) : BRANCH;
      else switch (meta.state) {
        case INVALID: st = BRANCH; break;
        case BRANCH: st = BRANCH; break;
        case TRUNK: st = TIP; break;
        default: st = (meta_no_clients && req_acquire) ? TRUNK : TIP; break;
      }
      f.state = st;
      f.clients = ((meta.hit ? (meta.clients & ~m.probes_toN) : 0) | (req_acquire ? (uint8_t)req_clientBit : 0)) & 1;
      f.tag = r.tag;
      f.hit = true;
    }
    if (m.bad_grant) {
      if (meta.hit) { f.hit = true; f.dirty = false; f.state = BRANCH; f.clients = meta.clients & ~m.probes_toN & 1; }
      else { f.hit = false; f.dirty = false; f.state = INVALID; f.clients = 0; }
    }
    o.fmw = f;
    bool honour_BtoT = meta.hit && (meta.clients & req_clientBit);
    uint8_t excluded = (meta.hit && (r.prio & 1) && skipProbeN(r.opcode)) ? (uint8_t)req_clientBit : 0;
    o.excluded = excluded;
    s.a_tag = r.tag; s.a_set = r.set;
    s.a_param = req_needT ? (meta.hit ? BtoT : NtoT) : NtoB;
    s.a_block = r.size != offsetBits || !(r.opcode == PutFullData || r.opcode == AcquirePerm);
    s.b_param = !m.s_rprobe ? toN : ((r.prio & 2) ? r.param : (req_needT ? toN : toB));
    s.b_tag = !m.s_rprobe ? meta.tag : r.tag;
    s.b_set = r.set;
    s.b_clients = meta.clients & ~excluded & 1;
    s.c.opcode = meta.dirty ? ReleaseData : Release;
    s.c.param = meta.state == BRANCH ? BtoN : TtoN;
    s.c.source = 0; s.c.tag = meta.tag; s.c.set = r.set; s.c.way = meta.way; s.c.dirty = meta.dirty;
    static_cast<Req&>(s.d) = r;
    if (req_acquire) {
      switch (r.param) {
        case NtoB: s.d.param = req_promoteT ? NtoT : NtoB; break;
        case BtoT: s.d.param = honour_BtoT ? BtoT : NtoT; break;
        case NtoT: s.d.param = NtoT; break;
        default: break;
      }
    }
    s.d.sink = 0; s.d.way = meta.way; s.d.bad = m.bad_grant;
    s.e_sink = m.sink;
    s.dir_set = r.set; s.dir_way = meta.way;
    if (!m.s_release) s.dir_data = DirEntry(); else s.dir_data = static_cast<const DirEntry&>(f);
  }

  // ---------------- evaluate ----------------
  void evaluate() override {
    if (fix_ && boomcpp::equal_words<sizeof(InT)>(&ports.in, &key_in_)) { fast_eval_(); return; }   // inline compare (kernel/copy.hh)
    fast_ = false; out_cached_ = false; ++n_full_evals;
    evaluate_full();
  }
  // The owner guarantees ports.in is unchanged since the previous evaluate() (kernel/merged.hh evaluate_unwritten_out).
  // If that one took the fast path (fast_: fix_ held and the inputs matched key_in_; latch() then left everything but the
  // counters as it was), this one does too: the outputs are in place except for the counter words, which are refreshed.
  void evaluate_unwritten() {
#ifndef BOOMCPP_TRUST_SCHEDULE
    if (fast_ && (!fix_ || !out_cached_ || std::memcmp(&ports.in, &key_in_, sizeof(InT)) != 0 || std::memcmp(&ports.out, &cached_out_, sizeof(OutT)) != 0)) {
      fprintf(stderr, "InclusiveCache evaluate_unwritten: fast-path invariant broken\n"); abort(); }
#endif
    if (fast_) { fast_eval_(); return; }
    evaluate();
  }

  void evaluate_full() {
    using namespace l2m;
    auto& in = ports.in; auto& out = ports.out;
    for (int i = 0; i < NM; i++) if (mdirty[i]) { mshr_comb(i); mdirty[i] = false; }

    // ---- source readies ----
    w.srcA_ready = !outAq.full();
    w.srcB_ready = b_remain == 0;
    bool sc_room = scq.count() <= 1;
    w.srcC_ready = !sc_busy && sc_room;
    w.srcD_ready = !sd_busy;
    w.srcE_ready = !outEq.full();
    w.srcX_ready = !srcXq.full();
    w.dirw_ready = !dirq.full();

    // ---- MSHR arbitration ----
    bool stall[NM];
    const MshrOut& bc = mo[NM - 2]; const MshrOut& cm = mo[NM - 1];
    for (int i = 0; i < NM - 2; i++)
      stall[i] = (bc.valid && mo[i].set == bc.set) || (cm.valid && mo[i].set == cm.set);
    stall[NM - 2] = cm.valid && bc.set == cm.set;
    stall[NM - 1] = false;
    unsigned mreq = 0;
    for (int i = 0; i < NM; i++) {
      const Sched& s = mo[i].s;
      bool ok = mo[i].sched_valid && !stall[i] &&
                (w.srcA_ready || !s.a_valid) && (w.srcB_ready || !s.b_valid) && (w.srcC_ready || !s.c_valid) &&
                (w.srcD_ready || !s.d_valid) && (w.srcE_ready || !s.e_valid) && (w.srcX_ready || !s.x_valid) &&
                (w.dirw_ready || !s.dir_valid);
      if (ok) mreq |= 1u << i;
    }
    w.mshr_request = mreq;
    unsigned robin_request = (mreq << NM) | (mreq & robin_filter);
    unsigned sel2 = lowbit(robin_request);
    w.selOH = ((sel2 >> NM) | sel2) & NM_MASK;
    w.sel = ohToUInt(w.selOH);
    if (w.selOH) w.sch = mo[w.sel].s; else w.sch = Sched();
    Sched& sch = w.sch;
    uint32_t scheduleTag = w.selOH ? mo[w.sel].tag : 0;
    uint16_t scheduleSet = w.selOH ? mo[w.sel].set : 0;
    sch.c.source = (sch.c.opcode & 2) ? w.sel : 0;
    sch.d.sink = w.sel;
    sch.dir_set = scheduleSet;

    // nested writeback
    bool select_c = (w.selOH >> (NM - 1)) & 1, select_bc = (w.selOH >> (NM - 2)) & 1;
    w.nwb_set = select_c ? cm.set : bc.set;
    w.nwb_tag = select_c ? cm.tag : bc.tag;
    w.b_toN = select_bc && bc.s.dir_valid && bc.s.dir_data.state == INVALID;
    w.b_toB = select_bc && bc.s.dir_valid && bc.s.dir_data.state == BRANCH;
    w.b_clr_dirty = select_bc && bc.s.dir_valid;
    w.c_set_dirty = select_c && cm.s.dir_valid && cm.s.dir_data.dirty;

    // ---- SourceB ----
    {
      bool busy = b_remain != 0;
      uint8_t todo = busy ? b_remain : sch.b_clients;
      w.b_next = lowbit(todo) & 1;
      w.b_valid = busy || sch.b_valid;
      w.b_fire = w.b_valid && in.auto_in_b_ready;
      w.b_req_fire = sch.b_valid && !busy;
      uint32_t tag = !busy ? sch.b_tag : b_tag_reg;
      uint16_t set = !busy ? sch.b_set : b_set_reg;
      uint8_t param = !busy ? sch.b_param : b_param_reg;
      out.auto_in_b_valid = w.b_valid;
      out.auto_in_b_bits_param = param & 3;
      out.auto_in_b_bits_address = expandAddress(tag, set);
    }

    // ---- SourceA / SourceE ----
    w.outA_enq = sch.a_valid && w.srcA_ready;
    w.outA_bits.opcode = sch.a_block ? AcquireBlock : AcquirePerm;
    w.outA_bits.param = sch.a_param; w.outA_bits.size = offsetBits;
    w.outA_bits.source = w.sel;
    w.outA_bits.address = expandAddress(sch.a_tag, sch.a_set); w.outA_bits.mask = (1u << outerBeatBytes) - 1; w.outA_bits.data = 0; w.outA_bits.corrupt = false;
    w.outE_enq = sch.e_valid && w.srcE_ready;
    {
      const OutA& h = outAq.head();
      out.auto_out_a_valid = !outAq.empty();
      out.auto_out_a_bits_opcode = h.opcode; out.auto_out_a_bits_param = h.param; out.auto_out_a_bits_size = h.size;
      out.auto_out_a_bits_source = h.source; out.auto_out_a_bits_address = h.address; out.auto_out_a_bits_mask = h.mask;
      out.auto_out_a_bits_data = h.data; out.auto_out_a_bits_corrupt = h.corrupt;
      w.outA_deq = !outAq.empty() && in.auto_out_a_ready;
      out.auto_out_e_valid = !outEq.empty();
      out.auto_out_e_bits_sink = outEq.head();
      w.outE_deq = !outEq.empty();
    }

    auto hazard_safe = [&](uint8_t way, uint16_t set) {
      return (!sd_busy || way != s1_req_reg.way || set != s1_req_reg.set) &&
             (!s2_full || way != s2_req.way || set != s2_req.set) &&
             (!s3_full || way != s3_req.way || set != s3_req.set) &&
             (!s4_full || way != s4_req.way || set != s4_req.set);
    };

    // ---- SourceC front ----
    {
      SrcCReq rq = sc_busy ? sc_req_reg : sch.c;
      w.sc_req = rq;
      w.sc_want_data = sc_busy || (sch.c_valid && sc_room && sch.c.dirty);
      w.evict_safe = hazard_safe(rq.way, rq.set);
      w.sc_bs_valid = (sc_beat != 0 || w.evict_safe) && w.sc_want_data;
      w.sc_req_fire = sch.c_valid && w.srcC_ready;
    }

    // ---- SinkC front ----
    {
      w.c_valid = !inCq.empty();
      w.cb = inCq.head();
      const InC& c = w.cb;
      w.c_hasData = c.opcode & 1;
      w.c_beats1 = w.c_hasData ? ((((1u << c.size) - 1) & (blockBytes - 1)) >> innerBeatShift) : 0;
      uint8_t counter1 = (c_counter - 1) & innerBeatMask;
      w.c_first = c_counter == 0;
      w.c_last = c_counter == 1 || w.c_beats1 == 0;
      w.c_beat = w.c_beats1 & ~counter1 & innerBeatMask;
      w.c_raw_resp = c.opcode == ProbeAck || c.opcode == ProbeAckData;
      w.c_resp = w.c_valid ? w.c_raw_resp : c_resp_reg;
      w.c_set = (c.address >> offsetBits) & SETMASK;
      w.c_ioset = w.c_valid ? w.c_set : c_set_reg;
      uint8_t way = 0;
      if (bc.valid && bc.set == w.c_ioset) way = bc.way;
      else for (int i = 0; i < NM - 2; i++) if (mo[i].valid && mo[i].set == w.c_ioset) way |= mo[i].way;
      w.c_way = way;
      w.c_bs_ready = true; // pipe queue whose output always drains (sinkC has top bank priority)
      w.c_bs_valid = w.c_resp && (!w.c_first || (w.c_valid && w.c_hasData));
      w.c_bs.noop = !w.c_valid; w.c_bs.way = way; w.c_bs.set = w.c_ioset;
      w.c_bs.beat = w.c_valid ? w.c_beat : c_beat_reg; w.c_bs.mask = innerWordMask;
      w.c_resp_valid = w.c_resp && w.c_valid && (w.c_first || w.c_last) && (!w.c_hasData || w.c_bs_ready);
      w.c_freeOH = lowbit(~listsC & ((1u << relLists) - 1)) & ((1u << relLists) - 1);
      w.c_freeIdx = ohToUInt(w.c_freeOH);
      w.c_put = w.c_first ? w.c_freeIdx : c_put_reg;
    }
    bool c_buf_block = w.c_hasData && !pbC.push_ready();
    bool c_set_block = w.c_hasData && w.c_first && listsC == ((1u << relLists) - 1);
    w.c_req_valid = !w.c_resp && w.c_valid && w.c_first && !c_buf_block && !c_set_block;

    // ---- SinkA front ----
    {
      w.a_hasData = !(in.auto_in_a_bits_opcode & 4);
      w.a_beats1 = w.a_hasData ? ((((1u << in.auto_in_a_bits_size) - 1) & (blockBytes - 1)) >> innerBeatShift) : 0;
      w.a_first = a_counter == 0;
      uint64_t lm = (1ull << putLists) - 1;
      w.a_freeOH = lowbit(~listsA & lm) & lm;
      w.a_freeIdx = ohToUInt(w.a_freeOH);
      w.a_put = w.a_first ? w.a_freeIdx : a_put_reg;
    }
    bool a_buf_block = w.a_hasData && !pbA.push_ready();
    bool a_set_block = w.a_hasData && w.a_first && listsA == ((1ull << putLists) - 1);
    w.a_req_valid = in.auto_in_a_valid && w.a_first && !a_buf_block && !a_set_block;

    // ---- Scheduler request ----
    bool dir_ready = (wipeCount >> setBits) & 1;
    bool x_req_valid = false;
    w.req_valid = dir_ready && (w.a_req_valid || x_req_valid || w.c_req_valid);
    Req rq;
    if (w.c_req_valid) {
      rq.prio = 4; rq.control = false; rq.opcode = w.cb.opcode; rq.param = w.cb.param; rq.size = w.cb.size; rq.source = w.cb.source;
      rq.offset = w.cb.address & (blockBytes - 1); rq.set = (w.cb.address >> offsetBits) & SETMASK; rq.tag = (w.cb.address >> (offsetBits + setBits)) & TAGMASK; rq.put = w.c_put;
    } else {
      rq.prio = 1; rq.control = false; rq.opcode = in.auto_in_a_bits_opcode; rq.param = in.auto_in_a_bits_param; rq.size = in.auto_in_a_bits_size;
      rq.source = in.auto_in_a_bits_source; rq.offset = in.auto_in_a_bits_address & (blockBytes - 1); rq.set = (in.auto_in_a_bits_address >> offsetBits) & SETMASK;
      rq.tag = (in.auto_in_a_bits_address >> (offsetBits + setBits)) & TAGMASK; rq.put = w.a_put;
    }
    w.req = rq;
    uint32_t setMatches = 0;
    for (int i = 0; i < NM; i++) if (mo[i].valid && mo[i].set == rq.set) setMatches |= 1 << i;
    w.setMatches = setMatches;
    w.alloc = !setMatches;
    bool bB = false, bC = false, nB = false, nC = false;
    for (int i = 0; i < NM; i++) if ((setMatches >> i) & 1) { bB |= mo[i].blockB; bC |= mo[i].blockC; nB |= mo[i].nestB; nC |= mo[i].nestC; }
    w.blockB = bB && (rq.prio & 2); w.blockC = bC && (rq.prio & 4);
    w.nestB = nB && (rq.prio & 2); w.nestC = nC && (rq.prio & 4);
    uint32_t prioFilter = (((rq.prio >> 2) & 1u) << (NM - 1)) | ((uint32_t)!(rq.prio & 1) << (NM - 2)) | ((1u << (NM - 2)) - 1);
    w.prioFilter = prioFilter;
    uint32_t lowerMatches = setMatches & prioFilter;
    w.queue = lowerMatches && !w.nestB && !w.nestC && !w.blockB && !w.blockC;
    const uint32_t topC = 1u << (NM - 1), topBC = 1u << (NM - 2);
    uint32_t lowerMatches1 = (lowerMatches & topC) ? topC : (lowerMatches & topBC) ? topBC : lowerMatches;
    w.lowerMatches1 = lowerMatches1;
    uint64_t rv = requests.valid;
    uint64_t selRep = (uint64_t)w.selOH | ((uint64_t)w.selOH << NM) | ((uint64_t)w.selOH << (2 * NM));
    uint64_t selected_requests = selRep & rv;
    bool a_pop = selected_requests & NM_MASK, b_pop = (selected_requests >> NM) & NM_MASK, c_pop = (selected_requests >> (2 * NM)) & NM_MASK;
    auto bmatch = [&](bool lm, bool ap, bool bp, bool cp) {
      return lm && ((cp || (rq.prio & 4)) ? !cp : ((bp || (rq.prio & 2)) ? !bp : !ap));
    };
    bool bypassMatches = bmatch((w.selOH & lowerMatches1) != 0, a_pop, b_pop, c_pop);
    bool may_pop = a_pop || b_pop || c_pop;
    bool bypass = w.req_valid && w.queue && bypassMatches;
    w.bypass_any = bypass;
    w.will_reload = sch.reload && (may_pop || bypass);
    w.will_pop = sch.reload && may_pop && !bypass;
    uint64_t prio_requests = ~(~rv | (rv >> NM) | (rv >> (2 * NM))) & ((1ull << (3 * NM)) - 1);
    w.pop_index = ohToUInt(selRep & prio_requests);
    const Req& lbdata = requests.peek(w.pop_index);
    bool lb_tag_mismatch = scheduleTag != lbdata.tag;
    bool mud_anb = sch.reload && may_pop && lb_tag_mismatch;
    w.mshr_uses_directory_for_lb = w.will_pop && lb_tag_mismatch;
    w.mshr_uses_directory = w.will_reload && scheduleTag != (bypass ? rq.tag : lbdata.tag);
    uint32_t validOH = 0; for (int i = 0; i < NM; i++) if (mo[i].valid) validOH |= 1u << i;
    bool mshr_free = (~validOH & prioFilter & NM_MASK) != 0;
    bool bypassQueue = sch.reload && bypassMatches;
    bool rac = (w.alloc && !mud_anb && mshr_free) ||
               (w.nestB && !mud_anb && !bc.valid && !cm.valid) ||
               (w.nestC && !mud_anb && !cm.valid);
    w.req_ready = rac || (w.queue && (bypassQueue || requests.push_ready()));
    w.alloc_uses_directory = w.req_valid && rac;
    w.dir_read_valid = w.mshr_uses_directory || w.alloc_uses_directory;
    w.dir_read_set = w.mshr_uses_directory_for_lb ? scheduleSet : rq.set;
    w.dir_read_tag = w.mshr_uses_directory_for_lb ? lbdata.tag : rq.tag;
    w.push_valid = w.req_valid && w.queue && !bypassQueue;
    {
      unsigned lm1 = ohToUInt(lowerMatches1);
      unsigned idx = 0;
      if (rq.prio & 1) idx |= lm1;
      if (rq.prio & 2) idx |= lm1 + NM;
      if (rq.prio & 4) idx |= lm1 + 2 * NM;
      w.push_index = idx;
    }
    uint32_t notValid = ~validOH & NM_MASK;
    w.mshr_insertOH = lowbit(notValid) & prioFilter;
    for (int i = 0; i < NM; i++) {
      bool sel = (w.selOH >> i) & 1;
      bool ap = (rv >> i) & 1, bp = (rv >> (i + NM)) & 1, cp = (rv >> (i + 2 * NM)) & 1;
      bool bm = bmatch((lowerMatches1 >> i) & 1, ap, bp, cp);
      bool mp = ap || bp || cp;
      bool byp = w.req_valid && w.queue && bm;
      bool wr = mo[i].s.reload && (mp || byp);
      Req ab = byp ? rq : lbdata;
      ab.set = mo[i].set;
      w.alloc_repeat[i] = ab.tag == mo[i].tag;
      w.alloc_bits[i] = ab;
      w.alloc_valid[i] = sel && wr;
      if (w.req_valid && w.alloc && ((w.mshr_insertOH >> i) & 1) && !mud_anb) {
        w.alloc_valid[i] = true; w.alloc_bits[i] = rq; w.alloc_repeat[i] = false;
      }
    }
    if (w.req_valid && w.nestB && !bc.valid && !cm.valid && !mud_anb) {
      w.alloc_valid[NM - 2] = true; w.alloc_bits[NM - 2] = rq; w.alloc_repeat[NM - 2] = false;
    }
    if (w.req_valid && w.nestC && !cm.valid && !mud_anb) {
      w.alloc_valid[NM - 1] = true; w.alloc_bits[NM - 1] = rq; w.alloc_repeat[NM - 1] = false;
    }
    {
      uint32_t dirTarget = w.alloc ? w.mshr_insertOH : (w.nestB ? (1u << (NM - 2)) : (1u << (NM - 1)));
      w.dirFanoutNext = w.mshr_uses_directory ? w.selOH : (w.alloc_uses_directory ? dirTarget : 0);
    }
    bool req_fire_ready = dir_ready && w.req_ready;
    bool c_req_ready = req_fire_ready;
    bool a_req_ready = req_fire_ready && !(w.c_req_valid || x_req_valid);

    // ---- SinkA ready ----
    {
      bool req_block = w.a_first && !a_req_ready;
      bool a_ready = !req_block && !a_buf_block && !a_set_block;
      out.auto_in_a_ready = a_ready;
      w.a_fire = in.auto_in_a_valid && a_ready;
      w.a_push_valid = in.auto_in_a_valid && w.a_hasData && !req_block && !a_set_block;
      w.a_lists_set = in.auto_in_a_valid && w.a_first && w.a_hasData && !req_block && !a_buf_block;
    }
    // ---- SinkC ready ----
    {
      bool req_block = w.c_first && !c_req_ready;
      w.c_ready = w.c_raw_resp ? (!w.c_hasData || w.c_bs_ready) : (!req_block && !c_buf_block && !c_set_block);
      w.c_push_valid = !w.c_resp && w.c_valid && w.c_hasData && !req_block && !c_set_block;
      w.c_lists_set = !w.c_resp && w.c_valid && w.c_first && w.c_hasData && !req_block && !c_buf_block;
      out.auto_in_c_ready = !inCq.full();
    }

    // ---- Directory result ----
    {
      bool bypass_valid = dirq.full();
      const DirWrite& bp = dirq.head();
      uint8_t victimWay = (lfsr >> (10 - clog2(WAYS))) & (WAYS - 1);   // lfsrBits = 10
      bool setQuash = bypass_valid && bp.set == dir_set;
      bool tagMatch = bp.data.tag == dir_tag;
      bool wayMatch = bp.way == victimWay;
      uint8_t hits = 0;
      for (int i = 0; i < WAYS; i++)
        if (dir_regout[i].tag == dir_tag && dir_regout[i].state != INVALID && (!setQuash || i != bp.way)) hits |= 1 << i;
      DirResult r;
      if (hits) {
        DirEntry e;
        for (int i = 0; i < WAYS; i++) if ((hits >> i) & 1) { e.dirty |= dir_regout[i].dirty; e.state |= dir_regout[i].state; e.clients |= dir_regout[i].clients; e.tag |= dir_regout[i].tag; }
        static_cast<DirEntry&>(r) = e;
      } else if (setQuash && (tagMatch || wayMatch)) static_cast<DirEntry&>(r) = bp.data;
      else static_cast<DirEntry&>(r) = dir_regout[victimWay];
      r.hit = hits || (setQuash && tagMatch && bp.data.state != INVALID);
      r.way = hits ? ohToUInt(hits) : ((setQuash && tagMatch) ? bp.way : victimWay);
      w.dir_result = r;
    }

    // ---- SinkD front ----
    {
      w.d_valid = !outDq.empty();
      w.db = outDq.head();
      const InD& d = w.db;
      w.d_hasData = d.opcode & 1;
      w.d_beats1 = w.d_hasData ? ((((1u << d.size) - 1) & (blockBytes - 1)) >> outerBeatShift) : 0;
      uint8_t counter1 = (d_counter - 1) & outerBeatMask;
      w.d_first = d_counter == 0;
      w.d_last = d_counter == 1 || w.d_beats1 == 0;
      w.d_beat = w.d_beats1 & ~counter1 & outerBeatMask;
      w.d_source = w.d_valid ? d.source : d_source_reg;
      w.d_way = w.d_source < NM ? mo[w.d_source].way : 0;
      w.d_set = w.d_source < NM ? mo[w.d_source].set : 0;
      w.grant_safe = hazard_safe(w.d_way, w.d_set);
      w.d_bs_valid = !w.d_first || (w.d_valid && w.grant_safe);
      w.d_bs.noop = !w.d_valid || !w.d_hasData; w.d_bs.way = w.d_way; w.d_bs.set = w.d_set;
      w.d_bs.beat = w.d_valid ? w.d_beat : d_beat_reg; w.d_bs.mask = 1;
    }

    // ---- SourceD stage 1 (pre-ready) ----
    bool req_d_valid = sch.d_valid;
    {
      w.s1_req = sd_busy ? s1_req_reg : sch.d;
      const DReq& r = w.s1_req;
      w.s1_beat = ((r.offset >> innerBeatShift) | s1_counter) & innerBeatMask;
      bool m2 = s2_req.set == r.set && s2_req.way == r.way && s2_beat == w.s1_beat && s2_full && s2_retires;
      bool m3 = s3_req.set == r.set && s3_req.way == r.way && s3_beat == w.s1_beat && s3_full && s3_retires;
      bool m4 = s4_req.set == r.set && s4_req.way == r.way && s4_beat == w.s1_beat && s4_full;
      w.s1_x_bypass = (m2 ? maskGen(s2_req.offset, s2_req.size) : 0) | (m3 ? maskGen(s3_req.offset, s3_req.size) : 0) |
                      (m4 ? maskGen(s4_req.offset, s4_req.size) : 0);
      w.s1_bypass = s1_latch_bypass ? w.s1_x_bypass : s1_bypass_reg;
      w.s1_mask = maskGen(r.offset, r.size) & ~w.s1_bypass & innerWordMask;
      w.s1_grant = (r.opcode == AcquireBlock && r.param == BtoT) || r.opcode == AcquirePerm;
      w.s1_need_r = w.s1_mask != 0 && (r.prio & 1) && r.opcode != Hint && !w.s1_grant && (r.opcode != PutFullData || r.size < clog2(writeBytes));
      w.s1_valid_r = (sd_busy || req_d_valid) && w.s1_need_r && !s1_block_r;
      w.s1_need_pb = (r.prio & 1) ? !(r.opcode & 4) : (r.opcode & 1);
      w.s1_single = (r.prio & 1) ? (r.opcode == Hint || w.s1_grant) : (r.opcode == Release);
      w.s1_retires = !w.s1_single;
      w.s1_beats1 = w.s1_single ? 0 : ((((1u << r.size) - 1) & (blockBytes - 1)) >> innerBeatShift);
      w.s1_last = s1_counter == w.s1_beats1;
      w.s1_first = s1_counter == 0;
    }

    // ---- BankedStore arbitration ----
    // priority: sinkC, sourceC, sinkD, sourceDw, sourceDr.  A request of `ports` write words occupies
    // `ports` adjacent banks of group (addr % (numBanks/ports)); row index = addr / (numBanks/ports).
    struct BR { bool valid; bool noop; bool wen; bool inner; uint8_t way; uint16_t set; uint8_t beat; uint32_t mask; const uint64_t* data;
                uint32_t sel, en; bool ready; uint32_t index; };
    BR br[5];
    {
      static const uint64_t zeros[IW] = {};
      const BsAdr& qc = sinkC_bsq.head();
      w.wmask = 0;
      for (int k = 0; k < IW; k++) if ((s4_pdata.mask >> (k * writeBytes)) & ((1u << writeBytes) - 1)) w.wmask |= 1u << k;
      w.atomics_out = atomics(s4_req.prio & 4, s4_adjusted_opcode, s4_req.param, s4_pdata.mask, s4_pdata.data, s4_rdata);
      br[0] = {!sinkC_bsq.empty(), qc.noop, true, true, qc.way, qc.set, qc.beat, qc.mask, sinkC_dat.w};
      br[1] = {w.sc_bs_valid, false, false, false, w.sc_req.way, w.sc_req.set, sc_beat, 1, zeros};
      br[2] = {w.d_bs_valid, w.d_bs.noop, true, false, w.d_bs.way, w.d_bs.set, w.d_bs.beat, 1, &w.db.data};
      br[3] = {s4_full && s4_need_bs, false, true, true, s4_req.way, s4_req.set, s4_beat, w.wmask, w.atomics_out.w};
      br[4] = {w.s1_valid_r, false, false, true, w.s1_req.way, w.s1_req.set, w.s1_beat, w.s1_mask, zeros};
      uint32_t sum = 0;
      for (int k = 0; k < 5; k++) {
        BR& b = br[k];
        const int ports = b.inner ? IW : 1;
        const int groups = numBanks / ports, gbits = clog2(groups), beatBits = b.inner ? innerBeatBits : outerBeatBits;
        const uint32_t pmask = (1u << ports) - 1;
        uint32_t a = ((uint32_t)b.way << (setBits + beatBits)) | ((uint32_t)b.set << beatBits) | b.beat;
        unsigned g = a & (groups - 1);
        b.index = a >> gbits;
        uint32_t m = b.mask & pmask;
        b.ready = !((sum >> (g * ports)) & m);
        b.sel = b.valid ? (m << (g * ports)) : 0;
        b.en = (b.noop || !b.ready) ? 0 : b.sel;
        sum |= b.sel;
      }
      for (int i = 0; i < numBanks; i++) {
        bool en = false; int who = -1;
        for (int k = 0; k < 5; k++) { if ((br[k].en >> i) & 1) en = true; if (who < 0 && ((br[k].sel >> i) & 1)) who = k; }
        bool wen = who >= 0 ? br[who].wen : false;
        uint32_t idx = who >= 0 ? br[who].index : 0;
        w.b_wr[i] = wen && en; w.b_rd[i] = !wen && en; w.b_idx[i] = idx;
        w.b_wdata[i] = who >= 0 ? br[who].data[br[who].inner ? (i % IW) : 0] : 0;
      }
      w.bankEnC = br[1].en; w.bankEnD = br[4].en;
      w.bank_conflict = false;
      for (int k = 0; k < 5; k++) if (br[k].valid && !br[k].ready) w.bank_conflict = true;
      w.sc_bs_ready = br[1].ready;
      w.radr_ready = br[4].ready;
      w.wadr_ready = br[3].ready;
      w.d_bs_ready = br[2].ready;
      w.d_ready = w.d_bs_ready && (!w.d_first || w.grant_safe);
      w.d_resp_valid = (w.d_first || w.d_last) && w.d_valid && w.d_ready;
      uint64_t dc = 0; IBeat dd{};
      for (int i = 0; i < numBanks; i++) { if ((regselC_d2 >> i) & 1) dc |= bs_regout[i]; if ((regselD_d2 >> i) & 1) dd.w[i % IW] |= bs_regout[i]; }
      w.sourceC_dat = dc; w.sourceD_rdat = dd;
    }

    // ---- SourceC rest ----
    {
      bool fire = w.sc_bs_valid && w.sc_bs_ready;
      w.sc_s2_latch = w.sc_want_data ? fire : w.sc_req_fire;
      w.scq_enq = sc_s3_valid && !scq.full();
      OutC& c = w.scq_enq_bits;
      c.opcode = sc_s3_req.opcode; c.param = sc_s3_req.param; c.size = offsetBits; c.source = sc_s3_req.source;
      c.address = expandAddress(sc_s3_req.tag, sc_s3_req.set); c.data = w.sourceC_dat; c.corrupt = false;
      w.scq_deq = !scq.empty() && in.auto_out_c_ready;
      const OutC& h = scq.head();
      out.auto_out_c_valid = !scq.empty();
      out.auto_out_c_bits_opcode = h.opcode; out.auto_out_c_bits_param = h.param; out.auto_out_c_bits_size = h.size;
      out.auto_out_c_bits_source = h.source; out.auto_out_c_bits_address = h.address; out.auto_out_c_bits_data = h.data;
      out.auto_out_c_bits_corrupt = h.corrupt;
    }

    // ---- SourceD ready chain ----
    {
      bool d_ready = in.auto_in_d_ready;
      w.s4_ready = !s3_retires || !s4_full || w.wadr_ready || !s4_need_bs;
      w.s3_valid = s3_full && (!s3_valid_d || d_ready);
      w.s3_ready = !s3_full || (w.s4_ready && (!s3_valid_d || d_ready));
      bool pbA_ok = pbA.isvalid(s2_req.put);
      bool pbC_ok = pbC.isvalid(s2_req.put % relLists);
      w.pb_ready = (s2_req.prio & 1) ? pbA_ok : pbC_ok;
      w.s2_valid = s2_full && (!s2_valid_pb || w.pb_ready);
      w.s2_ready = !s2_full || (w.s3_ready && (!s2_valid_pb || w.pb_ready));
      w.s1_valid = (sd_busy || req_d_valid) && (!w.s1_valid_r || w.radr_ready);
      w.radr_fire = w.s1_valid_r && w.radr_ready;
      w.s2_latch = w.s1_valid && w.s2_ready;
      w.s3_latch = w.s2_valid && w.s3_ready;
      w.s4_latch = w.s3_valid && s3_retires && w.s4_ready;
      w.retire = s4_full && (w.wadr_ready || !s4_need_bs);
      w.pbA_pop = s2_valid_pb && (s2_req.prio & 1) && pbA_ok; w.pbA_idx = s2_req.put; w.pbA_last = s2_last;
      w.pbC_pop = s2_valid_pb && !(s2_req.prio & 1) && pbC_ok; w.pbC_idx = s2_req.put % relLists; w.pbC_last = s2_last;
      PutA raw;
      if (s2_req.prio & 1) raw = pbA.peek(s2_req.put);
      else { const PutC& pc = pbC.peek(s2_req.put % relLists); raw.data = pc.data; raw.mask = innerByteMask; raw.corrupt = pc.corrupt; }
      w.s2_pdata = s2_valid_pb ? raw : s2_pdata_reg;
      bool enq_valid = sdq_enq_d2;
      bool empty = sdq.empty();
      w.sdq_deq_valid = !empty || enq_valid;
      w.sdq_deq_bits = empty ? w.sourceD_rdat : sdq.head();
      w.sdq_deq_ready = w.s3_valid && w.s4_ready && s3_need_r;
      w.sdq_do_enq = enq_valid && !sdq.full();
      w.sdq_do_deq = w.sdq_deq_ready && w.sdq_deq_valid;
      if (empty) { w.sdq_do_deq = false; if (w.sdq_deq_ready) w.sdq_do_enq = false; }
      const DReq& pre_s3_req = w.s3_latch ? s2_req : s3_req;
      const DReq& pre_s4_req = w.s4_latch ? s3_req : s4_req;
      const DReq& pre_s5_req = w.retire ? s4_req : s5_req;
      const DReq& pre_s6_req = w.retire ? s5_req : s6_req;
      uint8_t pre_s3_beat = w.s3_latch ? s2_beat : s3_beat;
      uint8_t pre_s4_beat = w.s4_latch ? s3_beat : s4_beat;
      uint8_t pre_s5_beat = w.retire ? s4_beat : s5_beat;
      uint8_t pre_s6_beat = w.retire ? s5_beat : s6_beat;
      const IBeat& pre_s5_dat = w.retire ? w.atomics_out : s5_dat;
      const IBeat& pre_s6_dat = w.retire ? s5_dat : s6_dat;
      const IBeat& pre_s7_dat = w.retire ? s6_dat : s7_dat;
      bool pre_s4_full = w.s4_latch || (!(w.wadr_ready || !s4_need_bs) && s4_full);
      bool m4 = pre_s4_req.set == pre_s3_req.set && pre_s4_req.way == pre_s3_req.way && pre_s4_beat == pre_s3_beat && pre_s4_full;
      bool m5 = pre_s5_req.set == pre_s3_req.set && pre_s5_req.way == pre_s3_req.way && pre_s5_beat == pre_s3_beat;
      bool m6 = pre_s6_req.set == pre_s3_req.set && pre_s6_req.way == pre_s3_req.way && pre_s6_beat == pre_s3_beat;
      w.pre_s3_4_bypass = m4 ? maskGen(pre_s4_req.offset, pre_s4_req.size) : 0;
      uint32_t b5 = m5 ? maskGen(pre_s5_req.offset, pre_s5_req.size) : 0;
      uint32_t b6 = m6 ? maskGen(pre_s6_req.offset, pre_s6_req.size) : 0;
      for (int k = 0; k < IW; k++) {
        w.s3_bypass_inner_next.w[k] = ((b5 >> k) & 1) ? pre_s5_dat.w[k] : (((b6 >> k) & 1) ? pre_s6_dat.w[k] : pre_s7_dat.w[k]);
        w.s3_bypass_data.w[k] = ((r_pre_s3_4_bypass >> k) & 1) ? w.atomics_out.w[k] : r_s3_bypass_inner.w[k];
        w.s3_rdata.w[k] = ((s3_bypass >> k) & 1) ? w.s3_bypass_data.w[k] : w.sdq_deq_bits.w[k];
      }
      w.s3_adjusted_opcode = s3_req.bad ? Get : s3_req.opcode;
      static const uint8_t resp_opcode_tbl[8] = {AccessAck, AccessAck, AccessAckData, AccessAckData, AccessAckData, HintAck, 0, Grant};
      bool s3_acq = s3_req.opcode == AcquireBlock || s3_req.opcode == AcquirePerm;
      uint8_t opc;
      if (s3_req.prio & 1) opc = (s3_req.opcode == AcquireBlock) ? (s3_req.param == BtoT ? Grant : GrantData) : resp_opcode_tbl[s3_req.opcode];
      else opc = ReleaseAck;
      out.auto_in_d_valid = s3_valid_d;
      out.auto_in_d_bits_opcode = opc;
      out.auto_in_d_bits_param = ((s3_req.prio & 1) && s3_acq) ? (s3_req.param != NtoB ? toT : toB) : 0;
      out.auto_in_d_bits_size = s3_req.size;
      out.auto_in_d_bits_source = s3_req.source;
      out.auto_in_d_bits_sink = s3_req.sink;
      out.auto_in_d_bits_denied = s3_req.bad;
      for (int k = 0; k < IW; k++) l2m::portWord(out.auto_in_d_bits_data, k) = w.s3_rdata.w[k];
      out.auto_in_d_bits_corrupt = s3_req.bad && (opc & 1);
    }

    out.auto_out_d_ready = !outDq.full();
    w.outD_enq = in.auto_out_d_valid && !outDq.full();
    w.outD_deq = w.d_valid && w.d_ready;

    // ---- ctrl port (unused in traces; Config register readout) ----
    out.auto_ctrls_ctrl_in_a_ready = 1;
    out.auto_ctrls_ctrl_in_d_valid = in.auto_ctrls_ctrl_in_a_valid;
    out.auto_ctrls_ctrl_in_d_bits_opcode = in.auto_ctrls_ctrl_in_a_bits_opcode == 4 ? 1 : 0;
    out.auto_ctrls_ctrl_in_d_bits_size = in.auto_ctrls_ctrl_in_a_bits_size;
    out.auto_ctrls_ctrl_in_d_bits_source = in.auto_ctrls_ctrl_in_a_bits_source;
    out.auto_ctrls_ctrl_in_d_bits_data = ((in.auto_ctrls_ctrl_in_a_bits_address & 0xff8) == 0) ? (uint64_t)(1 | (WAYS << 8) | (setBits << 16) | (offsetBits << 24)) : 0;   // Config: banks, ways, lgSets, lgBlockBytes

    // ---- perf counters ----
    out.l2PerfCounters_0 = perf[0]; out.l2PerfCounters_1 = perf[1]; out.l2PerfCounters_2 = perf[2];
    out.l2PerfCounters_3 = perf[3]; out.l2PerfCounters_4 = perf[4]; out.l2PerfCounters_5 = perf[5];
    out.l2PerfCounters_6 = perf[6]; out.l2PerfCounters_7 = perf[7]; out.l2PerfCounters_8 = perf[8];
    out.l2PerfCounters_9 = perf[9]; out.l2PerfCounters_10 = perf[10]; out.l2PerfCounters_11 = perf[11];
    out.l2PerfCounters_12 = perf[12]; out.l2PerfCounters_13 = perf[13]; out.l2PerfCounters_14 = perf[14];
    out.l2PerfCounters_15 = perf[15]; out.l2PerfCounters_16 = perf[16]; out.l2PerfCounters_17 = perf[17];
  }

  static l2m::IBeat atomics(bool write, uint8_t opcode, uint8_t param, uint32_t mask, const l2m::IBeat& adata, const l2m::IBeat& din) {
    using l2m::IW; using l2m::IBeat;
    constexpr int NB = 8 * IW;   // bytes per inner beat
    bool adder = (param >> 2) & 1, unsig = (param >> 1) & 1, take_max = param & 1;
    IBeat ma{}, inv_d{}, sum{};
    for (int k = 0; k < IW; k++) {
      uint64_t mb = 0; for (int i = 0; i < 8; i++) if ((mask >> (8 * k + i)) & 1) mb |= 0xffull << (8 * i);
      ma.w[k] = mb & adata.w[k];
      inv_d.w[k] = adder ? din.w[k] : ~din.w[k];
    }
    { unsigned carry = 0;
      for (int k = 0; k < IW; k++) { unsigned __int128 t = (unsigned __int128)ma.w[k] + inv_d.w[k] + carry; sum.w[k] = (uint64_t)t; carry = (unsigned)(t >> 64); } }
    const uint32_t bmask = (NB >= 32) ? ~0u : ((1u << NB) - 1);
    uint32_t signBit = mask & ((1u << (NB - 1)) | ((~mask & bmask) >> 1));
    auto sign = [&](const IBeat& x) { uint32_t t = 0; for (int i = 0; i < NB; i++) t |= (uint32_t)((x.w[i / 8] >> (8 * (i % 8) + 7)) & 1) << i; return (t & signBit) != 0; };
    bool sign_a = sign(adata), sign_d = sign(din), sign_s = sign(sum);
    bool a_bigger_uneq = unsig == sign_a;
    bool a_bigger = (sign_a == sign_d) ? !sign_s : a_bigger_uneq;
    bool pick_a = take_max == a_bigger;
    static const uint8_t lutv[4] = {0x6, 0xe, 0x8, 0xc};
    uint8_t lut = lutv[param & 3];
    unsigned select;
    if (write) select = 1;
    else switch (opcode) {
      case 0: case 1: select = 1; break;
      case 2: select = adder ? 2 : (pick_a ? 1 : 0); break;
      case 3: select = 3; break;
      default: select = 0; break;
    }
    if (select == 0) return din;
    IBeat r{};
    for (int k = 0; k < IW; k++) {
      uint64_t logical = 0;
      if (select == 3) for (int i = 0; i < 64; i++) { unsigned a = (adata.w[k] >> i) & 1, d = (din.w[k] >> i) & 1; logical |= (uint64_t)((lut >> ((a << 1) | d)) & 1) << i; }
      uint64_t src[4] = {din.w[k], adata.w[k], sum.w[k], logical};
      for (int i = 0; i < 8; i++) {
        unsigned s = ((mask >> (8 * k + i)) & 1) ? select : 0;
        r.w[k] |= src[s] & (0xffull << (8 * i));
      }
    }
    return r;
  }

  // ---------------- latch ----------------
  void latch() override {
    if (fast_) {   // fixed point: the counters advance by the cached increments, nothing else changes
#ifndef BOOMCPP_TRUST_SCHEDULE
      // check build: run the full latch and verify the claim (the wires w / mo still hold the full evaluation's values:
      // fast_eval_() re-ran evaluate_full() above)
      { const size_t n = state_noperf_size(); std::memcpy(snap_, state_begin(), n);
        uint64_t p0[18]; std::memcpy(p0, perf, sizeof p0); mem_written_ = false;
        latch_full();
        bool ok = !mem_written_ && std::memcmp(snap_, state_begin(), n) == 0;
        for (int i = 0; i < 18; i++) ok = ok && perf[i] == p0[i] + inc_cached_()[i];
        if (!ok) { fprintf(stderr, "InclusiveCache fixed-point fast path: the full latch changed the state or the counter increments differ\n"); abort(); }
        return; }
#endif
      if (inc_any_) { const uint64_t* inc = inc_cached_(); for (int i = 0; i < 18; i++) perf[i] += inc[i]; }
      return;
    }
    // only bother snapshotting when the inputs repeat (a fixed point needs repeated inputs to be useful) and reset is off
    bool try_fix = prev_valid_ && !ports.in.reset && boomcpp::equal_words<sizeof(InT)>(&ports.in, &prev_in_) && state_noperf_size() <= INC_OFF;
    boomcpp::copy_words<sizeof(InT)>(&prev_in_, &ports.in); prev_valid_ = true;
    if (!try_fix) { fix_ = false; latch_full(); return; }
    const size_t n = state_noperf_size();
    boomcpp::copy_bytes(snap_, state_begin(), n);   // inline copies / compares (kernel/copy.hh), not libc calls
    uint64_t p0[18]; boomcpp::copy_words<sizeof p0>(p0, perf);
    mem_written_ = false;
    latch_full();
    fix_ = !mem_written_ && boomcpp::equal_bytes(snap_, state_begin(), n);
    if (fix_) {
      boomcpp::copy_words<sizeof(InT)>(&key_in_, &ports.in); boomcpp::copy_words<sizeof(ports.out)>(&cached_out_, &ports.out); out_cached_ = true;
      inc_any_ = false;
      uint64_t* inc = inc_cached_();
      for (int i = 0; i < 18; i++) { inc[i] = perf[i] - p0[i]; inc_any_ |= inc[i] != 0; }
    }
  }

  void latch_full() {
    using namespace l2m;
    auto& in = ports.in;
    bool rst = in.reset;
    const Sched& sch = w.sch;

    perf_latch(rst);

    // ---- MSHRs ----
    for (int i = 0; i < NM; i++) {
      const MSHR old = mshr[i];
      MSHR& m = mshr[i];
      const MshrOut& o = mo[i];
      if (old.meta_valid && old.meta.state != INVALID && w.nwb_set == old.request.set && w.nwb_tag == old.meta.tag) {
        if (w.b_clr_dirty) m.meta.dirty = false;
        if (w.c_set_dirty) m.meta.dirty = true;
        if (w.b_toB) m.meta.state = BRANCH;
        if (w.b_toN) m.meta.hit = false;
      }
      bool no_wait = old.w_rprobeacklast && old.w_releaseack && old.w_grantlast && old.w_pprobeacklast && old.w_grantack;
      if ((w.selOH >> i) & 1) {
        m.s_rprobe = true;
        if (old.w_rprobeackfirst) m.s_release = true;
        m.s_pprobe = true;
        if (old.s_release && old.s_pprobe) m.s_acquire = true;
        if (old.w_releaseack) m.s_flush = true;
        if (old.w_pprobeackfirst) m.s_probeack = true;
        if (old.w_grantfirst) m.s_grantack = true;
        if (old.w_pprobeack && old.w_grant) m.s_execute = true;
        if (no_wait) m.s_writeback = true;
        if (no_wait) { m.request_valid = false; m.meta_valid = false; }
      }
      if (w.c_resp_valid && w.c_set == o.set) {
        uint8_t probe_bit = clientBit(w.cb.source);
        bool last_probe = ((old.probes_done | probe_bit) & 1) == (old.meta.clients & ~o.excluded & 1);
        bool probe_toN = isToN(w.cb.param);
        m.probes_done = (old.probes_done | probe_bit) & 1;
        m.probes_toN = (old.probes_toN | (probe_toN ? probe_bit : 0)) & 1;
        m.probes_noT = old.probes_noT || w.cb.param != TtoT;
        m.w_rprobeackfirst = old.w_rprobeackfirst || last_probe;
        m.w_rprobeacklast = old.w_rprobeacklast || (last_probe && w.c_last);
        m.w_pprobeackfirst = old.w_pprobeackfirst || last_probe;
        m.w_pprobeacklast = old.w_pprobeacklast || (last_probe && w.c_last);
        bool set_pprobeack = last_probe && (w.c_last || old.request.offset == 0);
        m.w_pprobeack = old.w_pprobeack || set_pprobeack;
        uint32_t ctag = (w.cb.address >> (offsetBits + setBits)) & TAGMASK;
        if (old.meta.state != INVALID && ctag == old.meta.tag && w.c_hasData) m.meta.dirty = true;
      }
      if (w.d_resp_valid && w.db.source == i) {
        if (w.db.opcode == Grant || w.db.opcode == GrantData) {
          m.sink = w.db.sink; m.w_grantfirst = true; m.w_grantlast = w.d_last; m.bad_grant = w.db.denied;
          m.w_grant = old.request.offset == 0 || w.d_last;
          m.gotT = w.db.param == toT;
        } else if (w.db.opcode == ReleaseAck) {
          m.w_releaseack = true;
        }
      }
      if (in.auto_in_e_valid && in.auto_in_e_bits_sink == (unsigned)i) m.w_grantack = true;
      bool av = w.alloc_valid[i], arep = av && w.alloc_repeat[i];
      bool dv = (directoryFanout >> i) & 1;
      if (dv || arep) {
        DirResult new_meta = arep ? o.fmw : w.dir_result;
        const Req& nr = av ? w.alloc_bits[i] : old.request;
        bool new_needT = needT(nr.opcode, nr.param);
        uint8_t new_clientBit = clientBit(nr.source);
        uint8_t new_skipProbe = skipProbeN(nr.opcode) ? new_clientBit : 0;
        m.meta_valid = true; m.meta = new_meta;
        m.probes_done = 0; m.probes_toN = 0; m.probes_noT = false; m.gotT = false; m.bad_grant = false;
        m.s_rprobe = m.w_rprobeackfirst = m.w_rprobeacklast = m.s_release = m.w_releaseack = m.s_pprobe = m.s_acquire =
          m.s_flush = m.w_grantfirst = m.w_grantlast = m.w_grant = m.w_pprobeackfirst = m.w_pprobeacklast = m.w_pprobeack =
          m.s_probeack = m.s_grantack = m.s_execute = m.w_grantack = m.s_writeback = true;
        if (nr.prio & 4) {
          m.s_execute = false;
          if ((nr.opcode & 1) && !new_meta.dirty) m.s_writeback = false;
          if (isToB(nr.param) && new_meta.state == TRUNK) m.s_writeback = false;
          if (isToN(nr.param) && (new_meta.clients & new_clientBit)) m.s_writeback = false;
        } else if (nr.control) {
          m.s_flush = false;
          if (new_meta.hit) {
            m.s_release = false; m.w_releaseack = false;
            if (new_meta.clients) { m.s_rprobe = false; m.w_rprobeackfirst = false; m.w_rprobeacklast = false; }
          }
        } else {
          m.s_execute = false;
          if (!new_meta.hit && new_meta.state != INVALID) {
            m.s_release = false; m.w_releaseack = false;
            if (new_meta.clients) { m.s_rprobe = false; m.w_rprobeackfirst = false; m.w_rprobeacklast = false; }
          }
          if (!new_meta.hit || (new_meta.state == BRANCH && new_needT)) {
            m.s_acquire = false; m.w_grantfirst = false; m.w_grantlast = false; m.w_grant = false; m.s_grantack = false; m.s_writeback = false;
          }
          if (new_meta.hit && (new_needT || new_meta.state == TRUNK) && (new_meta.clients & ~new_skipProbe & 1)) {
            m.s_pprobe = false; m.w_pprobeackfirst = false; m.w_pprobeacklast = false; m.w_pprobeack = false; m.s_writeback = false;
          }
          if (nr.opcode == AcquireBlock || nr.opcode == AcquirePerm) { m.w_grantack = false; m.s_writeback = false; }
          if (!(nr.opcode & 4) && new_meta.hit && !new_meta.dirty) m.s_writeback = false;
        }
      }
      if (av) { m.request_valid = true; m.request = w.alloc_bits[i]; }
      if (std::memcmp(&old, &m, sizeof(MSHR)) != 0) mdirty[i] = true;
      if (rst) {
        mdirty[i] = true;
        m.request_valid = false; m.meta_valid = false;
        m.s_rprobe = m.w_rprobeackfirst = m.w_rprobeacklast = m.s_release = m.w_releaseack = m.s_pprobe = m.s_acquire =
          m.s_flush = m.w_grantfirst = m.w_grantlast = m.w_grant = m.w_pprobeackfirst = m.w_pprobeacklast = m.w_pprobeack =
          m.s_probeack = m.s_grantack = m.s_execute = m.w_grantack = m.s_writeback = true;
      }
    }

    // ---- scheduler regs ----
    if (w.mshr_request) {
      uint32_t s = w.selOH, ro = s;
      for (int k = 1; k < NM; k++) ro |= s >> k;
      robin_filter = ~ro & NM_MASK;
    }
    if (rst) robin_filter = 0;
    directoryFanout = w.dirFanoutNext;
    dirFanoutAlloc = !w.mshr_uses_directory && w.alloc_uses_directory;

    requests.step(rst, w.push_valid && requests.push_ready(), w.push_index, w.req, w.will_pop, w.pop_index);

    // ---- directory ----
    {
      bool wipeDone = (wipeCount >> setBits) & 1;
      bool ren = w.dir_read_valid;
      bool wen = (!wipeDone && !wipeOff) || dirq.full();
      if (ren) {
        for (int i = 0; i < WAYS; i++) dir_regout[i] = dir[w.dir_read_set * WAYS + i];
        dir_tag = w.dir_read_tag; dir_set = w.dir_read_set;
      }
      if (!ren && wen) {
        mem_written_ = true;
        if (wipeDone) { const DirWrite& d = dirq.head(); dir[d.set * WAYS + d.way] = d.data; }
        else { uint16_t ws = wipeCount & SETMASK; for (int i = 0; i < WAYS; i++) dir[ws * WAYS + i] = DirEntry(); }
      }
      bool deq = dirq.full() && !ren;
      DirWrite dw; dw.set = sch.dir_set; dw.way = sch.dir_way; dw.data = sch.dir_data;
      dirq.step(rst, sch.dir_valid && !dirq.full(), dw, deq);
      if (!wipeDone && !wipeOff) wipeCount++;
      if (ren) {
        unsigned fb = (lfsr ^ (lfsr >> 2) ^ (lfsr >> 3) ^ (lfsr >> 5)) & 1;
        lfsr = (uint16_t)((lfsr >> 1) | (fb << 15));
      }
      ren1 = ren;
      wipeOff = false;
      if (rst) { wipeCount = 0; wipeOff = true; ren1 = false; lfsr = 1; }
    }

    // ---- SinkA ----
    {
      if (w.a_fire) a_counter = w.a_first ? w.a_beats1 : ((a_counter - 1) & innerBeatMask);
      if (w.a_first) a_put_reg = w.a_freeIdx;
      uint64_t lists_set = w.a_lists_set ? w.a_freeOH : 0;
      uint64_t lists_clr = (w.pbA_pop && w.pbA_last) ? (1ull << w.pbA_idx) : 0;
      PutA pa; for (int k = 0; k < IW; k++) pa.data.w[k] = l2m::portWord(in.auto_in_a_bits_data, k); pa.mask = in.auto_in_a_bits_mask; pa.corrupt = in.auto_in_a_bits_corrupt;
      pbA.step(rst, w.a_push_valid && pbA.push_ready(), w.a_put, pa, w.pbA_pop, w.pbA_idx);
      listsA = (listsA | lists_set) & ~lists_clr;
      if (rst) { listsA = 0; a_counter = 0; }
    }
    // ---- SinkC ----
    {
      bool fire = w.c_valid && w.c_ready;
      if (fire) c_counter = w.c_first ? w.c_beats1 : ((c_counter - 1) & innerBeatMask);
      if (w.c_valid) { c_resp_reg = w.c_raw_resp; c_set_reg = w.c_set; c_beat_reg = (w.c_beat + (w.c_bs_ready ? 1 : 0)) & innerBeatMask; }
      if (w.c_first) c_put_reg = w.c_freeIdx;
      bool bs_fire = w.c_bs_valid && w.c_bs_ready;
      if (bs_fire) sinkC_dat = w.cb.data;
      sinkC_bsq.step(rst, bs_fire, w.c_bs, !sinkC_bsq.empty());
      uint8_t lists_set = w.c_lists_set ? w.c_freeOH : 0;
      uint8_t lists_clr = (w.pbC_pop && w.pbC_last) ? (1u << w.pbC_idx) : 0;
      PutC pc; pc.data = w.cb.data; pc.corrupt = w.cb.corrupt;
      pbC.step(rst, w.c_push_valid && pbC.push_ready(), w.c_put % relLists, pc, w.pbC_pop, w.pbC_idx);
      listsC = (listsC | lists_set) & ~lists_clr & ((1u << relLists) - 1);
      InC ic; ic.opcode = in.auto_in_c_bits_opcode; ic.param = in.auto_in_c_bits_param; ic.size = in.auto_in_c_bits_size;
      ic.source = in.auto_in_c_bits_source; ic.address = in.auto_in_c_bits_address; for (int k = 0; k < IW; k++) ic.data.w[k] = l2m::portWord(in.auto_in_c_bits_data, k); ic.corrupt = in.auto_in_c_bits_corrupt;
      inCq.step(rst, in.auto_in_c_valid && !inCq.full(), ic, fire);
      if (rst) { listsC = 0; c_counter = 0; }
    }
    // ---- SinkD ----
    {
      if (w.outD_deq) d_counter = w.d_first ? w.d_beats1 : ((d_counter - 1) & outerBeatMask);
      if (w.d_valid) { d_source_reg = w.db.source; d_beat_reg = (w.d_beat + (w.d_bs_ready ? 1 : 0)) & outerBeatMask; }
      InD id; id.opcode = in.auto_out_d_bits_opcode; id.param = in.auto_out_d_bits_param; id.size = in.auto_out_d_bits_size;
      id.source = in.auto_out_d_bits_source; id.sink = in.auto_out_d_bits_sink; id.denied = in.auto_out_d_bits_denied;
      id.data = in.auto_out_d_bits_data; id.corrupt = in.auto_out_d_bits_corrupt;
      outDq.step(rst, w.outD_enq, id, w.outD_deq);
      if (rst) d_counter = 0;
    }
    // ---- SourceA / E / X ----
    outAq.step(rst, w.outA_enq, w.outA_bits, w.outA_deq);
    { uint8_t e = sch.e_sink; outEq.step(rst, w.outE_enq, e, w.outE_deq); }
    { uint8_t x = 0; srcXq.step(rst, sch.x_valid && !srcXq.full(), x, !srcXq.empty()); }
    // ---- SourceB ----
    {
      uint8_t set = w.b_req_fire ? (sch.b_clients & 1) : 0;
      uint8_t clr = w.b_fire ? w.b_next : 0;
      if (w.b_req_fire) { b_tag_reg = sch.b_tag; b_set_reg = sch.b_set; b_param_reg = sch.b_param; }
      b_remain = (b_remain | set) & ~clr & 1;
      if (rst) b_remain = 0;
    }
    // ---- SourceC ----
    {
      bool fire = w.sc_bs_valid && w.sc_bs_ready;
      bool last = sc_beat == outerBeatMask;
      if (!sc_busy && sch.c_valid) sc_req_reg = sch.c;
      bool room = scq.count() <= 1;
      if (sch.c_valid && room && sch.c.dirty) sc_busy = true;
      if (fire) { sc_beat = (sc_beat + 1) & outerBeatMask; if (last) { sc_busy = false; sc_beat = 0; } }
      if (sc_s2_valid) sc_s3_req = sc_s2_req;
      sc_s3_valid = sc_s2_valid;
      if (w.sc_s2_latch) sc_s2_req = w.sc_req;
      sc_s2_valid = w.sc_s2_latch;
      scq.step(rst, w.scq_enq, w.scq_enq_bits, w.scq_deq);
      if (rst) { sc_busy = 0; sc_beat = 0; }
    }
    // ---- SourceD ----
    {
      bool req_valid = sch.d_valid;
      if (!sd_busy && req_valid) s1_req_reg = sch.d;
      bool new_latch_bypass = !(sd_busy || req_valid) || w.s2_ready;
      if (s1_latch_bypass) s1_bypass_reg = w.s1_x_bypass;
      s1_latch_bypass = new_latch_bypass;
      if (w.radr_fire) s1_block_r = true;
      if (req_valid) sd_busy = true;
      if (w.s1_valid && w.s2_ready) {
        s1_counter = (s1_counter + 1) & innerBeatMask;
        s1_block_r = false;
        if (w.s1_last) { s1_counter = 0; sd_busy = false; }
      }
      sdq.step(rst, w.sdq_do_enq, w.sourceD_rdat, w.sdq_do_deq);
      sdq_enq_d2 = sdq_enq_d1; sdq_enq_d1 = w.radr_fire;
      if (w.retire) {
        s7_dat = s6_dat; s6_req = s5_req; s6_beat = s5_beat; s6_dat = s5_dat;
        s5_req = s4_req; s5_beat = s4_beat; s5_dat = w.atomics_out;
      }
      bool s4_clear = w.wadr_ready || !s4_need_bs;
      if (w.s4_latch) {
        s4_beat = s3_beat; s4_need_r = s3_need_r; s4_need_bs = s3_need_pb; s4_need_pb = s3_need_pb; s4_req = s3_req;
        s4_adjusted_opcode = w.s3_adjusted_opcode; s4_pdata = s3_pdata; s4_rdata = w.s3_rdata;
      }
      if (s4_clear) s4_full = false;
      if (w.s4_latch) s4_full = true;
      bool din = in.auto_in_d_ready;
      if (w.s3_latch) {
        s3_beat = s2_beat; s3_bypass = s2_bypass; s3_req = s2_req; s3_last = s2_last; s3_pdata = w.s2_pdata;
        s3_need_pb = s2_need_pb; s3_retires = s2_retires; s3_need_r = s2_need_r;
      }
      if (din) s3_valid_d = false;
      if (w.s3_valid && w.s4_ready) s3_full = false;
      if (w.s3_latch) { s3_valid_d = s2_need_d; s3_full = true; }
      if (s2_valid_pb) s2_pdata_reg = w.s2_pdata;
      if (w.s2_latch) {
        s2_beat = w.s1_beat; s2_bypass = w.s1_bypass; s2_req = w.s1_req; s2_last = w.s1_last; s2_need_r = w.s1_need_r;
        s2_need_pb = w.s1_need_pb; s2_retires = w.s1_retires; s2_need_d = !w.s1_need_pb || w.s1_first;
      }
      if (w.pb_ready) s2_valid_pb = false;
      if (w.s2_valid && w.s3_ready) s2_full = false;
      if (w.s2_latch) { s2_valid_pb = w.s1_need_pb; s2_full = true; }
      r_pre_s3_4_bypass = w.pre_s3_4_bypass;
      r_s3_bypass_inner = w.s3_bypass_inner_next;
      if (rst) {
        sd_busy = false; s1_block_r = false; s1_counter = 0;
        s2_full = s2_valid_pb = false; s3_full = s3_valid_d = false; s4_full = false;
      }
    }
    // ---- BankedStore ----
    for (int i = 0; i < numBanks; i++) {
      if (bs_ren_d[i]) bs_regout[i] = bs_sram_out[i];
      if (w.b_rd[i]) bs_sram_out[i] = bank[i][w.b_idx[i]];
      bs_ren_d[i] = w.b_rd[i];
      if (w.b_wr[i]) { bank[i][w.b_idx[i]] = w.b_wdata[i]; mem_written_ = true; }
    }
    regselC_d2 = regselC_d1; regselC_d1 = w.bankEnC;
    regselD_d2 = regselD_d1; regselD_d1 = w.bankEnD;
  }

  // ---------------- perf counters ----------------
  void perf_latch(bool rst) {
    uint64_t inc[18]; boomcpp::zero_words<sizeof inc>(inc);   // (the = {0} form became a libc memset call)
    // 13: occupancy of the abc MSHRs (BC not counted: verified with a Release allocated into BC);
    // 15: C MSHR (nested release) occupancy
    for (int i = 0; i < NM - 2; i++) if (mo[i].valid) inc[13]++;
    if (mo[NM - 1].valid) inc[15]++;
    if (dirFanoutAlloc) for (int i = 0; i < NM; i++) if ((directoryFanout >> i) & 1) {
      const Req& r = mshr[i].request;
      bool demand = (r.prio & 1) && !r.control && r.opcode != l2m::Hint;
      if (demand) { if (w.dir_result.hit) inc[8]++; else inc[4]++; }
    }
    {
      bool pend = false;
      for (int i = 0; i < NM; i++) {
        const l2m::MSHR& m = mshr[i]; const Req& r = m.request;
        bool demand = (r.prio & 1) && !r.control && r.opcode != l2m::Hint;
        if (m.request_valid && demand && m.s_acquire && !m.w_grantfirst) pend = true;
      }
      if (pend) inc[17] = 1;
    }
    if (w.sch.c_valid) { if (w.sch.c.opcode == l2m::ReleaseData) inc[10]++; else if (w.sch.c.opcode == l2m::Release) inc[11]++; }
    if (w.bank_conflict) inc[16]++;
    { bool full = true; for (int i = 0; i < NM - 2; i++) if (!mo[i].valid) full = false; if (full) inc[14]++; }
    if (w.req_valid && w.req_ready && ((wipeCount >> l2m::setBits) & 1) && w.queue) inc[9]++;
    for (int i = 0; i < 18; i++) perf[i] += inc[i];
    if (rst) for (auto& p : perf) p = 0;
  }
};

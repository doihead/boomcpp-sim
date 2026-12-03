#pragma once
// BoomTile glue (parent): everything not inside the tapped children
// (tlMasterXbar, TLFragmenter, IntXbar, HellaCacheArbiter, BoomPerfCounterDevice and wiring).
// Child<->child / port wiring is generated from BoomTile.sv into wiring.inc (gen/gen_wiring.py).
#include <cstdio>
#include "tools/perf/tma_counter_names.inc"   // the 110 BoomPerfCounterDevice counter names (RTL slot order)
#include "tile_composite.hh"
#include <cstddef>
#include <cstring>
#include <memory>
#include <type_traits>
#include "kernel/copy.hh"
#include <map>
#include <string>
#include "kernel/merged.hh"   // iter_stats() (diagnostics only).  NB: a forward declaration `namespace boomcpp {...}` here would open a
                              // nested m_tile::boomcpp inside the stitched tree and shadow ::boomcpp for the whole model (2026-10-12).
// ---- configuration (MediumBoomV3).  Everything below is derived from these.
namespace tile_params {
constexpr int systemBusWidthBits = 64;         // tlMasterXbar data width
constexpr int decodeWidth = 2;                 // core dispatch lanes (LSU dis_* / *_full vectors)
constexpr int memWidth = 1;                    // issue.mem.width (LSU clr_bsy = memWidth + 1)
constexpr int dcache_nMSHRs = 2, dcache_nMMIOs = 1;
constexpr int icache_prefetch = 0;             // icache sourceId = IdRange(0, 1 + prefetch)
constexpr int blockBytes = 64;                 // cache line (icache refill size 6)
constexpr int nPerfCounters = 110;             // BoomPerfCounterDevice counter slots (counters.inc)
// derived
constexpr int log2c(uint64_t x) { int r = 0; while ((1ull << r) < x) ++r; return r; }
constexpr int beatBytes = systemBusWidthBits / 8;
constexpr int beatShift = log2c(beatBytes);
constexpr uint64_t fullMask = beatBytes >= 64 ? ~0ull : (1ull << beatBytes) - 1;
constexpr int dataWords = systemBusWidthBits / 64;
constexpr int beatsBits = log2c(blockBytes / beatBytes) > 0 ? log2c(blockBytes / beatBytes) : 1;
constexpr uint64_t beatsMask = (1ull << beatsBits) - 1;
// TLXbar.mapInputIds: ranges padded to powers of two, largest first: dcache [0, 2^k), icache after it
constexpr int dcacheSrcBits = log2c(dcache_nMSHRs + 1 + dcache_nMMIOs);
constexpr uint64_t icacheSrcStart = 1ull << dcacheSrcBits;
constexpr int icacheSrcBits = log2c(1 + icache_prefetch);
constexpr uint64_t dcacheSrcMask = icacheSrcStart - 1;
}
// default construction (composite test driver): the model owns the children's port structs
struct BoomTileOwnedKids {
  BoomNonBlockingDCachePorts dcache{}; BoomFrontendPorts frontend{}; BoomCorePorts core{}; LSUPorts lsu{}; PTWPorts ptw{};
};
// per-section rdtsc accounting of the scheduled pass (BOOMCPP_TIMING builds only; printed by print_stats via iter_stats)
#ifdef BOOMCPP_TIMING
#define TILE_SEC(name, ...) do { static uint64_t& c__ = boomcpp::iter_stats()["tile sec " name]; const uint64_t t0__ = __rdtsc(); __VA_ARGS__; c__ += __rdtsc() - t0__; } while (0)
#else
#define TILE_SEC(name, ...) do { __VA_ARGS__; } while (0)
#endif
struct BoomTileModel : BoomTileComposite {
  using BoomTileComposite::BoomTileComposite;   // kids bundle (aliases of the children's ports) is passed in by the owner
  BoomTileModel() : BoomTileModel(std::make_unique<BoomTileOwnedKids>()) {}
  std::unique_ptr<BoomTileOwnedKids> owned_;
 private:
  explicit BoomTileModel(std::unique_ptr<BoomTileOwnedKids> o)
      : BoomTileComposite(BoomTileKids(o->dcache, o->frontend, o->core, o->lsu, o->ptw)), owned_(std::move(o)) {}
 public:
  // ---- tlMasterXbar state: TLArbiter(roundRobin) on A for {dcache, icache}
  uint64_t xa_beatsLeft = 0;   // beatsBits
  uint64_t xa_state = 0;       // one-hot (2)
  uint64_t xa_mask = 3;        // roundRobin mask (2)
  // ---- perf counter device state
  uint64_t snapshot[tile_params::nPerfCounters], snapshot2[tile_params::nPerfCounters];
  bool snapshotValid = 0, snapshot2Valid = 0;
  uint64_t readSelect = 0, controlWrite = 0, controlWrite2 = 0;
  bool controlWriteValid = 0, controlWrite2Valid = 0;

  // ---- glue wires (names match BoomTile.sv)
  uint64_t _intXbar_auto_anon_out_0, _intXbar_auto_anon_out_1, _intXbar_auto_anon_out_2,
      _intXbar_auto_anon_out_3, _intXbar_auto_anon_out_4;
  uint64_t _hellaCacheArb_io_mem_req_bits_addr, _hellaCacheArb_io_mem_req_valid, _hellaCacheArb_io_mem_s1_kill,
      _hellaCacheArb_io_requestor_0_req_ready, _hellaCacheArb_io_requestor_0_resp_bits_data,
      _hellaCacheArb_io_requestor_0_resp_valid, _hellaCacheArb_io_requestor_0_s2_nack,
      _hellaCacheArb_io_requestor_0_s2_xcpt_ae_ld;
  uint64_t _tlMasterXbar_auto_anon_in_0_a_ready, _tlMasterXbar_auto_anon_in_0_b_bits_address,
      _tlMasterXbar_auto_anon_in_0_b_bits_param, _tlMasterXbar_auto_anon_in_0_b_bits_size,
      _tlMasterXbar_auto_anon_in_0_b_bits_source, _tlMasterXbar_auto_anon_in_0_b_valid,
      _tlMasterXbar_auto_anon_in_0_c_ready,
      _tlMasterXbar_auto_anon_in_0_d_bits_opcode, _tlMasterXbar_auto_anon_in_0_d_bits_param,
      _tlMasterXbar_auto_anon_in_0_d_bits_sink, _tlMasterXbar_auto_anon_in_0_d_bits_size,
      _tlMasterXbar_auto_anon_in_0_d_bits_source, _tlMasterXbar_auto_anon_in_0_d_valid,
      _tlMasterXbar_auto_anon_in_0_e_ready, _tlMasterXbar_auto_anon_in_1_a_ready,
      _tlMasterXbar_auto_anon_in_1_d_bits_opcode,
      _tlMasterXbar_auto_anon_in_1_d_bits_size, _tlMasterXbar_auto_anon_in_1_d_valid;
  // bus data: uint64_t for a 64-bit bus, std::array of words when wider (generated port struct)
  using BusData = std::remove_cvref_t<decltype(std::declval<BoomTilePorts&>().in.auto_buffer_out_d_bits_data)>;
  static_assert(sizeof(BusData) == 8 * tile_params::dataWords, "systemBusWidthBits disagrees with the port struct");
  BusData _tlMasterXbar_auto_anon_in_0_d_bits_data, _tlMasterXbar_auto_anon_in_1_d_bits_data;
  // evaluate() temporaries used by latch()
  bool xa_idle, xa_latch, xa_fire, xa_anyValid; uint64_t xa_winner, xa_muxState, xa_readys, xa_initBeats;
  bool pc_fire, pc_write; uint64_t pc_index, pc_data;

  void init() override {
    xa_beatsLeft = 0; xa_state = 0; xa_mask = 3;
    for (int i = 0; i < tile_params::nPerfCounters; i++) snapshot[i] = snapshot2[i] = 0;
    snapshotValid = snapshot2Valid = 0; readSelect = controlWrite = controlWrite2 = 0;
    controlWriteValid = controlWrite2Valid = 0;
  }

  uint64_t counter(int i) const {
    const auto &c = kids.core.out; const auto &in = ports.in;
    switch (i) {
#include "counters.inc"
    }
    return 0;
  }
  uint64_t readValue(int i) const {
    switch (readSelect & 3) {
      case 1: return snapshot[i];
      case 2: return snapshot2[i];
      case 3: return counter(i);
      default: return snapshotValid ? snapshot[i] : counter(i);
    }
  }

  // ---- scheduled evaluation (see eval_pass below).  The children are reached directly through the stitched tree node
  // (`nd`, see harness/gen_merged.py: its members dcache, frontend, core, lsu, ptw are the children's nodes, so the calls
  // below inline instead of going through function-pointer hooks + switch).  kid_ctx / kid_report serve the diagnostics only.
  void* kid_ctx = nullptr;
  enum { K_DCACHE = 0, K_FRONTEND = 1, K_CORE = 2, K_LSU = 3, K_PTW = 4 };   // BoomTileKids order (tile_composite.hh)
  // First evaluation of a child in the cycle (NodeBase::evaluate_first_ranges): the input snapshot covers only the byte ranges
  // the end-of-pass check compares (nothing else of it is read), and nothing at all when that check is compiled out.
#ifdef BOOMCPP_TRUST_SCHEDULE
#define TILE_FIRST_RNG(r, n) nullptr, 0
#else
#define TILE_FIRST_RNG(r, n) r, n
#endif
  // ---- mid-pass hook from the core (tile.core/gen/vgen_sched.py PARENT_HOOKS, hook 0).  The core raises it once its
  // first-slot dispatch valids are final; the LSU's dispatch-side outputs for the second slot (queue full flags and
  // enqueue indices) are a function of its queue state and exactly those valids, so they are computed here by the
  // LSU's own partial evaluation and fed back before the core reads them.  Without this the core's first pass used
  // the previous cycle's values and the end-of-pass check forced a second pass of the whole tile (0.1-0.7 per cycle).
  // Exact: the values are the LSU's own function of (state, inputs); every core read of these four inputs is placed
  // after the hook, so refreshing the core's input snapshot keeps it equal to the inputs the evaluation used; the
  // LSU's own snapshot is untouched (its next slot re-evaluates it fully), and the end-of-pass check still compares
  // every child's inputs with its last full evaluation.
  // (the core's input snapshot is refreshed only over the byte ranges a hook wrote, NodeBase::snapshot_ranges; the rest of
  // its snapshot already equals its inputs, the hook writes nothing else)
  // Hook 1: once the core's memory-unit request is final, the LSU's fp_stdata_ready (a function of that request's
  // valid / is_sta / is_std only, see LSUModel::eval_partial) is fed back before the FpPipeline reads it.
  template <class Node> void kid_hook(Node& nd, int kid, int which) {
    if (kid != K_CORE) return;
    auto& c = kids.core; auto& l = kids.lsu;
    // (the core's LSU-bound outputs are forwarded: its glue stores them directly into l.in, see wiring_sched.inc fwd_setup,
    // so the hooks feed nothing core -> lsu; they only run the LSU's partial evaluation and feed its results back)
    (void)c; (void)l;
    // per-lane vectors of the core<->LSU dispatch interface are consecutive words in both port structs (lane stride 8;
    // clr_bsy: {valid, bits} pairs, stride 16): the hooks index them by lane
    using namespace tile_params;
#define TILE_CORE_IN_OFF(f) (uint32_t)(offsetof(BoomCorePorts, in.f) - offsetof(BoomCorePorts, in))
#define TILE_LSU_OUT_OFF(f) (uint32_t)(offsetof(LSUPorts, out.f) - offsetof(LSUPorts, out))
    static_assert(TILE_CORE_IN_OFF(io_lsu_dis_stq_idx_0) - TILE_CORE_IN_OFF(io_lsu_dis_ldq_idx_0) == 8 * decodeWidth &&
                  TILE_CORE_IN_OFF(io_lsu_ldq_full_0) - TILE_CORE_IN_OFF(io_lsu_dis_stq_idx_0) == 8 * decodeWidth &&
                  TILE_CORE_IN_OFF(io_lsu_stq_full_0) - TILE_CORE_IN_OFF(io_lsu_ldq_full_0) == 8 * decodeWidth &&
                  TILE_CORE_IN_OFF(io_lsu_fp_stdata_ready) - TILE_CORE_IN_OFF(io_lsu_stq_full_0) == 8 * decodeWidth, "decodeWidth (core)");
    static_assert(TILE_LSU_OUT_OFF(io_core_dis_stq_idx_0) - TILE_LSU_OUT_OFF(io_core_dis_ldq_idx_0) == 8 * decodeWidth &&
                  TILE_LSU_OUT_OFF(io_core_ldq_full_0) - TILE_LSU_OUT_OFF(io_core_dis_stq_idx_0) == 8 * decodeWidth &&
                  TILE_LSU_OUT_OFF(io_core_stq_full_0) - TILE_LSU_OUT_OFF(io_core_ldq_full_0) == 8 * decodeWidth, "decodeWidth (lsu)");
    static_assert(TILE_CORE_IN_OFF(io_lsu_spec_ld_wakeup_0_valid) - TILE_CORE_IN_OFF(io_lsu_clr_bsy_0_valid) == 16 * (memWidth + 1) &&
                  TILE_LSU_OUT_OFF(io_core_clr_bsy_1_valid) - TILE_LSU_OUT_OFF(io_core_clr_bsy_0_valid) == 16, "clr_bsy (memWidth + 1)");
    // hook numbering (core PARENT_HOOKS): 0 .. decodeWidth-2 -> dispatch lane which+1, decodeWidth-1 -> fp_stdata_ready,
    // decodeWidth -> brupdate/exception-dependent outputs
    constexpr int hookFp = decodeWidth - 1, hookBr = decodeWidth;
    uint32_t rng[4 * decodeWidth + 2 * (memWidth + 1) + 8]; int nrng = 0;
    auto addr = [&](uint32_t off) { rng[nrng++] = off; rng[nrng++] = 8; };
    if (which == hookBr) {
      // the core's branch-kill masks (block 0 of its pass) and exception register: the dcache is evaluated with them,
      // and the LSU outputs that depend on them and on the dcache's response (clr_bsy valids, lxcpt_valid, ld_miss,
      // stldForwardSuccess) are recomputed by its partial evaluation 12 and fed back before the core reads them
      // (ROB, issue units, CSR events)
      auto& d = kids.dcache;
      TILE_SEC("h4 lsu partial 13", nd.lsu.model.eval_partial(13));   // dmem passthroughs of the three
#ifndef BOOMCPP_TRUST_SCHEDULE   // (the dcache reads them through its alias of the LSU's outputs, wiring_sched.inc ALIAS; the check build keeps its ports.in current)
      d.in.io_lsu_brupdate_b1_resolve_mask = l.out.io_dmem_brupdate_b1_resolve_mask;
      d.in.io_lsu_brupdate_b1_mispredict_mask = l.out.io_dmem_brupdate_b1_mispredict_mask;
      d.in.io_lsu_exception = l.out.io_dmem_exception;
#else
      (void)d;
#endif
      // the dcache's first full evaluation of the cycle: tile inputs, a_ready and the kill masks / exception are final;
      // its outputs depend on no other LSU input (the request, s1_kill, release_ready and force_order only reach latch())
      TILE_SEC("h4 dcache", nd.dcache.evaluate_first_ranges(TILE_FIRST_RNG(rng_dcache_glue, n_rng_dcache_glue)));
      TILE_SEC("h4 lsu partial 12", feed_lsu_dcache(); nd.lsu.model.eval_partial(12));   // clr_bsy / lxcpt / ld_miss / stldForwardSuccess, hellacache response
#ifndef BOOMCPP_TRUST_SCHEDULE   // (the core reads the LSU's core-facing outputs through its alias, wiring_sched.inc ALIAS / vgen_sched.py IN_ALIAS; the check build keeps its ports.in current)
      for (int i = 0; i <= memWidth; ++i) (&c.in.io_lsu_clr_bsy_0_valid)[2 * i] = (&l.out.io_core_clr_bsy_0_valid)[2 * i];
      c.in.io_lsu_lxcpt_valid = l.out.io_core_lxcpt_valid;
      c.in.io_lsu_ld_miss = l.out.io_core_ld_miss; c.in.io_lsu_perf_stldForwardSuccess = l.out.io_core_perf_stldForwardSuccess;
#endif
      for (int i = 0; i <= memWidth; ++i) addr(TILE_CORE_IN_OFF(io_lsu_clr_bsy_0_valid) + 16 * i);
      addr(TILE_CORE_IN_OFF(io_lsu_lxcpt_valid)); addr(TILE_CORE_IN_OFF(io_lsu_ld_miss)); addr(TILE_CORE_IN_OFF(io_lsu_perf_stldForwardSuccess));
    } else if (which == hookFp) {
      nd.lsu.model.eval_partial(3);
#ifndef BOOMCPP_TRUST_SCHEDULE
      c.in.io_lsu_fp_stdata_ready = l.out.io_core_fp_stdata_ready;
#endif
      addr(TILE_CORE_IN_OFF(io_lsu_fp_stdata_ready));
    } else if (which >= 0 && which < hookFp) {
      nd.lsu.model.eval_partial(which);
      const int w = which + 1;
#ifndef BOOMCPP_TRUST_SCHEDULE
      (&c.in.io_lsu_ldq_full_0)[w] = (&l.out.io_core_ldq_full_0)[w]; (&c.in.io_lsu_stq_full_0)[w] = (&l.out.io_core_stq_full_0)[w];
      (&c.in.io_lsu_dis_ldq_idx_0)[w] = (&l.out.io_core_dis_ldq_idx_0)[w]; (&c.in.io_lsu_dis_stq_idx_0)[w] = (&l.out.io_core_dis_stq_idx_0)[w];
#endif
      addr(TILE_CORE_IN_OFF(io_lsu_ldq_full_0) + 8 * w); addr(TILE_CORE_IN_OFF(io_lsu_stq_full_0) + 8 * w);
      addr(TILE_CORE_IN_OFF(io_lsu_dis_ldq_idx_0) + 8 * w); addr(TILE_CORE_IN_OFF(io_lsu_dis_stq_idx_0) + 8 * w);
    } else return;
#undef TILE_CORE_IN_OFF
#undef TILE_LSU_OUT_OFF
#ifndef BOOMCPP_TRUST_SCHEDULE   // (the snapshot only serves the end-of-pass compare)
    nd.core.snapshot_ranges(rng, nrng / 2);
#else
    (void)rng; (void)nrng;
#endif
#ifdef BOOMCPP_VERIFY_RANGES
    if (nd.core.inputs_differ()) { fprintf(stderr, "BOOMCPP_VERIFY_RANGES(hook %d): core snapshot differs from inputs after the range refresh\n", which); abort(); }
#endif
  }
  // Record overlay for the LSU (check build only; nothing calls snapshot() in timed runs).  The core glue stores a lane's
  // dispatch payload into the LSU's inputs only when that lane's valid is set (modules/tile.core/gen/vgen_sched.py GATED;
  // the LSU reads the payload only under the valid, LSUModel::dis_uop); the skipped values live in the core's shadow and
  // are written into the LSU's record copy here, at the forward target's offsets (fwd_setup: lsu.in.io_core_exe_0_req_valid.. <- core.out.io_lsu_exe_0_req_valid..io_lsu_exception).
  template <class Node> static void lsu_in_fixup_fn(const void* ctx, void* t) {
    const Node& nd = *static_cast<const Node*>(ctx);
    using FwdSrc = std::remove_reference_t<decltype(nd.core.model)>;
    constexpr int src0 = offsetof(BoomCorePorts, out.io_lsu_exe_0_req_valid) - offsetof(BoomCorePorts, out);
    constexpr int src1 = offsetof(BoomCorePorts, out.io_lsu_exception) - offsetof(BoomCorePorts, out) + 8;
    constexpr int dst = offsetof(LSUPorts, in.io_core_exe_0_req_valid) - offsetof(LSUPorts, in);
    static_assert(FwdSrc::fwd_index(src0, src1 - src0) >= 0, "the core glue must forward exactly this output range");
    nd.core.model.fixup_fwd(FwdSrc::fwd_index(src0, src1 - src0), reinterpret_cast<uint64_t*>(static_cast<char*>(t) + dst));
  }
  template <class Node> void fixup_setup(Node& nd) { nd.lsu.in_fixup = &lsu_in_fixup_fn<Node>; nd.lsu.in_fixup_ctx = &nd; }
#include "wiring_sched.inc"
  // end-of-pass re-feed (see eval_pass): per child, the feeds from sources evaluated after its last evaluation, plus the glue
  void feed_late() {
    // (a feed is omitted when its source was not evaluated after the last time it was fed: the values are identical)
    feed_dcache_glue();                                            // dcache (hook 4, request side in round 2): glue; lsu fed + refreshed in round 2
    feed_frontend_glue();                                          // frontend (round 1): glue; core and ptw fed + refreshed in round 2
    feed_core_glue(); feed_core_lsu(); feed_core_ptw();            // core: lsu and ptw evaluated after it; glue (frontend not re-evaluated)
    feed_lsu_glue(); feed_lsu_ptw();                               // lsu: ptw evaluated after it; glue (the dcache's request side writes no output)
    feed_ptw_glue();                                               // ptw (last): glue (lsu not re-evaluated after it)
  }

  template <class Node> bool eval_pass(Node& nd) {
    // ---- round 0: the children's STATE-ONLY outputs, by partial evaluations (outputs only), so that the glue
    // wires and every slot below see this cycle's values.  Exactness never depends on a partial: each child's full
    // evaluation runs later in the cycle and rewrites every output, and the end-of-pass check compares every
    // child's inputs with those of its last full evaluation; a wrong partial costs a pass, never a value.
    TILE_SEC("r0 frontend partial 0", nd.frontend.model.eval_partial(0));              // icache A request, ITLB request
    TILE_SEC("r0 dcache partial 0", nd.dcache.model.eval_partial(0));                // A request, ordered, refill_in_flight
    TILE_SEC("r0 lsu partial 11", nd.lsu.model.eval_partial(11));                  // PTW request valid/addr, hellacache req_ready / s2_nack / s2_xcpt
    TILE_SEC("r0 ptw partial 0", feed_ptw_lsu(); nd.ptw.model.eval_partial(0));   // request readies (from the LSU's request valid), hellacache request / s1_kill, responses, perf
    TILE_SEC("r0 glue_wires", glue_wires());                                     // a_ready (xbar arbiter over the two A requests), hella wires
    TILE_SEC("r0 dcache partial 1", feed_dcache_glue(); nd.dcache.model.eval_partial(1));   // perf_acquire / perf_release (a_ready, c_ready)
    // ---- round 1: the frontend (its outputs are functions of its state, reset, a_ready and io_ptw_req_ready only,
    // all final), the LSU's core-facing outputs (partial 10; its kill- / response-dependent part is refreshed at hook
    // 4), then the core.  Mid-pass hooks from the core (kid_hook): dispatch (0-2), fp_stdata_ready (3), and hook 4,
    // where the dcache gets its (only) full evaluation with this cycle's branch-kill mask / exception and the LSU's
    // clr_bsy / lxcpt / ld_miss / stldForwardSuccess are recomputed from the dcache's response before the core reads them.
    // (only the inputs the evaluation reads are fed here; the full feeds follow in round 2, before the readers' latch)
    // (the frontend's and the LSU's ptw- / dcache-fed words below are read through the models' aliases of the producers'
    // outputs, wiring_sched.inc ALIAS: the single-word feeds are kept in the check build only, where ports.in stays current)
#ifndef BOOMCPP_TRUST_SCHEDULE
    kids.frontend.in.io_ptw_req_ready = kids.ptw.out.io_requestor_1_req_ready;
    kids.lsu.in.io_ptw_req_ready = kids.ptw.out.io_requestor_0_req_ready;
    kids.lsu.in.io_dmem_ordered = kids.dcache.out.io_lsu_ordered; kids.lsu.in.io_dmem_refill_in_flight = kids.dcache.out.io_lsu_refill_in_flight;
    kids.lsu.in.io_dmem_perf_acquire = kids.dcache.out.io_lsu_perf_acquire; kids.lsu.in.io_dmem_perf_release = kids.dcache.out.io_lsu_perf_release;
#endif
    TILE_SEC("r1 frontend", feed_frontend_glue(); nd.frontend.evaluate_first_ranges(TILE_FIRST_RNG(rng_frontend_glue, n_rng_frontend_glue)));
    TILE_SEC("r1 lsu partial 10", nd.lsu.model.eval_partial(10));
    TILE_SEC("r1 core", feed_core_glue(); feed_core_lsu(); feed_core_frontend(); feed_core_ptw(); nd.core.evaluate_first_ranges(TILE_FIRST_RNG(rng_core_end, n_rng_core_end)));
    // ---- round 2: the ptw's passthroughs of the core's CSR outputs (partial 1: the LSU's TLB reads them), the LSU
    // (every input final: core, dcache (hook 4), ptw (state-only outputs from partial 0, passthroughs from partial 1)),
    // then the dcache's request side with the LSU's final request, then the ptw (every input final, including the
    // LSU's hellacache response through the glue).  The LSU's end-of-pass check compares its dcache and ptw ranges.
    TILE_SEC("r2 ptw partial 1", feed_ptw_core(); nd.ptw.model.eval_partial(1));
    TILE_SEC("r2 lsu feeds", feed_lsu_glue(); feed_lsu_dcache(); feed_lsu_ptw(); feed_lsu_core());
    TILE_SEC("r2 lsu", nd.lsu.evaluate_first_ranges(TILE_FIRST_RNG(rng_lsu_first, n_rng_lsu_first)));   // its later checks compare only rng_lsu_end (= rng_lsu_first)
    // the dcache with the LSU's final request: no output depends on it (only latch() temporaries do, recomputed by its
    // request-side partial; verified under BOOMCPP_VERIFY_RANGES), so it is not re-evaluated
    TILE_SEC("r2 dcache request side", feed_dcache_lsu(); nd.dcache.model.eval_partial(3); verify_independent(nd.dcache, "dcache outputs depend on an LSU input other than the kill masks / exception"));
    TILE_SEC("r2 ptw", glue_hella_from_lsu(); feed_ptw_glue(); feed_ptw_lsu(); feed_ptw_frontend(); nd.ptw.evaluate_first_ranges(TILE_FIRST_RNG(rng_ptw_end, n_rng_ptw_end)));
    // the frontend's core- and ptw-fed inputs: its outputs do not depend on them and its evaluate() writes no latch
    // temporaries (a property of the model, verified under BOOMCPP_VERIFY_RANGES): fed for latch(), not re-evaluated
    TILE_SEC("r2 frontend feeds", feed_frontend_core(); feed_frontend_ptw(); verify_independent(nd.frontend, "frontend outputs depend on a core- or ptw-fed input"));
    // ---- final: re-feed from the final child outputs and check the fixpoint.  A child's outputs change only when it
    // is evaluated, so only the feeds from sources evaluated after the child's last evaluation above (and from the
    // glue wires, recomputed here from the final outputs) can differ from the values fed before it; the other feeds
    // would store the values the child already holds.  After feed_late() every child input equals what feed_all()
    // would produce, so the check below is unchanged.
    TILE_SEC("end glue + feed_late", glue_wires(); feed_late(); wire_outputs());
    // Per child, only an input range whose source produced new output values after the child's last evaluation can
    // differ from that evaluation's (a source's outputs change only when it is evaluated or a partial writes them),
    // so only those ranges are compared; a range the child's outputs do not depend on (dcache <- lsu request,
    // frontend <- core / ptw, see above) is fed for latch() and never compared.
    //   dcache: glue (recomputed here; the kill masks were final at hook 4); core: glue, lsu (full evaluation after the
    //   core), ptw (full evaluation after the core); frontend: glue; lsu: glue, ptw (full evaluation after the lsu);
    //   ptw: glue, lsu (not re-evaluated after the ptw: identical, cheap)
#ifdef BOOMCPP_TRUST_SCHEDULE
    // run_soc trusts the schedule: the end-of-pass compare is the check binary's assertion (zero second passes on every
    // trace and checkpoint window since iteration 10, reported there by child and field when it ever fails)
    return false;
#else
    bool d_dc, d_core, d_fe, d_lsu, d_ptw;
    TILE_SEC("end checks", d_dc = nd.dcache.inputs_differ_ranges(rng_dcache_glue, n_rng_dcache_glue);
      d_core = nd.core.inputs_differ_ranges(rng_core_end, n_rng_core_end);
      d_fe = nd.frontend.inputs_differ_ranges(rng_frontend_glue, n_rng_frontend_glue);
      d_lsu = nd.lsu.inputs_differ_ranges(rng_lsu_end, n_rng_lsu_end);
      d_ptw = nd.ptw.inputs_differ_ranges(rng_ptw_end, n_rng_ptw_end));
    const bool again = d_dc | d_core | d_fe | d_lsu | d_ptw;
    if (again) report_second_pass(nd, d_dc, d_core, d_fe, d_lsu, d_ptw);   // observable event (BOOMCPP_ITER_STATS), not a silent fix
    return again;
#endif
  }
  // Inputs of a child that its outputs do not depend on and that its evaluate() leaves no latch temporaries of (a
  // property of the model, stated at each call site) are fed for latch() (which reads ports.in directly) without
  // re-evaluating the child, and the end-of-pass check never compares them.  BOOMCPP_VERIFY_RANGES builds re-evaluate
  // the child here and abort if any output byte differs.
  template <class Kid> void verify_independent(Kid& kid, const char* what) {
#ifdef BOOMCPP_VERIFY_RANGES
    const auto before = kid.model.ports.out; kid.evaluate_if_changed();
    if (std::memcmp(&before, &kid.model.ports.out, sizeof before) != 0) { fprintf(stderr, "BOOMCPP_VERIFY_RANGES: %s\n", what); abort(); }
#else
    (void)kid; (void)what;
#endif
  }
  // diagnostic: which child's inputs changed after its last evaluation of the pass, and which fields (check driver,
  // BOOMCPP_ITER_STATS=1; the per-child counts appear in print_stats as "tile second pass ...")
  int (*kid_report)(void*, int, const uint32_t*, int, const char*) = nullptr;
  template <class Node> void report_second_pass(Node&, bool d_dc, bool d_core, bool d_fe, bool d_lsu, bool d_ptw) {
    if (!Node::iter_diag()) return;
    auto& st = boomcpp::iter_stats();
    if (d_dc) ++st["tile second pass: dcache inputs changed"]; if (d_core) ++st["tile second pass: core inputs changed"];
    if (d_fe) ++st["tile second pass: frontend inputs changed"]; if (d_lsu) ++st["tile second pass: lsu inputs changed"]; if (d_ptw) ++st["tile second pass: ptw inputs changed"];
    if (!kid_report) return;
    if (d_dc) kid_report(kid_ctx, K_DCACHE, rng_dcache_glue, n_rng_dcache_glue, "second pass"); if (d_core) kid_report(kid_ctx, K_CORE, rng_core_end, n_rng_core_end, "second pass");
    if (d_fe) kid_report(kid_ctx, K_FRONTEND, rng_frontend_glue, n_rng_frontend_glue, "second pass");
    if (d_lsu) kid_report(kid_ctx, K_LSU, rng_lsu_end, n_rng_lsu_end, "second pass");
    if (d_ptw) kid_report(kid_ctx, K_PTW, rng_ptw_end, n_rng_ptw_end, "second pass");
  }
  // composite test driver (no stitched tree): glue only; the scheduled pass runs inside the tree node (eval_pass(node))
  void evaluate() override { glue_wires(); feed_all(); feed_forwarded(); wire_outputs(); }
  // glue logic proper (everything not inside the tapped children): writes the _* wires and the parent's
  // outputs that are not plain child wires
  // HellaCacheArbiter wires from the LSU to the ptw (1 requestor: passthrough); part of glue_wires(), also run alone
  void glue_hella_from_lsu() {
    _hellaCacheArb_io_requestor_0_req_ready = kids.lsu.out.io_hellacache_req_ready;
    _hellaCacheArb_io_requestor_0_s2_nack = kids.lsu.out.io_hellacache_s2_nack;
    _hellaCacheArb_io_requestor_0_resp_valid = kids.lsu.out.io_hellacache_resp_valid;
    _hellaCacheArb_io_requestor_0_resp_bits_data = kids.lsu.out.io_hellacache_resp_bits_data;
    _hellaCacheArb_io_requestor_0_s2_xcpt_ae_ld = kids.lsu.out.io_hellacache_s2_xcpt_ae_ld;
  }
  void glue_wires() {
    using namespace tile_params;
    auto &in = ports.in; auto &out = ports.out;
    auto &dc = kids.dcache.out; auto &fe = kids.frontend.out;
    // ---- IntXbar
    _intXbar_auto_anon_out_0 = in.auto_int_local_in_0_0;
    _intXbar_auto_anon_out_1 = in.auto_int_local_in_1_0;
    _intXbar_auto_anon_out_2 = in.auto_int_local_in_1_1;
    _intXbar_auto_anon_out_3 = in.auto_int_local_in_2_0;
    _intXbar_auto_anon_out_4 = in.auto_int_local_in_3_0;
    // ---- HellaCacheArbiter (1 requestor: passthrough)
    _hellaCacheArb_io_mem_req_valid = kids.ptw.out.io_mem_req_valid;
    _hellaCacheArb_io_mem_req_bits_addr = kids.ptw.out.io_mem_req_bits_addr;
    _hellaCacheArb_io_mem_s1_kill = kids.ptw.out.io_mem_s1_kill;
    glue_hella_from_lsu();

    // ---- tlMasterXbar A: TLArbiter roundRobin over {0: dcache, 1: icache}
    {
      uint64_t valids = (dc.auto_out_a_valid & 1) | ((fe.auto_icache_master_out_a_valid & 1) << 1);
      xa_idle = xa_beatsLeft == 0;
      bool sinkReady = in.auto_buffer_out_a_ready & 1;
      xa_latch = xa_idle && sinkReady;
      // roundRobin policy, width 2
      uint64_t filter = ((valids & ~xa_mask & 3) << 2) | valids;            // 4 bits
      uint64_t ro = filter; ro |= ro >> 1; ro |= ro >> 2; ro &= 0xf;         // rightOR
      uint64_t unready = (ro >> 1) | (xa_mask << 2);
      xa_readys = ~((unready >> 2) & unready) & 3;
      xa_winner = xa_readys & valids;
      xa_anyValid = valids != 0;
      xa_muxState = xa_idle ? xa_winner : xa_state;
      uint64_t allowed = xa_idle ? xa_readys : xa_state;
      _tlMasterXbar_auto_anon_in_0_a_ready = sinkReady && (allowed & 1);
      _tlMasterXbar_auto_anon_in_1_a_ready = sinkReady && (allowed & 2);
      bool sv = xa_idle ? xa_anyValid : ((xa_state & 1) && (valids & 1)) || ((xa_state & 2) && (valids & 2));
      out.auto_buffer_out_a_valid = sv;
      bool s0 = xa_muxState & 1, s1 = xa_muxState & 2;
      out.auto_buffer_out_a_bits_opcode = (s0 ? dc.auto_out_a_bits_opcode : 0) | (s1 ? 4 : 0);
      out.auto_buffer_out_a_bits_param = s0 ? dc.auto_out_a_bits_param : 0;
      out.auto_buffer_out_a_bits_size = (s0 ? dc.auto_out_a_bits_size : 0) | (s1 ? 6 : 0);
      out.auto_buffer_out_a_bits_source = (s0 ? dc.auto_out_a_bits_source : 0) | (s1 ? icacheSrcStart : 0);
      out.auto_buffer_out_a_bits_address = (s0 ? dc.auto_out_a_bits_address : 0) | (s1 ? fe.auto_icache_master_out_a_bits_address : 0);
      out.auto_buffer_out_a_bits_mask = (s0 ? dc.auto_out_a_bits_mask : 0) | (s1 ? fullMask : 0);
      out.auto_buffer_out_a_bits_data = s0 ? dc.auto_out_a_bits_data : BusData{};
      // numBeats1 of each source
      auto nb1 = [](uint64_t opcode, uint64_t size) -> uint64_t {
        if (opcode & 4) return 0;
        return (((1ull << size) - 1) & (blockBytes - 1)) >> beatShift; };
      xa_initBeats = ((xa_winner & 1) ? nb1(dc.auto_out_a_bits_opcode, dc.auto_out_a_bits_size) : 0);
      xa_fire = sv && sinkReady;
    }
    // ---- B (only dcache)
    {
      bool sel = (in.auto_buffer_out_b_bits_source >> dcacheSrcBits) == 0;
      _tlMasterXbar_auto_anon_in_0_b_valid = in.auto_buffer_out_b_valid && sel;
      _tlMasterXbar_auto_anon_in_0_b_bits_param = in.auto_buffer_out_b_bits_param;
      _tlMasterXbar_auto_anon_in_0_b_bits_size = in.auto_buffer_out_b_bits_size;
      _tlMasterXbar_auto_anon_in_0_b_bits_source = in.auto_buffer_out_b_bits_source & dcacheSrcMask;
      _tlMasterXbar_auto_anon_in_0_b_bits_address = in.auto_buffer_out_b_bits_address;
      out.auto_buffer_out_b_ready = sel && (dc.auto_out_b_ready & 1);
    }
    // ---- C, E passthrough
    out.auto_buffer_out_c_valid = dc.auto_out_c_valid;
    out.auto_buffer_out_c_bits_opcode = dc.auto_out_c_bits_opcode;
    out.auto_buffer_out_c_bits_param = dc.auto_out_c_bits_param;
    out.auto_buffer_out_c_bits_size = dc.auto_out_c_bits_size;
    out.auto_buffer_out_c_bits_source = dc.auto_out_c_bits_source;
    out.auto_buffer_out_c_bits_address = dc.auto_out_c_bits_address;
    out.auto_buffer_out_c_bits_data = dc.auto_out_c_bits_data;
    _tlMasterXbar_auto_anon_in_0_c_ready = in.auto_buffer_out_c_ready;
    out.auto_buffer_out_e_valid = dc.auto_out_e_valid;
    out.auto_buffer_out_e_bits_sink = dc.auto_out_e_bits_sink;
    _tlMasterXbar_auto_anon_in_0_e_ready = in.auto_buffer_out_e_ready;
    // ---- D: route by source
    {
      bool to1 = (in.auto_buffer_out_d_bits_source >> icacheSrcBits) == (icacheSrcStart >> icacheSrcBits);
      bool to0 = (in.auto_buffer_out_d_bits_source >> dcacheSrcBits) == 0;
      _tlMasterXbar_auto_anon_in_0_d_valid = in.auto_buffer_out_d_valid && to0;
      _tlMasterXbar_auto_anon_in_0_d_bits_opcode = in.auto_buffer_out_d_bits_opcode;
      _tlMasterXbar_auto_anon_in_0_d_bits_param = in.auto_buffer_out_d_bits_param;
      _tlMasterXbar_auto_anon_in_0_d_bits_size = in.auto_buffer_out_d_bits_size;
      _tlMasterXbar_auto_anon_in_0_d_bits_source = in.auto_buffer_out_d_bits_source & dcacheSrcMask;
      _tlMasterXbar_auto_anon_in_0_d_bits_sink = in.auto_buffer_out_d_bits_sink;
      _tlMasterXbar_auto_anon_in_0_d_bits_data = in.auto_buffer_out_d_bits_data;
      _tlMasterXbar_auto_anon_in_1_d_valid = in.auto_buffer_out_d_valid && to1;
      _tlMasterXbar_auto_anon_in_1_d_bits_opcode = in.auto_buffer_out_d_bits_opcode;
      _tlMasterXbar_auto_anon_in_1_d_bits_size = in.auto_buffer_out_d_bits_size;
      _tlMasterXbar_auto_anon_in_1_d_bits_data = in.auto_buffer_out_d_bits_data;
      out.auto_buffer_out_d_ready = (to0 && (dc.auto_out_d_ready & 1)) || to1;
    }

    // ---- fragmenter + perf counter device (single-beat accesses only)
    {
      bool dready = in.auto_buffer_in_d_ready & 1;
      bool avalid = in.auto_buffer_in_a_valid & 1;
      out.auto_buffer_in_a_ready = dready;
      out.auto_buffer_in_d_valid = avalid;
      bool read = in.auto_buffer_in_a_bits_opcode == 4;
      out.auto_buffer_in_d_bits_opcode = read ? 1 : 0;
      out.auto_buffer_in_d_bits_size = in.auto_buffer_in_a_bits_size;
      out.auto_buffer_in_d_bits_source = in.auto_buffer_in_a_bits_source;
      pc_index = (in.auto_buffer_in_a_bits_address >> 3) & 127;
      uint64_t d = 0;
      if (pc_index == 0) d = controlWrite;
      else if (pc_index == 0x378 / 8) d = controlWrite2;
      else if (pc_index == 0x380 / 8) d = readSelect;
      else if (pc_index <= tile_params::nPerfCounters) d = readValue(pc_index - 1);
      out.auto_buffer_in_d_bits_data = d;
      pc_fire = avalid && dready;
      pc_write = pc_fire && !read;
      pc_data = in.auto_buffer_in_a_bits_data;
    }

  }

  void latch() override {
    bool reset = ports.in.reset & 1;
    // tlMasterXbar arbiter
    if (reset) { xa_beatsLeft = 0; xa_state = 0; xa_mask = 3; }
    else {
      uint64_t nb = xa_latch ? xa_initBeats : ((xa_beatsLeft - (xa_fire ? 1 : 0)) & tile_params::beatsMask);
      if (xa_latch && xa_anyValid) {
        uint64_t x = xa_winner;
        xa_mask = (x | (x << 1)) & 3; // leftOR
      }
      xa_state = xa_muxState;
      xa_beatsLeft = nb;
    }
    // perf counter device
    bool cwv = controlWriteValid, cw2v = controlWrite2Valid;
    uint64_t cw = controlWrite, cw2 = controlWrite2;
    if (cw & 1 && cwv) { for (int i = 0; i < tile_params::nPerfCounters; i++) snapshot[i] = counter(i); snapshotValid = true; }
    if (cw & 2 && cwv) snapshotValid = false;
    if (cw & 4 && cwv) {   // control bit 2: dump (live - snapshot) to the console, as the RTL device's SynthesizePrintf does
      fprintf(stderr, "===== TMA PERFORMANCE COUNTERS =====\n");
      for (int i = 0; i < tile_params::nPerfCounters; i++) fprintf(stderr, "  %24s = %llu\n", kTmaCounterNames[i], (unsigned long long)(snapshotValid ? counter(i) - snapshot[i] : counter(i)));
      fprintf(stderr, "====================================\n");
    }
    if (cw2 & 1 && cw2v) { for (int i = 0; i < tile_params::nPerfCounters; i++) snapshot2[i] = counter(i); snapshot2Valid = true; }
    if (cw2 & 2 && cw2v) snapshot2Valid = false;
    bool w0 = pc_write && pc_index == 0, w1 = pc_write && pc_index == 0x378 / 8, w2 = pc_write && pc_index == 0x380 / 8;
    if (w0) { controlWrite = pc_data; controlWriteValid = true; } else controlWriteValid = false;
    if (w1) { controlWrite2 = pc_data; controlWrite2Valid = true; } else controlWrite2Valid = false;
    if (w2) readSelect = pc_data;
    if (reset) { snapshotValid = snapshot2Valid = false; readSelect = controlWrite = controlWrite2 = 0;
                 controlWriteValid = controlWrite2Valid = false; }
  }
};

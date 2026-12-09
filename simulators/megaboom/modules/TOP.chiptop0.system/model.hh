#pragma once
#include <deque>
#include <map>
#include <vector>
#include "TOP.chiptop0.system_composite.hh"
#include "tl.hh"
#include "bootrom.hh"
#include <cstdio>
#include <immintrin.h>
#include <cstdlib>
static const bool DTOP_DBG = getenv("DTOP_DBG") != nullptr;
#define DBG(...) do { if (DTOP_DBG) { fprintf(stderr, "[%llu] ", (unsigned long long)cyc); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)
// DigitalTop (TOP.chiptop0.system) GLUE model: everything in the module that is not inside a tapped child.
// Uncore: tile crossing buffers, sbus xbar, cbus (+bootrom/CLINT/prci/tile-slave), fbus + serial-TL,
// L2 outer side (TLCacheCork + TLToAXI4), interrupts.
// ---- configuration (Chisel parameters); everything below derives from these
namespace dtop_cfg {
constexpr int systemBusWidthBits = 128;                  // sbus (tile <-> L2 inner side)
constexpr int cbusWidthBits = 64, fbusWidthBits = 64, mbusWidthBits = 64;
constexpr int lg2(int x) { return x <= 1 ? 0 : 1 + lg2(x / 2); }
constexpr int LG_SBUS = lg2(systemBusWidthBits / 8), LG_CBUS = lg2(cbusWidthBits / 8);
constexpr int LG_FBUS = lg2(fbusWidthBits / 8), LG_MBUS = lg2(mbusWidthBits / 8);
constexpr int coreWidth = 4;                             // decodeWidth: retire trace lanes
constexpr int tileSources = 32;                          // tile master source-id space (dcache MSHRs + mmio + icache)
constexpr int fbusSources = 32;                          // fbus client source-id space
// TLXbar.mapInputIds: ranges assigned largest first (ties: port order, tile = port 0)
constexpr uint32_t TILE_SRC_BASE = tileSources >= fbusSources ? 0 : fbusSources;
constexpr uint32_t FBUS_SRC_BASE = tileSources >= fbusSources ? tileSources : 0;
}
struct DigitalTopModel : DigitalTopComposite {
  using DigitalTopComposite::DigitalTopComposite;   // kids bundle (aliases of the children's ports) is passed in by the owner
  // standalone (composite test driver): own the children's port structs
  static DigitalTopKids ownKids() {
    static InclusiveCachePorts l2; static BoomTilePorts tile; static TLUARTPorts uart;
    return DigitalTopKids(l2, tile, uart);
  }
  DigitalTopModel() : DigitalTopComposite(ownKids()) {}
  using TLA = dtop::TLA; using TLB = dtop::TLB; using TLC = dtop::TLC; using TLD = dtop::TLD; using TLE = dtop::TLE;
  template <class T> using Q2 = dtop::Queue<T, 2>;
  using DW = dtop::DW;
  static constexpr int LG_SBUS = dtop_cfg::LG_SBUS, LG_CBUS = dtop_cfg::LG_CBUS, LG_FBUS = dtop_cfg::LG_FBUS, LG_MBUS = dtop_cfg::LG_MBUS;
  struct ARW { uint8_t wen = 0, id = 0, len = 0, size = 0, src = 0, tlsize = 0; uint64_t addr = 0; };
  // AXI4UserYanker per-AXI-id echo FIFO: TL source (incl. the AXI4IdIndexer extra id bits) + size
  struct Echo { uint8_t src = 0, size = 0; };
  struct EchoQ { Echo e[4]; uint8_t h = 0, n = 0; void clear() { h = n = 0; } void push(Echo x) { e[(h + n) & 3] = x; n++; } void pop() { if (n) { h = (h + 1) & 3; n--; } } };
  struct W { uint64_t data = 0; uint8_t strb = 0, last = 0; };
  struct Msg { uint64_t t = 0; TLA a; };                 // serial-in A message, valid at sbus from cycle t
  struct OutMsg { uint64_t after = 0; int ticks = 0; std::vector<uint32_t> phits; };

  // ---------------- state
  uint64_t cyc = 0;
  uint8_t rs1 = 0, rs2 = 0, rs3 = 0; bool first = true; uint32_t since_rst = 0;
  // PLIC (TLPLIC.sv: one source, uart_0's interrupt; contexts 0 = M and 1 = S of hart 0; 1-bit priority / thresholds
  // (maxPriorities = 1).  pl_maxdev / pl_maxreg: maxDevs / intnodeOut_REG (registered fan-in); pl_infl: the LevelGateway's
  // inFlight; int_plic_q: the IntSyncCrossingSource register in front of the tile's meip (bit 0) / seip (bit 1).
  uint8_t pl_prio = 0, pl_thr[2] = {}, pl_en[2] = {}, pl_pend = 0, pl_infl = 0, pl_maxdev[2] = {}, pl_maxreg[2] = {}, int_plic_q = 0;
  // CLINT
  uint64_t mtime = 0, mtimecmp = 0; uint8_t msip = 0; uint16_t rtc = 0; uint8_t int_clint_q = 0;
  // tile crossing
  Q2<TLA> tA; Q2<TLB> tB; Q2<TLC> tC; Q2<TLD> tD; Q2<TLE> tE;
  dtop::Queue<TLA, 1, false, true> l2fA; dtop::Queue<TLD, 1, false, true> l2fD;   // InclusiveCache bufInnerExterior (flowAD)
  dtop::Arb arbAL2, arbAC, arbDT, arbDF, arbCD, arbPD;
  // cbus
  Q2<TLA> cA; Q2<TLD> cD;
  bool br_full = false; TLA br_saved; uint32_t br_cnt = 0;           // bootrom fragmenter repeater
  bool er_full = false; TLA er_saved; uint32_t er_cnt = 0;           // error device repeater (beats of a multi-beat denied AccessAckData)
  Q2<TLA> pA1, pA2; Q2<TLD> pD1, pD2;                               // prci ctrl domain
  Q2<TLA> xA; Q2<TLD> xD;                                           // tile slave port crossing
  // serial
  uint8_t prev_sclk = 0; int sin_state = 0; uint32_t sin_chan = 0; std::vector<uint32_t> sin_flits; std::vector<uint64_t> sin_beats;
  std::deque<Msg> fbA;
  std::deque<OutMsg> sout; uint8_t so_valid = 0; uint32_t so_phit = 4; uint32_t sd_cnt = 0;  // sd_cnt: beats left in fbus D msg
  // memory side: cork + TLToAXI4
  dtop::Arb arbKA, arbKD;
  Q2<TLD> kcD, kaD;
  uint32_t ka_cnt = 0;        // first/last counter of cork out A (= TLToAXI4 in A)
  bool doneAW = false;
  dtop::Queue<ARW, 1, false, true> qARW; dtop::Queue<W, 1, false, true> qW;
  static constexpr int AXI_IDS = 16, TL_IDS = 32;   // 4-bit AXI port id; 5-bit TLToAXI4 id (cork doubles the L2 source space)
  uint8_t idcnt[TL_IDS] = {0}; uint8_t idwrite[TL_IDS] = {0}; EchoQ yq_r[AXI_IDS], yq_w[AXI_IDS];
  bool r_holds_d = false; uint8_t b_delay = 0;
  uint32_t kd_cnt = 0; uint8_t kd_sink_held = 0;      // cork in.d first/last counter
  uint8_t pool_bitmap = 0xff, pool_select = 0; bool pool_valid = true;

  // ---------------- evaluate temporaries
  struct Tmp {
    bool rst;
    bool taV, taL2, faV, faL2; TLA ta, fa;
    bool l2a_ready; bool cA_enq_v; TLA cA_enq_b;
    bool ta_fire, fa_fire, l2a_fire;
    bool cAv; TLA ca, cA_enq_n; int cdev; bool cA_deq_fire;
    // cbus devices
    bool dv[8]; TLD db[8]; bool dready[8]; bool cD_enq_v; TLD cD_enq_b;
    bool br_fire, er_fire, cl_fire, p_fire, x_fire;
    bool xa_deq_fire, xd_enq_fire; bool pa2_deq_fire; bool pd_enq_v; TLD pd_enq_b; uint32_t vPD;
    // sbus D
    bool l2dV, cdV; TLD l2d, cdd, l2dRaw; bool l2fD_deq_ready; TLA l2a_enq; bool l2d_fire, cd_fire; bool tD_enq_v; TLD tD_enq_b; bool fD_v; TLD fD_b;
    uint32_t vAL2, vAC, vDT, vDF, vCD;
    // mem side
    TLA ka_bits; bool ka_valid; uint32_t vKA; bool toaxi_a_ready; bool la_ready, lc_ready;
    bool ka_fire; bool a_isPut, a_first, a_last; bool arw_v; ARW arw; bool w_v; W wb;
    bool qarw_deq_fire, qw_deq_fire; bool ar_fire, aw_fire; ARW qarw; uint8_t d_tlid;
    bool r_wins; bool td_valid; TLD td; bool td_ready;
    uint32_t vKD; TLD kd_bits; bool kd_valid; bool ind_valid, ind_ready; bool d_first, d_grant; bool l2_d_fire;
    bool kcD_enq, kaD_enq; TLD kcD_b, kaD_b; bool kcD_deq, kaD_deq; bool dd_fire;
    bool so_tick;
  } t;

  // retire trace lanes: parent tio_traces_0_trace_insns_<l>_* <- tile auto_trace_source_out_insns_<l>_*
  using PO = decltype(DigitalTopPorts::out); using TO = decltype(BoomTilePorts::out);
  static constexpr int TR_NF = 9;
#define DTOP_TR(S, P, l) { &S::P##l##_valid, &S::P##l##_iaddr, &S::P##l##_insn, &S::P##l##_priv, &S::P##l##_exception, \
                          &S::P##l##_interrupt, &S::P##l##_cause, &S::P##l##_tval, &S::P##l##_wdata }
  static constexpr uint64_t PO::* TR_OUT[][TR_NF] = { DTOP_TR(PO, tio_traces_0_trace_insns_, 0), DTOP_TR(PO, tio_traces_0_trace_insns_, 1),
                                                      DTOP_TR(PO, tio_traces_0_trace_insns_, 2), DTOP_TR(PO, tio_traces_0_trace_insns_, 3) };
  static constexpr uint64_t TO::* TR_IN[][TR_NF] = { DTOP_TR(TO, auto_trace_source_out_insns_, 0), DTOP_TR(TO, auto_trace_source_out_insns_, 1),
                                                     DTOP_TR(TO, auto_trace_source_out_insns_, 2), DTOP_TR(TO, auto_trace_source_out_insns_, 3) };
#undef DTOP_TR
  static_assert(sizeof(TR_OUT) / sizeof(TR_OUT[0]) == dtop_cfg::coreWidth, "trace lane table must match coreWidth");

  bool sreset() const { return ports.in.auto_chipyard_prcictrl_domain_reset_setter_clock_in_member_allClocks_uncore_reset || rs3; }
  // sbus xbar port order (D: L2 / cbus, A: tile / fbus); all arbiters are TLArbiter.roundRobin
  static constexpr int IL2 = 0, ICB = 1, ITL = 0, IFB = 1; static constexpr uint32_t DL2 = 1u << IL2, DCB = 1u << ICB;
  static constexpr bool RRA = true, RRD = true;
  static constexpr int ID_MAXFLIGHT = 2;   // TLToAXI4 per-id flight limit (> 1)
  // TLWidthWidget A mask on a 2^lg-byte bus (edge.mask(address, size))
  static uint32_t busMask(uint64_t addr, uint8_t size, int lg) {
    if (size >= lg) return (uint32_t)((1ull << (1 << lg)) - 1);
    uint32_t bytes = 1u << size; return ((1u << bytes) - 1) << ((addr & ((1u << lg) - 1)) & ~(bytes - 1));
  }
  // fbus -> sbus: source offset + TLWidthWidget merge of a single narrow A beat (data replicated, mask re-derived)
  static TLA fbusToSbus(TLA a) {
    constexpr int R = 1 << (LG_SBUS - LG_FBUS);
    a.source |= dtop_cfg::FBUS_SRC_BASE;
    uint32_t rep = 0; for (int i = 0; i < R; i++) rep |= (uint32_t)(a.mask & ((1u << (1 << LG_FBUS)) - 1)) << (i << LG_FBUS);
    a.mask = busMask(a.address, a.size, LG_SBUS) & (dtop::aHasData(a.opcode) ? rep : 0xffffffffu);
    for (int i = 1; i < R; i++) a.data[i] = a.data[0];
    return a;
  }
  // sbus -> cbus: TLWidthWidget split of a single wide A beat (the half selected by the address)
  static TLA sbusToCbus(TLA a) {
    uint32_t sel = (a.address >> LG_CBUS) & ((1u << (LG_SBUS - LG_CBUS)) - 1);
    a.data = dtop::dw(a.data[sel]); a.mask = (a.mask >> (sel << LG_CBUS)) & ((1u << (1 << LG_CBUS)) - 1);
    return a;
  }
  static bool isTileSrc(uint32_t s) { return s >= dtop_cfg::TILE_SRC_BASE && s < dtop_cfg::TILE_SRC_BASE + dtop_cfg::tileSources; }
  static bool toL2(uint64_t a) { return a >= 0x80000000ull; }
  static int cbusDev(uint64_t a) {
    if (a >= 0x1000 && a < 0x2000) return 6;            // pbus: boot addr reg
    if (a >= 0x10000 && a < 0x20000) return 1;          // bootrom
    if (a >= 0x10030000 && a < 0x10031000) return 2;    // tile slave port
    if (a < 0x1000) return 3;                           // debug
    if (a >= 0x3000 && a < 0x4000) return 0;            // error device
    if (a >= 0xc000000 && a < 0x10000000) return 4;     // plic
    if (a >= 0x2000000 && a < 0x2010000) return 5;      // clint
    if (a >= 0x10020000 && a < 0x10021000) return 6;    // pbus (uart)
    return 7;                                           // l2 ctrl
  }
  uint64_t plicRead(uint64_t a) const {   // TLPLIC regmap (8-byte words; anything else reads 0)
    switch (a & 0x3fffff8) {
      case 0x0:      return (uint64_t)pl_prio << 32;                       // priority[1] at +4
      case 0x1000:   return (uint64_t)pl_pend << 1;                        // pending bit 1
      case 0x2000:   return (uint64_t)pl_en[0] << 1;                       // enables, context 0 / 1
      case 0x2080:   return (uint64_t)pl_en[1] << 1;
      case 0x200000: return (uint64_t)pl_maxdev[0] << 32 | pl_thr[0];      // threshold, claim/complete at +4
      case 0x201000: return (uint64_t)pl_maxdev[1] << 32 | pl_thr[1];
    }
    return 0;
  }
  uint64_t clintRead(uint64_t a) const {
    uint64_t off = a & 0xfff8;
    if (off == 0x0) return msip;
    if (off == 0x4000) return mtimecmp;
    if (off == 0xbff8) return mtime;
    return 0;
  }

  bool uFragToggle = false;   // uart-side TLFragmenter dToggle
  // sbus coupler to cbus: TLWidthWidget D merge (cbus beats -> sbus beats)
  static constexpr int CB_RATIO = 1 << (LG_SBUS - LG_CBUS);
  static_assert(CB_RATIO <= 2, "DW carries at most two cbus words");
  uint32_t mg_count = 0; bool mg_corrupt = false; uint64_t mg_rdata[CB_RATIO] = {0};
  struct MergeT { bool last; uint32_t limit; uint64_t mdata[CB_RATIO]; } mg;
  // sbus coupler from fbus: TLWidthWidget D split (Repeater + per-source address LSBs from the fbus A beats)
  static constexpr int FB_RATIO = 1 << (LG_SBUS - LG_FBUS);
  bool fs_full = false; TLD fs_saved; uint32_t fs_count = 0, fs_hold = 0; uint8_t fs_srcSel[dtop_cfg::fbusSources] = {0};
  struct SplitT { bool rep_ready, last, first, out_v; uint32_t sel; TLD out; } fs;
  static uint32_t limitBeats(uint8_t size, int lgWide, int lgNarrow) { return (uint32_t)(((1ull << size) - 1) & ((1ull << lgWide) - 1)) >> lgNarrow; }
  void init() override {
    cyc = 0; rs1 = rs2 = rs3 = 0; first = true; since_rst = 0;
    pl_prio = pl_pend = pl_infl = int_plic_q = 0; for (int c = 0; c < 2; c++) pl_thr[c] = pl_en[c] = pl_maxdev[c] = pl_maxreg[c] = 0;
    mtime = mtimecmp = 0; msip = 0; rtc = 0; int_clint_q = 0;
    l2fA.init(); l2fD.init(); tA.init(); tB.init(); tC.init(); tD.init(); tE.init(); cA.init(); cD.init();
    fs_full = false; fs_saved = TLD(); fs_count = fs_hold = 0; for (auto& x : fs_srcSel) x = 0;
    uFragToggle = false; mg_count = 0; mg_corrupt = false; for (auto& x : mg_rdata) x = 0;
    pA1.init(); pA2.init(); pD1.init(); pD2.init(); xA.init(); xD.init(); kcD.init(); kaD.init(); qARW.init(); qW.init();
    arbAL2.init(2, RRA); arbAC.init(2, RRA); arbDT.init(2, RRD); arbDF.init(2, RRD); arbCD.init(8, true); arbPD.init(2, true);
    arbKA.init(2, false); arbKD.init(3, false);
    br_full = false; br_cnt = 0; er_full = false; er_cnt = 0;
    prev_sclk = 0; sin_state = 0; sin_flits.clear(); sin_beats.clear(); fbA.clear(); sout.clear(); so_valid = 0; so_phit = 4; sd_cnt = 0;
    ka_cnt = 0; doneAW = false; for (int i = 0; i < TL_IDS; i++) idcnt[i] = idwrite[i] = 0; for (int i = 0; i < AXI_IDS; i++) { yq_r[i].clear(); yq_w[i].clear(); }
    r_holds_d = false; b_delay = 0; kd_cnt = 0; kd_sink_held = 0; pool_bitmap = 0xff; pool_select = 0; pool_valid = true;
    memo_valid_ = false; memo_dirty_ = true; latch_skip_ = false; pass_stamp_ = 0;
  }

  // ---- scheduled evaluation (hooks set by the stitched tree, see harness/gen_merged.py).  The generic
  // sequential fixpoint ran the glue before the first child (to compute the tile's inputs), again after the
  // tile and again after the l2: 2-3 glue evaluations per cycle.  eval_pass() feeds the tile's inputs (functions
  // of the queue state and of the l2's / uart's current outputs only, see feed_tile) and evaluates the tile
  // first, then runs the glue once with the tile's fresh outputs, then the l2 and the uart; the glue re-runs
  // only if one of those two changed its outputs.  The pass ends by checking every child's inputs against
  // those of its last evaluation (another pass if any differ): returning false means (glue, children) are at
  // the cycle's fixpoint, exactly as with the sequential iteration.
  // `nd` is the stitched tree node owning this glue (harness/gen_merged.py): its members l2, element_reset_domain_boom_tile
  // and uart_0 are the children's nodes, called directly (no function-pointer hooks).
  // mem_current: set by eval_pass() around its first evaluate() when the l2's outputs did not change at the l2's first
  // evaluation of the pass.  feed_l2() already ran evalMem() in this pass from the same parent inputs, queue / arbiter
  // state and l2 outputs (the only things evalMem() reads; the glue above it in evaluate() writes none of them and
  // state only changes in latch()), so evalMem() would recompute exactly the values (l2 inputs, AXI outputs, t.*
  // temporaries) it left and evaluate() skips it.  Always false outside eval_pass() (composite driver: plain evaluate()).
  bool mem_current = false;
  // fed_current: set by eval_pass() around its first evaluate() of a pass.  feed_l2() / feed_tile() have just written the
  // l2 / tile input fields marked below from the same queue / arbiter state, parent inputs and l2 outputs (the l2 is not
  // re-evaluated between feed_tile() and that evaluate(), and the tile's evaluation writes only its own outputs), so
  // evaluate() skips re-storing them: the same expressions of the same values.  A second evaluate() of the pass (l2 or
  // uart outputs changed) and every other caller run the full function.
  bool fed_current = false;
  // ---- idle memo of the glue (iteration 51).  feed_l2(), feed_tile(), evaluate() and evalMem() are pure functions of
  //   (a) this model's state (written by latch() and init() only; the members evaluate() reads are listed in DTOP_MEMO_STATE),
  //   (b) the parent's inputs ports.in (serial_tl_0_clock_in excepted: latch() alone reads it, in serialTick()),
  //   (c) the l2's, the tile's and the uart's output structs as they are when each function runs (of the l2's, the perf
  //       counters are read by feed_tile() alone; of the tile's, the retire-trace fields by the passthrough alone),
  // plus three things handled separately: since_rst (read only as since_rst >= 11), cyc (read only as fbA.front().t <= cyc,
  // i.e. when the serial-input queue fbA is non-empty) and the CLINT / PLIC registers (read only for a cbus A beat to
  // device 5 / 4 at the head of cA: clintRead / plicRead).
  // latch() reports in memo_dirty_ whether it wrote any of (a) (every state write ORs into it, see chg_; reset counts).
  // When it did not, the parent's inputs equal those of the previous pass, fbA is empty and no such access is pending,
  // every value feed_l2() would store (li.*, po.mem_axi4_*, t.*) is already in place from the last real glue evaluation:
  // the same expressions of the same values (the l2's output struct is untouched since the previous pass's end, whose
  // values that evaluation saw).  When the l2's first evaluation of the cycle then leaves its non-counter outputs equal to
  // those that evaluation saw (feed_tile() runs whenever any l2 output changed), the same holds for evaluate() provided
  // the tile's non-trace outputs are unchanged too (the uart's output struct is untouched until its evaluation after
  // evaluate(); if that or the l2's second evaluation changes outputs, evaluate() runs in full as before and the l2
  // snapshot is retaken).  Only the retire-trace passthrough runs on a skipped evaluation.  The check build cross-checks
  // memo_dirty_ against a byte image of the listed state every cycle (abort on a missed change) and takes the same memo
  // path, so a wrong skip would show as a mismatch of the l2's / tile's / uart's inputs or of this module's outputs
  // against the RTL records; BOOMCPP_VERIFY_RANGES builds also run the full glue after every skip and abort on any
  // differing value.
  // (of an arbiter only its persistent state: mask / beatsLeft / state; the eval() results it also holds are recomputed by
  // every glue evaluation from the inputs and that state)
#define DTOP_ARB(X, a) X(a.mask) X(a.beatsLeft) X(a.state)
#define DTOP_MEMO_STATE(X) X(rs3) X(int_clint_q) X(int_plic_q) X(tA) X(tB) X(tC) X(tD) X(tE) X(l2fA) X(l2fD) \
    DTOP_ARB(X, arbAL2) DTOP_ARB(X, arbAC) DTOP_ARB(X, arbDT) DTOP_ARB(X, arbDF) DTOP_ARB(X, arbCD) DTOP_ARB(X, arbPD) X(cA) X(cD) X(br_full) X(br_saved) X(br_cnt) X(er_full) X(er_saved) X(er_cnt) \
    X(pA1) X(pA2) X(pD1) X(pD2) X(xA) X(xD) X(so_valid) X(so_phit) DTOP_ARB(X, arbKA) DTOP_ARB(X, arbKD) X(kcD) X(kaD) X(ka_cnt) X(doneAW) \
    X(qARW) X(qW) X(idcnt) X(idwrite) X(yq_r) X(yq_w) X(r_holds_d) X(b_delay) X(kd_cnt) X(kd_sink_held) \
    X(pool_bitmap) X(pool_select) X(pool_valid) X(uFragToggle) X(mg_count) X(mg_corrupt) X(mg_rdata) \
    X(fs_full) X(fs_saved) X(fs_count) X(fs_hold) X(fs_srcSel)
#define DTOP_MEMO_SZ(m) + sizeof(m)
#define DTOP_MEMO_CP(m) std::memcpy(img + o, &(m), sizeof(m)); o += sizeof(m);
  static constexpr size_t MEMO_RAW = 8 DTOP_MEMO_STATE(DTOP_MEMO_SZ);   // 8 leading bytes: derived values
  static constexpr size_t MEMO_BYTES = (MEMO_RAW + 63) / 64 * 64;
  using PIN_T = decltype(DigitalTopPorts::in); using LO_T = decltype(InclusiveCachePorts::out);
  static constexpr size_t TR_OFF = offsetof(TO, auto_trace_source_out_insns_0_valid);   // the trace fields end the tile's output struct
  static constexpr size_t PC_OFF = offsetof(LO_T, l2PerfCounters_0);                     // the perf counters end the l2's output struct
  static_assert(offsetof(TO, auto_trace_source_out_custom_rob_empty) + 8 == sizeof(TO) && offsetof(TO, auto_trace_source_out_time) > TR_OFF &&
                offsetof(TO, auto_trace_source_out_insns_3_wdata) > TR_OFF && offsetof(TO, auto_trace_source_out_insns_3_wdata) < sizeof(TO), "trace fields contiguous at the end of the tile's outputs");
  static_assert(offsetof(LO_T, l2PerfCounters_17) + 8 == sizeof(LO_T) && offsetof(LO_T, l2PerfCounters_17) == PC_OFF + 17 * 8, "perf counters contiguous at the end of the l2's outputs");
  static_assert(sizeof(PIN_T) % 8 == 0 && TR_OFF % 8 == 0 && PC_OFF % 8 == 0, "whole 64-bit words");
  bool memo_valid_ = false, memo_dirty_ = true;
  // ---- idle latch (iteration 55).  latch() is a function of (a) the state above, (b) the parent's inputs, (c) the children's
  // output structs, the uart's input struct and this model's ports.out, and (d) the evaluate() temporaries t / fs / mg, plus
  // the non-memoized state it alone reads (CLINT registers / counters, the reset synchronizer, since_rst, cyc, the serial
  // adapter).  When a pass took the memo path (memo_valid_ && !memo_dirty_: the previous latch wrote none of (a); pi / l2 /
  // tile outputs equal those of the previous pass; fbA empty; no CLINT / PLIC access pending) and neither the l2's second
  // evaluation nor the uart's changed an output (so evaluate() was not re-run and the uart's outputs equal the previous
  // cycle's), every value the queue / arbiter / memory-side statements of latch() read equals what the previous cycle's
  // latch read: (a) by !memo_dirty_, (b) / (c) by the compares, (d) because evaluate() was skipped (its temporaries still
  // hold the previous full evaluation's values, which the memo guarantees equal those of a fresh evaluation), ports.out and
  // the uart's inputs likewise.  Those statements are deterministic in exactly these values and in the previous cycle wrote
  // nothing (every write of (a) reports through chg_; the non-memoized state they touch is written only under conditions
  // that report, fs.out_v / t.fa_fire, or under a pending CLINT / PLIC access), so they write nothing now either and the
  // timed build skips them (latch_skip_).  The parts that read non-memoized state (CLINT counters and registers, serial
  // clock tick, reset synchronizer, since_rst, cyc) always run; they alone can set memo_dirty_ on a skipped latch.  The
  // check build runs the full latch and aborts if the skipped statements report a change on a cycle the timed build skips.
  // Only the first pass of a cycle can set the flag: a later pass's compares are against snapshots of the first pass.
  bool latch_skip_ = false; uint64_t pass_stamp_ = 0;
  alignas(64) uint8_t snap_pi_[sizeof(PIN_T)] = {}, snap_to_[TR_OFF] = {}, snap_lo_[PC_OFF] = {};
#ifndef BOOMCPP_TRUST_SCHEDULE
#define DTOP_MEMO_CROSSCHECK 1
#elif defined(BOOMCPP_VERIFY_RANGES)
#define DTOP_MEMO_CROSSCHECK 1
#endif
#ifdef DTOP_MEMO_CROSSCHECK
  alignas(64) uint8_t memo_img_[MEMO_BYTES] = {}, memo_snap_[MEMO_BYTES] = {};
#endif
  // compare cur with snap and refresh snap where it differs (as kernel/merged.hh snapshot_update, fixed N); true iff equal
  template <size_t N> static bool eq_refresh_(uint8_t* snap, const uint8_t* cur) {
    bool same = true; size_t i = 0;
#if defined(__AVX512BW__)
    for (; i + 64 <= N; i += 64) {
      __m512i a = _mm512_loadu_si512(cur + i), b = _mm512_loadu_si512(snap + i);
      if (_mm512_cmpneq_epi64_mask(a, b)) { same = false; _mm512_storeu_si512(snap + i, a); }
    }
#endif
    for (; i + 8 <= N; i += 8) { uint64_t a, b; std::memcpy(&a, cur + i, 8); std::memcpy(&b, snap + i, 8); if (a != b) { same = false; std::memcpy(snap + i, &a, 8); } }
    for (; i < N; ++i) if (snap[i] != cur[i]) { same = false; snap[i] = cur[i]; }
    return same;
  }
#ifdef DTOP_MEMO_CROSSCHECK
#define DTOP_MEMO_CMP(m) if (std::memcmp(memo_snap_ + o, &(m), sizeof(m))) fprintf(stderr, "  DigitalTop idle memo: %s differs\n", #m); o += sizeof(m);
  void memo_report_() { size_t o = 8; if (memo_snap_[0] != (uint8_t)(since_rst >= 11)) fprintf(stderr, "  DigitalTop idle memo: since_rst>=11 differs\n"); DTOP_MEMO_STATE(DTOP_MEMO_CMP) }
  bool memo_state_same_() {   // byte image of the listed state vs. the previous pass's (check / verify builds only)
    uint8_t* img = memo_img_; size_t o = 8;
    img[0] = since_rst >= 11;
    DTOP_MEMO_STATE(DTOP_MEMO_CP)
    const bool same = std::memcmp(memo_snap_, memo_img_, MEMO_BYTES) == 0;
    if (!same && memo_valid_ && !memo_dirty_) memo_report_();
    std::memcpy(memo_snap_, memo_img_, MEMO_BYTES);
    return same;
  }
#endif
  // as eq_refresh_, with the 8-byte word at SKIP excluded from the compare (and never refreshed): a lane mask per block
  template <size_t N, size_t SKIP> static bool eq_refresh_skip_(uint8_t* snap, const uint8_t* cur) {
    static_assert(N % 8 == 0 && SKIP % 8 == 0 && SKIP + 8 <= N, "whole words");
    bool same = true; size_t i = 0;
#if defined(__AVX512BW__)
    for (; i + 64 <= N; i += 64) {
      const __mmask8 m = (SKIP >= i && SKIP < i + 64) ? (__mmask8)~(1u << ((SKIP - i) / 8)) : (__mmask8)0xFF;
      __m512i a = _mm512_loadu_si512(cur + i), b = _mm512_loadu_si512(snap + i);
      if (_mm512_mask_cmpneq_epi64_mask(m, a, b)) { same = false; _mm512_mask_storeu_epi64(snap + i, m, a); }
    }
#endif
    for (; i + 8 <= N; i += 8) { if (i == SKIP) continue; uint64_t a, b; std::memcpy(&a, cur + i, 8); std::memcpy(&b, snap + i, 8); if (a != b) { same = false; std::memcpy(snap + i, &a, 8); } }
    return same;
  }
  bool memo_pi_same_() {   // parent inputs except serial_tl_0_clock_in (its word is masked out of the compare)
#ifndef BOOMCPP_TRUST_SCHEDULE
    // check build: the masked compare must agree with the copy-and-zero compare it replaced (iteration 59)
    alignas(64) uint8_t cur[sizeof(PIN_T)]; std::memcpy(cur, &ports.in, sizeof(PIN_T));
    std::memset(cur + offsetof(PIN_T, serial_tl_0_clock_in), 0, 8);
    alignas(64) uint8_t snap2[sizeof(PIN_T)]; std::memcpy(snap2, snap_pi_, sizeof(PIN_T)); std::memset(snap2 + offsetof(PIN_T, serial_tl_0_clock_in), 0, 8);
    const bool ref = eq_refresh_<sizeof(PIN_T)>(snap2, cur);
    const bool got = eq_refresh_skip_<sizeof(PIN_T), offsetof(PIN_T, serial_tl_0_clock_in)>(snap_pi_, reinterpret_cast<const uint8_t*>(&ports.in));
    if (ref != got) { fprintf(stderr, "DigitalTop memo_pi_same_: masked compare %d, reference %d (cyc %llu)\n", (int)got, (int)ref, (unsigned long long)cyc); abort(); }
    return got;
#else
    return eq_refresh_skip_<sizeof(PIN_T), offsetof(PIN_T, serial_tl_0_clock_in)>(snap_pi_, reinterpret_cast<const uint8_t*>(&ports.in));
#endif
  }
  // Kid-input write tracking (iteration 59).  The l2's inputs are written only by feed_l2() and evaluate() (evalMem() runs
  // inside those), the uart's only by evaluate(); each sets its flag.  A kid whose flag is clear is evaluated through
  // LeafNode::evaluate_unwritten_out() (no input snapshot copy or compare; a no-op within the cycle of an earlier
  // evaluation; the l2 skips its own key compare and cached-output copy when its previous evaluation was a memo hit),
  // otherwise through evaluate_out_report() (snapshot, evaluate, and the output compare only when the model reports a
  // full evaluation), which clears the flag.  On idle-memo cycles (feed_l2 / evaluate skipped) this removes the ~2.5 KB
  // of per-cycle snapshot copies and compares of the l2 and uart bundles.  The check build verifies every skipped
  // compare (LeafNode::evaluate_unwritten_out, InclusiveCacheModel::evaluate_unwritten) and aborts on a disagreement.
  bool l2_in_written_ = true, uart_in_written_ = true;
  template <class Node> bool eval_l2_(Node& nd) { if (l2_in_written_) { l2_in_written_ = false; return nd.l2.evaluate_out_report(); } return nd.l2.evaluate_unwritten_out(); }
  template <class Node> bool eval_uart_(Node& nd) { if (uart_in_written_) { uart_in_written_ = false; return nd.uart_0.evaluate_out_report(); } return nd.uart_0.evaluate_unwritten_out(); }
  bool memo_lo_same_() { return eq_refresh_<PC_OFF>(snap_lo_, reinterpret_cast<const uint8_t*>(&kids.l2.out)); }
  bool memo_to_same_() { return eq_refresh_<TR_OFF>(snap_to_, reinterpret_cast<const uint8_t*>(&kids.element_reset_domain_boom_tile.out)); }
  bool memo_device_pending_() const {   // a cbus A beat to the PLIC / CLINT at the head of cA: evaluate() reads their registers
    if (!cA.deq_valid()) return false; const int d = cbusDev(cA.head().address); return d == 4 || d == 5;
  }
  void trace_passthrough() {
    auto& po = ports.out; auto& to = kids.element_reset_domain_boom_tile.out;
    for (int l = 0; l < dtop_cfg::coreWidth; l++)
      for (int f = 0; f < TR_NF; f++) po.*TR_OUT[l][f] = to.*TR_IN[l][f];
    po.tio_traces_0_trace_time = to.auto_trace_source_out_time;
    po.tio_traces_0_trace_custom_rob_empty = to.auto_trace_source_out_custom_rob_empty;
  }
  template <class Node> bool eval_pass(Node& nd) {
    // idle memo (see above).  The compares run every pass: they refresh the snapshots.
    const bool pi_same = memo_pi_same_();
#ifdef DTOP_MEMO_CROSSCHECK
    { const bool s_same = memo_state_same_();
      if (memo_valid_ && !memo_dirty_ && !s_same) { fprintf(stderr, "DigitalTop idle memo: latch() changed state without reporting it (cyc %llu)\n", (unsigned long long)cyc); abort(); } }
#endif
    bool memo = memo_valid_ && !memo_dirty_ && pi_same && fbA.empty() && !memo_device_pending_();
    if (!memo) feed_l2();
    const bool l2chg = eval_l2_(nd);                        // l2 first: the tile reads its (registered) perf counters / D beats
    // l2 outputs except the perf counters.  Unchanged outputs (l2chg false) still equal snap_lo_: every evaluation that
    // changes them reports it, and the compare below (or the one after `ch`) refreshes the snapshot right after.
#ifndef BOOMCPP_TRUST_SCHEDULE
    const bool lo_same = memo_lo_same_();
    if (!l2chg && !lo_same) { fprintf(stderr, "DigitalTop: l2 outputs changed without an evaluation reporting it (cyc %llu)\n", (unsigned long long)cyc); abort(); }
#else
    const bool lo_same = l2chg ? memo_lo_same_() : true;
#endif
    if (!memo || l2chg) feed_tile();
    memo = memo && lo_same;
#ifdef BOOMCPP_TRUST_SCHEDULE
    // run_soc: the tile's input snapshot only serves the end-of-pass check compiled out below, so its first evaluation of
    // the cycle takes no snapshot (NodeBase::evaluate_first_ranges with no ranges); a later pass of the same cycle (the
    // runner re-evaluating the SoC with changed inputs, a few times per program) re-evaluates it unconditionally, which
    // is exact (evaluate is a pure function of state and inputs within a cycle) instead of comparing its inputs.
    nd.element_reset_domain_boom_tile.evaluate_first_ranges(nullptr, 0);
#else
    nd.element_reset_domain_boom_tile.evaluate_if_changed();
#endif
    const bool to_same = memo_to_same_();
    memo = memo && to_same;
    memo_valid_ = true;
    if (memo) trace_passthrough();
    else { mem_current = !l2chg; fed_current = true; evaluate(); mem_current = false; fed_current = false; }
#ifdef BOOMCPP_VERIFY_RANGES
    if (memo) {   // the skipped glue must have been a no-op: run it and compare everything it writes
      const auto li0 = kids.l2.in; const auto ti0 = kids.element_reset_domain_boom_tile.in; const auto ui0 = kids.uart_0.in; const auto po0 = ports.out;
      const Tmp t0 = t; const MergeT mg0 = mg; const SplitT fs0 = fs;
      feed_l2(); feed_tile(); evaluate();
      if (std::memcmp(&li0, &kids.l2.in, sizeof li0) || std::memcmp(&ti0, &kids.element_reset_domain_boom_tile.in, sizeof ti0) || std::memcmp(&ui0, &kids.uart_0.in, sizeof ui0) ||
          std::memcmp(&po0, &ports.out, sizeof po0) || std::memcmp(&t0, &t, sizeof t0) || std::memcmp(&mg0, &mg, sizeof mg0) || std::memcmp(&fs0, &fs, sizeof fs0)) {
        fprintf(stderr, "BOOMCPP_VERIFY_RANGES: DigitalTop idle memo skipped a glue evaluation that changes a value (cyc %llu)\n", (unsigned long long)cyc); abort(); }
    }
#endif
    bool ch = eval_l2_(nd); ch |= eval_uart_(nd);
    if (ch) { evaluate(); (void)memo_lo_same_(); }   // the l2 snapshot must hold the outputs this evaluation saw
    { const bool first_pass = pass_stamp_ != boomcpp::NodeBase::cycle_stamp; pass_stamp_ = boomcpp::NodeBase::cycle_stamp;
      latch_skip_ = first_pass && memo && !ch; }   // idle latch (see latch_skip_)
#ifdef BOOMCPP_TRUST_SCHEDULE
    return false;   // run_soc trusts the schedule (the check binary keeps the end-of-pass compare below)
#else
    return nd.l2.inputs_differ() | nd.element_reset_domain_boom_tile.inputs_differ() | nd.uart_0.inputs_differ();
#endif
  }
  // the l2's inputs as evaluate() computes them (same expressions, from the queue / arbiter state, the parent's
  // inputs and the l2's own current outputs; a missed or stale one costs a pass, never exactness)
  void feed_l2() {
    auto& li = kids.l2.in;
    l2_in_written_ = true;
    bool rst = sreset();
    li.reset = rst; li.auto_ctrls_ctrl_in_a_valid = 0; li.auto_ctrls_ctrl_in_d_ready = 1;
    li.auto_in_b_ready = tB.enq_ready();
    {
      const TLC& c = tC.head();
      li.auto_in_c_valid = tC.deq_valid(); li.auto_in_c_bits_opcode = c.opcode; li.auto_in_c_bits_param = c.param; li.auto_in_c_bits_size = c.size;
      li.auto_in_c_bits_source = c.source | dtop_cfg::TILE_SRC_BASE; li.auto_in_c_bits_address = c.address; li.auto_in_c_bits_data = c.data; li.auto_in_c_bits_corrupt = c.corrupt;
      li.auto_in_e_valid = tE.deq_valid(); li.auto_in_e_bits_sink = tE.head().sink;
    }
    t.taV = tA.deq_valid(); t.ta = tA.head(); t.ta.source |= dtop_cfg::TILE_SRC_BASE; t.taL2 = toL2(t.ta.address);
    t.faV = !fbA.empty() && fbA.front().t <= cyc; if (t.faV) t.fa = fbusToSbus(fbA.front().a); else t.fa = TLA(); t.faL2 = toL2(t.fa.address);
    t.vAL2 = (t.faV && t.faL2 ? 1u << IFB : 0u) | (t.taV && t.taL2 ? 1u << ITL : 0u);
    t.l2a_ready = l2fA.enq_ready();
    arbAL2.eval(t.vAL2, t.l2a_ready);
    {
      int s = arbAL2.sel(); t.l2a_enq = s == IFB ? t.fa : s == ITL ? t.ta : TLA();
      const TLA& a = l2fA.deq_bits(t.l2a_enq);
      li.auto_in_a_valid = l2fA.deq_valid(arbAL2.valid); li.auto_in_a_bits_opcode = a.opcode; li.auto_in_a_bits_param = a.param; li.auto_in_a_bits_size = a.size;
      li.auto_in_a_bits_source = a.source; li.auto_in_a_bits_address = a.address; li.auto_in_a_bits_mask = a.mask; li.auto_in_a_bits_data = a.data;
      li.auto_in_a_bits_corrupt = a.corrupt;
    }
    li.auto_in_d_ready = l2fD.enq_ready();
    evalMem();   // outer side (cork + AXI): auto_out_a/c_ready, auto_out_d_*
  }
  // the tile's inputs as evaluate() computes them (same expressions; a missed one costs a pass, never exactness)
  void feed_tile() {
    auto& ti = kids.element_reset_domain_boom_tile.in; auto& lo = kids.l2.out;
    bool rst = sreset();
    ti.reset = rst; ti.auto_hartid_in = 0;
    ti.auto_int_local_in_0_0 = 0; ti.auto_int_local_in_2_0 = int_plic_q & 1; ti.auto_int_local_in_3_0 = (int_plic_q >> 1) & 1;
    ti.auto_int_local_in_1_0 = int_clint_q & 1; ti.auto_int_local_in_1_1 = (int_clint_q >> 1) & 1;
    ti.auto_l2perf_counter_sink_in_0 = lo.l2PerfCounters_0; ti.auto_l2perf_counter_sink_in_1 = lo.l2PerfCounters_1;
    ti.auto_l2perf_counter_sink_in_2 = lo.l2PerfCounters_2; ti.auto_l2perf_counter_sink_in_3 = lo.l2PerfCounters_3;
    ti.auto_l2perf_counter_sink_in_4 = lo.l2PerfCounters_4; ti.auto_l2perf_counter_sink_in_5 = lo.l2PerfCounters_5;
    ti.auto_l2perf_counter_sink_in_6 = lo.l2PerfCounters_6; ti.auto_l2perf_counter_sink_in_7 = lo.l2PerfCounters_7;
    ti.auto_l2perf_counter_sink_in_8 = lo.l2PerfCounters_8; ti.auto_l2perf_counter_sink_in_9 = lo.l2PerfCounters_9;
    ti.auto_l2perf_counter_sink_in_10 = lo.l2PerfCounters_10; ti.auto_l2perf_counter_sink_in_11 = lo.l2PerfCounters_11;
    ti.auto_l2perf_counter_sink_in_12 = lo.l2PerfCounters_12; ti.auto_l2perf_counter_sink_in_13 = lo.l2PerfCounters_13;
    ti.auto_l2perf_counter_sink_in_14 = lo.l2PerfCounters_14; ti.auto_l2perf_counter_sink_in_15 = lo.l2PerfCounters_15;
    ti.auto_l2perf_counter_sink_in_16 = lo.l2PerfCounters_16; ti.auto_l2perf_counter_sink_in_17 = lo.l2PerfCounters_17;
    ti.auto_buffer_out_a_ready = tA.enq_ready();
    ti.auto_buffer_out_c_ready = tC.enq_ready();
    ti.auto_buffer_out_e_ready = tE.enq_ready();
    {
      const TLB& b = tB.head();
      ti.auto_buffer_out_b_valid = tB.deq_valid(); ti.auto_buffer_out_b_bits_opcode = b.opcode; ti.auto_buffer_out_b_bits_param = b.param;
      ti.auto_buffer_out_b_bits_size = b.size; ti.auto_buffer_out_b_bits_source = b.source; ti.auto_buffer_out_b_bits_address = b.address;
      ti.auto_buffer_out_b_bits_mask = b.mask; ti.auto_buffer_out_b_bits_corrupt = b.corrupt;
      const TLD& d = tD.head();
      ti.auto_buffer_out_d_valid = tD.deq_valid(); ti.auto_buffer_out_d_bits_opcode = d.opcode; ti.auto_buffer_out_d_bits_param = d.param;
      ti.auto_buffer_out_d_bits_size = d.size; ti.auto_buffer_out_d_bits_source = d.source; ti.auto_buffer_out_d_bits_sink = d.sink;
      ti.auto_buffer_out_d_bits_denied = d.denied; ti.auto_buffer_out_d_bits_data = d.data; ti.auto_buffer_out_d_bits_corrupt = d.corrupt;
    }
    {
      bool v = xA.deq_valid(); const TLA& a = xA.head();
      ti.auto_buffer_in_a_valid = v;
      ti.auto_buffer_in_a_bits_opcode = a.opcode; ti.auto_buffer_in_a_bits_param = a.param; ti.auto_buffer_in_a_bits_size = a.size;
      ti.auto_buffer_in_a_bits_source = a.source; ti.auto_buffer_in_a_bits_address = a.address; ti.auto_buffer_in_a_bits_mask = a.mask;
      ti.auto_buffer_in_a_bits_data = a.data[0]; ti.auto_buffer_in_a_bits_corrupt = a.corrupt;
      ti.auto_buffer_in_d_ready = xD.enq_ready();
    }
  }

  void evaluate() override {
    auto& pi = ports.in; auto& po = ports.out;
    auto& T = kids.element_reset_domain_boom_tile; auto& L = kids.l2; auto& U = kids.uart_0;
    auto& to = T.out; auto& ti = T.in; auto& lo = L.out; auto& li = L.in;
    l2_in_written_ = true; uart_in_written_ = true;
    t.rst = sreset();
    bool rst = t.rst;
    // ================= parent constant / clock outputs
    po.auto_mbus_fixedClockNode_anon_out_clock = 1;
    po.auto_cbus_fixedClockNode_anon_out_clock = 1;
    po.auto_cbus_fixedClockNode_anon_out_reset = rst;
    po.tio_traces_0_clock = 1; po.tio_traces_0_reset = rst; po.clock_tap = 1;
    po.debug_systemjtag_jtag_TDO_data = 0; po.debug_dmactive = 0;
    po.uart_0_txd = U.out.auto_io_out_txd;
    po.serial_tl_0_in_ready = (!rst && since_rst >= 11) ? 1 : 0;
    po.serial_tl_0_out_valid = so_valid; po.serial_tl_0_out_bits_phit = so_phit;
    // ================= trace passthrough
    trace_passthrough();

    // ================= tile misc inputs (as feed_tile(); skipped when it just ran in this pass, see fed_current)
    if (!fed_current) {
    ti.reset = rst; ti.auto_hartid_in = 0;
    ti.auto_int_local_in_0_0 = 0; ti.auto_int_local_in_2_0 = int_plic_q & 1; ti.auto_int_local_in_3_0 = (int_plic_q >> 1) & 1;
    ti.auto_int_local_in_1_0 = int_clint_q & 1; ti.auto_int_local_in_1_1 = (int_clint_q >> 1) & 1;
    ti.auto_l2perf_counter_sink_in_0 = lo.l2PerfCounters_0; ti.auto_l2perf_counter_sink_in_1 = lo.l2PerfCounters_1;
    ti.auto_l2perf_counter_sink_in_2 = lo.l2PerfCounters_2; ti.auto_l2perf_counter_sink_in_3 = lo.l2PerfCounters_3;
    ti.auto_l2perf_counter_sink_in_4 = lo.l2PerfCounters_4; ti.auto_l2perf_counter_sink_in_5 = lo.l2PerfCounters_5;
    ti.auto_l2perf_counter_sink_in_6 = lo.l2PerfCounters_6; ti.auto_l2perf_counter_sink_in_7 = lo.l2PerfCounters_7;
    ti.auto_l2perf_counter_sink_in_8 = lo.l2PerfCounters_8; ti.auto_l2perf_counter_sink_in_9 = lo.l2PerfCounters_9;
    ti.auto_l2perf_counter_sink_in_10 = lo.l2PerfCounters_10; ti.auto_l2perf_counter_sink_in_11 = lo.l2PerfCounters_11;
    ti.auto_l2perf_counter_sink_in_12 = lo.l2PerfCounters_12; ti.auto_l2perf_counter_sink_in_13 = lo.l2PerfCounters_13;
    ti.auto_l2perf_counter_sink_in_14 = lo.l2PerfCounters_14; ti.auto_l2perf_counter_sink_in_15 = lo.l2PerfCounters_15;
    ti.auto_l2perf_counter_sink_in_16 = lo.l2PerfCounters_16; ti.auto_l2perf_counter_sink_in_17 = lo.l2PerfCounters_17;
    // l2 ctrl port + uart: unused, idle values
    li.reset = rst; li.auto_ctrls_ctrl_in_a_valid = 0; li.auto_ctrls_ctrl_in_d_ready = 1;
    }
    U.in.reset = rst;
    {
      bool v = pA2.deq_valid(); const TLA& a = pA2.head(); bool isU = v && a.address >= 0x10020000 && a.address < 0x10021000;
      auto& ui = U.in;
      ui.auto_control_xing_in_a_valid = isU; ui.auto_control_xing_in_a_bits_opcode = a.opcode; ui.auto_control_xing_in_a_bits_param = a.param;
      ui.auto_control_xing_in_a_bits_size = a.size; ui.auto_control_xing_in_a_bits_source = (a.source << 4) | (uFragToggle ? 0 : 8);  // TLFragmenter: Cat(src, !dToggle, frag)
      ui.auto_control_xing_in_a_bits_address = a.address; ui.auto_control_xing_in_a_bits_mask = a.mask;
      ui.auto_control_xing_in_a_bits_data = a.data[0]; ui.auto_control_xing_in_a_bits_corrupt = 0;
    }
    U.in.auto_io_out_rxd = pi.uart_0_rxd;

    // ================= tile crossing: A/C/E enq sides, B/D deq sides (as feed_tile() / feed_l2(); see fed_current)
    if (!fed_current) {
    ti.auto_buffer_out_a_ready = tA.enq_ready();
    ti.auto_buffer_out_c_ready = tC.enq_ready();
    ti.auto_buffer_out_e_ready = tE.enq_ready();
    {
      const TLB& b = tB.head();
      ti.auto_buffer_out_b_valid = tB.deq_valid(); ti.auto_buffer_out_b_bits_opcode = b.opcode; ti.auto_buffer_out_b_bits_param = b.param;
      ti.auto_buffer_out_b_bits_size = b.size; ti.auto_buffer_out_b_bits_source = b.source; ti.auto_buffer_out_b_bits_address = b.address;
      ti.auto_buffer_out_b_bits_mask = b.mask; ti.auto_buffer_out_b_bits_corrupt = b.corrupt;
      const TLD& d = tD.head();
      ti.auto_buffer_out_d_valid = tD.deq_valid(); ti.auto_buffer_out_d_bits_opcode = d.opcode; ti.auto_buffer_out_d_bits_param = d.param;
      ti.auto_buffer_out_d_bits_size = d.size; ti.auto_buffer_out_d_bits_source = d.source; ti.auto_buffer_out_d_bits_sink = d.sink;
      ti.auto_buffer_out_d_bits_denied = d.denied; ti.auto_buffer_out_d_bits_data = d.data; ti.auto_buffer_out_d_bits_corrupt = d.corrupt;
    }
    li.auto_in_b_ready = tB.enq_ready();
    {
      const TLC& c = tC.head();
      li.auto_in_c_valid = tC.deq_valid(); li.auto_in_c_bits_opcode = c.opcode; li.auto_in_c_bits_param = c.param; li.auto_in_c_bits_size = c.size;
      li.auto_in_c_bits_source = c.source | dtop_cfg::TILE_SRC_BASE; li.auto_in_c_bits_address = c.address; li.auto_in_c_bits_data = c.data; li.auto_in_c_bits_corrupt = c.corrupt;
      li.auto_in_e_valid = tE.deq_valid(); li.auto_in_e_bits_sink = tE.head().sink;
    }
    }

    // ================= sbus A: inputs [ITL]=tile, [IFB]=fbus (lowestIndexFirst)
    if (!fed_current) {   // (as feed_l2(); see fed_current)
    t.taV = tA.deq_valid(); t.ta = tA.head(); t.ta.source |= dtop_cfg::TILE_SRC_BASE; t.taL2 = toL2(t.ta.address);
    t.faV = !fbA.empty() && fbA.front().t <= cyc; if (t.faV) t.fa = fbusToSbus(fbA.front().a); else t.fa = TLA(); t.faL2 = toL2(t.fa.address);
    t.vAL2 = (t.faV && t.faL2 ? 1u << IFB : 0u) | (t.taV && t.taL2 ? 1u << ITL : 0u);
    }
    t.vAC = (t.faV && !t.faL2 ? 1u << IFB : 0u) | (t.taV && !t.taL2 ? 1u << ITL : 0u);
    if (!fed_current) {   // (as feed_l2(); see fed_current)
    t.l2a_ready = l2fA.enq_ready();
    arbAL2.eval(t.vAL2, t.l2a_ready);
    {
      int s = arbAL2.sel(); t.l2a_enq = s == IFB ? t.fa : s == ITL ? t.ta : TLA();
      const TLA& a = l2fA.deq_bits(t.l2a_enq);
      li.auto_in_a_valid = l2fA.deq_valid(arbAL2.valid); li.auto_in_a_bits_opcode = a.opcode; li.auto_in_a_bits_param = a.param; li.auto_in_a_bits_size = a.size;
      li.auto_in_a_bits_source = a.source; li.auto_in_a_bits_address = a.address; li.auto_in_a_bits_mask = a.mask; li.auto_in_a_bits_data = a.data;
      li.auto_in_a_bits_corrupt = a.corrupt;
    }
    }
    arbAC.eval(t.vAC, cA.enq_ready());
    { int s = arbAC.sel(); t.cA_enq_b = s == IFB ? t.fa : s == ITL ? t.ta : TLA(); t.cA_enq_v = arbAC.valid; }
    t.cA_enq_n = sbusToCbus(t.cA_enq_b);
    t.ta_fire = t.taV && (t.taL2 ? arbAL2.in_ready(ITL, t.l2a_ready) : arbAC.in_ready(ITL, cA.enq_ready()));
    t.fa_fire = t.faV && (t.faL2 ? arbAL2.in_ready(IFB, t.l2a_ready) : arbAC.in_ready(IFB, cA.enq_ready()));
    t.l2a_fire = arbAL2.valid && t.l2a_ready;

    // ================= cbus devices
    t.cAv = cA.deq_valid(); t.ca = cA.head(); t.cdev = cbusDev(t.ca.address);
    for (int i = 0; i < 8; i++) { t.dv[i] = false; t.db[i] = TLD(); }
    // [6] pbus: queues pA1 -> pA2 -> pbus xbar (bootaddr reg, uart) -> pD1 -> pD2
    {
      t.dv[6] = pD2.deq_valid(); t.db[6] = pD2.head();
    }
    // [1] bootrom behind fragmenter (repeater)
    TLA brcur = br_full ? br_saved : t.ca; bool brv = br_full || (t.cAv && t.cdev == 1); uint32_t brk = br_full ? br_cnt : 0;
    if (brv) {
      TLD d; d.opcode = 1; d.size = brcur.size; d.source = brcur.source;
      uint64_t ad = (brcur.address & ~7ull) + 8ull * brk; uint64_t w = (ad - 0x10000) / 8;
      d.data = dtop::dw(w < (uint64_t)dtop::BOOTROM_WORDS ? dtop::BOOTROM[w] : 0);
      t.dv[1] = true; t.db[1] = d;
    }
    // [0] error device (0x3000-0x3fff, chipyard's TLError): answers every request with denied (and corrupt data), so a
    // wrong-path instruction fetch or a stray access there completes instead of waiting forever.  A data response gets
    // one cbus beat per 8 bytes through a repeater like the bootrom's.  Requests reaching it are single-beat (I-cache Gets,
    // uncached core accesses of at most 8 bytes); a multi-beat Put would be answered per beat.
    TLA ercur = er_full ? er_saved : t.ca; bool erv = er_full || (t.cAv && t.cdev == 0);
    if (erv) {
      TLD d; d.opcode = errRespOp_(ercur.opcode); d.size = ercur.size; d.source = ercur.source; d.denied = 1; d.corrupt = d.opcode == 1;
      t.dv[0] = true; t.db[0] = d;
    }
    // [2] tile slave port: xA -> tile, tile -> xD
    { t.dv[2] = xD.deq_valid(); t.db[2] = xD.head(); }
    // [5] CLINT (combinational regmap)
    if (t.cAv && t.cdev == 5) {
      TLD d; d.opcode = aHasData_(t.ca.opcode) ? 0 : 1; d.size = t.ca.size; d.source = t.ca.source; d.data = dtop::dw(clintRead(t.ca.address));
      t.dv[5] = true; t.db[5] = d;
    }
    // [3] debug, [4] PLIC: combinational register devices (the PLIC's side effects: latch())
    if (t.cAv && (t.cdev == 3 || t.cdev == 4)) {
      TLD d; d.opcode = aHasData_(t.ca.opcode) ? 0 : 1; d.size = t.ca.size; d.source = t.ca.source;
      d.data = DW{};
      if (t.cdev == 4) d.data = dtop::dw(plicRead(t.ca.address));
      t.dv[t.cdev] = true; t.db[t.cdev] = d;
    }
    t.vCD = 0; for (int i = 0; i < 8; i++) if (t.dv[i]) t.vCD |= 1u << i;
    arbCD.eval(t.vCD, cD.enq_ready());
    for (int i = 0; i < 8; i++) t.dready[i] = arbCD.in_ready(i, cD.enq_ready());
    { int s = arbCD.sel(); t.cD_enq_b = s >= 0 ? t.db[s] : TLD(); t.cD_enq_v = arbCD.valid; }
    // A-side readiness per device
    bool caReady = false;
    switch (t.cdev) {
      case 6: caReady = pA1.enq_ready(); break;
      case 1: caReady = t.dready[1] && !br_full; break;
      case 0: caReady = t.dready[0] && !er_full; break;
      case 2: caReady = xA.enq_ready(); break;
      case 5: caReady = t.dready[5]; break;
      case 3: case 4: caReady = t.dready[t.cdev]; break;
      default: caReady = false;
    }
    t.cA_deq_fire = t.cAv && caReady;
    t.br_fire = brv && t.dready[1];
    t.er_fire = erv && t.dready[0];
    // pbus internals: pA2 -> {boot addr reg (combinational), uart (child)} -> pD1
    {
      auto& uo = kids.uart_0.out;
      bool v = pA2.deq_valid(); const TLA& a = pA2.head(); bool isU = a.address >= 0x10020000 && a.address < 0x10021000;
      TLD rd; rd.opcode = aHasData_(a.opcode) ? 0 : 1; rd.size = a.size; rd.source = a.source;
      rd.data = dtop::dw(((a.address & ~7ull) == 0x1000) ? 0x80000000ull : 0);
      TLD ud; ud.opcode = uo.auto_control_xing_in_d_bits_opcode; ud.size = uo.auto_control_xing_in_d_bits_size;
      ud.source = uo.auto_control_xing_in_d_bits_source >> 4; ud.data = dtop::dw(uo.auto_control_xing_in_d_bits_data);
      t.vPD = (v && !isU ? 1u : 0u) | (uo.auto_control_xing_in_d_valid ? 2u : 0u);
      arbPD.eval(t.vPD, pD1.enq_ready());
      int s = arbPD.sel(); t.pd_enq_b = s == 0 ? rd : s == 1 ? ud : TLD(); t.pd_enq_v = arbPD.valid;
      kids.uart_0.in.auto_control_xing_in_d_ready = arbPD.in_ready(1, pD1.enq_ready());
      t.pa2_deq_fire = v && (isU ? (bool)uo.auto_control_xing_in_a_ready : arbPD.in_ready(0, pD1.enq_ready()));
    }
    // tile slave port
    {
      bool v = xA.deq_valid(); const TLA& a = xA.head();
      ti.auto_buffer_in_a_valid = v;
      ti.auto_buffer_in_a_bits_opcode = a.opcode; ti.auto_buffer_in_a_bits_param = a.param; ti.auto_buffer_in_a_bits_size = a.size;
      ti.auto_buffer_in_a_bits_source = a.source; ti.auto_buffer_in_a_bits_address = a.address; ti.auto_buffer_in_a_bits_mask = a.mask;
      ti.auto_buffer_in_a_bits_data = a.data[0]; ti.auto_buffer_in_a_bits_corrupt = a.corrupt;
      ti.auto_buffer_in_d_ready = xD.enq_ready();
      t.xa_deq_fire = v && to.auto_buffer_in_a_ready;
      t.xd_enq_fire = to.auto_buffer_in_d_valid && xD.enq_ready();
    }

    // ================= sbus D: tile arb [0]=L2,[1]=cbus ; fbus arb [0]=L2,[1]=cbus
    t.l2dRaw.opcode = lo.auto_in_d_bits_opcode; t.l2dRaw.param = lo.auto_in_d_bits_param; t.l2dRaw.size = lo.auto_in_d_bits_size;
    t.l2dRaw.source = lo.auto_in_d_bits_source; t.l2dRaw.sink = lo.auto_in_d_bits_sink; t.l2dRaw.denied = lo.auto_in_d_bits_denied;
    t.l2dRaw.data = lo.auto_in_d_bits_data; t.l2dRaw.corrupt = lo.auto_in_d_bits_corrupt;
    t.l2dV = l2fD.deq_valid(lo.auto_in_d_valid); t.l2d = l2fD.deq_bits(t.l2dRaw);
    {
      const TLD& raw = cD.head();
      mg.limit = limitBeats(raw.size, LG_SBUS, LG_CBUS);
      mg.last = mg_count == mg.limit || !dtop::cdHasData(raw.opcode);
      for (int i = 0; i < CB_RATIO; i++) {
        bool en = ((mg_count ^ (uint32_t)i) & mg.limit) == 0;
        mg.mdata[i] = (en || i == CB_RATIO - 1) ? raw.data[0] : mg_rdata[i];
      }
      t.cdV = cD.deq_valid() && mg.last; t.cdd = raw; t.cdd.corrupt = raw.corrupt || mg_corrupt;
      for (int i = 0; i < 2; i++) t.cdd.data[i] = i < CB_RATIO ? mg.mdata[i] : 0;
    }
    bool l2T = isTileSrc(t.l2d.source), cT = isTileSrc(t.cdd.source);
    t.vDT = (t.l2dV && l2T ? DL2 : 0u) | (t.cdV && cT ? DCB : 0u);
    t.vDF = (t.l2dV && !l2T ? DL2 : 0u) | (t.cdV && !cT ? DCB : 0u);
    arbDT.eval(t.vDT, tD.enq_ready());
    fs.rep_ready = !fs_full;   // Repeater enq.ready (fbus D is always ready)
    arbDF.eval(t.vDF, fs.rep_ready);
    { int s = arbDT.sel(); t.tD_enq_b = s == IL2 ? t.l2d : s == ICB ? t.cdd : TLD(); t.tD_enq_b.source -= dtop_cfg::TILE_SRC_BASE; t.tD_enq_v = arbDT.valid; }
    { int s = arbDF.sel(); t.fD_b = s == IL2 ? t.l2d : s == ICB ? t.cdd : TLD(); t.fD_v = arbDF.valid; }
    {
      // Repeater -> split: deq = full ? saved : enq; the low word always comes from enq (Cat(repeated.hi, in.lo))
      const TLD& rb = fs_full ? fs_saved : t.fD_b;
      fs.out_v = t.fD_v || fs_full;
      uint32_t limit = limitBeats(rb.size, LG_SBUS, LG_FBUS);
      fs.first = fs_count == 0;
      fs.last = fs_count == limit || !dtop::cdHasData(rb.opcode);
      uint32_t src = (rb.source - dtop_cfg::FBUS_SRC_BASE) % dtop_cfg::fbusSources;
      fs.sel = fs_srcSel[src];
      uint32_t hold = fs.first ? fs.sel : fs_hold;
      uint32_t index = (hold & ~limit) | fs_count;
      fs.out = rb; fs.out.data = dtop::dw(index == 0 ? t.fD_b.data[0] : rb.data[index]);
    }
    li.auto_in_d_ready = l2fD.enq_ready();
    t.l2fD_deq_ready = l2T ? arbDT.in_ready(IL2, tD.enq_ready()) : arbDF.in_ready(IL2, fs.rep_ready);
    bool cdReady = cT ? arbDT.in_ready(ICB, tD.enq_ready()) : arbDF.in_ready(ICB, fs.rep_ready);
    t.l2d_fire = t.l2dV && t.l2fD_deq_ready; t.cd_fire = cD.deq_valid() && (cdReady || !mg.last);

    // ================= memory side: TLCacheCork + TLToAXI4 (already current from feed_l2() when the l2's outputs did not change, see mem_current)
    if (!mem_current) evalMem();
  }

  static bool aHasData_(uint8_t op) { return op < 4; }
  // TileLink D opcode answering an A opcode: Put{Full,Partial}Data -> AccessAck, Arithmetic/Logical/Get -> AccessAckData, Hint -> HintAck
  static uint8_t errRespOp_(uint8_t op) { return op <= 1 ? 0 : op <= 4 ? 1 : 2; }

  void evalMem() {
    auto& pi = ports.in; auto& po = ports.out;
    auto& L = kids.l2; auto& lo = L.out; auto& li = L.in;
    // cork inputs
    uint8_t aop = lo.auto_out_a_bits_opcode, apar = lo.auto_out_a_bits_param;
    bool toD = (aop == 6 && apar == 2) || aop == 7;
    bool la_v = lo.auto_out_a_valid, lc_v = lo.auto_out_c_valid;
    uint8_t cop = lo.auto_out_c_bits_opcode;
    TLA a_a; a_a.opcode = aop; a_a.param = apar; a_a.size = lo.auto_out_a_bits_size; a_a.source = (lo.auto_out_a_bits_source << 1);
    a_a.address = lo.auto_out_a_bits_address; a_a.mask = lo.auto_out_a_bits_mask; a_a.data = dtop::dw(lo.auto_out_a_bits_data); a_a.corrupt = lo.auto_out_a_bits_corrupt;
    bool aIsPut = aop == 0 || aop == 1;
    if (aIsPut) a_a.source |= 1;   // per CacheCork: Put sources get low bit 1
    if (aop == 6 || aop == 7) { a_a.opcode = 4; a_a.param = 0; a_a.source = (lo.auto_out_a_bits_source << 1) | 1; }
    bool a_a_v = la_v && !toD;
    TLA c_a; c_a.opcode = 0; c_a.param = 0; c_a.size = lo.auto_out_c_bits_size; c_a.source = lo.auto_out_c_bits_source << 1;
    c_a.address = lo.auto_out_c_bits_address; c_a.mask = 0xff; c_a.data = dtop::dw(lo.auto_out_c_bits_data); c_a.corrupt = lo.auto_out_c_bits_corrupt;
    bool c_a_v = lc_v && cop == 7;
    t.vKA = (c_a_v ? 1u : 0u) | (a_a_v ? 2u : 0u);
    arbKA.eval(t.vKA, true);
    int s = arbKA.sel();
    t.ka_bits = s == 0 ? c_a : s == 1 ? a_a : TLA(); t.ka_valid = arbKA.valid;
    // TLToAXI4 A side
    const TLA& ia = t.ka_bits;
    t.a_isPut = ia.opcode == 0 || ia.opcode == 1;
    uint32_t b1 = dtop::beats1(t.a_isPut, ia.size, LG_MBUS);
    t.a_first = ka_cnt == 0; t.a_last = ka_cnt == 1 || b1 == 0;
    uint8_t id = ia.source & (TL_IDS - 1);
    // TLToAXI4 per-id flight tracking (maxCount > 1: stall on read/write mismatch or full)
    bool stall = ((idcnt[id] != 0 && idwrite[id] != (uint8_t)t.a_isPut) || idcnt[id] >= ID_MAXFLIGHT) && t.a_first;
    bool arw_ready = qARW.enq_ready(), w_ready = qW.enq_ready();
    t.toaxi_a_ready = !stall && (t.a_isPut ? ((doneAW || arw_ready) && w_ready) : arw_ready);
    arbKA.eval(t.vKA, t.toaxi_a_ready);
    t.ka_fire = t.ka_valid && t.toaxi_a_ready;
    t.arw_v = !stall && t.ka_valid && (t.a_isPut ? (!doneAW && w_ready) : true);
    t.w_v = !stall && t.ka_valid && t.a_isPut && (doneAW || arw_ready);
    t.arw.wen = t.a_isPut; t.arw.id = id & (AXI_IDS - 1); t.arw.src = id; t.arw.tlsize = ia.size; t.arw.addr = ia.address;
    t.arw.len = ia.size >= 3 ? ((1u << (ia.size - 3)) - 1) : 0; t.arw.size = ia.size >= 3 ? 3 : ia.size;
    t.wb.data = ia.data[0]; t.wb.strb = ia.mask; t.wb.last = t.a_last;
    // L2 out ready
    li.auto_out_a_ready = toD ? kaD.enq_ready() : arbKA.in_ready(1, t.toaxi_a_ready);
    li.auto_out_c_ready = (cop == 6) ? kcD.enq_ready() : arbKA.in_ready(0, t.toaxi_a_ready);
    t.kaD_enq = la_v && toD && kaD.enq_ready();
    t.kaD_b = TLD(); t.kaD_b.opcode = 4; t.kaD_b.param = 0; t.kaD_b.size = lo.auto_out_a_bits_size; t.kaD_b.source = lo.auto_out_a_bits_source;
    t.kcD_enq = lc_v && cop == 6 && kcD.enq_ready();
    t.kcD_b = TLD(); t.kcD_b.opcode = 6; t.kcD_b.param = 0; t.kcD_b.size = lo.auto_out_c_bits_size; t.kcD_b.source = lo.auto_out_c_bits_source;
    // AXI AR/AW/W
    bool qv = qARW.deq_valid(t.arw_v); const ARW& q = qARW.deq_bits(t.arw); t.qarw = q;
    po.mem_axi4_0_ar_valid = qv && !q.wen; po.mem_axi4_0_aw_valid = qv && q.wen;
    po.mem_axi4_0_ar_bits_id = q.id; po.mem_axi4_0_aw_bits_id = q.id;
    po.mem_axi4_0_ar_bits_addr = q.addr; po.mem_axi4_0_aw_bits_addr = q.addr;
    po.mem_axi4_0_ar_bits_len = q.len; po.mem_axi4_0_aw_bits_len = q.len;
    po.mem_axi4_0_ar_bits_size = q.size; po.mem_axi4_0_aw_bits_size = q.size;
    po.mem_axi4_0_ar_bits_burst = 1; po.mem_axi4_0_aw_bits_burst = 1;
    po.mem_axi4_0_ar_bits_lock = 0; po.mem_axi4_0_aw_bits_lock = 0; po.mem_axi4_0_ar_bits_cache = 0; po.mem_axi4_0_aw_bits_cache = 0;
    po.mem_axi4_0_ar_bits_prot = 1; po.mem_axi4_0_aw_bits_prot = 1; po.mem_axi4_0_ar_bits_qos = 0; po.mem_axi4_0_aw_bits_qos = 0;
    bool qready = q.wen ? pi.mem_axi4_0_aw_ready : pi.mem_axi4_0_ar_ready;
    t.qarw_deq_fire = qv && qready;
    t.ar_fire = qv && !q.wen && pi.mem_axi4_0_ar_ready; t.aw_fire = qv && q.wen && pi.mem_axi4_0_aw_ready;
    bool wv = qW.deq_valid(t.w_v); const W& wq = qW.deq_bits(t.wb);
    po.mem_axi4_0_w_valid = wv; po.mem_axi4_0_w_bits_data = wq.data; po.mem_axi4_0_w_bits_strb = wq.strb; po.mem_axi4_0_w_bits_last = wq.last;
    t.qw_deq_fire = wv && pi.mem_axi4_0_w_ready;
    // R/B -> D
    t.r_wins = (pi.mem_axi4_0_r_valid && b_delay != 7) || r_holds_d;
    t.td_valid = t.r_wins ? pi.mem_axi4_0_r_valid : pi.mem_axi4_0_b_valid;
    {
      uint8_t rid = pi.mem_axi4_0_r_bits_id & (AXI_IDS - 1), bid = pi.mem_axi4_0_b_bits_id & (AXI_IDS - 1);
      const EchoQ& yq = t.r_wins ? yq_r[rid] : yq_w[bid];
      Echo ye = yq.n ? yq.e[yq.h] : Echo{ (uint8_t)(t.r_wins ? rid : bid), 0 };
      TLD d;
      if (t.r_wins) { d.opcode = 1; d.size = ye.size; d.source = ye.src; d.denied = 0; d.corrupt = pi.mem_axi4_0_r_bits_resp != 0; }
      else { d.opcode = 0; d.size = ye.size; d.source = ye.src; d.denied = pi.mem_axi4_0_b_bits_resp != 0; }
      t.d_tlid = ye.src;
      d.data = dtop::dw(pi.mem_axi4_0_r_bits_data);
      // cork D conversion
      bool odd = d.source & 1;
      if (d.opcode == 1 && odd) { d.opcode = 5; d.param = 0; }
      if (d.opcode == 0 && !odd) { d.opcode = 6; }
      d.source >>= 1;
      t.td = d;
    }
    // cork D arbiter (lowestIndexFirst): [0]=d_d, [1]=Queue(c_d), [2]=Queue(a_d)
    bool kcv = kcD.deq_valid(), kav = kaD.deq_valid();
    t.vKD = (t.td_valid ? 1u : 0u) | (kcv ? 2u : 0u) | (kav ? 4u : 0u);
    arbKD.eval(t.vKD, true);
    int ks = arbKD.sel();
    t.kd_bits = ks == 0 ? t.td : ks == 1 ? kcD.head() : ks == 2 ? kaD.head() : TLD(); t.kd_valid = arbKD.valid;
    t.d_first = kd_cnt == 0; t.d_grant = t.kd_bits.opcode == 5 || t.kd_bits.opcode == 4;
    bool gate = pool_valid || !t.d_first || !t.d_grant;
    bool l2dr = lo.auto_out_d_ready;
    t.ind_ready = l2dr && gate;
    arbKD.eval(t.vKD, t.ind_ready);
    li.auto_out_d_valid = t.kd_valid && gate;
    li.auto_out_d_bits_opcode = t.kd_bits.opcode; li.auto_out_d_bits_param = t.kd_bits.param; li.auto_out_d_bits_size = t.kd_bits.size;
    li.auto_out_d_bits_source = t.kd_bits.source; li.auto_out_d_bits_sink = t.d_first ? pool_select : kd_sink_held;
    li.auto_out_d_bits_denied = t.kd_bits.denied; li.auto_out_d_bits_data = t.kd_bits.data[0]; li.auto_out_d_bits_corrupt = t.kd_bits.corrupt;
    t.l2_d_fire = li.auto_out_d_valid && l2dr;
    t.td_ready = arbKD.in_ready(0, t.ind_ready);
    po.mem_axi4_0_r_ready = t.td_ready && t.r_wins;
    po.mem_axi4_0_b_ready = t.td_ready && !t.r_wins;
    t.kcD_deq = kcv && arbKD.in_ready(1, t.ind_ready);
    t.kaD_deq = kav && arbKD.in_ready(2, t.ind_ready);
  }

  bool serialTick() {   // returns true when it changed state evaluate() reads: fbA, so_valid, so_phit (idle memo)
    auto& pi = ports.in; bool chg_ = false; const uint8_t sv0 = so_valid; const uint32_t sp0 = so_phit;
    // input phit
    if (pi.serial_tl_0_in_valid && ports.out.serial_tl_0_in_ready) {
      uint32_t ph = (uint32_t)pi.serial_tl_0_in_bits_phit;
      if (sin_state == 0) { sin_chan = ph; sin_state = 1; }
      else {
        sin_state = 0; sin_flits.push_back(ph);
        if (sin_flits.size() == 3) {
          unsigned __int128 v = (unsigned __int128)sin_flits[0] | ((unsigned __int128)sin_flits[1] << 32) | ((unsigned __int128)sin_flits[2] << 64);
          sin_flits.clear();
          sin_beats.push_back((uint64_t)v); sin_beats.push_back((uint64_t)(v >> 64));
          if ((uint64_t)v & 1) {   // tail
            unsigned __int128 h = (unsigned __int128)sin_beats[0] | ((unsigned __int128)sin_beats[1] << 64);
            TLA a; a.address = (uint64_t)(h >> 2); a.source = (uint32_t)(h >> 66) & 0xff; a.size = (uint8_t)(h >> 74);
            a.param = (uint8_t)(h >> 82) & 7; a.opcode = (uint8_t)(h >> 85) & 7;
            if (sin_beats.size() >= 4) {
              unsigned __int128 db = (unsigned __int128)sin_beats[2] | ((unsigned __int128)sin_beats[3] << 64);
              a.corrupt = (uint8_t)(db >> 2) & 1; a.data = dtop::dw((uint64_t)(db >> 3)); a.mask = (uint8_t)(db >> 67);
            } else {
              uint32_t bytes = 1u << a.size; if (bytes >= 8) a.mask = 0xff; else a.mask = (uint8_t)(((1u << bytes) - 1) << (a.address & 7));
              a.data = dtop::dw((uint64_t)(h >> 3)); a.corrupt = (uint8_t)(h >> 2) & 1;
            }
            sin_beats.clear();
            Msg m; m.t = cyc + 8; m.a = a; fbA.push_back(m); chg_ = true;
            DBG("serial in A op%d sz%d addr %llx data %llx mask %x", a.opcode, a.size, (unsigned long long)a.address, (unsigned long long)a.data[0], a.mask);
          }
        }
      }
    }
    // output messages: count ticks
    for (auto& m : sout) if (cyc >= m.after) m.ticks++;
    if (!so_valid || pi.serial_tl_0_out_ready) {
      if (!sout.empty() && sout.front().ticks >= 4 && !sout.front().phits.empty()) {
        so_valid = 1; so_phit = sout.front().phits.front(); sout.front().phits.erase(sout.front().phits.begin());
        if (sout.front().phits.empty()) sout.pop_front();
      } else { so_valid = 0; so_phit = 4; }
    }
    return chg_ || so_valid != sv0 || so_phit != sp0;
  }

  void latch() override {
    auto& pi = ports.in;
    auto& T = kids.element_reset_domain_boom_tile; auto& L = kids.l2;
    auto& to = T.out; auto& lo = L.out;
    bool in_r = pi.auto_chipyard_prcictrl_domain_reset_setter_clock_in_member_allClocks_uncore_reset;
    bool rst = t.rst;
    bool chg_ = rst;   // any write of state evaluate() reads (idle memo, see memo_dirty_)
#if defined(BOOMCPP_TRUST_SCHEDULE) && !defined(BOOMCPP_VERIFY_RANGES)
    const bool run_q_ = !latch_skip_;   // timed build: the queue / arbiter / memory-side statements are skipped on an idle cycle
#else
    const bool run_q_ = true;           // check / verify builds: always run them and assert below that a skip would have been exact
#endif
    bool chgq_ = false;   // changes reported by the skippable statements
    if (latch_skip_ && boomcpp::NodeBase::iter_diag()) ++boomcpp::iter_stats()["dtop idle latch skips"];   // diagnostic (BOOMCPP_ITER_STATS=1)
    if (run_q_) {
    // ---- tile crossing queues
    {
      TLA a; a.opcode = to.auto_buffer_out_a_bits_opcode; a.param = to.auto_buffer_out_a_bits_param; a.size = to.auto_buffer_out_a_bits_size;
      a.source = to.auto_buffer_out_a_bits_source; a.address = to.auto_buffer_out_a_bits_address; a.mask = to.auto_buffer_out_a_bits_mask;
      a.data = to.auto_buffer_out_a_bits_data; a.corrupt = 0;
      chgq_ |= tA.step(to.auto_buffer_out_a_valid && tA.enq_ready(), a, t.ta_fire, false, rst);
      TLB b; b.opcode = 6; b.param = lo.auto_in_b_bits_param; b.size = 6; b.source = 0; b.address = lo.auto_in_b_bits_address; b.mask = (1u << (1 << LG_SBUS)) - 1;
      chgq_ |= tB.step(lo.auto_in_b_valid && tB.enq_ready(), b, tB.deq_valid() && to.auto_buffer_out_b_ready, false, rst);
      TLC c; c.opcode = to.auto_buffer_out_c_bits_opcode; c.param = to.auto_buffer_out_c_bits_param; c.size = to.auto_buffer_out_c_bits_size;
      c.source = to.auto_buffer_out_c_bits_source; c.address = to.auto_buffer_out_c_bits_address; c.data = to.auto_buffer_out_c_bits_data;
      chgq_ |= tC.step(to.auto_buffer_out_c_valid && tC.enq_ready(), c, tC.deq_valid() && lo.auto_in_c_ready, false, rst);
      TLE e; e.sink = to.auto_buffer_out_e_bits_sink;
      chgq_ |= tE.step(to.auto_buffer_out_e_valid && tE.enq_ready(), e, tE.deq_valid(), false, rst);
      chgq_ |= tD.step(t.tD_enq_v && tD.enq_ready(), t.tD_enq_b, tD.deq_valid() && to.auto_buffer_out_d_ready, false, rst);
    }
    // ---- L2 inner flow queues
    chgq_ |= l2fA.step(arbAL2.valid && l2fA.enq_ready(), t.l2a_enq, l2fA.deq_valid(arbAL2.valid) && lo.auto_in_a_ready, lo.auto_in_a_ready, rst);
    chgq_ |= l2fD.step(lo.auto_in_d_valid && l2fD.enq_ready(), t.l2dRaw, t.l2d_fire, t.l2fD_deq_ready, rst);
    // ---- sbus arbiters
    {
      uint32_t ib = 0; int s = arbAL2.sel(); if (s == IFB) ib = dtop::beats1(dtop::aHasData(t.fa.opcode), t.fa.size, LG_SBUS); else if (s == ITL) ib = dtop::beats1(dtop::aHasData(t.ta.opcode), t.ta.size, LG_SBUS);
      chgq_ |= arbAL2.step(t.vAL2, t.l2a_fire, ib, rst);
      s = arbAC.sel(); ib = s >= 0 ? dtop::beats1(dtop::aHasData(t.cA_enq_b.opcode), t.cA_enq_b.size, LG_SBUS) : 0;
      chgq_ |= arbAC.step(t.vAC, t.cA_enq_v && cA.enq_ready(), ib, rst);
      ib = arbDT.sel() >= 0 ? dtop::beats1(dtop::cdHasData(t.tD_enq_b.opcode), t.tD_enq_b.size, LG_SBUS) : 0;
      chgq_ |= arbDT.step(t.vDT, t.tD_enq_v && tD.enq_ready(), ib, rst);
      ib = arbDF.sel() >= 0 ? dtop::beats1(dtop::cdHasData(t.fD_b.opcode), t.fD_b.size, LG_SBUS) : 0;
      chgq_ |= arbDF.step(t.vDF, t.fD_v && fs.rep_ready, ib, rst);
      // fbus D width widget
      if (fs.first && fs_hold != fs.sel) { fs_hold = fs.sel; chgq_ = true; }
      if (t.fa_fire) { fs_srcSel[t.fa.source - dtop_cfg::FBUS_SRC_BASE] = (t.fa.address >> LG_FBUS) & (FB_RATIO - 1); chgq_ = true; }
      if (fs.out_v) { fs_count = fs.last ? 0 : (fs_count + 1) & (FB_RATIO - 1); chgq_ = true; }
      if (t.fD_v && fs.rep_ready && !fs.last) { fs_full = true; fs_saved = t.fD_b; chgq_ = true; }
      if (fs.out_v && fs.last) fs_full = false;
      if (rst) { fs_count = 0; fs_full = false; }
      ib = arbCD.sel() >= 0 ? dtop::beats1(dtop::cdHasData(t.cD_enq_b.opcode), t.cD_enq_b.size, LG_CBUS) : 0;
      chgq_ |= arbCD.step(t.vCD, t.cD_enq_v && cD.enq_ready(), ib, rst);
    }
    // ---- cbus
    chgq_ |= cA.step(t.cA_enq_v && cA.enq_ready(), t.cA_enq_n, t.cA_deq_fire, false, rst);
    if (t.cd_fire) { chgq_ = true;
      if (!mg.last) for (int i = 0; i < CB_RATIO; i++) mg_rdata[i] = mg.mdata[i];
      mg_corrupt = mg.last ? false : t.cdd.corrupt;
      mg_count = mg.last ? 0 : (mg_count + 1) & (CB_RATIO - 1);
    }
    if (rst) { mg_count = 0; mg_corrupt = false; }
    chgq_ |= cD.step(t.cD_enq_v && cD.enq_ready(), t.cD_enq_b, t.cd_fire, false, rst);
    // bootrom repeater
    if (rst) { br_full = false; br_cnt = 0; }
    else if (t.br_fire) { chgq_ = true;
      TLA cur = br_full ? br_saved : t.ca;
      uint32_t n = cur.size > 3 ? (1u << (cur.size - 3)) : 1;
      if (!br_full) { if (n > 1) { br_full = true; br_saved = cur; br_cnt = 1; } }
      else { br_cnt++; if (br_cnt >= n) { br_full = false; br_cnt = 0; } }
    }
    // error device repeater
    if (rst) { er_full = false; er_cnt = 0; }
    else if (t.er_fire) { chgq_ = true;
      TLA cur = er_full ? er_saved : t.ca;
      uint32_t n = errRespOp_(cur.opcode) == 1 && cur.size > 3 ? (1u << (cur.size - 3)) : 1;
      if (!er_full) { if (n > 1) { er_full = true; er_saved = cur; er_cnt = 1; } }
      else { er_cnt++; if (er_cnt >= n) { er_full = false; er_cnt = 0; } }
    }
    // prci
    {
      bool pa1_deq = pA1.deq_valid() && pA2.enq_ready();
      chgq_ |= arbPD.step(t.vPD, t.pd_enq_v && pD1.enq_ready(), 0, rst);
      if (rst) uFragToggle = false;
      else if (kids.uart_0.out.auto_control_xing_in_d_valid && kids.uart_0.in.auto_control_xing_in_d_ready) {
        uFragToggle = (kids.uart_0.out.auto_control_xing_in_d_bits_source >> 3) & 1; chgq_ = true; }
      bool pd1_deq = pD1.deq_valid() && pD2.enq_ready();
      TLD d1 = pD1.head();
      chgq_ |= pD2.step(pd1_deq, d1, t.dv[6] && t.dready[6], false, rst);
      chgq_ |= pD1.step(t.pd_enq_v && pD1.enq_ready(), t.pd_enq_b, pd1_deq, false, rst);
      TLA a1 = pA1.head();
      chgq_ |= pA2.step(pa1_deq, a1, t.pa2_deq_fire, false, rst);
      chgq_ |= pA1.step(t.cA_deq_fire && t.cdev == 6, t.ca, pa1_deq, false, rst);
    }
    // tile slave
    {
      chgq_ |= xA.step(t.cA_deq_fire && t.cdev == 2, t.ca, t.xa_deq_fire, false, rst);
      TLD d; d.opcode = to.auto_buffer_in_d_bits_opcode; d.size = to.auto_buffer_in_d_bits_size; d.source = to.auto_buffer_in_d_bits_source; d.data = dtop::dw(to.auto_buffer_in_d_bits_data);
      chgq_ |= xD.step(t.xd_enq_fire, d, t.dv[2] && t.dready[2], false, rst);
    }
    }   // run_q_
    // CLINT
    {
      bool clr = rst;   // clint domain reset
      uint8_t mtip = mtime >= mtimecmp;
      { const uint8_t icq = clr ? 0 : (uint8_t)((mtip << 1) | msip); chg_ |= icq != int_clint_q; int_clint_q = icq; }
      bool tick = rtc == 999;
      if (t.cA_deq_fire && t.cdev == 5 && aHasData_(t.ca.opcode)) {
        uint64_t off = t.ca.address & 0xfff8; uint8_t m = t.ca.mask; uint64_t d = t.ca.data[0];
        auto wr = [&](uint64_t& r) { for (int b = 0; b < 8; b++) if ((m >> b) & 1) r = (r & ~(0xffull << (8 * b))) | (d & (0xffull << (8 * b))); };
        if (off == 0 && (m & 1)) msip = d & 1;
        if (off == 0x4000) wr(mtimecmp);
        if (off == 0xbff8) wr(mtime);
      }
      if (tick) mtime++;
      if (clr) { msip = 0; mtime = 0; rtc = 0; } else rtc = tick ? 0 : rtc + 1;
    }
    // PLIC (TLPLIC.sv / LevelGateway.sv / PLICFanIn.sv).  Like the CLINT, outside the skippable part: a register access
    // (cbus A beat to device 4) disables the memo, and t holds no stale fire on a skipped latch (see latch_skip_).
    {
      const bool acc = t.cA_deq_fire && t.cdev == 4, rd = acc && !aHasData_(t.ca.opcode), wr = acc && aHasData_(t.ca.opcode);
      const uint64_t off = t.ca.address & 0x3fffff8, d = t.ca.data[0]; const uint8_t m = t.ca.mask;
      const uint8_t intin = kids.uart_0.out.auto_int_xing_out_sync_0 & 1, dev = (d >> 32) & 1;
      bool claiming = false, complete = false;
      for (int c = 0; c < 2; c++) {
        const uint64_t cr = c ? 0x201000 : 0x200000;
        if (rd && off == cr && (m & 0xf0) && pl_maxdev[c]) claiming = true;                     // claim read
        if (wr && off == cr && (m & 0xf0) == 0xf0 && dev && pl_en[c]) complete = true;           // complete write
      }
      const uint8_t pend = pl_pend, infl = pl_infl;
      const uint8_t q = rst ? 0 : (uint8_t)((pl_maxreg[0] && !pl_thr[0]) | (pl_maxreg[1] && !pl_thr[1]) << 1);
      chg_ |= q != int_plic_q; int_plic_q = q;
      for (int c = 0; c < 2; c++) pl_maxdev[c] = pl_maxreg[c] = pl_en[c] & pend & pl_prio;
      pl_pend = rst ? 0 : (claiming || (intin && !infl)) ? !claiming : pend;
      pl_infl = rst ? 0 : !complete && ((intin && !pend) || infl);
      if (wr) {
        if (off == 0x0 && ((m >> 4) & 1)) pl_prio = dev;
        if (off == 0x2000 && (m & 1)) pl_en[0] = (d >> 1) & 1;
        if (off == 0x2080 && (m & 1)) pl_en[1] = (d >> 1) & 1;
        if (off == 0x200000 && (m & 1)) pl_thr[0] = d & 1;
        if (off == 0x201000 && (m & 1)) pl_thr[1] = d & 1;
      }
    }
    if (run_q_) {
    // ---- fbus / serial
    if (t.fa_fire && !fbA.empty()) { DBG("fbus A fire"); fbA.pop_front(); chgq_ = true; }
    if (t.cA_deq_fire) DBG("cA deq dev %d addr %llx", t.cdev, (unsigned long long)t.ca.address);
    if (fs.out_v) {
      // first beat of a message starts the serial response; data beats append
      const TLD& d = fs.out;
      auto pushBeat = [&](std::vector<uint32_t>& ph, unsigned __int128 v) {
        for (int i = 0; i < 3; i++) { ph.push_back(1); ph.push_back((uint32_t)(v >> (32 * i))); }
      };
      if (sd_cnt == 0) {
        OutMsg m; m.after = cyc + 4; m.ticks = 0;
        bool hasData = dtop::cdHasData(d.opcode);
        unsigned __int128 h = (hasData ? 0 : 1) | (1u << 1) | ((unsigned __int128)d.denied << 2) | ((unsigned __int128)d.sink << 3) |
                              ((unsigned __int128)((d.source - dtop_cfg::FBUS_SRC_BASE) & 0xff) << 11) | ((unsigned __int128)d.size << 19) | ((unsigned __int128)d.param << 27) |
                              ((unsigned __int128)d.opcode << 29);
        pushBeat(m.phits, h);
        sout.push_back(m);
        sd_cnt = hasData ? dtop::beats1(true, d.size, LG_FBUS) + 1 : 0;
      }
      if (sd_cnt > 0) {
        bool last = sd_cnt == 1;
        unsigned __int128 v = (last ? 1 : 0) | ((unsigned __int128)d.corrupt << 2) | ((unsigned __int128)d.data[0] << 3);
        pushBeat(sout.back().phits, v);
        sd_cnt--;
      }
    }
    }   // run_q_
    {
      uint8_t sclk = pi.serial_tl_0_clock_in;
      if (sclk && !prev_sclk) chg_ |= serialTick();
      prev_sclk = sclk;
    }
    // ---- memory side
    if (run_q_) chgq_ |= latchMem();
    // ---- reset sync
    { const uint8_t o3 = rs3; if (in_r) { rs1 = rs2 = rs3 = 1; } else { rs3 = rs2; rs2 = rs1; rs1 = 0; } chg_ |= rs3 != o3; }
    { const bool o = since_rst >= 11; since_rst = rst ? 0 : since_rst + 1; chg_ |= (since_rst >= 11) != o; }
    first = false;
    cyc++;
#if !defined(BOOMCPP_TRUST_SCHEDULE) || defined(BOOMCPP_VERIFY_RANGES)
    if (latch_skip_ && chgq_) { fprintf(stderr, "DigitalTop idle latch: a skipped statement changed state (cyc %llu)\n", (unsigned long long)cyc); abort(); }
#endif
    memo_dirty_ = chg_ | chgq_;
  }

  bool latchMem() {   // returns true when it wrote any state evaluate() reads (idle memo)
    auto& pi = ports.in; auto& po = ports.out;
    auto& lo = kids.l2.out;
    bool rst = t.rst; bool chg_ = rst;
    if (DTOP_DBG && (t.ka_valid || t.td_valid)) DBG("mem: ka op%d src%d isPut%d first%d last%d doneAW%d cnt[id]=%d aready%d fire%d | td v%d op%d src%d ready%d | l2 a_ready%d c_ready%d", t.ka_bits.opcode, t.ka_bits.source, t.a_isPut, t.a_first, t.a_last, doneAW, idcnt[t.ka_bits.source & 15], t.toaxi_a_ready, t.ka_fire, t.td_valid, t.td.opcode, t.td.source, t.td_ready, (int)kids.l2.in.auto_out_a_ready, (int)kids.l2.in.auto_out_c_ready);
    // cork A arbiter
    {
      uint32_t ib = arbKA.sel() >= 0 ? dtop::beats1(dtop::aHasData(t.ka_bits.opcode), t.ka_bits.size, LG_MBUS) : 0;
      chg_ |= arbKA.step(t.vKA, t.ka_fire, ib, rst);
    }
    if (rst) ka_cnt = 0; else if (t.ka_fire) { ka_cnt = t.a_first ? dtop::beats1(t.a_isPut, t.ka_bits.size, LG_MBUS) : ka_cnt - 1; chg_ = true; }
    if (rst) doneAW = false; else if (t.ka_fire) { doneAW = !t.a_last; chg_ = true; }
    // per-id counts
    {
      bool arw_fire = t.arw_v && qARW.enq_ready();
      uint8_t did = t.d_tlid;
      bool dlast = t.r_wins ? (bool)pi.mem_axi4_0_r_bits_last : true;
      bool dec = t.td_valid && t.td_ready && dlast;
      // (the per-id loop of the RTL, written as its only two non-identity cases: inc is 1 only for i == t.arw.src when
      // arw_fire, de is 1 only for i == did when dec; every other id keeps its count.  Same uint8_t wraparound arithmetic.)
      if (rst) { for (int i = 0; i < TL_IDS; i++) idcnt[i] = 0; }
      else { if (arw_fire) idcnt[t.arw.src] = idcnt[t.arw.src] + 1; if (dec && did < TL_IDS) idcnt[did] = idcnt[did] - 1; }
      if (arw_fire) idwrite[t.arw.src] = t.arw.wen;
      chg_ |= arw_fire || dec;
      if (DTOP_DBG) { for (int i = 0; i < TL_IDS; i++) if (idcnt[i]) DBG("idcnt[%d]=%d w%d", i, idcnt[i], idwrite[i]); if (t.ar_fire || t.aw_fire) DBG("arw fire w%d id%d src%d", t.aw_fire, t.qarw.id, t.qarw.src); if (dec) DBG("dec %d", did); }
      // AXI4UserYanker: enqueue echo on AR/AW fire, dequeue on R last / B fire
      if (rst) { for (int i = 0; i < AXI_IDS; i++) { yq_r[i].clear(); yq_w[i].clear(); } }
      else {
        if (pi.mem_axi4_0_r_valid && po.mem_axi4_0_r_ready && pi.mem_axi4_0_r_bits_last) { yq_r[pi.mem_axi4_0_r_bits_id & (AXI_IDS - 1)].pop(); chg_ = true; }
        if (pi.mem_axi4_0_b_valid && po.mem_axi4_0_b_ready) { yq_w[pi.mem_axi4_0_b_bits_id & (AXI_IDS - 1)].pop(); chg_ = true; }
        if (t.ar_fire) { yq_r[t.qarw.id].push(Echo{ t.qarw.src, t.qarw.tlsize }); chg_ = true; }
        if (t.aw_fire) { yq_w[t.qarw.id].push(Echo{ t.qarw.src, t.qarw.tlsize }); chg_ = true; }
      }
      chg_ |= qARW.step(arw_fire, t.arw, t.qarw_deq_fire, t.qarw_deq_fire || false, rst);
      chg_ |= qW.step(t.w_v && qW.enq_ready(), t.wb, t.qw_deq_fire, pi.mem_axi4_0_w_ready, rst);
    }
    // R/B arbitration state
    if (rst) r_holds_d = false; else if (pi.mem_axi4_0_r_valid && po.mem_axi4_0_r_ready) { r_holds_d = !pi.mem_axi4_0_r_bits_last; chg_ = true; }
    { const uint8_t bd = (pi.mem_axi4_0_b_valid && !po.mem_axi4_0_b_ready) ? (uint8_t)((b_delay + 1) & 7) : (uint8_t)0; chg_ |= bd != b_delay; b_delay = bd; }
    // cork D
    {
      uint32_t ib = arbKD.sel() >= 0 ? dtop::beats1(dtop::cdHasData(t.kd_bits.opcode), t.kd_bits.size, LG_MBUS) : 0;
      chg_ |= arbKD.step(t.vKD, t.l2_d_fire, ib, rst);
      if (rst) kd_cnt = 0; else if (t.l2_d_fire) { kd_cnt = t.d_first ? dtop::beats1(dtop::cdHasData(t.kd_bits.opcode), t.kd_bits.size, LG_MBUS) : kd_cnt - 1; chg_ = true; }
      if (t.d_first && kd_sink_held != pool_select) { kd_sink_held = pool_select; chg_ = true; }
      chg_ |= kcD.step(t.kcD_enq, t.kcD_b, t.kcD_deq, false, rst);
      chg_ |= kaD.step(t.kaD_enq, t.kaD_b, t.kaD_deq, false, rst);
      // IDPool
      bool alloc = t.l2_d_fire && t.d_first && t.d_grant;
      bool freev = lo.auto_out_e_valid; uint8_t fb = lo.auto_out_e_bits_sink & 7;
      if (rst) { pool_bitmap = 0xff; pool_select = 0; pool_valid = true; }
      else {
        uint8_t taken = alloc ? (1u << pool_select) : 0, allocated = freev ? (1u << fb) : 0;
        uint8_t bm1 = (pool_bitmap & ~taken) | allocated;
        uint8_t sel1 = 0; for (int i = 0; i < 8; i++) if ((bm1 >> i) & 1) { sel1 = i; break; }
        bool v1 = (pool_bitmap != 0 && !(__builtin_popcount(pool_bitmap) == 1 && alloc)) || freev;
        bool upd_sel = alloc || (!pool_valid && freev);
        if (alloc || freev) { pool_bitmap = bm1; pool_valid = v1; chg_ = true; }
        if (upd_sel) pool_select = sel1;   // upd_sel implies alloc || freev
      }
    }
    return chg_;
  }
};

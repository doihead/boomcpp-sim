// RegisterRead (integer): numLanes x [issue -> RRd regs (+RegisterReadDecode) -> exe regs (+bypass)].
// Lane/port counts come from params.hh; per-lane port subsets (narrow exe_reqs on some lanes) are
// discovered from the generated port table by name, so lanes are plain loops.
#pragma once
#include <algorithm>
#include <cstring>
#include <vector>
#include <string>
#include "kernel/module.hh"
#include "kernel/copy.hh"
#include "RegisterRead_1_ports.hh"
#include "params.hh"
#include "dectab.hh"

// MicroOp fields carried RRd -> exe (union over lanes); the ctrl_* ones are produced by the decoder.
#define RR_UOP_FIELDS(X) \
  X(uopc) X(inst) X(debug_inst) X(is_rvc) X(debug_pc) X(iq_type) X(fu_code) X(iw_state) X(is_br) X(is_jalr) \
  X(is_jal) X(is_sfb) X(br_mask) X(br_tag) X(ftq_idx) X(edge_inst) X(pc_lob) X(taken) X(imm_packed) X(csr_addr) \
  X(rob_idx) X(ldq_idx) X(stq_idx) X(rxq_idx) X(pdst) X(prs1) X(prs2) X(prs3) X(ppred) X(prs1_busy) X(prs2_busy) \
  X(prs3_busy) X(ppred_busy) X(stale_pdst) X(exception) X(exc_cause) X(bypassable) X(mem_cmd) X(mem_size) \
  X(mem_signed) X(is_fence) X(is_fencei) X(is_amo) X(uses_ldq) X(uses_stq) X(is_sys_pc2epc) X(is_unique) \
  X(flush_on_commit) X(ldst_is_rs1) X(ldst) X(lrs1) X(lrs2) X(lrs3) X(ldst_val) X(dst_rtype) X(lrs1_rtype) \
  X(lrs2_rtype) X(frs3_en) X(fp_val) X(fp_single) X(xcpt_pf_if) X(xcpt_ae_if) X(xcpt_ma_if) X(bp_debug_if) \
  X(bp_xcpt_if) X(debug_fsrc) X(debug_tsrc) X(debug_seqno) X(ctrl_br_type) X(ctrl_op1_sel) X(ctrl_op2_sel) \
  X(ctrl_imm_sel) X(ctrl_op_fcn) X(ctrl_fcn_dw) X(ctrl_csr_cmd) X(ctrl_is_load) X(ctrl_is_sta) X(ctrl_is_std)

struct RegisterRead_1Model : boomcpp::Module<RegisterRead_1Ports> {
  using P = RegisterRead_1Ports;
  static constexpr int NL = rr_params::numLanes, NB = rr_params::numBypassPorts;
  enum Field : uint16_t {
#define RR_ENUM(f) F_##f,
    RR_UOP_FIELDS(RR_ENUM)
#undef RR_ENUM
    NF };
  static constexpr const char* FIELD_NAMES[NF] = {
#define RR_NAME(f) #f,
    RR_UOP_FIELDS(RR_NAME)
#undef RR_NAME
  };
  // Chisel constants
  static constexpr uint64_t uopLD = 1, uopSTA = 2, uopSTD = 3, uopAMO_AG = 67, M_XLR = 6;
  static constexpr uint64_t CSR_R = 2, CSR_S = 6, CSR_C = 7, RT_FIX = 0, RT_X = 2;
  static_assert(sizeof(P::in) == P::N_IN * sizeof(uint64_t) && sizeof(P::out) == P::N_OUT * sizeof(uint64_t));

  // ---- port maps (built from the port name table) ----
  struct Map { uint16_t port, field; };
  struct LaneMap {
    Map in[NF]; int n_in = 0;        // io_iss_uops_<l>_<f>
    Map out[NF]; int n_out = 0;      // io_exe_reqs_<l>_bits_uop_<f>
    int iss_valid, prs1, prs2, fu_code, rf_addr1, rf_addr2, rf_data1, rf_data2, exe_valid, rs1_data, rs2_data;
  };
  struct BypassMap { int valid, pdst, rtype, data; };
  struct Maps { LaneMap lane[NL]; BypassMap byp[NB]; int kill, resolve, mispredict, reset; };
  static int find(const boomcpp::PortDesc* t, size_t n, const std::string& name) {
    for (size_t i = 0; i < n; i++) if (name == t[i].name) return int(i);
    return -1;
  }
  static int need(const boomcpp::PortDesc* t, size_t n, const std::string& name) {
    int i = find(t, n, name);
    if (i < 0) { fprintf(stderr, "RegisterRead model: missing port %s\n", name.c_str()); abort(); }
    return i;
  }
  static const Maps& maps() {
    static const Maps m = [] {
      Maps m{};
      const auto *I = P::INPUTS, *O = P::OUTPUTS; const size_t NI = P::N_IN, NO = P::N_OUT;
      for (int l = 0; l < NL; l++) {
        LaneMap& L = m.lane[l]; const std::string s = std::to_string(l);
        for (int f = 0; f < NF; f++) {
          int i = find(I, NI, "io_iss_uops_" + s + "_" + FIELD_NAMES[f]);
          if (i >= 0) L.in[L.n_in++] = {uint16_t(i), uint16_t(f)};
          int o = find(O, NO, "io_exe_reqs_" + s + "_bits_uop_" + FIELD_NAMES[f]);
          if (o >= 0) L.out[L.n_out++] = {uint16_t(o), uint16_t(f)};
        }
        L.iss_valid = need(I, NI, "io_iss_valids_" + s);
        L.prs1 = need(I, NI, "io_iss_uops_" + s + "_prs1");
        L.prs2 = need(I, NI, "io_iss_uops_" + s + "_prs2");
        L.fu_code = need(I, NI, "io_iss_uops_" + s + "_fu_code");
        L.rf_addr1 = need(O, NO, "io_rf_read_ports_" + std::to_string(2 * l) + "_addr");
        L.rf_addr2 = need(O, NO, "io_rf_read_ports_" + std::to_string(2 * l + 1) + "_addr");
        L.rf_data1 = need(I, NI, "io_rf_read_ports_" + std::to_string(2 * l) + "_data");
        L.rf_data2 = need(I, NI, "io_rf_read_ports_" + std::to_string(2 * l + 1) + "_data");
        L.exe_valid = need(O, NO, "io_exe_reqs_" + s + "_valid");
        L.rs1_data = need(O, NO, "io_exe_reqs_" + s + "_bits_rs1_data");
        L.rs2_data = need(O, NO, "io_exe_reqs_" + s + "_bits_rs2_data");
      }
      for (int b = 0; b < NB; b++) {
        const std::string s = "io_bypass_" + std::to_string(b);
        m.byp[b] = {need(I, NI, s + "_valid"), need(I, NI, s + "_bits_uop_pdst"),
                    need(I, NI, s + "_bits_uop_dst_rtype"), need(I, NI, s + "_bits_data")};
      }
      if (find(I, NI, "io_bypass_" + std::to_string(NB) + "_valid") >= 0 ||
          find(I, NI, "io_iss_valids_" + std::to_string(NL)) >= 0) {
        fprintf(stderr, "RegisterRead model: params.hh lane/bypass counts do not match the ports\n"); abort();
      }
      m.kill = need(I, NI, "io_kill"); m.resolve = need(I, NI, "io_brupdate_b1_resolve_mask");
      m.mispredict = need(I, NI, "io_brupdate_b1_mispredict_mask"); m.reset = need(I, NI, "reset");
      return m;
    }();
    return m;
  }
  static constexpr const Dec* lane_dec(int l) { return dec_table(rr_params::lane_units(l)); }

  // ---- state ----
  // The exe-stage registers of every lane ARE the output words they drive (io_exe_reqs_<l>_valid, io_exe_reqs_<l>_bits_uop_*,
  // io_exe_reqs_<l>_bits_rs1_data/rs2_data: one contiguous block of IMG words of the output struct, verified in init()):
  // latch() writes them there directly (the output field is the register's storage, as the core glue's REG_OUT_ALIAS),
  // so evaluate() only refreshes the read-port addresses.  Exact: latch() is the only writer of those words and runs
  // after every reader of the cycle (the glue's slots, the snapshot); between two latches the words hold the registers'
  // pre-edge values, exactly what the copy they replace stored there.  Uop fields the RTL keeps for a lane but does not
  // output (narrow lanes: prs2, mem_cmd, lrs*_rtype) are never read at the exe stage, so they exist in the RRd image only.
  // The RRd registers are one image in the same slot layout (image slots [0, img_n), ext slots from img_n).
  //
  // Idle lanes (B, activity-bounded latch): an issue port carries either a uop issued this cycle (iss_valid 1, or 0 when
  // the core squashed it for a load-miss poisoning: core.scala gates iregister_read.io.iss_valids with
  // !(ld_miss && poisoned) and passes the uop through) or the NULL uop (RTL IssueUnitCollapsing: io.iss_uops(w) :=
  // NullMicroOp with prs*/rtype overrides, the same constant words on every idle cycle; the models write exactly those
  // words, verified against the RTL trace of every issue unit).  An issued uop has a nonzero fu_code (it matched a
  // port's fu_types), the null uop's fu_code is 0, so `iss_valid == 0 && fu_code == 0` identifies a null port.  When a
  // lane's port is null and its RRd image already holds the decoded null uop (rrd_null[l]: the null words plus the
  // RegisterReadDecode of uopc 0), the copy + decode would rewrite every word with the value it holds: skipped.  Likewise at the exe stage: an RRd lane holding the decoded null uop produces fixed exe outputs (valid 0,
  // rs1/rs2 0 (prs1 = prs2 = 0), the null uop with br_mask 0), so when the output lane already holds them (exe_null[l])
  // and no kill rewrites the uop, nothing is written.  The check build (no BOOMCPP_TRUST_SCHEDULE) verifies the producer
  // property on every skipped lane: the issue-port words must equal the lane's RRd words (abort otherwise).
  static constexpr int MAXIMG = P::N_OUT, BUFW = MAXIMG + NL * NF;
  struct Lane {
    int valid, rs1, rs2;            // image slots
    int slot[NF];                   // buffer slot of uop field f: an image slot, or an ext slot (>= img_n) for fields the lane does not output
    int uop_lo, uop_n;              // image slots [uop_lo, uop_lo + uop_n) hold the lane's uop fields
    struct Run { int dst, src, n; } in_runs[NF]; int n_runs;   // issue-port words -> buffer slots (contiguous runs)
    int ext_slot[NF]; int n_ext;    // ext slots the lane's issue ports write
  };
  Lane LN[NL]; int img_base = 0, img_n = 0;
  alignas(64) uint64_t rrd[BUFW];   // RRd registers: [0, img_n) image slots, [img_n, img_n + NL*NF) ext fields
  bool rrd_valid[NL], rrd_rs1z[NL], rrd_rs2z[NL];
  bool rrd_null[NL], exe_null[NL];
  // write generation of each lane's exe request words (iteration 68, kernel/exe_memo.hh): stepped at every edge that writes
  // the lane's output words (the idle-lane skip below leaves them untouched), read by the execution unit the lane feeds
  // through a pointer the core glue hands it at tree construction (exe_gen_ptr / bind_req_gen)
  uint64_t exe_gen_[NL] = {};
  const uint64_t* exe_gen_ptr(int l) const { return &exe_gen_[l]; }
  const Maps* M = nullptr;
  // evaluate() memo: the exe-side outputs are state (written by latch()); the read-port addresses are the only
  // outputs that depend on the inputs (prs1/prs2 of each lane): skip a re-evaluation when none changed.
  bool memo_valid = false; uint64_t n_full_evals = 0; uint64_t memo_prs[NL][2] = {};

  const uint64_t* in_words() const { return reinterpret_cast<const uint64_t*>(&ports.in); }
  uint64_t* out_words() { return reinterpret_cast<uint64_t*>(&ports.out); }
  uint64_t* exe_img() { return out_words() + img_base; }   // the exe registers (output words)
  // Output forwarding (core glue, vgen_sched.py KID_FORWARD): the owner redirects an exe-register output word to the exe
  // unit's input word it feeds (fwd_out), so latch() writes the register there (ip[slot]: the address of image slot s,
  // the output word itself unless forwarded) and the glue's copy disappears.  A lane whose uop block is forwarded to
  // consecutive words keeps its block copy (uop_contig); pre_snapshot() (kernel/merged.hh LeafNode::snapshot, check
  // build only) copies the forwarded words back into ports.out so the trace record is unchanged.  Pairs are recorded at
  // construction and applied by init() (which lays the image out).
  uint64_t* ip[MAXIMG] = {}; bool uop_contig[NL] = {};
  struct FwdPair { uint64_t* from; uint64_t* to; };
  std::vector<FwdPair> fwd_pairs;
  void fwd_out(uint64_t* from, uint64_t* to) { fwd_pairs.push_back({from, to}); }
  void apply_fwd() {
    uint64_t* e = exe_img();
    for (int s_ = 0; s_ < img_n; s_++) ip[s_] = e + s_;
    for (const auto& p : fwd_pairs) {
      const ptrdiff_t s_ = p.from - e;
      if (s_ < 0 || s_ >= img_n) { fprintf(stderr, "RegisterRead model: fwd_out of a word outside the exe image\n"); abort(); }
      ip[s_] = p.to;
    }
    for (int l = 0; l < NL; l++) {
      const Lane& X = LN[l]; bool c = true;
      for (int k = 1; k < X.uop_n; k++) c = c && ip[X.uop_lo + k] == ip[X.uop_lo] + k;
      uop_contig[l] = c;
    }
  }
  void pre_snapshot() { for (const auto& p : fwd_pairs) *p.from = *p.to; }

  void init() override {
    M = &maps();
    // image layout: every output word of the exe_reqs bundles, in port order
    int lo = P::N_OUT, hi = -1;
    for (int l = 0; l < NL; l++) {
      const LaneMap& L = M->lane[l];
      int ids[NF + 3]; int n = 0;
      ids[n++] = L.exe_valid; ids[n++] = L.rs1_data; ids[n++] = L.rs2_data;
      for (int k = 0; k < L.n_out; k++) ids[n++] = L.out[k].port;
      for (int k = 0; k < n; k++) { lo = std::min(lo, ids[k]); hi = std::max(hi, ids[k]); }
    }
    img_base = lo; img_n = hi - lo + 1;
    std::vector<char> used(img_n, 0);
    for (int l = 0; l < NL; l++) {
      const LaneMap& L = M->lane[l]; Lane& X = LN[l];
      X.valid = L.exe_valid - lo; X.rs1 = L.rs1_data - lo; X.rs2 = L.rs2_data - lo;
      used[X.valid] = used[X.rs1] = used[X.rs2] = 1;
      for (int f = 0; f < NF; f++) X.slot[f] = img_n + l * NF + f;   // default: ext slot
      int ulo = img_n, uhi = -1;
      for (int k = 0; k < L.n_out; k++) { const int sl = L.out[k].port - lo; X.slot[L.out[k].field] = sl; used[sl] = 1; ulo = std::min(ulo, sl); uhi = std::max(uhi, sl); }
      X.uop_lo = ulo; X.uop_n = uhi - ulo + 1;
      if (X.uop_n != L.n_out) { fprintf(stderr, "RegisterRead model: lane %d uop outputs are not contiguous\n", l); abort(); }
      if (X.valid >= ulo && X.valid < ulo + X.uop_n) { fprintf(stderr, "RegisterRead model: lane %d valid inside the uop block\n", l); abort(); }
      if ((X.rs1 >= ulo && X.rs1 < ulo + X.uop_n) || (X.rs2 >= ulo && X.rs2 < ulo + X.uop_n)) { fprintf(stderr, "RegisterRead model: lane %d rs data inside the uop block\n", l); abort(); }
      // issue-port words -> buffer slots: contiguous runs (image and ext slots alike)
      X.n_runs = 0; X.n_ext = 0;
      for (int k = 0; k < L.n_in; k++) {
        const int f = L.in[k].field, port = L.in[k].port, sl = X.slot[f];
        if (sl >= img_n) X.ext_slot[X.n_ext++] = sl;
        if (X.n_runs && X.in_runs[X.n_runs - 1].dst + X.in_runs[X.n_runs - 1].n == sl && X.in_runs[X.n_runs - 1].src + X.in_runs[X.n_runs - 1].n == port) X.in_runs[X.n_runs - 1].n++;
        else X.in_runs[X.n_runs++] = {sl, port, 1};
      }
    }
    for (int i = 0; i < img_n; i++) if (!used[i]) { fprintf(stderr, "RegisterRead model: output word %d is not an exe_reqs word\n", i + lo); abort(); }
    if (img_n + NL * NF > BUFW) { fprintf(stderr, "RegisterRead model: buffer too small\n"); abort(); }
    std::memset(rrd, 0, sizeof rrd);
    std::memset(exe_img(), 0, sizeof(uint64_t) * img_n);   // the exe registers (output words) start at 0, as the image did
    for (int l = 0; l < NL; l++) { rrd_valid[l] = rrd_rs1z[l] = rrd_rs2z[l] = false; rrd_null[l] = exe_null[l] = false; }
    for (int l = 0; l < NL; l++) ++exe_gen_[l];   // init rewrites the lanes
    memo_valid = false;
    apply_fwd();
    for (const auto& p : fwd_pairs) *p.to = 0;   // the forwarded words start at 0, as the image does
  }
  void evaluate() override {
    const uint64_t* I = in_words(); uint64_t* O = out_words();
    if (memo_valid) {
      // The exe-side outputs are state (latch() wrote them); the read-port addresses are the only outputs that depend
      // on the inputs (prs1/prs2 of each lane), so refresh just those.  n_full_evals still advances whenever an output
      // changed (the owner uses it as "outputs may have changed").
      bool same = true;
      for (int l = 0; l < NL; l++) {
        const LaneMap& L = M->lane[l];
        const uint64_t p1 = I[L.prs1], p2 = I[L.prs2];
        if (p1 != memo_prs[l][0]) { same = false; memo_prs[l][0] = p1; O[L.rf_addr1] = p1; }
        if (p2 != memo_prs[l][1]) { same = false; memo_prs[l][1] = p2; O[L.rf_addr2] = p2; }
      }
      if (!same) ++n_full_evals;
      return;
    }
    ++n_full_evals; memo_valid = true;
    for (int l = 0; l < NL; l++) {
      const LaneMap& L = M->lane[l];
      memo_prs[l][0] = I[L.prs1]; memo_prs[l][1] = I[L.prs2];
      O[L.rf_addr1] = I[L.prs1]; O[L.rf_addr2] = I[L.prs2];
    }
  }
  // Partial evaluation 0 (modules/tile.core/gen/vgen_sched.py PARTIALS): the exe-stage registers -> io_exe_reqs_* (a function
  // of the state only).  They already sit in ports.out (latch() stores them there), so nothing is copied; the full
  // evaluate() later in the pass takes its memo path and writes only the read-port addresses.
  void eval_partial(int) {
    memo_valid = true;
    for (int l = 0; l < NL; l++) memo_prs[l][0] = memo_prs[l][1] = ~0ull;   // no 7-bit address matches: evaluate() rewrites every address
  }
  // operand: bypass (first matching port wins) for integer sources, else regfile (x0 reads 0).  `bm` is the set of
  // bypass ports that are valid with an integer destination this cycle, `bp` their pdsts (computed once per latch).
  uint64_t operand(const uint64_t* I, uint64_t prs, bool rt_fix, bool zero, uint64_t rf, uint32_t bm, const uint64_t* bp) const {
    if (rt_fix && prs) {
      for (uint32_t m = bm; m; m &= m - 1) {
        const int b = __builtin_ctz(m);
        if (prs == bp[b]) return I[M->byp[b].data];
      }
    }
    return zero ? 0 : rf;
  }
  void latch() override {
    const uint64_t* I = in_words();
    memo_valid = false;   // the state changes below
    const uint64_t mis = I[M->mispredict], res = I[M->resolve];
    const bool kill_all = I[M->kill], reset = I[M->reset];
    uint32_t bmask = 0; uint64_t bp[NB];
    for (int b = 0; b < NB; b++) { const BypassMap& B = M->byp[b]; bp[b] = I[B.pdst]; if (I[B.valid] && I[B.rtype] == RT_FIX) bmask |= 1u << b; }
    // exe stage: RRd registers (+ bypass) -> the exe registers (output words).  Everything read here is the pre-edge RRd
    // image, which the RRd stage below rewrites afterwards.
    for (int l = 0; l < NL; l++) {
      const LaneMap& L = M->lane[l]; const Lane& X = LN[l];
      auto R = [&](int f) -> uint64_t { return rrd[X.slot[f]]; };
      if (rrd_null[l] && exe_null[l] && !kill_all) continue;   // idle lane: every output word already holds its value (see above)
      ++exe_gen_[l];   // the lane's request words are (re)written below
      const uint64_t bm = R(F_br_mask);
      const bool kill = kill_all || (mis & bm);
      *ip[X.valid] = reset ? 0 : (uint64_t)(!kill && rrd_valid[l]);
      *ip[X.rs1] = operand(I, R(F_prs1), R(F_lrs1_rtype) == RT_FIX, rrd_rs1z[l], I[L.rf_data1], bmask, bp);
      *ip[X.rs2] = operand(I, R(F_prs2), R(F_lrs2_rtype) == RT_FIX, rrd_rs2z[l], I[L.rf_data2], bmask, bp);
      uint64_t* const eu = ip[X.uop_lo];   // the lane's uop block (its own output words, or the exe unit's input words)
      if (kill) {
        if (uop_contig[l]) std::memset(eu, 0, sizeof(uint64_t) * X.uop_n);
        else for (int k = 0; k < X.uop_n; k++) *ip[X.uop_lo + k] = 0;
        if (X.slot[F_dst_rtype] < img_n) *ip[X.slot[F_dst_rtype]] = RT_X;
      } else {
        if (uop_contig[l]) boomcpp::copy_bytes(eu, rrd + X.uop_lo, sizeof(uint64_t) * X.uop_n);   // inline 512-bit copy (kernel/copy.hh), not a libc call
        else for (int k = 0; k < X.uop_n; k++) *ip[X.uop_lo + k] = rrd[X.uop_lo + k];
      }
      if (X.slot[F_br_mask] < img_n) *ip[X.slot[F_br_mask]] = bm & ~res;
      exe_null[l] = rrd_null[l] && !kill;
    }
    // RRd stage: issue regs + RegisterReadDecode (every word read by latch() is rewritten here or is never written at
    // all and stays 0)
    uint64_t* r = rrd;
    for (int l = 0; l < NL; l++) {
      const LaneMap& L = M->lane[l]; const Lane& X = LN[l];
      auto F = [&](int f) -> uint64_t& { return r[X.slot[f]]; };
      const bool iss_valid = I[L.iss_valid] != 0;
      const bool null_port = !iss_valid && I[L.fu_code] == 0;
      if (null_port && rrd_null[l]) {   // null port, lane already holds the decoded null uop: the copy + decode would change nothing
#ifndef BOOMCPP_TRUST_SCHEDULE
        for (int k = 0; k < X.n_runs; k++) {   // verify the producer property: an idle port carries the null uop's words
          const Lane::Run& Rn = X.in_runs[k];
          for (int q = 0; q < Rn.n; q++) if (r[Rn.dst + q] != I[Rn.src + q]) {
            fprintf(stderr, "RegisterRead model: lane %d idle issue port word %d differs from the null uop (0x%llx vs 0x%llx)\n", l, Rn.src + q, (unsigned long long)I[Rn.src + q], (unsigned long long)r[Rn.dst + q]); abort();
          }
        }
#endif
        rrd_valid[l] = false; rrd_rs1z[l] = true; rrd_rs2z[l] = true;
        continue;
      }
      for (int k = 0; k < X.n_runs; k++) {   // short runs (1-3 words on the narrow lanes) as word copies, not memcpy calls
        const Lane::Run& Rn = X.in_runs[k];
        if (Rn.n > 4) boomcpp::copy_bytes(r + Rn.dst, I + Rn.src, sizeof(uint64_t) * Rn.n);
        else for (int q = 0; q < Rn.n; q++) r[Rn.dst + q] = I[Rn.src + q];
      }
      rrd_valid[l] = iss_valid && !(mis & F(F_br_mask));
      F(F_br_mask) &= ~res;
      const uint64_t prs1 = F(F_prs1), prs2 = F(F_prs2);
      rrd_rs1z[l] = prs1 == 0; rrd_rs2z[l] = prs2 == 0;
      const uint64_t u = F(F_uopc);
      const Dec& d = lane_dec(l)[u & 127];
      F(F_ctrl_br_type) = d.br; F(F_ctrl_op1_sel) = d.op1; F(F_ctrl_op2_sel) = d.op2;
      F(F_ctrl_imm_sel) = d.imm; F(F_ctrl_op_fcn) = d.fn; F(F_ctrl_fcn_dw) = d.dw;
      F(F_ctrl_csr_cmd) = ((d.csr == CSR_S || d.csr == CSR_C) && prs1 == 0) ? CSR_R : d.csr;
      F(F_ctrl_is_load) = u == uopLD;
      const uint64_t is_sta = u == uopSTA || u == uopAMO_AG;
      F(F_ctrl_is_sta) = is_sta;
      F(F_ctrl_is_std) = u == uopSTD || (is_sta && F(F_lrs2_rtype) == RT_FIX);
      if (u == uopAMO_AG || (u == uopLD && F(F_mem_cmd) == M_XLR)) F(F_imm_packed) = 0;
      // the lane now holds the decoded null uop iff the port was null (null uop words: br_mask 0 so the resolve step is the
      // identity, uopc 0 so the decode is the constant row 0 and imm_packed is untouched, prs1 = prs2 = 0)
      rrd_null[l] = null_port;
    }
  }
};

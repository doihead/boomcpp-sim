// Standalone BOOM SoC run: harness model + stitched SoC, no trace needed.
//   run_soc --elf <program> [--max-cycles N] [--trace-dir <bench dir>]   (with --trace-dir the DigitalTop trace is
//   compared cycle by cycle on both directions: the ultimate self-check of harness + SoC together)
// Per cycle: fixpoint between the harness model (SoC outputs -> SoC inputs) and the SoC (inputs -> outputs); the
// harness model signals completion through `done` / `exit_code` members (see loop/prompts/harness_block.md).
#include "kernel/sect_prof.hh"   // BOOMCPP_TIMING section profiling (global-scope struct; no-op macros otherwise)
#include <link.h>        // system headers used by tools/hugepages.hh, included at global scope before the harness model
#include <sys/mman.h>    // (modules/harness/model.hh includes <sys/mman.h> inside its namespace)
#ifdef BOOMCPP_CBP
#include "modules/tile.frontend.swbpd/cbp_host.hh"   // at global scope (the frontend model refers to ::cbpsim)
#endif
#ifndef MERGED_TREE_HDR
#define MERGED_TREE_HDR "merged_tree.hh"
#include "tools/perf/tma_counter_names.inc"   // the 110 BoomPerfCounterDevice counter names (RTL slot order)
#endif
#include MERGED_TREE_HDR
#include "TestHarness_ports.hh"
namespace m_harness {
#include "modules/harness/model.hh"
}
#include <chrono>
#include <unistd.h>
using namespace boomcpp;

// ---- 2 MB pages for the runner's code and the SoC state (tools/hugepages.hh).  A cycle executes roughly half a megabyte of
// straight-line code (the generated core glue alone is 80 KB) and touches a few megabytes of model state, so with 4 KB pages
// the instruction and data TLBs miss continuously; backing the text segment and the tree with transparent huge pages removes
// those misses.  Nothing about the simulation changes: the same bytes are executed and the same state is read and written,
// only the page size of the mappings differs (the layout needed for the text remap comes from the link flags in the
// Makefile: -no-pie -Wl,-z,max-page-size=0x200000 put the text segment alone in its 2 MB-aligned range).  BOOMCPP_HUGEPAGES=0
// disables both (A/B switch); unsuitable layouts or a kernel without THP just leave the mappings as they are.
#include "hugepages.hh"

#ifdef BOOMCPP_CBP
// The core-side signals the CBP host needs, after the cycle's evaluation (read only).
template <class Tile> static void cbp_capture(Tile& t, cbpsim::CoreFacts& c) {
    const auto& ri = t.core.rob.model.ports.in; const auto& ro = t.core.rob.model.ports.out;
    // dispatched uops: the ROB reads them from the shared dispatch image (its enqueue port words are not all written)
#define CBP_CL(k) c.commit_v[k] = ro.io_commit_valids_##k; c.commit_pc[k] = ro.io_commit_uops_##k##_debug_pc; \
    c.enq[k].v = ri.io_enq_valids_##k; c.enq[k].rob = (uint32_t)t.core.rob.model.dis_img_[k]->rob_idx; c.enq[k].pc = t.core.rob.model.dis_img_[k]->debug_pc; \
    c.enq[k].xcpt = t.core.rob.model.dis_img_[k]->exception;
    CBP_CL(0) CBP_CL(1) CBP_CL(2) CBP_CL(3)
#undef CBP_CL
    c.flush = ro.io_flush_valid;
    c.b2_misp = ri.io_brupdate_b2_mispredict; c.b2_rob = (uint32_t)ri.io_brupdate_b2_uop_rob_idx;
#define CBP_BR(k, u) { const auto& o = t.core.u.model.ports.out; auto& b = c.br[k]; b.v = o.io_brinfo_valid; b.misp = o.io_brinfo_mispredict; \
    b.taken = o.io_brinfo_taken; b.rob = (uint32_t)o.io_brinfo_uop_rob_idx; b.has_jalr = false; b.jalr_target = 0; }
    CBP_BR(0, alu_exe_unit) CBP_BR(1, alu_exe_unit_1) CBP_BR(2, alu_exe_unit_2) CBP_BR(3, alu_exe_unit_3)
#undef CBP_BR
    c.br[0].has_jalr = true; c.br[0].jalr_target = t.core.alu_exe_unit.model.ports.out.io_brinfo_jalr_target;   // the jump unit
#define CBP_WB(k) c.wb[k].v = ri.io_wb_resps_##k##_valid; c.wb[k].rob = (uint32_t)ri.io_wb_resps_##k##_bits_uop_rob_idx; \
    c.wb[k].dv = ri.io_debug_wb_valids_##k; c.wb[k].data = (uint64_t)ri.io_debug_wb_wdata_##k;
    CBP_WB(0) CBP_WB(1) CBP_WB(2) CBP_WB(3) CBP_WB(4) CBP_WB(5) CBP_WB(6) CBP_WB(7) CBP_WB(8) CBP_WB(9)
#undef CBP_WB
#define CBP_CLR(k) c.clr[k].v = ri.io_lsu_clr_bsy_##k##_valid; c.clr[k].rob = (uint32_t)ri.io_lsu_clr_bsy_##k##_bits;
    CBP_CLR(0) CBP_CLR(1) CBP_CLR(2)
#undef CBP_CLR
    const auto& li = t.lsu.model.ports.in;
#define CBP_AG(k) c.ag[k].v = li.io_core_exe_##k##_req_valid; c.ag[k].ld = li.io_core_exe_##k##_req_bits_uop_ctrl_is_load; \
    c.ag[k].sta = li.io_core_exe_##k##_req_bits_uop_ctrl_is_sta; c.ag[k].rob = (uint32_t)li.io_core_exe_##k##_req_bits_uop_rob_idx; \
    c.ag[k].size = (uint32_t)li.io_core_exe_##k##_req_bits_uop_mem_size; c.ag[k].addr = li.io_core_exe_##k##_req_bits_addr;
    CBP_AG(0) CBP_AG(1)
#undef CBP_AG
}
// The predicted directions of the packet the host just notified, into the bank harness lanes F2 / F3 read
// (fe::SwBPD: halfword i of the packet at pc is lane i % BW of physical bank bank_of(pc) ^ (i / BW)).
template <class Tile> static void cbp_apply(Tile& t) {
    auto& h = cbpsim::host; auto& bpd = t.frontend.model.bpd;
    const unsigned b0 = (unsigned)((h.pred_pc >> 3) & 1);
    for (int n = 0; n < h.n_pred; n++) {
        const int i = h.pred_lane[n];
        auto& bank = bpd.bk[b0 ^ (unsigned)(i / cbpsim::BW)];
        bank.pr_tmp[i % cbpsim::BW] = bank.pr_reg[i % cbpsim::BW] = h.pred_val[n];
    }
}
#endif

template <class T> auto done_of(const T& h, int) -> decltype(h.done, bool()) { return h.done; }
template <class T> bool done_of(const T&, long) { return false; }
template <class T> auto exit_of(const T& h, int) -> decltype(h.exit_code, int()) { return h.exit_code; }
template <class T> int exit_of(const T&, long) { return 0; }

int main(int argc, char** argv) {
    std::string elf, tdir; uint64_t max_cycles = 400000000ull; bool dump_counters = getenv("BOOMCPP_DUMP_COUNTERS") != nullptr;
    std::string cbp_lib, cbp_name; bool cbp_check = false;
    for (int i = 1; i < argc; ++i) { std::string a = argv[i]; if (a == "--elf") elf = argv[++i]; else if (a == "--dump-counters" || a == "+dump-tma-counters") dump_counters = true; else if (a == "--max-cycles") max_cycles = strtoull(argv[++i], nullptr, 10); else if (a == "--trace-dir") tdir = argv[++i];
        else if (a == "--cbp-lib") cbp_lib = argv[++i]; else if (a == "--cbp-name") cbp_name = argv[++i]; else if (a == "--cbp-check") cbp_check = true; }
#ifdef BOOMCPP_CBP
    if (cbp_lib.empty()) { fprintf(stderr, "run_soc_cbp: --cbp-lib <predictor .so> is required\n"); return 2; }
    cbpsim::host.bp = cbpsim::load(cbp_lib, cbp_name); cbpsim::host.check = cbp_check;
    cbpsim::host.bp->initialize_branch_predictor();
    cbpsim::CoreFacts cbp_core{};
#else
    if (!cbp_lib.empty()) { fprintf(stderr, "run_soc: --cbp-lib needs run_soc_cbp\n"); return 2; }
#endif
    if (elf.empty() && tdir.empty()) { fprintf(stderr, "usage: run_soc --elf prog.riscv [--max-cycles N] [--trace-dir DIR]\n"); return 2; }
    // the harness model finds the program as <trace_context().dir>/bench.elf: point it at the ELF's directory
    { auto& tc = trace_context();
      if (!elf.empty()) {   // the harness model loads <trace_context().dir>/bench.elf: stage a symlink in a private dir
          char tmpl[] = "/tmp/boomcpp_run_XXXXXX"; const char* d = mkdtemp(tmpl); if (!d) { perror("mkdtemp"); return 2; }
          std::string link = std::string(d) + "/bench.elf"; std::string abs = elf[0] == '/' ? elf : std::string(getcwd(nullptr, 0)) + "/" + elf;
          if (symlink(abs.c_str(), link.c_str())) { perror("symlink"); return 2; }
          // the harness reads a checkpoint window's ROI from <dir>/roi.txt or <dir>/run.json next to the ELF: stage them too
          { auto sl = abs.rfind('/'); std::string src_dir = sl == std::string::npos ? "." : abs.substr(0, sl);
            for (const char* fn : {"roi.txt", "run.json"}) { std::string src = src_dir + "/" + fn; if (access(src.c_str(), R_OK) == 0) (void)!symlink(src.c_str(), (std::string(d) + "/" + fn).c_str()); } }
          tc.dir = d; auto s = elf.rfind('/'); tc.bench = elf.substr(s == std::string::npos ? 0 : s + 1);
      } else tc.dir = tdir; }
    boomcpp::hugepages::text();
    MergedRoot& soc = *boomcpp::hugepages::make<MergedRoot>(); m_harness::TestHarnessModel hw;   // the tree in a huge-page region (never freed: the process ends with main)
    TraceReader* tr = tdir.empty() ? nullptr : new TraceReader(tdir + "/" + MERGED_ROOT_ID + ".bct");
    soc.init(); hw.init();
    // the harness writes the SoC's inputs and reads its outputs in place (modules/harness/model.hh bind_out / bind_in):
    // no per-cycle copy of either port struct
    hw.bind_out(&soc.model.ports.in); hw.bind_in(&soc.model.ports.out);
    uint64_t total = tr ? std::min<uint64_t>(tr->n_cycles(), max_cycles) : max_cycles, c = 0; bool ok = true; std::vector<std::string> bad;
    auto t0 = std::chrono::steady_clock::now();
    static_assert(sizeof(hw.ports.out) == sizeof(soc.model.ports.in), "harness out must mirror SoC in");
    static_assert(sizeof(hw.ports.in) == sizeof(soc.model.ports.out), "harness in must mirror SoC out");
    [[maybe_unused]] constexpr size_t N_IN = sizeof(soc.model.ports.in), N_OUT = sizeof(soc.model.ports.out);   // inline block copies / compare (kernel/copy.hh) instead of libc calls
    for (; c < total; ++c) {
        soc.begin_cycle();
        // One harness evaluation per cycle.  The harness model's evaluate() is a pure function of its own state
        // (modules/harness/model.hh: every output is assigned from its registers, its cycle counter or const accessors of
        // the serial model; it reads none of its inputs, which only latch() consumes), so its outputs are final before the
        // SoC runs and the harness <-> SoC fixpoint the loop used to iterate (re-evaluate the harness from the SoC's new
        // outputs, compare with the SoC's inputs) is settled after the SoC's first evaluation: the re-evaluation would
        // reproduce the same outputs and the compare would always pass.  The SoC's outputs are copied to the harness's
        // inputs once, for its latch().  BOOMCPP_VERIFY_RANGES builds keep the old check and abort if it ever fails.
        hw.evaluate();   // writes soc.model.ports.in directly (bind_out)
#if defined(BOOMCPP_TRUST_SCHEDULE) && !defined(BOOMCPP_VERIFY_RANGES)
        soc.evaluate_root();                                   // the SoC's (single) evaluation of the cycle; the root's input snapshot only serves re-evaluations within a cycle, which this loop never makes
#else
        soc.evaluate_if_changed();                             // the SoC's (single) evaluation of the cycle
#endif
#ifdef BOOMCPP_VERIFY_RANGES
        { const auto before = soc.model.ports.in; hw.evaluate();
          if (!equal_words<N_IN>(&before, &soc.model.ports.in)) { fprintf(stderr, "BOOMCPP_VERIFY_RANGES: harness outputs changed after the SoC's evaluation (cycle %llu)\n", (unsigned long long)c); abort(); } }
#endif
        // the harness reads the SoC outputs in place (bind_in) in hw.latch()
        if (tr) { if (soc.check(tr->record(c), &bad)) { ok = false; break; } }
#ifdef BOOMCPP_CBP
        cbp_capture(soc.element_reset_domain_boom_tile, cbp_core);
#endif
        hw.latch(); soc.latch();
#ifdef BOOMCPP_CBP
        cbpsim::host.cycle(cbp_core);
        cbp_apply(soc.element_reset_domain_boom_tile);
#endif
        if (done_of(hw, 0)) { ++c; break; }
    }
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (getenv("BOOMCPP_ITER_STATS")) soc.print_stats(stderr, c);   // evaluation counts per module (same hook as the check driver)
    if (dump_counters) {   // like the RTL's SimTMACounterDump (+dump-tma-counters): the device's 110 counters at the end of the run, then the HPM CSRs
        auto& tile = soc.element_reset_domain_boom_tile;
        fprintf(stderr, "===== TMA PERFORMANCE COUNTERS (tile 0) =====\n");
        for (int i = 0; i < 110; i++) fprintf(stderr, "  %-32s = %20llu\n", kTmaCounterNames[i], (unsigned long long)tile.model.counter(i));
        fprintf(stderr, "==============================================\n");
        auto& csr = tile.core.model.u_csr;
        fprintf(stderr, "===== HPM COUNTERS (CSR) =====\n  %-32s = %20llu\n  %-32s = %20llu\n", "mcycle", (unsigned long long)csr.reg_cycle, "minstret", (unsigned long long)csr.reg_instret);
        for (int i = 0; i < (int)(sizeof(csr.hpmcounter) / sizeof(csr.hpmcounter[0])); i++)
            if (csr.hpmevent[i] || csr.hpmcounter[i]) fprintf(stderr, "  mhpmcounter%-2d (event 0x%04llx)   = %20llu\n", i + 3, (unsigned long long)csr.hpmevent[i], (unsigned long long)csr.hpmcounter[i]);
        fprintf(stderr, "==============================\n");
    }
#ifdef BOOMCPP_CBP
    cbpsim::host.print(stderr);
    cbpsim::host.bp->cbp_terminate();
#endif
    if (tr) fprintf(stderr, "%s vs trace: %llu/%llu cycles\n", ok ? "MATCH" : "MISMATCH", (unsigned long long)c, (unsigned long long)total);
    for (auto& s : bad) fprintf(stderr, "  %s\n", s.c_str());
    fprintf(stderr, "run: %llu core cycles in %.1f s (%.0f cyc/s), %s exit=%d\n", (unsigned long long)c, secs, secs > 0 ? c / secs : 0.0, done_of(hw, 0) ? "program finished" : "stopped (max-cycles or mismatch)", exit_of(hw, 0));
    return ok ? exit_of(hw, 0) : 1;
}

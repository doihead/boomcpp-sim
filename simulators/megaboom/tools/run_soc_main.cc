// Standalone BOOM SoC run: harness model + stitched SoC, no trace needed.
//   run_soc --elf <program> [--max-cycles N] [--trace-dir <bench dir>]   (with --trace-dir the DigitalTop trace is
//   compared cycle by cycle on both directions: the ultimate self-check of harness + SoC together)
// Per cycle: fixpoint between the harness model (SoC outputs -> SoC inputs) and the SoC (inputs -> outputs); the
// harness model signals completion through `done` / `exit_code` members (see loop/prompts/harness_block.md).
#include "kernel/sect_prof.hh"   // BOOMCPP_TIMING section profiling (global-scope struct; no-op macros otherwise)
#include <link.h>        // system headers used by tools/hugepages.hh, included at global scope before the harness model
#include <sys/mman.h>    // (modules/harness/model.hh includes <sys/mman.h> inside its namespace)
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

template <class T> auto done_of(const T& h, int) -> decltype(h.done, bool()) { return h.done; }
template <class T> bool done_of(const T&, long) { return false; }
template <class T> auto exit_of(const T& h, int) -> decltype(h.exit_code, int()) { return h.exit_code; }
template <class T> int exit_of(const T&, long) { return 0; }

int main(int argc, char** argv) {
    std::string elf, tdir; uint64_t max_cycles = 400000000ull; bool dump_counters = getenv("BOOMCPP_DUMP_COUNTERS") != nullptr;
    for (int i = 1; i < argc; ++i) { std::string a = argv[i]; if (a == "--elf") elf = argv[++i]; else if (a == "--dump-counters" || a == "+dump-tma-counters") dump_counters = true; else if (a == "--max-cycles") max_cycles = strtoull(argv[++i], nullptr, 10); else if (a == "--trace-dir") tdir = argv[++i]; }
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
        hw.latch(); soc.latch();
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
    if (tr) fprintf(stderr, "%s vs trace: %llu/%llu cycles\n", ok ? "MATCH" : "MISMATCH", (unsigned long long)c, (unsigned long long)total);
    for (auto& s : bad) fprintf(stderr, "  %s\n", s.c_str());
    fprintf(stderr, "run: %llu core cycles in %.1f s (%.0f cyc/s), %s exit=%d\n", (unsigned long long)c, secs, secs > 0 ? c / secs : 0.0, done_of(hw, 0) ? "program finished" : "stopped (max-cycles or mismatch)", exit_of(hw, 0));
    return ok ? exit_of(hw, 0) : 1;
}

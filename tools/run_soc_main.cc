// Standalone BOOM SoC run: harness model + stitched SoC, no trace needed.
//   run_soc --elf <program> [--max-cycles N] [--trace-dir <bench dir>]   (with --trace-dir the DigitalTop trace is
//   compared cycle by cycle on both directions: the ultimate self-check of harness + SoC together)
// Per cycle: fixpoint between the harness model (SoC outputs -> SoC inputs) and the SoC (inputs -> outputs); the
// harness model signals completion through `done` / `exit_code` members (see loop/prompts/harness_block.md).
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

template <class T> auto done_of(const T& h, int) -> decltype(h.done, bool()) { return h.done; }
template <class T> bool done_of(const T&, long) { return false; }
template <class T> auto exit_of(const T& h, int) -> decltype(h.exit_code, int()) { return h.exit_code; }
template <class T> int exit_of(const T&, long) { return 0; }

int main(int argc, char** argv) {
    std::string elf, tdir; uint64_t max_cycles = 400000000ull; bool dump_counters = getenv("BOOMCPP_DUMP_COUNTERS") != nullptr;
    // checkpoint windows: the RTL ran with +roi_start_pc/+roi_skip/+roi_insts (WithRetireCountStop); taken from the flags,
    // else from the "+roi_*=" plusargs recorded in run.json next to the ELF / in the trace dir
    uint64_t roi_pc = 0, roi_skip = 0, roi_insts = 0;
    for (int i = 1; i < argc; ++i) { std::string a = argv[i]; if (a == "--elf") elf = argv[++i]; else if (a == "--dump-counters" || a == "+dump-tma-counters") dump_counters = true; else if (a == "--max-cycles") max_cycles = strtoull(argv[++i], nullptr, 10); else if (a == "--trace-dir") tdir = argv[++i];
        else if (a == "--roi-start-pc") roi_pc = strtoull(argv[++i], nullptr, 16); else if (a == "--roi-skip") roi_skip = strtoull(argv[++i], nullptr, 10); else if (a == "--roi-insts") roi_insts = strtoull(argv[++i], nullptr, 10); }
    if (elf.empty() && tdir.empty()) { fprintf(stderr, "usage: run_soc --elf prog.riscv [--max-cycles N] [--trace-dir DIR] [--roi-start-pc HEX --roi-skip N --roi-insts N]\n"); return 2; }
    std::string abs_elf, cwd = getcwd(nullptr, 0);
    if (!tdir.empty() && tdir[0] != '/') tdir = cwd + "/" + tdir;              // the staged symlink below must not depend on cwd
    if (!elf.empty()) abs_elf = elf[0] == '/' ? elf : cwd + "/" + elf; else abs_elf = tdir + "/bench.elf";
    std::string src_dir = abs_elf.substr(0, abs_elf.rfind('/'));
    if (!roi_insts) {   // run.json of the RTL run: ... "+roi_start_pc=8000052c", "+roi_skip=335", "+roi_insts=10000000" ...
        FILE* f = fopen((src_dir + "/run.json").c_str(), "rb");
        if (f) { std::string j; char buf[65536]; size_t n; while ((n = fread(buf, 1, sizeof buf, f)) > 0) j.append(buf, n); fclose(f);
            auto grab = [&](const char* key, int base) -> uint64_t { auto p = j.find(key); return p == std::string::npos ? 0 : strtoull(j.c_str() + p + strlen(key), nullptr, base); };
            uint64_t pc = grab("+roi_start_pc=", 16), sk = grab("+roi_skip=", 10), in = grab("+roi_insts=", 10);
            if (pc && in) { roi_pc = pc; roi_skip = sk; roi_insts = in; } }
    }
    // the harness model loads <trace_context().dir>/bench.elf (+ roi.txt for a checkpoint window): stage both in a private dir
    { auto& tc = trace_context();
      char tmpl[] = "/tmp/boomcpp_run_XXXXXX"; const char* d = mkdtemp(tmpl); if (!d) { perror("mkdtemp"); return 2; }
      if (symlink(abs_elf.c_str(), (std::string(d) + "/bench.elf").c_str())) { perror("symlink"); return 2; }
      if (roi_insts) { FILE* f = fopen((std::string(d) + "/roi.txt").c_str(), "w"); fprintf(f, "%llx %llu %llu\n", (unsigned long long)roi_pc, (unsigned long long)roi_skip, (unsigned long long)roi_insts); fclose(f);
          fprintf(stderr, "run_soc: checkpoint window: arm at pc %llx, skip %llu, measure %llu retired instructions\n", (unsigned long long)roi_pc, (unsigned long long)roi_skip, (unsigned long long)roi_insts); }
      tc.dir = d; auto s = abs_elf.rfind('/'); tc.bench = abs_elf.substr(s + 1); }
    MergedRoot soc; m_harness::TestHarnessModel hw;
    TraceReader* tr = tdir.empty() ? nullptr : new TraceReader(tdir + "/" + MERGED_ROOT_ID + ".bct");
    soc.init(); hw.init();
    uint64_t total = tr ? std::min<uint64_t>(tr->n_cycles(), max_cycles) : max_cycles, c = 0; bool ok = true; std::vector<std::string> bad;
    auto t0 = std::chrono::steady_clock::now();
    static_assert(sizeof(hw.ports.out) == sizeof(soc.model.ports.in), "harness out must mirror SoC in");
    for (; c < total; ++c) {
        soc.begin_cycle();
        for (int it = 0; it < 8; ++it) {                       // harness <-> SoC fixpoint
            std::memcpy(&hw.ports.in, &soc.model.ports.out, sizeof(hw.ports.in));   // same field order: DigitalTop outputs
            hw.evaluate();
            std::memcpy(&soc.model.ports.in, &hw.ports.out, sizeof(soc.model.ports.in));
            auto before = soc.model.ports.out; soc.evaluate();
            if (std::memcmp(&before, &soc.model.ports.out, sizeof(before)) == 0) break;
        }
        if (tr) { if (soc.check(tr->record(c), &bad)) { ok = false; break; } }
        hw.latch(); soc.latch();
        if (done_of(hw, 0)) { ++c; break; }
    }
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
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

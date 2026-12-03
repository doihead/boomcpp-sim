// Co-simulation driver: the stitched SoC checked cycle by cycle against a LIVE Verilator run, no trace files.
// The RTL sampler streams every tapped module's record through a FIFO (+bct_stream=, harness/rtl/bct_sampler.cc,
// kernel/stream.hh); this driver drives the root (DigitalTop) with the streamed harness inputs, compares every
// node that has a streamed record (the kernel/check.hh contract, exactly as tools/eval_merged_main.cc does with
// files) and stops at the first divergence: it reports the module and ports, dumps the last --ring cycles of
// every streamed module as ordinary .bct files (+ run.json with first_cycle) into --dump-dir, and closes the
// FIFO so the RTL run ends (EPIPE -> $finish).  Launch both sides with harness/cosim.py.
//   cosim_merged --stream FIFO [--ring N] [--dump-dir D] [--progress N] [--max-cycles N] [--json out]
// exit 0 MATCH and the RTL finished (or --max-cycles reached), 1 MISMATCH, 2 usage/setup error,
//      3 MATCH so far but the RTL stream ended without its end marker (the RTL process died)
#ifndef MERGED_TREE_HDR
#define MERGED_TREE_HDR "merged_tree.hh"
#endif
#include MERGED_TREE_HDR
#include "kernel/check.hh"
#include "kernel/stream.hh"
#include "kernel/trace.hh"
#include <chrono>
#include <fstream>
#include <memory>
#include <sys/stat.h>
using namespace boomcpp;

template <class R> auto begin_cycle_if(R& r, int) -> decltype(r.begin_cycle(), void()) { r.begin_cycle(); }
template <class R> void begin_cycle_if(R&, long) {}
template <class R> auto stats_if(R& r, FILE* f, uint64_t c, int) -> decltype(r.print_stats(f, c), void()) { r.print_stats(f, c); }
template <class R> void stats_if(R&, FILE*, uint64_t, long) {}

static std::string jesc(const std::string& s) { std::string o; for (char c : s) { if (c == '"' || c == '\\') o += '\\'; o += c; } return o; }

// The ring holds the last cycles of every streamed module; write them as .bct files so bctdump/eval tools can
// look at the divergence.  They start at first_cycle, not at reset: module models cannot replay them (no state
// snapshot yet).
static void dump_ring(StreamReader& sr, const std::string& dir, const std::string& where, const std::vector<std::string>& bad) {
    mkdir(dir.c_str(), 0775);
    uint64_t first = sr.ring_first(), last = sr.cycle();
    for (size_t m = 0; m < sr.modules().size(); ++m) {
        TraceWriter w(dir + "/" + sr.modules()[m].id + ".bct", sr.modules()[m].record_bytes);
        for (uint64_t c = first; c <= last; ++c) w.append(sr.ring_record(c, (int)m));
        w.close();
    }
    std::ofstream o(dir + "/run.json");
    o << "{\n \"cycles\": " << (last - first + 1) << ",\n \"first_cycle\": " << first << ",\n \"mismatch_cycle\": " << last
      << ",\n \"where\": \"" << jesc(where) << "\",\n \"ports\": [";
    for (size_t i = 0; i < bad.size(); ++i) o << (i ? ", " : "") << "\"" << jesc(bad[i]) << "\"";
    o << "],\n \"modules\": [";
    for (size_t i = 0; i < sr.modules().size(); ++i) o << (i ? ", " : "") << "{\"id\": \"" << sr.modules()[i].id << "\", \"module\": \"" << sr.modules()[i].module << "\", \"record_bytes\": " << sr.modules()[i].record_bytes << "}";
    o << "],\n \"sample_point\": \"" << (sr.phase() ? "posedge (pre-edge values)" : "negedge") << "\",\n"
      << " \"note\": \"co-simulation ring dump: records start at first_cycle, not at reset\"\n}\n";
}

int main(int argc, char** argv) {
    std::string path, json, dump; uint64_t ring = 16384, progress = 1000000, max_cycles = UINT64_MAX;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--stream" && i + 1 < argc) path = argv[++i]; else if (a == "--ring" && i + 1 < argc) ring = strtoull(argv[++i], nullptr, 10);
        else if (a == "--dump-dir" && i + 1 < argc) dump = argv[++i]; else if (a == "--progress" && i + 1 < argc) progress = strtoull(argv[++i], nullptr, 10);
        else if (a == "--max-cycles" && i + 1 < argc) max_cycles = strtoull(argv[++i], nullptr, 10); else if (a == "--json" && i + 1 < argc) json = argv[++i];
        else { fprintf(stderr, "cosim: unknown argument %s\n", a.c_str()); path.clear(); break; }
    }
    if (path.empty()) { fprintf(stderr, "usage: cosim_merged --stream FIFO [--ring N] [--dump-dir D] [--progress N] [--max-cycles N] [--json out]\n"); return 2; }
    MergedRoot root;
    std::vector<CheckNode*> nodes; root.for_each_node([&](auto& n) { nodes.push_back(static_cast<CheckNode*>(&n)); });
    CheckNode* rootn = static_cast<CheckNode*>(&root);
    fprintf(stderr, "[cosim] waiting for the RTL stream at %s\n", path.c_str()); fflush(stderr);
    std::unique_ptr<StreamReader> srp;
    try { srp.reset(new StreamReader(path, ring)); } catch (std::exception& e) { fprintf(stderr, "[cosim] %s\n", e.what()); return 2; }
    StreamReader& sr = *srp;
    int root_idx = sr.module_index(MERGED_ROOT_ID);
    if (root_idx < 0) { fprintf(stderr, "[cosim] the stream has no root module %s\n", MERGED_ROOT_ID); return 2; }
    if (sr.modules()[root_idx].record_bytes != rootn->record_bytes()) { fprintf(stderr, "[cosim] root record size %u != stream %u\n", rootn->record_bytes(), sr.modules()[root_idx].record_bytes); return 2; }
    std::vector<std::pair<CheckNode*, int>> checked;      // non-root nodes with a streamed record
    for (auto* n : nodes) {
        if (n == rootn || !n->id()[0]) continue;
        int m = sr.module_index(n->id()); if (m < 0) continue;
        if (sr.modules()[m].record_bytes != n->record_bytes()) { fprintf(stderr, "[cosim] %s: record size %u != stream %u\n", n->id(), n->record_bytes(), sr.modules()[m].record_bytes); return 2; }
        checked.push_back({n, m});
    }
    fprintf(stderr, "[cosim] stream: %zu modules, chunks of %u cycles, %zu bytes/cycle; checking %zu of them + root, ring %llu cycles\n",
            sr.modules().size(), sr.chunk_cycles(), sr.cycle_bytes(), checked.size(), (unsigned long long)ring); fflush(stderr);
    root.init();
    uint64_t c = 0; bool ok = true; std::string where; std::vector<std::string> bad;
    auto t0 = std::chrono::steady_clock::now(); auto tp = t0; uint64_t cp = 0;
    while (c < max_cycles && sr.next()) {
        begin_cycle_if(root, 0);
        rootn->unpack_inputs(sr.record(root_idx));
        root.evaluate();
        if (check_node(*rootn, sr.record(root_idx), &bad)) { ok = false; where = MERGED_ROOT_ID; }
        for (auto& [n, m] : checked) { std::vector<std::string> b2; if (check_node(*n, sr.record(m), &b2)) { if (ok || where == MERGED_ROOT_ID) { where = n->id(); bad = b2; } ok = false; } }
        if (!ok) break;
        root.latch(); ++c;
        if (progress && c % progress == 0) {
            auto now = std::chrono::steady_clock::now(); double dt = std::chrono::duration<double>(now - tp).count(), tot = std::chrono::duration<double>(now - t0).count();
            fprintf(stderr, "[cosim] cycle %llu  %.0f cyc/s (last %llu)  %.0f cyc/s overall  %.1f min\n", (unsigned long long)c, dt > 0 ? (c - cp) / dt : 0.0, (unsigned long long)(c - cp), tot > 0 ? c / tot : 0.0, tot / 60); fflush(stderr);
            tp = now; cp = c;
        }
    }
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    int rc;
    if (!ok) {
        fprintf(stderr, "MISMATCH matched=%llu first divergence in %s at cycle %llu %.0f cyc/s (%zu module streams checked)\n", (unsigned long long)c, where.c_str(), (unsigned long long)c, secs > 0 ? c / secs : 0.0, checked.size() + 1);
        for (auto& s : bad) fprintf(stderr, "  %s\n", s.c_str());
        if (!dump.empty()) { dump_ring(sr, dump, where, bad); fprintf(stderr, "[cosim] dumped cycles %llu..%llu of %zu modules to %s\n", (unsigned long long)sr.ring_first(), (unsigned long long)sr.cycle(), sr.modules().size(), dump.c_str()); }
        sr.close();                                        // the RTL side gets EPIPE on its next chunk and finishes
        rc = 1;
    } else if (sr.ended_cleanly()) {
        fprintf(stderr, "MATCH matched=%llu/%llu %.0f cyc/s (%zu module streams checked, RTL finished)\n", (unsigned long long)c, (unsigned long long)sr.writer_cycles(), secs > 0 ? c / secs : 0.0, checked.size() + 1);
        rc = (c == sr.writer_cycles()) ? 0 : 3;
    } else if (c >= max_cycles) {
        fprintf(stderr, "MATCH matched=%llu (max-cycles reached) %.0f cyc/s (%zu module streams checked)\n", (unsigned long long)c, secs > 0 ? c / secs : 0.0, checked.size() + 1);
        sr.close(); rc = 0;
    } else {
        fprintf(stderr, "MATCH matched=%llu but the RTL stream ended without its end marker (RTL process died?) %.0f cyc/s\n", (unsigned long long)c, secs > 0 ? c / secs : 0.0);
        rc = 3;
    }
    if (getenv("BOOMCPP_ITER_STATS")) stats_if(root, stderr, c, 0);
    if (!json.empty()) {
        std::ofstream o(json);
        o << "{\"matched\": " << c << ", \"ok\": " << (ok ? "true" : "false") << ", \"rtl_finished\": " << (sr.ended_cleanly() ? "true" : "false") << ", \"rtl_cycles\": " << sr.writer_cycles()
          << ", \"where\": \"" << jesc(where) << "\", \"ports\": [";
        for (size_t i = 0; i < bad.size(); ++i) o << (i ? ", " : "") << "\"" << jesc(bad[i]) << "\"";
        o << "], \"checked_modules\": " << checked.size() + 1 << ", \"streamed_modules\": " << sr.modules().size() << ", \"cycles_per_second\": " << (secs > 0 ? c / secs : 0.0) << ", \"seconds\": " << secs << ", \"rc\": " << rc << "}\n";
    }
    return rc;
}

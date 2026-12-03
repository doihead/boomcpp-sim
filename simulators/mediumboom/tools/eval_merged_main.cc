// PINNED (speed loop): stitched SoC vs RTL check driver.  Drives the root (DigitalTop) with the
// recorded harness inputs and compares its snapshot with the golden record every cycle; with
// --check-all every module node is compared with its own trace too, and the first diverging module
// is reported.  Only the kernel/check.hh contract is used:
//   MergedRoot root;  root.init();  root.evaluate();  root.latch();  root.for_each_node(f);
//   plus the CheckNode interface on every node (id, record_bytes, snapshot, port_descs, unpack_inputs).
//   Optional: root.begin_cycle() (called before each cycle), root.print_stats(FILE*, cycles).
//   eval_merged --bench-dir <dir with <id>.bct> [--check-all] [--max-cycles N] [--json out]
#ifndef MERGED_TREE_HDR
#define MERGED_TREE_HDR "merged_tree.hh"
#endif
#include MERGED_TREE_HDR
#include "kernel/check.hh"
#include <chrono>
#include <fstream>
#include <map>
#include <utility>
using namespace boomcpp;

template <class R> auto begin_cycle_if(R& r, int) -> decltype(r.begin_cycle(), void()) { r.begin_cycle(); }
template <class R> void begin_cycle_if(R&, long) {}
template <class R> auto stats_if(R& r, FILE* f, uint64_t c, int) -> decltype(r.print_stats(f, c), void()) { r.print_stats(f, c); }
template <class R> void stats_if(R&, FILE*, uint64_t, long) {}

int main(int argc, char** argv) {
    std::string dir, json; bool check_all = false; uint64_t max_cycles = UINT64_MAX;
    for (int i = 1; i < argc; ++i) { std::string a = argv[i]; if (a == "--bench-dir") dir = argv[++i]; else if (a == "--check-all") check_all = true; else if (a == "--max-cycles") max_cycles = strtoull(argv[++i], nullptr, 10); else if (a == "--json") json = argv[++i]; }
    if (dir.empty()) { fprintf(stderr, "usage: eval_merged --bench-dir DIR [--check-all] [--max-cycles N] [--json out]\n"); return 2; }
    MergedRoot root;
    auto open_trace = [&](const std::string& id) -> TraceReader* { std::string p = dir + "/" + id + ".bct"; FILE* f = fopen(p.c_str(), "rb"); if (!f) return nullptr; fclose(f); return new TraceReader(p); };
    std::vector<CheckNode*> nodes; root.for_each_node([&](auto& n) { nodes.push_back(static_cast<CheckNode*>(&n)); });
    CheckNode* rootn = static_cast<CheckNode*>(&root);
    rootn->trace = open_trace(MERGED_ROOT_ID);
    if (!rootn->trace) { fprintf(stderr, "no root trace %s/%s.bct\n", dir.c_str(), MERGED_ROOT_ID); return 2; }
    if (rootn->trace->record_bytes() != rootn->record_bytes()) { fprintf(stderr, "root record size %u != trace %u\n", rootn->record_bytes(), rootn->trace->record_bytes()); return 2; }
    int attached = 0;
    if (check_all) for (auto* n : nodes) if (n != rootn && n->id()[0]) {
        n->trace = open_trace(n->id());
        if (n->trace && n->trace->record_bytes() != n->record_bytes()) { fprintf(stderr, "%s: record size %u != trace %u\n", n->id(), n->record_bytes(), n->trace->record_bytes()); return 2; }
        if (n->trace) ++attached;
    }
    root.init();
    uint64_t total = std::min<uint64_t>(rootn->trace->n_cycles(), max_cycles), c = 0; bool ok = true; std::string where; std::vector<std::string> bad;
    auto t0 = std::chrono::steady_clock::now();
    for (; c < total; ++c) {
        begin_cycle_if(root, 0);
        rootn->unpack_inputs(rootn->trace->record(c));
        root.evaluate();
        if (check_node(*rootn, rootn->trace->record(c), &bad)) { ok = false; where = MERGED_ROOT_ID; }
        if (check_all) for (auto* n : nodes) { if (n == rootn || !n->trace || c >= n->trace->n_cycles()) continue; std::vector<std::string> b2; if (check_node(*n, n->trace->record(c), &b2)) { if (ok || where == MERGED_ROOT_ID) { where = n->id(); bad = b2; } ok = false; } }
        if (!ok) break;
        root.latch();
    }
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    fprintf(stderr, "%s matched=%llu/%llu %.0f cyc/s%s (%d module traces checked)\n", ok ? "MATCH" : "MISMATCH", (unsigned long long)c, (unsigned long long)total, secs > 0 ? c / secs : 0.0, ok ? "" : (" first divergence in " + where).c_str(), attached + 1);
    for (auto& s : bad) fprintf(stderr, "  %s\n", s.c_str());
    if (getenv("BOOMCPP_ITER_STATS")) stats_if(root, stderr, c, 0);
    if (!json.empty()) { std::ofstream o(json); o << "{\"cycles\": " << total << ", \"matched\": " << c << ", \"ok\": " << (ok ? "true" : "false") << ", \"where\": \"" << where << "\", \"checked_modules\": " << attached + 1 << ", \"cycles_per_second\": " << (secs > 0 ? c / secs : 0.0) << "}\n"; }
    return ok ? 0 : 1;
}

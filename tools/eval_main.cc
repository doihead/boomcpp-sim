// Generic module evaluation: run MODEL_T (a boomcpp::Module<PORTS_T>) against
// one or more traces, stop each at its first mismatch, print a JSON score.
//   eval --json out.json [--window N] trace1.bct trace2.bct ...
// Score (docs/kernel.md): matched_cycles_total, traces_matched, cycles/s.
#include "kernel/compare.hh"
#include PORTS_HDR
#include MODEL_HDR
#include <string>
#include <vector>
#include <fstream>
int main(int argc, char** argv) {
    std::vector<std::string> traces; std::string json; int window = 8, evals = 1; bool quiet = false, perturb = false;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--json" && i + 1 < argc) json = argv[++i];
        else if (a == "--window" && i + 1 < argc) window = atoi(argv[++i]);
        else if (a == "--quiet") quiet = true;
        else if (a == "--evals" && i + 1 < argc) evals = atoi(argv[++i]);
        else if (a == "--perturb") perturb = true;
        else traces.push_back(a);
    }
    if (traces.empty()) { fprintf(stderr, "usage: eval [--json out] [--window N] [--quiet] trace.bct...\n"); return 2; }
    uint64_t matched = 0, total = 0; int n_ok = 0; double secs = 0;
    std::string per = "";
    for (auto& t : traces) {
        boomcpp::TraceReader tr(t);
        { auto& tc = boomcpp::trace_context(); auto slash = t.rfind('/'); tc.dir = slash == std::string::npos ? "." : t.substr(0, slash); auto s2 = tc.dir.rfind('/'); tc.bench = s2 == std::string::npos ? tc.dir : tc.dir.substr(s2 + 1); }
        MODEL_T m;
        boomcpp::CompareOptions o; o.window = window; o.evals = evals; o.perturb = perturb; o.report = quiet ? nullptr : stderr;
        if (!quiet) fprintf(stderr, "== %s\n", t.c_str());
        auto r = boomcpp::compare_module(m, tr, o);
        matched += r.cycles_matched; total += r.cycles_total; n_ok += r.matched; secs += r.seconds;
        per += (per.empty() ? "" : ",\n") + std::string("  {\"trace\": \"") + t + "\", \"cycles\": " + std::to_string(r.cycles_total) +
               ", \"matched\": " + std::to_string(r.cycles_matched) + ", \"ok\": " + (r.matched ? "true" : "false") + ", \"first_mismatch_ports\": [";
        for (size_t i = 0; i < r.ports.size(); ++i) per += (i ? ", " : "") + std::string("\"") + r.ports[i].name + "\"";
        per += "]}";
    }
    double cps = secs > 0 ? matched / secs : 0;
    std::string out = "{\n \"traces\": " + std::to_string(traces.size()) + ", \"traces_matched\": " + std::to_string(n_ok) +
        ",\n \"cycles_total\": " + std::to_string(total) + ", \"matched_cycles_total\": " + std::to_string(matched) +
        ",\n \"cycles_per_second\": " + std::to_string((long long)cps) + ",\n \"per_trace\": [\n" + per + "\n ]\n}\n";
    if (!json.empty()) std::ofstream(json) << out; else fputs(out.c_str(), stdout);
    fprintf(stderr, "SCORE matched=%llu/%llu traces_ok=%d/%zu %.0f cyc/s\n", (unsigned long long)matched, (unsigned long long)total, n_ok, traces.size(), cps);
    return n_ok == (int)traces.size() ? 0 : 1;
}

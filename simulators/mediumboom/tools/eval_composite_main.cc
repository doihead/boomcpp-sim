// Composite evaluation: parent glue model + children as replay stubs.
//   eval_composite --parent <parent.bct> --child <inst>=<child.bct> ... [--json out] [--window N] [--quiet]
// Per cycle: unpack parent inputs; fixpoint(glue, stubs); compare parent outputs
// with the parent trace AND every child's inputs (as driven by the glue) with the
// child's recorded inputs.  First mismatch of either kind stops the trace.
#include "kernel/compare.hh"
#include "kernel/composite.hh"
#include COMPOSITE_HDR
#include MODEL_HDR
#include <map>
#include <fstream>
using namespace boomcpp;

template <class CP>
static void report_ports(const char* kind, const char* inst, const uint8_t* exp, const uint8_t* got, bool inputs, FILE* f, std::vector<std::string>& names) {
    const PortDesc* descs = inputs ? CP::INPUTS : CP::OUTPUTS; size_t n = inputs ? CP::N_IN : CP::N_OUT;
    for (size_t i = 0; i < n; ++i) {
        const PortDesc& d = descs[i];
        for (uint32_t b = 0; b < d.width; b += 64) {
            unsigned w = d.width - b > 64 ? 64 : d.width - b;
            uint64_t e = get_bits(exp, d.offset + b, w), g = get_bits(got, d.offset + b, w);
            if (e != g) { fprintf(f, "  %s %s.%s%s expected 0x%llx got 0x%llx\n", kind, inst, d.name, d.width > 64 ? "[+]" : "", (unsigned long long)e, (unsigned long long)g); names.push_back(std::string(inst) + "." + d.name); }
        }
    }
}

int main(int argc, char** argv) {
    std::string parent_trace, json; std::map<std::string, std::string> child_traces; int window = 8; bool quiet = false; uint64_t max_cycles = UINT64_MAX;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--parent") parent_trace = argv[++i];
        else if (a == "--child") { std::string s = argv[++i]; auto p = s.find('='); child_traces[s.substr(0, p)] = s.substr(p + 1); }
        else if (a == "--json") json = argv[++i];
        else if (a == "--window") window = atoi(argv[++i]);
        else if (a == "--max-cycles") max_cycles = strtoull(argv[++i], nullptr, 10);
        else if (a == "--quiet") quiet = true;
    }
    if (parent_trace.empty()) { fprintf(stderr, "usage: eval_composite --parent p.bct --child inst=c.bct ...\n"); return 2; }
    TraceReader ptr(parent_trace);
    MODEL_T glue;
    std::map<std::string, TraceReader*> kid_tr;
    for (auto& [inst, path] : child_traces) kid_tr[inst] = new TraceReader(path);
    using P = typename MODEL_T::Ports;
    if (ptr.record_bytes() != P::RECORD_BYTES) { fprintf(stderr, "parent record size mismatch\n"); return 2; }
    uint64_t total = std::min<uint64_t>(ptr.n_cycles(), max_cycles), c = 0; bool ok = true; std::vector<std::string> bad; std::string bad_kind;
    glue.init();
    auto t0 = std::chrono::steady_clock::now();
    std::vector<uint8_t> pbuf(P::RECORD_BYTES);
    for (; c < total; ++c) {
        const uint8_t* prec = ptr.record(c);
        glue.ports.unpack_inputs(prec);
        auto run_child = [&](const char* inst, auto& kp) {
            auto it = kid_tr.find(inst);
            if (it != kid_tr.end() && c < it->second->n_cycles()) kp.unpack_outputs(it->second->record(c));   // stub: recorded outputs
        };
        composite_evaluate(glue, run_child);
        // parent outputs
        std::memcpy(pbuf.data(), prec, P::RECORD_BYTES); glue.ports.pack_outputs(pbuf.data());
        if (std::memcmp(pbuf.data(), prec, P::RECORD_BYTES) != 0) { ok = false; bad_kind = "parent output"; if (!quiet) { fprintf(stderr, "MISMATCH (parent outputs) at cycle %llu\n", (unsigned long long)c); report_ports<P>("out", "parent", prec, pbuf.data(), false, stderr, bad); } break; }
        // child inputs as driven by the glue vs the child's recorded inputs
        bool child_bad = false;
        glue.kids.for_each([&](const char* inst, const char* id, auto& kp) {
            using CP = std::remove_reference_t<decltype(kp)>;
            auto it = kid_tr.find(inst); if (it == kid_tr.end() || c >= it->second->n_cycles() || child_bad) return;
            const uint8_t* crec = it->second->record(c);
            std::vector<uint8_t> cbuf(crec, crec + CP::RECORD_BYTES); kp.pack_inputs(cbuf.data());
            if (std::memcmp(cbuf.data(), crec, CP::RECORD_BYTES) != 0) { child_bad = true; bad_kind = std::string("child input ") + id; if (!quiet) { fprintf(stderr, "MISMATCH (inputs to child %s) at cycle %llu\n", id, (unsigned long long)c); report_ports<CP>("in ", inst, crec, cbuf.data(), true, stderr, bad); } }
        });
        if (child_bad) { ok = false; break; }
        glue.latch();
    }
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    if (!quiet && !ok) {
        uint64_t lo = c >= (uint64_t)window ? c - window : 0;
        fprintf(stderr, "  parent inputs, cycles %llu..%llu (nonzero, width<=64):\n", (unsigned long long)lo, (unsigned long long)c);
        for (uint64_t k = lo; k <= c && k < total; ++k) { const uint8_t* r = ptr.record(k); fprintf(stderr, "  [%llu]", (unsigned long long)k); for (size_t i = 0; i < P::N_IN; ++i) { const PortDesc& d = P::INPUTS[i]; if (d.width <= 64) { uint64_t v = get_bits(r, d.offset, d.width); if (v) fprintf(stderr, " %s=0x%llx", d.name, (unsigned long long)v); } } fprintf(stderr, "\n"); }
    }
    fprintf(stderr, "%s matched=%llu/%llu %.0f cyc/s%s\n", ok ? "MATCH" : "MISMATCH", (unsigned long long)c, (unsigned long long)total, secs > 0 ? c / secs : 0.0, ok ? "" : (" (" + bad_kind + ")").c_str());
    if (!json.empty()) { std::ofstream o(json); o << "{\"cycles\": " << total << ", \"matched\": " << c << ", \"ok\": " << (ok ? "true" : "false") << ", \"kind\": \"" << bad_kind << "\", \"ports\": ["; for (size_t i = 0; i < bad.size(); ++i) o << (i ? ", " : "") << "\"" << bad[i] << "\""; o << "], \"cycles_per_second\": " << (secs > 0 ? c / secs : 0.0) << "}\n"; }
    return ok ? 0 : 1;
}

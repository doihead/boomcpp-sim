// Trace comparator: drive one module with recorded inputs, compare every
// output bit every cycle, stop at the first mismatch.  See docs/kernel.md.
#pragma once
#include <chrono>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "module.hh"
#include "trace.hh"

namespace boomcpp {

struct MismatchPort { std::string name; uint64_t expected, got; uint32_t width; };
struct CompareResult {
    uint64_t cycles_total = 0, cycles_matched = 0;
    bool matched = false;
    std::vector<MismatchPort> ports;          // differing outputs at first mismatch (width<=64 shown as values)
    double seconds = 0, cycles_per_second = 0;
};

struct CompareOptions {
    uint64_t max_cycles = UINT64_MAX;
    int window = 8;                            // cycles of context printed around the mismatch
    FILE* report = stderr;
    int evals = 1;                             // evaluate() calls per cycle (>1 tests idempotence, as in a fixpoint)
    bool perturb = false;                      // first evaluate the cycle on the PREVIOUS cycle's inputs (unsettled values, as in a fixpoint), then the real ones
};

template <class M>
CompareResult compare_module(M& m, TraceReader& tr, const CompareOptions& opt = {}) {
    using P = typename M::Ports;
    if (tr.record_bytes() != P::RECORD_BYTES) throw std::runtime_error("record size mismatch: trace vs port struct");
    CompareResult r; r.cycles_total = std::min<uint64_t>(tr.n_cycles(), opt.max_cycles);
    std::vector<uint8_t> buf(P::RECORD_BYTES);
    auto t0 = std::chrono::steady_clock::now();
    m.init();
    uint64_t c = 0;
    for (; c < r.cycles_total; ++c) {
        if (opt.perturb && c > 0) { m.ports.unpack_inputs(tr.record(c - 1)); m.evaluate(); }   // before record(c): a record pointer is only valid until the next record() call
        const uint8_t* rec = tr.record(c);
        m.ports.unpack_inputs(rec);
        for (int k = 0; k < opt.evals; ++k) m.evaluate();
        std::memcpy(buf.data(), rec, P::RECORD_BYTES);
        m.ports.pack_outputs(buf.data());
        if (std::memcmp(buf.data(), rec, P::RECORD_BYTES) != 0) {
            for (size_t i = 0; i < P::N_OUT; ++i) {
                const PortDesc& d = P::OUTPUTS[i];
                for (uint32_t b = 0; b < d.width; b += 64) {
                    unsigned w = d.width - b > 64 ? 64 : d.width - b;
                    uint64_t e = get_bits(rec, d.offset + b, w), g = get_bits(buf.data(), d.offset + b, w);
                    if (e != g) { r.ports.push_back({d.name + (d.width > 64 ? "[" + std::to_string(b) + "+]" : ""), e, g, w}); }
                }
            }
            break;
        }
        m.latch();
    }
    r.cycles_matched = c; r.matched = (c == r.cycles_total);
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    r.cycles_per_second = r.seconds > 0 ? c / r.seconds : 0;
    if (opt.report) {
        if (r.matched) fprintf(opt.report, "MATCH %llu cycles (%.0f cyc/s)\n", (unsigned long long)c, r.cycles_per_second);
        else {
            fprintf(opt.report, "MISMATCH at cycle %llu of %llu (%.0f cyc/s)\n", (unsigned long long)c, (unsigned long long)r.cycles_total, r.cycles_per_second);
            for (auto& p : r.ports) fprintf(opt.report, "  %-48s expected 0x%llx got 0x%llx\n", p.name.c_str(), (unsigned long long)p.expected, (unsigned long long)p.got);
            // context window: inputs and expected outputs around the mismatch
            uint64_t lo = c >= (uint64_t)opt.window ? c - opt.window : 0, hi = std::min<uint64_t>(r.cycles_total, c + 2);
            fprintf(opt.report, "  context cycles %llu..%llu (nonzero ports only):\n", (unsigned long long)lo, (unsigned long long)hi - 1);
            for (uint64_t k = lo; k < hi; ++k) {
                const uint8_t* rec = tr.record(k);
                fprintf(opt.report, "  [%llu]%s", (unsigned long long)k, k == c ? " <-- mismatch" : "");
                int n = 0;
                for (size_t i = 0; i < P::N_IN; ++i) { const PortDesc& d = P::INPUTS[i]; if (d.width <= 64) { uint64_t v = get_bits(rec, d.offset, d.width); if (v) { fprintf(opt.report, "%s %s=0x%llx", n++ ? "," : "\n     in :", d.name, (unsigned long long)v); } } }
                n = 0;
                for (size_t i = 0; i < P::N_OUT; ++i) { const PortDesc& d = P::OUTPUTS[i]; if (d.width <= 64) { uint64_t v = get_bits(rec, d.offset, d.width); if (v) { fprintf(opt.report, "%s %s=0x%llx", n++ ? "," : "\n     out:", d.name, (unsigned long long)v); } } }
                fprintf(opt.report, "\n");
            }
        }
    }
    return r;
}

} // namespace boomcpp

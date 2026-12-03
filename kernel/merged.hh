// Stitched-SoC node interface (see harness/gen_merged.py).
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "bits.hh"
#include "module.hh"
#include "trace.hh"
#include "check.hh"

namespace boomcpp {

inline std::map<std::string, uint64_t>& iter_stats() { static std::map<std::string, uint64_t> s; return s; }

struct NodeBase : CheckNode {     // CheckNode (kernel/check.hh, pinned): id/record_bytes/snapshot/port_descs/unpack_inputs
    std::vector<uint8_t> last_in; bool evaluated_this_cycle = false; uint64_t n_evals = 0;
    virtual ~NodeBase() = default;
    virtual const char* id() const = 0;
    virtual void init() = 0;
    virtual void evaluate() = 0;
    virtual void begin_cycle() = 0;                       // clears the evaluated flags down the tree
    virtual bool inputs_changed_since_eval() = 0;         // memcmp of the input bundle vs last evaluation
    // Evaluate only if this node has not run this cycle or its inputs changed: exact, since
    // evaluate() is a pure function of (state, inputs) within a cycle.
    // NOTE: the snapshot of the inputs must be refreshed on EVERY call, including the first evaluation of a cycle;
    // short-circuiting it there (the 2026-10-06 bug) left last_in at the previous cycle's settled inputs, so a later
    // pass whose inputs equalled those was wrongly treated as unchanged (gcc ckpt window, cycle 5,594,032, dcache).
    bool evaluate_if_changed() { bool changed = inputs_changed_since_eval(); if (!evaluated_this_cycle || changed) { evaluate(); evaluated_this_cycle = true; ++n_evals; return true; } return false; }
    virtual void latch() = 0;
    virtual void for_each_node(const std::function<void(NodeBase&)>& f) = 0;
    // optional hook used by the check driver with BOOMCPP_ITER_STATS=1
    void print_stats(FILE* f, uint64_t c) {
        for (auto& [k, v] : iter_stats()) fprintf(f, "  fixpoint iterations at %s: %.2f per cycle\n", k.c_str(), c ? (double)v / c : 0.0);
        for_each_node([&](NodeBase& n) { if (&n != this) fprintf(f, "  evaluations of %-45s %.2f per cycle\n", n.id(), c ? (double)n.n_evals / c : 0.0); });
    }
    int check(const uint8_t* rec, std::vector<std::string>* bad) const { return check_node(*this, rec, bad); }   // compare in+out with a record; returns #differing ports
};

template <class P>
int check_ports(P& ports, const uint8_t* rec, std::vector<std::string>* bad) {
    std::vector<uint8_t> buf(P::RECORD_BYTES, 0); ports.pack_inputs(buf.data()); ports.pack_outputs(buf.data());
    if (std::memcmp(buf.data(), rec, P::RECORD_BYTES) == 0) return 0;
    int n = 0;
    auto scan = [&](const PortDesc* d, size_t cnt, const char* k) {
        for (size_t i = 0; i < cnt; ++i) for (uint32_t b = 0; b < d[i].width; b += 64) {
            unsigned w = d[i].width - b > 64 ? 64 : d[i].width - b;
            uint64_t e = get_bits(rec, d[i].offset + b, w), g = get_bits(buf.data(), d[i].offset + b, w);
            if (e != g) { ++n; if (bad && bad->size() < 12) { char s[256]; snprintf(s, sizeof s, "%s %s exp=0x%llx got=0x%llx", k, d[i].name, (unsigned long long)e, (unsigned long long)g); bad->push_back(s); } }
        }
    };
    scan(P::INPUTS, P::N_IN, "in "); scan(P::OUTPUTS, P::N_OUT, "out");
    return n;
}

template <class P>
bool snapshot_inputs_changed(P& ports, std::vector<uint8_t>& last) {
    const uint8_t* cur = reinterpret_cast<const uint8_t*>(&ports.in); size_t n = sizeof(ports.in);
    if (last.size() == n && std::memcmp(last.data(), cur, n) == 0) return false;
    last.assign(cur, cur + n); return true;
}

template <class M>
struct LeafNode : NodeBase {
    M model; std::string id_;
    const char* id() const override { return id_.c_str(); }
    void init() override { model.init(); }
    void evaluate() override { model.evaluate(); }
    void begin_cycle() override { evaluated_this_cycle = false; }
    bool inputs_changed_since_eval() override { return snapshot_inputs_changed(model.ports, last_in); }
    void latch() override { model.latch(); }
    void for_each_node(const std::function<void(NodeBase&)>& f) override { f(*this); }
    uint32_t record_bytes() const override { return decltype(model.ports)::RECORD_BYTES; }
    void snapshot(uint8_t* buf) const override { model.ports.pack_inputs(buf); model.ports.pack_outputs(buf); }
    void port_descs(const PortDesc*& in, size_t& n_in, const PortDesc*& out, size_t& n_out) const override { using P = decltype(model.ports); in = P::INPUTS; n_in = P::N_IN; out = P::OUTPUTS; n_out = P::N_OUT; }
    void unpack_inputs(const uint8_t* rec) override { model.ports.unpack_inputs(rec); }
};

} // namespace boomcpp

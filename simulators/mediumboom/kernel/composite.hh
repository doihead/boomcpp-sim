// Composite module: a parent's own ("glue") logic plus tapped children.
// The glue model drives kids.<inst>.in and reads kids.<inst>.out; the harness
// runs each child (a ReplayStub fed from the child's trace, or a real model)
// between glue evaluations until the cycle's values reach a fixpoint
// (evaluate() is idempotent, so iterating is correct; BOOM has no
// combinational loops across module boundaries).  See docs/kernel.md.
#pragma once
#include <cstring>
#include <functional>
#include <type_traits>
#include <string>
#include <vector>
#include "module.hh"
#include "trace.hh"

namespace boomcpp {

// The Kids bundle holds REFERENCES to the children's own port structs (harness/gen_composite.py), so
// the glue writes a child's inputs and reads its outputs in place: no copies between the parent and
// the children per fixpoint iteration.  The bundle is built by the owner (the stitched tree node or
// the composite test driver) and passed to the constructor.
template <class P, class K>
struct Composite : Module<P> {
    using Kids = K;
    K kids;
    explicit Composite(const K& k) : kids(k) {}
};

// One child slot: either replays the child's trace (stub) or wraps a model.
template <class CP>
struct ChildSlot {
    std::string inst, id;
    TraceReader* trace = nullptr;        // child's own trace (for stub outputs and input checks)
    std::function<void(CP&)> eval;       // real model: evaluate from .in into .out (empty => stub)
    std::function<void()> latch;         // real model latch (empty for stub)
    const uint8_t* rec = nullptr;        // current cycle's child record
};

// Fixpoint evaluation of glue + children for one cycle.  `run_child(name, ports)`
// is supplied by the harness (knows the slots).  Returns iterations used.
template <class C, class RunChild>
int composite_evaluate(C& glue, RunChild run_child, int max_iter = 16) {
    // Convergence = no port value changed: compare the raw bytes of the kids
    // bundle and the parent's port struct (plain structs of uint64_t/arrays,
    // zero-initialised, so padding is stable).  No bit-packing per iteration.
    static thread_local std::vector<uint8_t> prev;
    const size_t kb = sizeof(glue.kids), pb = sizeof(glue.ports);
    prev.resize(kb + pb);
    int it = 0;
    for (; it < max_iter; ++it) {
        std::memcpy(prev.data(), &glue.kids, kb); std::memcpy(prev.data() + kb, &glue.ports, pb);
        glue.evaluate();                                      // glue: parent.in + state + kids.out -> kids.in, parent.out
        glue.kids.for_each([&](const char* inst, const char*, auto& kp) { run_child(inst, kp); });   // children: kids.in -> kids.out
        if (std::memcmp(prev.data(), &glue.kids, kb) == 0 && std::memcmp(prev.data() + kb, &glue.ports, pb) == 0) break;
    }
    glue.evaluate();   // final pass so parent.out reflects settled child outputs
    return it;
}

} // namespace boomcpp

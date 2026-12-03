// Module model base.  See docs/kernel.md.
//   evaluate(): ports.out = f(state, ports.in); no state writes; idempotent.
//   latch():    state <- next-state; may read ports; must not change ports.
// Reset is an ordinary input port (sampled from the trace), handled inside
// evaluate()/latch() exactly like the RTL's synchronous reset.
#pragma once
#include <cstdint>
#include <cstddef>
#include <string>
#include "bits.hh"

namespace boomcpp {

// Per-trace context set by the evaluation tools before init(): the directory of the trace being
// replayed (bench dir in the trace cache).  Models that need side files (the harness model needs
// <dir>/bench.elf) read it in init().
struct TraceContext { std::string dir; std::string bench; };
inline TraceContext& trace_context() { static TraceContext c; return c; }

struct ModuleBase {
    virtual ~ModuleBase() = default;
    virtual void init() {}          // power-on state (Verilator x-initial zero unless noted)
    virtual void evaluate() = 0;
    virtual void latch() = 0;
};

// P is a generated port struct (harness/gen_ports.py) providing:
//   static constexpr uint32_t RECORD_BYTES, IN_BITS, OUT_BITS;
//   void unpack_inputs(const uint8_t*); void unpack_outputs(const uint8_t*);
//   void pack_outputs(uint8_t*) const;
//   static const PortDesc INPUTS[], OUTPUTS[]; static constexpr size_t N_IN, N_OUT;
template <class P>
struct Module : ModuleBase {
    using Ports = P;
    P ports{};
};

// Replay stub: outputs come from the trace, inputs are ignored.
template <class P>
struct ReplayStub : Module<P> {
    const uint8_t* rec = nullptr;      // set by the kernel before evaluate()
    void evaluate() override { if (rec) this->ports.unpack_outputs(rec); }
    void latch() override {}
};

} // namespace boomcpp

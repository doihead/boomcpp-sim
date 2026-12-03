# boomcpp kernel convention

The one global decision every module model must obey. Fixed before any loop
starts; changing it later invalidates every frozen module.

## Clock model
One `Cycle` = two phases, run by the kernel for the whole design:

1. **evaluate()** — each module computes its combinational outputs for this
   cycle from (a) its registered state and (b) its current inputs. Modules are
   called in dependency order (below), so an output computed by module A in
   this phase is visible to module B's evaluate() in the same cycle.
   evaluate() must not modify registered state. It may be called more than
   once per cycle (the kernel may re-evaluate a module whose inputs changed
   within the phase); it must be idempotent for fixed inputs + state.
2. **latch()** — each module commits its next state. Order is irrelevant; no
   module may read another module's ports during latch().

Reset: the kernel holds `reset=1` for exactly the number of cycles the RTL
harness does (TestHarness reset sequence; read from the trace header), running
evaluate()/latch() each cycle, so module reset behaviour is traced and
compared like everything else.

## Same-cycle (combinational) dependencies
BOOM has combinational paths across module boundaries in the same cycle:
ready chains (issue queues, ROB, LSU -> dispatch -> rename -> decode -> fetch
buffer), the branch kill mask (brupdate) broadcast to nearly everything,
flush/exception signals, LSU<->dcache request/response handshakes, bypass
network values into register read.

Each module declares, per output port, which of its *input* ports it depends
on combinationally (`comb_deps` in its port spec, generated from the RTL by
the harness and checked at trace time). The kernel builds the per-cycle
evaluation order from these edges and asserts there is no combinational cycle
across module boundaries (the RTL has none; Chisel would have rejected it).
Where a module model's declared deps are weaker than the RTL's (it reads an
input it did not declare), the comparator flags it: outputs would match on
replay but mis-order after merge.

## Module model contract
```cpp
struct FetchBufferPorts { /* generated from the IO bundle: in.*, out.* bitfields */ };
class FetchBufferModel : public Module<FetchBufferPorts> {
  void reset() override;      // state <- RTL reset values
  void evaluate() override;   // ports.out = f(state, ports.in); no state writes
  void latch() override;      // state <- next-state(state, ports.in, ports.out)
};
```
- Control state is modelled exactly (every register that influences any
  output in any future cycle). Datapath storage (register file contents,
  cache data arrays, queue payloads) is plain C++ containers.
- A module may hold "next-state" temporaries computed in evaluate() and
  applied in latch(); that is the normal way to write it.
- Values a module does not compute (e.g. ALU results arriving on a port) come
  from its inputs; during module-level testing those inputs are the recorded
  trace, after merge they are neighbouring models.
- The ISA layer (Spike as a library) supplies decode/execute for modules that
  need instruction semantics (decode units, exe units, LSU address/data).

## Replay stubs
A `ReplayStub<Ports>` is a Module whose evaluate() writes its recorded
outputs for the current cycle from the trace and ignores its inputs. Any
manifest module can be stubbed. A module under test is surrounded by stubs
for every neighbour; the comparator then checks the module's outputs against
its recorded outputs each cycle.

## Score
`score = (matched_cycles_total, trace_count_matched, cycles_per_second)`,
lexicographic. `matched_cycles_total` = sum over traces of cycles before the
first output mismatch (full length if none). The comparator stops at the first
mismatch, so evaluation cost grows with progress, not corpus size.

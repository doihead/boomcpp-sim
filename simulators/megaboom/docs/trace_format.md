# boomcpp golden trace format (v1)

One RTL run per benchmark dumps every manifest module at once (Verilator
`--trace-fst`, scoped with `dumpvars(1, <instance path>)` per manifest
instance; fallback: DPI-C sampler). The converter then writes **one trace
file per module per benchmark**, so a loop fetches only its slice.

## Files
```
s3://<bucket>/traces/v1/<bench>/<module id>.bct      packed cycle records
s3://<bucket>/traces/v1/<bench>/<module id>.ports.json   port spec (order, widths, dir, comb_deps)
s3://<bucket>/traces/v1/<bench>/run.json          RTL cycles, instret, reset cycles, config, git shas, sha256 of each .bct
```
`<module id>` is the manifest `id` (e.g. `tile.frontend.fb`).

## Record
Per cycle: all **input** ports then all **output** ports, in ports.json
order, bit-packed little-endian, padded to a byte. Record size is fixed per
module (`in_bits + out_bits` from the manifest, e.g. FetchBuffer 584 bits =
73 bytes).

Encoding: records are XOR'd with the previous cycle's record (cycle 0 against
zero), then grouped into frames of 65536 cycles, each frame zstd-compressed
independently (level 9) with a frame index at the end of the file. Partial
reads (the comparator stops at the first mismatch) touch only the frames they
need. Expected ratio on pipeline signals: 20-50x.

## ports.json
```json
{"module":"FetchBuffer","instance":"TOP.chiptop0.system.tile_prci_domain.element_reset_domain_boom_tile.frontend.fb",
 "clock":"clock","reset":"reset",
 "inputs":[{"name":"io_enq_valid","width":1},{"name":"io_enq_bits_pc","width":40},...],
 "outputs":[{"name":"io_deq_valid","width":1},...],
 "comb_deps":{"io_enq_ready":["io_deq_ready","io_clear"], ...}}
```
`comb_deps` is extracted from the RTL (firtool emits `assign`s; a port-to-port
combinational path is found by a dependency walk over the module's own
Verilog) and is the ground truth for the kernel's evaluation order.

## Deterministic power-on state
The stock Chipyard Verilator build (`--x-initial fast`, seeded) starts every
uninitialized register at a pseudo-random value; the first FetchBuffer trace
showed random uop contents on invalid dequeue slots and random inputs during
reset. A model cannot reproduce Verilator's RNG, so the trace simulator is
built with `--x-initial 0 --x-assign 0` and `+define+RANDOM=32'h0`
(harness/rtl/bct.mk). Chipyard's common-sim-flags.mk defines
RANDOMIZE_REG_INIT / RANDOMIZE_MEM_INIT / RANDOMIZE_GARBAGE_ASSIGN, so firtool's
initial blocks load every register from `RANDOM`; redefining RANDOM as a
constant zero makes every register and memory start at zero. Models therefore init() all state to zero. The
final whole-SoC lockstep target is this zero-init simulator. Timing can differ
slightly from the stock sim (e.g. predictor tables start empty rather than
random), which is intended.

## Clock
The Chipyard TestDriver clock runs at 2x the chip clock (the harness's
ClockSourceAtFreqMHz divides it); the harness's "Completed after N simulation
cycles" counts TestDriver cycles, i.e. 2x core cycles. All tapped modules
(tile, L2, UART) run on the one chip clock (verified in a VCD: 450 posedges
each per 899 TestDriver posedges). The sampler is bound into BoomTile and
samples at the negedge of the tile clock, so trace cycle = core cycle and the
sampled count is about half the harness count (CF1: 42,523 core cycles,
harness reports 85,046). Cycle counts in this project
always mean core clock cycles.

## Sampling point
Values are sampled at the rising edge of the tile clock **before** the edge
takes effect (a DPI call from `always @(posedge clock)` in a module bound into
BoomTile runs in the active region, ahead of the non-blocking register
updates). Record k therefore holds the state before posedge k, the inputs the
registers capture at posedge k, and the outputs driven during cycle k. Record
0 is the power-on state (all zeros) with the first cycle's inputs. This is
exactly the model contract: evaluate(state_k, in_k) must give out_k, then
latch() gives state_{k+1}. The sampler can also record at negedge
(+bct_phases=neg|both); negedge record k equals posedge record k+1.

## Corpus
`boomcpp/traces/corpus_v1.json` lists which benches/checkpoint windows are
train vs holdout. Checkpoint windows (Ckpt config, 64 GiB memory, same core)
are traced from reset through restore, warmup and ROI to $finish.

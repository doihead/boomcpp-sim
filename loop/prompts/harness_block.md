## This is the TEST HARNESS pseudo-module: you model everything OUTSIDE the SoC
Your model stands in for the Chipyard test harness around `DigitalTop`: the recorded trace is the
DigitalTop trace with roles swapped, so `ports.in.*` are what the SoC drives (AXI4 memory requests on
`mem_axi4_0_*`, `serial_tl_0_out`, UART tx, debug/JTAG outputs, clock-node outputs, `tio_traces`), and
`ports.out.*` are what the harness drives into the SoC and what you must reproduce every cycle (`reset`
and the reset-setter clock/reset inputs, `mem_axi4_0_{r,b}` responses and `aw/w/ar` readies,
`serial_tl_0_in`, `debug_*` inputs, `resetctrl_hartIsInReset_0`, UART rx).
Sources in `rtl/harness/`: `TestDriver.v` (clock generation, reset timing, +max-cycles), `TestHarness.sv`
(SimDRAM, SerialRAM/TSI, UARTAdapter instantiation and the clock/reset wiring), `ChipTop.sv` (IO cells,
reset synchronizers, clock gate around DigitalTop), `SimDRAM.{v,cc}` + `mm.{cc,h}` (the memory model;
this config runs it in magic mode: 1 beat/cycle, no DRAM latency, +loadmem preloads the program),
`SimTSI.{v,cc}`, `testchip_tsi.*`, `testchip_htif.*`, `fesvr/*` (program load, HTIF tohost polling and
exit), `SimUART.{v,cc}`, `uart.*`. Note the TestDriver clock is 2x the SoC clock; the trace is sampled
on the SoC clock, so harness logic on the fast clock must be modelled as two steps per trace cycle.
The program for the current trace is `boomcpp::trace_context().dir + "/bench.elf"`: load it in init()
exactly as +loadmem does (ELF segments into the memory image at their physical addresses).
Only ubench programs are in training for now (checkpoint windows need the 64 GiB checkpoint image).
Contract for standalone runs (tools/run_soc_main.cc pairs your model with the stitched SoC): expose two
public members, `bool done = false;` (set when the program has exited: the HTIF `tohost` write the harness
would act on) and `int exit_code = 0;`. During trace evaluation they are ignored. Keep memory as a sparse
map of pages so the 64 GiB address space costs nothing.

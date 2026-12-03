// Binds the boomcpp sampler into the BOOM tile so it runs on the DESIGN clock.
// The TestDriver clock runs at 2x the chip clock (ClockSourceAtFreqMHz in the
// harness divides it), so binding to TestDriver would sample every core cycle
// twice (found 2026-10-06).  Sample at negedge: all signals settled, equal to
// what the registers capture at the next posedge.  See bct_sampler.cc.
module bct_hook(input clock, input reset);
  import "DPI-C" function void bct_sample(input int phase);
  import "DPI-C" function void bct_finish();
  always @(negedge clock) bct_sample(0);
  always @(posedge clock) bct_sample(1);
  final bct_finish();
endmodule
bind BoomTile bct_hook bct_hook_i(.clock(clock), .reset(reset));

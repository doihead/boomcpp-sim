// ComposedBranchPredictorBank of SwBPDMegaBoomV3Config: one SwBranchPredictorBank whose lanes are DPI harnesses
// (BTBHarness, BranchPredictorHarness) calling the C predictor in btb_sw.cc / predictor_sw.cc.  Paths are relative to
// this file (verilator -F); the C/C++ files are compiled and linked by make run_soc_rtlbpd.  btb_sw.cc is compiled
// through dpi_order.cc (the BTB calls' order across the two separately evaluated banks; see there).
ComposedBranchPredictorBank.sv
SwBranchPredictorBank.sv
btb_harness.v
predictor_harness.v
dpi_order.cc
predictor_sw.cc

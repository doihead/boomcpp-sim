// The Verilator headers of fe::RtlBPD (rtlbpd.hh).  run_soc compiles each module's model inside a namespace of the
// merged tree (namespace m_tile_frontend { #include "modules/tile.frontend/model.hh" }), where these headers cannot
// be included: tools/run_soc_main.cc includes this file at global scope first, and the include in rtlbpd.hh is then
// a no-op.  The bank's model class is ::VComposedBranchPredictorBank.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <memory>
#include "verilated.h"
#include "VComposedBranchPredictorBank.h"   // build/rtlbpd/<impl>/obj (make rtlbpd_verilate)
// optional hook of an implementation's DPI C code, called by RtlBPD::latch after both banks' clock edges
extern "C" void rtlbpd_dpi_edge_end() __attribute__((weak));

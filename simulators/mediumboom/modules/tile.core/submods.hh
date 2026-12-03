// Hand-written models of BoomCore's untapped submodules (non-CSR).  Lane loops use the generated
// member-pointer tables (IN_/OUT_<port family>) of the IO structs in glue_gen.hh.
#pragma once
#include "glue_gen.hh"
#include "params.hh"

struct BranchMaskGenModel {
  using IO = U_dec_brmask_logic_IO;
  static constexpr int W = boomcore_params::decodeWidth, NB = boomcore_params::maxBrCount;
  static constexpr uint64_t FULL = boomcore_params::brMaskFull;
  IO io;
  uint64_t branch_mask = 0;
  uint64_t tag_mask[W] = {};
  void eval() {
    uint64_t alloc = branch_mask;
    for (int w = 0; w < W; w++) {
      uint64_t isb = io.in.*IO::IN_io_is_branch_N[w];
      uint64_t tag = 0, tm = 0;
      const uint64_t free = ~alloc & FULL;   // lowest free tag (the RTL's high-to-low scan keeps the lowest free index; none free: 0 / empty)
      if (free) { tag = __builtin_ctzll(free); tm = 1ull << tag; }
      tag_mask[w] = tm;
      io.out.*IO::OUT_io_br_tag_N[w] = tag;
      io.out.*IO::OUT_io_is_full_N[w] = (alloc == FULL) && isb;
      if (isb) alloc |= tm;
    }
    io.out.io_br_mask_0 = branch_mask & ~io.in.io_brupdate_b1_resolve_mask & FULL;
  }
  // mask after the will_fire lanes < n
  uint64_t curr_mask(int n) const {
    uint64_t c = branch_mask;
    for (int w = 0; w < n; w++) if (io.in.*IO::IN_io_will_fire_N[w]) c |= tag_mask[w];
    return c;
  }
  void eval_mask() {
    for (int w = 1; w < W; w++) io.out.*IO::OUT_io_br_mask_N[w] = curr_mask(w) & ~io.in.io_brupdate_b1_resolve_mask & FULL;
  }
  void latch() {
    uint64_t c = curr_mask(W);
    uint64_t nm;
    if (io.in.io_flush_pipeline) nm = 0;
    else {
      uint64_t m = io.in.io_brupdate_b2_mispredict ? io.in.io_brupdate_b2_uop_br_mask : FULL;
      nm = c & ~io.in.io_brupdate_b1_resolve_mask & m & FULL;
    }
    if (io.in.reset) nm = 0;
    branch_mask = nm;
  }
};

struct DispatcherModel {
  using IO = U_dispatcher_IO;
  static constexpr int W = boomcore_params::decodeWidth, Q = boomcore_params::numIssueQueues;
  IO io;
  void eval_ready() {
    for (int w = 0; w < W; w++) {
      uint64_t r = 1;
      for (int q = 0; q < Q; q++) r &= io.in.*IO::IN_io_dis_uops_N_N_ready[q][w];
      io.out.*IO::OUT_io_ren_uops_N_ready[w] = r;
    }
  }
  void eval() {
    for (int w = 0; w < W; w++) {
      uint64_t v = io.in.*IO::IN_io_ren_uops_N_valid[w], t = io.in.*IO::IN_io_ren_uops_N_bits_iq_type[w];
      for (int q = 0; q < Q; q++) io.out.*IO::OUT_io_dis_uops_N_N_valid[q][w] = v && (t & boomcore_params::dispatchIqType[q]);
    }
    // the dis_uops bits are pass-through wires of the ren uops, emitted directly by the glue generator
  }
  void latch() {}
};

struct LLWbArbModel {
  U_ll_wbarb_IO io;
  // group eval_ready (vgen.py UNTAPPED_GROUPS): a function of the memory unit's response valid only, so the FpPipeline's
  // to_int_ready is final before its (single) evaluation
  void eval_ready() { io.out.io_in_1_ready = !io.in.io_in_0_valid; }
  void eval() {
    io.out.io_out_valid = io.in.io_in_0_valid | io.in.io_in_1_valid;
    io.mux_bits(io.in.io_in_0_valid ? 0 : 1);
  }
  void latch() {}
};

struct FtqArbModel {
  U_ftq_arb_IO io;
  void eval() {
    io.out.io_in_2_ready = !(io.in.io_in_0_valid | io.in.io_in_1_valid);
    io.mux_bits(io.in.io_in_0_valid ? 0 : io.in.io_in_1_valid ? 1 : 2);
  }
  void latch() {}
};

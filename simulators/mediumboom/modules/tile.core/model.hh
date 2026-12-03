#pragma once
#include "tile.core_composite.hh"
#include "params.hh"
#include "glue_gen.hh"
#include "submods.hh"
#include "csr.hh"
// BoomCore (tile.core) GLUE model.  The bulk of the glue is generated from
// BoomCore.sv by `gen/vgen_sched.py --standalone` into glue_gen.hh (lane counts from params.hh,
// widths from the Verilog); untapped submodules (branch-mask logic, dispatcher,
// arbiters, CSR file) are hand-written in submods.hh / csr.hh.
struct BoomCoreModel : BoomCoreKidStore<BoomCoreKids>, BoomCoreComposite, BoomCoreGlueGen<BoomCoreModel> {
  // kids bundle (aliases of the children's ports) is passed in by the owner; the forward pointers (glue_gen.hh FORWARD)
  // default to ports.out until the owner's fwd_setup points them at the siblings' inputs (modules/tile/wiring_sched.inc)
  explicit BoomCoreModel(const BoomCoreKids& k) : BoomCoreComposite(k) { this->fwd_default(this->ports); this->in_alias_default(this->ports); }
  BoomCoreModel() : BoomCoreComposite(this->kids_bundle()) { this->fwd_default(this->ports); this->in_alias_default(this->ports); }   // standalone: kids' ports owned by BoomCoreKidStore
  // before a snapshot (kernel/check.hh, every cycle in the check driver, never in timed runs): bring the forwarded output
  // fields of ports.out up to date from the forward targets so the record is packed from the values the siblings read
  void pre_snapshot() const { this->fwd_pre_snapshot(const_cast<BoomCorePorts&>(this->ports)); }
  BranchMaskGenModel u_dec_brmask_logic;
  DispatcherModel u_dispatcher;
  LLWbArbModel u_ll_wbarb;
  FtqArbModel u_ftq_arb;
  CSRFileModel u_csr;
  void init() override {}
  // gen_eval(nd) is one scheduled pass (children evaluated inside, directly through the stitched tree node `nd`,
  // see harness/gen_merged.py); it returns true if a stale child-output read differed from the fresh output,
  // i.e. the owner must run another pass.
  template <class Node> bool eval_pass(Node& nd) { return gen_eval(nd); }
  // Standalone (composite test driver): the children are replay stubs the driver runs between glue passes until the
  // cycle settles, so the kid slots of the pass are no-ops (glue_gen.hh generated with --standalone: every kid input
  // is stored by the glue, no producer->consumer forwarding).
  void evaluate() override { BoomCoreStubNode nd; gen_eval(nd); }
  void latch() override { gen_latch(); }
};

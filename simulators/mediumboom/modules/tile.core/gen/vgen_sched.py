#!/usr/bin/env python3
"""Scheduled variant of vgen.py: translate BoomCore.sv glue into glue_gen.hh with the tapped
children evaluated INSIDE the glue pass (gen_eval() evaluates each child directly through the stitched
tree node at the point where its inputs are complete).

Schedule model (one pass = one cycle):
  * every kid has exactly ONE full slot (its evaluate()), placed after every input its evaluate() reads is
    final (EVAL_INS / LATCH_ONLY_INS: the other inputs are read by latch() only and are written at the end
    of the pass);
  * a kid may in addition have PARTIAL slots ('kid:N' -> model.eval_partial(N)), each declaring the outputs
    it writes (pure functions of the kid's state and of the declared inputs, which must be final before it);
  * a read of a kid output is FRESH when placed after the kid's full slot, or after a partial slot that
    declares that output.  Every other read is a schedule gap (the generator fails) unless listed in
    STALE_OK (compared in every build, fixpoint iteration as before).
  Reads placed after a declaring partial but before the full slot are compared with the full evaluation's
  value in the CHECK build (gen_eval() returns true = another pass, counted by the tree's second-pass
  counters: the partial declarations are verified on every cycle of every trace); run_soc
  (BOOMCPP_TRUST_SCHEDULE) compiles the compares out and runs exactly one pass.
  python3 vgen_sched.py [--order slot,slot,...] [--stats]   (run from anywhere; paths derive from __file__)
"""
import re, sys, json, os
sys.setrecursionlimit(1000000)
from collections import defaultdict
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import vgen
WS = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
SV = WS + '/rtl/verilog/BoomCore.sv'
OUT = os.path.join(HERE, '..', 'glue_gen.hh')
_EXE = [i for m, i in vgen.KIDS if m.startswith('ALUExeUnit')]
_DEC = [i for m, i in vgen.KIDS if m == 'DecodeUnit']
# SLOTS: 'kid' = the kid's single full evaluation, 'kid:N' = partial N (model.eval_partial(N)).
#  0 iregister_read:0   exe-stage registers -> io_exe_reqs_* (state only), read by the exe units
#  1-6 exe units        inputs: exe_reqs, glue registers (brupdate.b1 is a function of the registered brinfos), parent inputs
#  7 FpPipeline         ll write ports (mem units, alu_exe_unit ll_fresp), to_sdq_ready (parent hook 3), to_int_ready (ll_wbarb)
#  8 rob                csr_stall (CSR state group), brupdate.b2 (glue registers); everything else is latch-only
#  9-10 issue units     fu_types (exe units), flush_pipeline; dispatch / wakeups are latch-only
#  11-12 rename:0       state-only outputs (stalls, ren2 mask, uop flags) the dispatch logic reads
#  13-16 decode:0       io_csr_decode_inst (the instruction word) -> CSR decode
#  17-20 decode         full decode with the CSR decode results
#  21-22 rename         dispatch fire (-> bypassed prs1/prs2/stale_pdst)
#  23 iregister_read    issue uops -> register-file read addresses
#  24 iregfile
DEFAULT_ORDER = (['iregister_read:0'] + _EXE + ['FpPipeline', 'rob', 'mem_issue_unit', 'int_issue_unit', 'rename_stage:0', 'fp_rename_stage:0']
                 + [d + ':0' for d in _DEC] + _DEC + ['rename_stage', 'fp_rename_stage', 'iregister_read', 'iregfile'])
# Partial evaluations: (kid, N) -> (regex of the outputs eval_partial(N) writes, regex of the inputs it reads or None).
# The outputs must be the same values the kid's full evaluate() produces for this cycle (verified in the check build).
PARTIALS = {
    ('iregister_read', 0): (r'^io_exe_reqs_\d+_(valid$|bits_)', None),   # RegisterRead_1Model::eval_partial: the exe image (state)
    ('rename_stage', 0): (r'^io_ren_stalls_\d+$|^io_ren2_mask_\d+$|^io_ren2_uops_\d+_(exception|uses_ldq|uses_stq|is_unique|is_br|is_jalr|is_jal|is_sfb|br_tag|ldst_val|dst_rtype|is_fence|is_fencei|is_amo|fp_val|iq_type|ldst|lrs1|lrs2|lrs3|lrs1_rtype|lrs2_rtype)$', None),
    ('fp_rename_stage', 0): (r'^io_ren_stalls_\d+$', None),
}
for _d in _DEC: PARTIALS[(_d, 0)] = (r'^io_csr_decode_inst$', r'^io_enq_uop_inst$')   # DecodeUnitModel::eval_partial: inst passthrough
# Inputs read by a kid's evaluate() (regex); every other input is read by latch() only (LATCH-ONLY: written at the end of
# the pass, no slot constraint).  Kids absent from both tables: every input is evaluate-read.  Keep in step with the models
# (each memoizes its evaluate() on exactly these inputs, or documents them).
EVAL_INS = {
    'rob': r'^io_csr_stall$|^io_brupdate_b2_(mispredict|uop_rob_idx)$',
    'FpPipeline': r'^io_brupdate_b1_|^io_ll_wports_|^io_from_int_|^io_to_sdq_ready$|^io_to_int_ready$|^io_flush_pipeline$',
    'rename_stage': r'^io_brupdate_b1_|^io_kill$|^io_dis_fire_',
    'fp_rename_stage': r'^io_dis_fire_',
    'mem_issue_unit': r'^io_fu_types_|^io_flush_pipeline$',
    'int_issue_unit': r'^io_fu_types_|^io_flush_pipeline$',
    'iregister_read': r'^io_iss_uops_\d+_prs[12]$',
}
LATCH_ONLY_INS = {   # the complement form: inputs NOT read by evaluate()
    'alu_exe_unit': r'^io_ll_fresp_ready$|^io_fcsr_rm$',   # the ALU unit with the ll_fresp queue: queue enq/deq decided in latch()
}
STALE_OK = []   # (kid, output regex) reads allowed to stay stale (compared in every build; fixpoint): none
# parent hooks: (hook id, outputs that must be final before the hook, inputs the parent provides at the hook).
_D = vgen.D
# parent-port layout facts derived from the port spec (no configuration-specific numbers in this file)
def _spec_runs(side):
    '''{io_<group>: (byte offset, byte length)} of each contiguous run of ports.<side> fields sharing the io_<group>_ prefix'''
    d = json.load(open(WS + '/traces/specs/BoomCore.ports.json')); r = {}; o = 0
    for x in d[side]:
        g = x['name'].split('_')[1] if x['name'].startswith('io_') else x['name']
        n = 8 * ((x['width'] + 63) // 64)
        if g in r: assert r[g][0] + r[g][1] == o, ('non-contiguous port group', side, g); r[g] = (r[g][0], r[g][1] + n)
        else: r[g] = (o, n)
        o += n
    return r
_SPEC_NAMES = set(x['name'] for s_ in ('inputs', 'outputs') for x in json.load(open(WS + '/traces/specs/BoomCore.ports.json'))[s_])
_N_CLR_BSY = len([n for n in _SPEC_NAMES if re.match(r'^io_lsu_clr_bsy_\d+_valid$', n)])
def _dis_outs(w): return ['io_lsu_dis_uops_valid_early_%d' % w, 'io_lsu_dis_uops_%d_valid' % w] + \
    ['io_lsu_dis_uops_%d_bits_%s' % (w, f) for f in ('uses_ldq', 'uses_stq', 'exception')]
PARENT_HOOKS = [(w, sum((_dis_outs(v) for v in range(w + 1)), []),
                 ['io_lsu_ldq_full_%d' % (w + 1), 'io_lsu_stq_full_%d' % (w + 1), 'io_lsu_dis_ldq_idx_%d' % (w + 1), 'io_lsu_dis_stq_idx_%d' % (w + 1)])
                for w in range(_D - 1)] + \
               [(_D - 1, ['io_lsu_exe_0_req_valid', 'io_lsu_exe_0_req_bits_uop_ctrl_is_load', 'io_lsu_exe_0_req_bits_uop_ctrl_is_sta', 'io_lsu_exe_0_req_bits_uop_ctrl_is_std', 'io_lsu_exe_0_req_bits_sfence_valid'],
                 ['io_lsu_fp_stdata_ready'])] + \
               [(_D, ['io_lsu_brupdate_b1_resolve_mask', 'io_lsu_brupdate_b1_mispredict_mask', 'io_lsu_exception'],
                 ['io_lsu_clr_bsy_%d_valid' % k for k in range(_N_CLR_BSY)] + ['io_lsu_lxcpt_valid', 'io_lsu_ld_miss', 'io_lsu_perf_stldForwardSuccess'])]
# hook _D (4): the LSU outputs that are functions of this cycle's branch-kill mask / exception (clr_bsy, lxcpt, ld_miss,
# stldForwardSuccess) are refreshed by the owner once io_lsu_brupdate_b1_mispredict_mask (block 0) and io_lsu_exception
# (a register) are written; every read of them is placed after the hook (modules/tile/model.hh kid_hook, LSU eval_partial 12).
KIDS_BUNDLE = [i for _, i in vgen.KIDS]
# One guard per HPM counter (iteration 60): a counter's event cone (its three mask / hit wires) is zero whenever its own
# eventSel is zero, and the programs enable 2 of the 16 counters, so 14 cones are skipped per cycle (the single guard over
# all 16 selectors of earlier turns ran every cone whenever any counter was enabled; measured 215 tsc/cycle).
ZERO_GUARDS = [('hpm%d' % _i, r'^_csr_io_counters_%d_eventSel$' % _i) for _i in range(vgen.PARAMS['nPerfCounters'])]
# Forwarded output ranges: the parent outputs whose bytes [off, off+len) of ports.out are, in the tile, copied unchanged
# into one sibling's input struct (modules/tile/wiring_sched.inc feed_<sib>_core: one block move each).  The glue writes
# them through fwd_[k] (a word pointer) instead of into ports.out: the owner points fwd_[k] at the sibling's input fields
# (modules/tile/wiring_sched.inc fwd_setup, which static_asserts both layouts against this table), so the sibling reads the
# core's outputs where the glue stored them and the tile's copy disappears; without an owner (fwd_default) fwd_[k] points
# at ports.out itself and the glue behaves as before.  ports.out's forwarded fields are refreshed from the forward targets
# by fwd_pre_snapshot() before the node is snapshotted (kernel/check.hh), so the trace record is unchanged.
_OUT_RUNS = _spec_runs('outputs'); _IN_RUNS = _spec_runs('inputs')
FORWARD = [(sib, ) + _OUT_RUNS[g] for sib, g in (('frontend', 'ifu'), ('ptw', 'ptw'), ('lsu', 'lsu'))]
# Aliased parent-input ranges (iteration 49, the consumer side of modules/tile/gen/split_wiring.py ALIAS): the bytes
# [off, off+len) of ports.in that the tile copied from one sibling's outputs (feed_core_<sib>: one block move) are read
# through in_src_[k] instead of ports.in: the owner points in_src_[k] (alias_in_<sib>) at the sibling's output struct
# shifted so that ports.in's own offsets land on the sibling's output words, and its copy disappears.  Every read of the
# range in the generated code (gen_eval references, hooked locals, block moves into kids, gen_latch reads) is rewritten
# textually to the alias (see the end of main()); without an owner (in_alias_default) in_src_[k] is &ports.in and the glue
# behaves as before.  Exact: the frontend is evaluated once per cycle, before the core, and not again (tile eval_pass),
# so the words hold the fed values at every core read; nothing writes ports.in's range any more (the check build's tile
# keeps the copy for its records / compares; fwd_pre_snapshot refreshes the range before a record is packed).
# ('lsu', ...): the LSU's core-facing outputs.  Exact: the core's r1 evaluation reads them after the LSU's partial 10, the
# hooked inputs (PARENT_HOOKS) are re-read after their hook (the LSU's partials 0-3 / 12 write them; everything else those
# partials write is a state-only word with the value partial 10 already wrote), gen_latch reads them after the LSU's full
# evaluation; in every case the word read holds the value the tile's copy (feed_core_lsu / kid_hook feedback) stored.
IN_ALIAS = [(sib, ) + _IN_RUNS[g] for sib, g in (('frontend', 'ifu'), ('lsu', 'lsu'))]
ZERO_GUARD_MIN = 3   # smallest cone (nodes in one block) worth a guard
# Valid-gated stores (dispatch payloads).  A consumer listed here reads lane w's payload fields only when the lane's valid
# input is 1 (a property of the consumer model: IssueUnitCollapsing dis_uop()/build_dis() under DVALID, FpPipeline
# disUop() under *D.valid, RobModel ENQF under enq[w], LSUModel dis_uop() under dis_ld_val/dis_st_val), so the stores of
# those fields are emitted under `if (valid)`: in most cycles most lanes of each consumer are idle and the ~1.4 KB of
# copies per consumer per cycle are skipped.  Exact for the consumer by the property above (the lane keeps an older
# payload it never reads); for the trace record the check build stores the skipped values into a shadow struct and the
# record overlays (fixup_<kid> through LeafNode::in_fixup, fixup_out in pre_snapshot, fixup_fwd for the forwarded LSU
# lanes through the tile) write them into the record copy, so every module's record is the RTL's while the models run on
# exactly the inputs the timed build (which has no shadows) gives them.  Fields matching GATE_EXCLUDE are always stored
# (the LSU's dispatch partials read uses_ldq / uses_stq / exception of every lane regardless of valid).
GATED = [   # (kid instance or 'ports' for parent outputs, lane field regex (group 1 = lane), guard field (lane substituted))
    ('int_issue_unit', r'^io_dis_uops_(\d+)_bits_', 'io_dis_uops_%s_valid'),
    ('mem_issue_unit', r'^io_dis_uops_(\d+)_bits_', 'io_dis_uops_%s_valid'),
    ('FpPipeline', r'^io_dis_uops_(\d+)_bits_', 'io_dis_uops_%s_valid'),
    ('rob', r'^io_enq_uops_(\d+)_', 'io_enq_valids_%s'),
    ('ports', r'^io_lsu_dis_uops_(\d+)_bits_', 'io_lsu_dis_uops_%s_valid'),
]
GATE_EXCLUDE = r'_(exception|uses_ldq|uses_stq)$'
# Shared dispatch image (iteration 50, DIS_SHARE).  The dispatched MicroOp of lane w is stored by the glue in ONE place: the
# parent-output lane io_lsu_dis_uops_<w>_bits_* (the full MicroOp, one word per field in spec order: kernel/uop_image.hh
# UopImage, whose layout fixup_setup static_asserts against BoomCorePorts), written through fwd_[k] into the LSU's input
# struct when the tile forwards the range (modules/tile/wiring_sched.inc fwd_setup), else into ports.out.  The other
# dispatch consumers listed below (int/mem issue units, FpPipeline, ROB) read their lane through a pointer to that image
# (model.alias_dis(w, &fwd_[k], word offset), set by fixup_setup) instead of receiving a copy: the timed build emits none of
# their lane stores; the check build keeps them (under #ifndef BOOMCPP_TRUST_SCHEDULE) exactly as before, so every record
# is unchanged, while the models read the image in both builds.  Exact: (1) every consumer lane field is verified (below)
# to be the same value as the image lane's field: both stores' expressions expand to the same canonical form over kid
# outputs, parent inputs and registers, and the two spec widths are equal, so the same masking applies; (2) the image lane
# is stored under the OR of every consumer's lane valid (the LSU's own, plus the issue units', FpPipeline's and the ROB's),
# so whenever a consumer reads its lane (only under its own valid: the GATED property) the words hold this cycle's values;
# the three GATE_EXCLUDE fields are stored unconditionally; (3) the consumers read the lane in latch() only (EVAL_INS), after
# the glue's pass stored it, and nothing writes the image words between that store and the consumers' latches (the LSU's
# evaluate/partials/latch never write its inputs; the next write is the next cycle's pass); (4) writing the LSU's words more
# often is unobservable (the LSU reads them only under its own valid, and in the check build the record overlay fixup_fwd
# uses the same union flag g_ports_<w>, so the record's lane is the RTL's in both cases).
DIS_SHARE = [('int_issue_unit', r'^io_dis_uops_(\d+)_bits_(\w+)$', 'io_dis_uops_%s_valid'),
             ('mem_issue_unit', r'^io_dis_uops_(\d+)_bits_(\w+)$', 'io_dis_uops_%s_valid'),
             ('FpPipeline', r'^io_dis_uops_(\d+)_bits_(\w+)$', 'io_dis_uops_%s_valid'),
             ('rob', r'^io_enq_uops_(\d+)_(\w+)$', 'io_enq_valids_%s')]
DIS_SHARE_SRC = (r'^io_lsu_dis_uops_(\d+)_bits_(\w+)$', 'io_lsu_dis_uops_%s_valid')   # the image lane (parent outputs)
# Register-output aliasing: a parent output that is a plain copy of a glue register (`assign io_x = r;`) is stored by
# gen_latch straight into ports.out.io_x (the register's storage IS the output field) instead of being copied there by
# every evaluation (see the alias table built in main()).
REG_OUT_ALIAS = True
# Latch-needed wires that are plain kid-output / group-output reads are read by gen_latch from their source instead of
# being copied out to a member at the end of every pass (see the emission code).
LATCH_DIRECT_READS = True
# Recomputing the remaining copy-outs' small cones in gen_latch instead (LATCH_RECOMPUTE) was measured 1-2% SLOWER on
# tb_filterbank / em_xgboost (paired no-reprofile A/B, iteration 46): the cone's reloads of kid outputs and registers
# cost more than the store + load they replace.  Left available, off.
# Store placement (iteration 48).  STORE_ASAP: a kid input no slot needs (latch-only) and a parent output no hook needs are
# stored in the first block where their sources are final instead of at the end of the pass, so the wires feeding them are
# consumed where they are computed instead of staying live (spilled) across the kids' evaluations.  Exact: the kid's
# evaluate() and partials do not read a latch-only input (EVAL_INS / LATCH_ONLY_INS / PARTIALS, the same tables that make the
# single pass sound), nothing in the pass reads a parent output back, and the same value is stored (the sources are final).
# BLOCK_DFS_ORDER: within a block the statements are emitted sink by sink (each store preceded by its not-yet-emitted
# cone), a topological order of the same DAG: every statement is a pure function of values final before it (no kid is
# evaluated inside a block, stores go to distinct fields), so the order of independent statements changes no value.
STORE_ASAP = True
BLOCK_DFS_ORDER = True
# Kid-to-kid output forwarding (iteration 48).  For each (producer, consumer) pair, every consumer input that is a plain copy
# (through alias wires) of a producer output is not stored by the glue: the owner (fixup_setup) hands the producer a
# (producer output word, consumer input word) pair (model.fwd_out), and the producer writes that output straight into
# the consumer's input word (the issue units drive their issue uops through per-field pointer tables).  The glue's own
# reads of the forwarded output read the consumer's word (the producer's own word is no longer written).  Exact: the
# producer writes the word at its slot, the same time and value as its own output word before; the consumer read the
# copy only at its slot (after the producer's) and in its latch, and the consumer's evaluate() never writes its inputs;
# nothing else stores the field (single writer by construction); the producer's latch does not write its outputs; the
# kids' latch order (modules.yaml) latches the producer before the consumer, which does not matter since neither writes the
# word in latch.  Record: the producer's pre_snapshot() (kernel/merged.hh LeafNode::snapshot) copies the forwarded words
# back into its ports.out before packing, so both modules' trace records are unchanged.
KID_FORWARD = [('int_issue_unit', 'iregister_read'), ('mem_issue_unit', 'iregister_read')] + [('iregister_read', x) for x in _EXE]
DEAD_REGS = True   # drop the updates of registers nothing reads (see gen_latch)
# --standalone: glue for the composite test driver (children are replay stubs that only fill their own ports.out):
# no producer->consumer forwarding, no valid-gated / shared dispatch stores, so every kid input is stored by the glue.
STANDALONE = '--standalone' in sys.argv
if STANDALONE: KID_FORWARD = []; GATED = []; DIS_SHARE = []
LATCH_RECOMPUTE = False; LATCH_RECOMPUTE_MAX = 12   # recompute a copy-out wire in gen_latch when its cone has at most this many nodes

def main():
    order_kids = DEFAULT_ORDER
    args = sys.argv[1:]
    stats = False; timing = False; out_path = OUT; timing_fine = 0; copy_report = False
    while args:
        if args[0] == '--order': order_kids = args[1].split(','); args = args[2:]
        elif args[0] == '--stats': stats = True; args = args[1:]   # debug build: count mismatches per checked read, print at exit
        elif args[0] == '--timing': timing = True; args = args[1:]   # BOOMCPP_TIMING builds: rdtsc per block / slot into iter_stats (diagnostic)
        elif args[0] == '--timing-fine': timing = True; timing_fine = int(args[1]); args = args[2:]
        elif args[0] == '--out': out_path = args[1]; args = args[2:]
        elif args[0] == '--standalone': args = args[1:]   # handled at import (STANDALONE)
        elif args[0] == '--copy-report': copy_report = True; args = args[1:]
        else: raise SystemExit('usage: vgen_sched.py [--order a,b,...] [--stats]')
    slots = order_kids; NK = len(slots)
    def split_slot(s):
        k, _, p = s.partition(':'); return k, (int(p) if p else None)
    kid_of = [split_slot(s)[0] for s in slots]; part_of = [split_slot(s)[1] for s in slots]
    kids_unique = list(dict.fromkeys(kid_of))
    assert sorted(kids_unique) == sorted(KIDS_BUNDLE), order_kids
    full_slot = {}
    for b in range(NK):
        if part_of[b] is None:
            assert kid_of[b] not in full_slot, 'kid %s has two full slots' % kid_of[b]
            full_slot[kid_of[b]] = b
    assert set(full_slot) == set(kids_unique), 'every kid needs exactly one full slot'
    part_slots = defaultdict(list)   # kid -> [(slot, N)]
    for b in range(NK):
        if part_of[b] is not None:
            assert (kid_of[b], part_of[b]) in PARTIALS, 'undeclared partial ' + slots[b]
            part_slots[kid_of[b]].append((b, part_of[b]))
    for (k, n) in PARTIALS: assert any(bn == n for _, bn in part_slots[k]), 'partial %s:%d not in the slot list' % (k, n)
    kslots_all = {k: [b for b in range(NK) if kid_of[b] == k] for k in kids_unique}
    assert not (set(EVAL_INS) & set(LATCH_ONLY_INS))
    def evaluate_reads(k, p):
        if k in EVAL_INS: return re.search(EVAL_INS[k], p) is not None
        if k in LATCH_ONLY_INS: return re.search(LATCH_ONLY_INS[k], p) is None
        return True
    def required_slots(k, p):   # slots at which input p of kid k must be final
        r = [full_slot[k]] if evaluate_reads(k, p) else []
        for b, n in part_slots[k]:
            ins = PARTIALS[(k, n)][1]
            if ins is not None and re.search(ins, p): r.append(b)
        return r
    def fresh_slots(k, q):   # slots after which output q of kid k holds this cycle's value
        return [full_slot[k]] + [b for b, n in part_slots[k] if re.search(PARTIALS[(k, n)][0], q)]
    g, ident, gen_assign_rhs, deps_of, swidth, ctype = vgen.g, vgen.ident, vgen.gen_assign_rhs, vgen.deps_of, vgen.swidth, vgen.ctype
    WIDTH, KIND, DRIVEN = vgen.WIDTH, vgen.KIND, vgen.DRIVEN
    text = vgen.preprocess(open(SV).read())
    vgen.parse_module(text)
    instances, assigns, always_stmts = vgen.instances, vgen.assigns, vgen.always_stmts
    # ---- register-output aliasing (REG_OUT_ALIAS): a parent output driven by `assign io_x = r;` with r a glue register is
    # not copied into ports.out.io_x by gen_eval; the register's storage IS the field ports.out.io_x (ident(r) renders as
    # ports.out.io_x everywhere, the register member is not declared, the output store statement is dropped).  Exact:
    # gen_latch is the only writer of the field and runs after every reader of the cycle (the kids' and siblings' evaluations,
    # the owner's copies of the field, the snapshot), so during a pass the field holds the register's pre-edge value, which
    # is exactly the value the dropped copy stored there.  Excluded: outputs inside a FORWARD range (their words live in a
    # sibling's input struct that the sibling's latch reads after the core's latch), u128 fields, and all but the first
    # output of a register that drives several.
    _ospec = json.load(open(WS + '/traces/specs/BoomCore.ports.json'))
    _ooff = {}; _oo = 0
    for x in _ospec['outputs']: _ooff[x['name']] = 8 * _oo; _oo += (x['width'] + 63) // 64
    def _fwd_hit(off): return any(o_ <= off < o_ + l for _, o_, l in FORWARD)
    reg_alias = {}   # register name -> output name
    alias_out = set()
    if REG_OUT_ALIAS:
        for name, e in assigns:
            if KIND.get(name) == 'out' and e[0] == 'id' and KIND.get(e[1]) == 'reg' and WIDTH[name] <= 64 and WIDTH[e[1]] <= 64 \
               and name in _ooff and not _fwd_hit(_ooff[name]) and e[1] not in reg_alias:
                reg_alias[e[1]] = name; alias_out.add(name)
    _ident0 = vgen.ident
    def ident(n): return ('ports.out.' + reg_alias[n]) if n in reg_alias else _ident0(n)
    vgen.ident = ident   # vgen.g() / gen_assign_rhs() look ident up in vgen's globals at call time
    print('register-output aliases: %d outputs stored by gen_latch directly (REG_OUT_ALIAS)' % len(reg_alias), file=sys.stderr)
    specs = {}
    for mod, inst, conns in instances:
        if mod in vgen.TAPPED:
            d = json.load(open(WS + '/traces/specs/%s.ports.json' % mod))
            specs[inst] = ({x['name']: x['width'] for x in d['inputs']}, {x['name']: x['width'] for x in d['outputs']})
    # node: dict(defs, deps, code, rk=kid read or None, wk=kid written or None, out=bool)
    nodes = []
    def add(defs, deps, code, rk=None, wk=None, out=False, expr=None):
        nodes.append(dict(defs=set(defs), deps=set(deps), code=code, rk=rk, wk=wk, out=out, expr=expr))
    for name, e in assigns:
        add({name}, deps_of(e, set()), '%s = %s;' % (ident(name), gen_assign_rhs(e, WIDTH[name])), expr=e)
    unt_structs = []; latch_calls = []; unt_insts = []
    for mod, inst, conns in instances:
        if mod in vgen.TAPPED:
            assert inst in full_slot, inst
            ins, outs = specs[inst]
            seen = set()
            for port, e in conns:
                if port in ins:
                    seen.add(port)
                    w = ins[port]; rhs = gen_assign_rhs(e, w)
                    code = ('set_arr(kids.%s.in.%s, %s);' if w > 64 else 'kids.%s.in.%s = %s;') % (inst, port, rhs)
                    add({'kidin:%s.%s' % (inst, port)}, deps_of(e, set()), code, wk=inst)
                    nodes[-1]['port'] = port; nodes[-1]['kexpr'] = e   # (kexpr: the stored expression, DIS_SHARE)
                elif port in outs:
                    assert e[0] == 'id', (inst, port, e)
                    w = outs[port]; name = e[1]
                    code = ('%s = get_arr(kids.%s.out.%s);' if w > 64 else '%s = kids.%s.out.%s;') % (ident(name), inst, port)
                    if WIDTH[name] != w: print('WARN width', inst, port, WIDTH[name], w, file=sys.stderr)
                    add({name}, set(), code, rk=inst); DRIVEN.add(name)
                    nodes[-1]['fresh_expr'] = ('get_arr(kids.%s.out.%s)' if w > 64 else 'kids.%s.out.%s') % (inst, port)
                    nodes[-1]['var'] = ident(name); nodes[-1]['port'] = port
                elif port != 'clock':
                    print('WARN: kid port not in spec', inst, port, file=sys.stderr)
            for port in ins:
                if port not in seen: print('WARN: kid input unconnected', inst, port, file=sys.stderr)
        else:
            ins = []; outs = []
            for port, e in conns:
                if port in ('clock', 'io_ungated_clock'): continue
                if e[0] == 'id' and e[1] not in DRIVEN and KIND.get(e[1]) in ('wire', 'out'):
                    outs.append((port, e[1]))
                else:
                    ins.append((port, e))
            if mod == 'BasicDispatcher':
                # The dispatcher's io_dis_uops_<q>_<w>_bits_* outputs are plain copies of io_ren_uops_<w>_bits_* (the RTL
                # does io.dis_uops(q)(w).bits := io.ren_uops(w).bits; only valid/ready depend on the dispatcher logic).
                # Emit them as glue wires driven directly by the ren uop expressions instead of routing every field
                # through the dispatcher's In/Out structs.  Only the inputs the hand-written DispatcherModel reads stay in its IO.
                ren = dict(ins)
                ins = [(p, e) for p, e in ins if not (re.match(r'io_ren_uops_\d+_bits_', p) and not p.endswith('_bits_iq_type'))]
                outs_kept = []
                for port, n in outs:
                    m = re.match(r'io_dis_uops_(\d+)_(\d+)_bits_(\w+)', port)
                    if not m: outs_kept.append((port, n)); continue
                    src = 'io_ren_uops_%s_bits_%s' % (m.group(2), m.group(3))
                    if src in ren:
                        e = ren[src]
                        if swidth(e) != WIDTH[n]: print('WARN dispatcher width', port, swidth(e), WIDTH[n], file=sys.stderr)
                        add({n}, deps_of(e, set()), '%s = %s;' % (ident(n), gen_assign_rhs(e, WIDTH[n])), expr=e)
                    else:
                        add({n}, set(), '%s = 0;' % ident(n), expr=('num', 0, WIDTH[n]))
                    DRIVEN.add(n)
                outs = outs_kept
            sname = 'U_%s_IO' % mod
            unt_insts.append((mod, inst))
            lines = ['struct %s {' % sname, '  struct In {']
            for port, e in ins: lines.append('    %s %s;  // %d' % (ctype(swidth(e)), port, swidth(e)))
            lines.append('  } in{};'); lines.append('  struct Out {')
            for port, n in outs: lines.append('    %s %s;  // %d' % (ctype(WIDTH[n]), port, WIDTH[n]))
            lines.append('  } out{};')
            inn = {p for p, _ in ins}
            if mod.startswith('Arbiter'):
                lines.append('  void mux_bits(int sel) {')
                for port, n in outs:
                    m = re.match(r'io_out_bits(\w*)', port)
                    if m:
                        nin = 3 if mod.startswith('Arbiter3') else 2
                        for i in range(nin):
                            src = 'io_in_%d_bits%s' % (i, m.group(1))
                            lines.append('    if (sel == %d) out.%s = %s;' % (i, port, ('in.' + src) if src in inn else '0'))
                lines.append('  }')
            # lane tables: member pointers for every port family io_x_<i>[_<j>]_y (indices replaced by N), so the
            # hand-written models loop over lanes: in.*IN_io_is_branch_N[w]
            for side, plist, sn in (('in', [p for p, e in ins if swidth(e) <= 64], 'In'), ('out', [p for p, n in outs if WIDTH[n] <= 64], 'Out')):
                fams = defaultdict(dict)
                for p in plist:
                    idx = tuple(int(x) for x in re.findall(r'_(\d+)(?=_|$)', p))
                    if idx: fams[re.sub(r'_(\d+)(?=_|$)', '_N', p)][idx] = p
                for f, m in fams.items():
                    nd = len(next(iter(m)))
                    if len(m) < 2 or any(len(k) != nd for k in m) or nd > 2: continue
                    dims = [max(k[d] for k in m) + 1 for d in range(nd)]
                    if len(m) != (dims[0] * (dims[1] if nd == 2 else 1)): continue
                    if nd == 1: init = ', '.join('&%s::%s' % (sn, m[(i,)]) for i in range(dims[0]))
                    else: init = ', '.join('{' + ', '.join('&%s::%s' % (sn, m[(i, j)]) for j in range(dims[1])) + '}' for i in range(dims[0]))
                    lines.append('  static constexpr uint64_t %s::* %s_%s%s = {%s};' % (sn, side.upper(), f, ''.join('[%d]' % d for d in dims), init))
            lines.append('};')
            lines.append('using U_%s_IO = %s;' % (inst, sname))
            unt_structs.append('\n'.join(lines))
            for port, e in ins:
                add({'uin:%s.%s' % (inst, port)}, deps_of(e, set()), 'u_%s.io.in.%s = %s;' % (inst, port, gen_assign_rhs(e, swidth(e))))
            outs_left = dict(outs)
            for gname, gdeps in vgen.UNTAPPED_GROUPS[inst]:
                if gdeps is None: gd = {'uin:%s.%s' % (inst, p) for p, _ in ins}
                else: gd = {'uin:%s.%s' % (inst, p) for p in gdeps if any(p == q for q, _ in ins)}
                gouts = vgen.GROUP_OUTS.get((inst, gname))
                if gouts is None: gouts = list(outs_left.keys())
                elif hasattr(gouts, 'match'): gouts = [p for p in outs_left if gouts.match(p)]
                code = ['u_%s.%s();' % (inst, gname)]; defs = set()
                for port in gouts:
                    n = outs_left.pop(port)
                    code.append('%s = u_%s.io.out.%s;' % (ident(n), inst, port))
                    defs.add(n); DRIVEN.add(n)
                add(defs | {'ugrp:%s.%s' % (inst, gname)}, gd, ' '.join(code))
            latch_calls.append('u_%s.latch();' % inst)
    for name, k in KIND.items():
        if k == 'out':
            w = WIDTH[name]
            if name in alias_out: add({'pout:' + name}, {name}, '// ports.out.%s: the register itself (REG_OUT_ALIAS, stored by gen_latch)' % name, out=True, expr=('id', name)); continue
            add({'pout:' + name}, {name}, ('set_arr(ports.out.%s, %s);' if w > 64 else 'ports.out.%s = %s;') % (name, ident(name)), out=True, expr=('id', name))
    # PARENT HOOKS: inputs of this module that the parent can provide mid-pass once a given set of this module's
    # outputs is final.  The hook node depends on the output writes it needs (placed before it) and defines the inputs
    # (every read of them is placed after it).
    hooked_ins = set()
    for hid, outs_needed, ins_defined in PARENT_HOOKS:
        for x in outs_needed: assert KIND.get(x) == 'out', x
        for x in ins_defined: assert KIND.get(x) == 'in' and WIDTH[x] <= 64, x
        code = 'self.template hook<%d>(nd); ' % hid + ' '.join('%s = ports.in.%s;' % (ident(x), x) for x in ins_defined)
        add(set(ins_defined) | {'phook:%d' % hid}, {'pout:' + x for x in outs_needed}, code)
        hooked_ins |= set(ins_defined)
    # ---- valid-gated stores (GATED): mark the nodes and make each depend on its lane's guard (stored before it)
    gated = {}; gated_fields = defaultdict(list)   # node -> (target, lane, guard expr, guard def); (target, lane) -> [fields]
    for i, n in enumerate(nodes):
        if n['wk'] is not None: tgt, port = n['wk'], n['port']
        elif n['out']: tgt, port = 'ports', n['expr'][1]
        else: continue
        for gk, rx, gt in GATED:
            if gk != tgt: continue
            m = re.match(rx, port)
            if not m or re.search(GATE_EXCLUDE, port): continue
            w = m.group(1); guard = gt % w
            if tgt == 'ports':
                assert KIND.get(guard) == 'out', guard
                gdefs, gexprs = {guard}, [ident(guard)]   # the wire feeding the guard output (ports.out itself may be forwarded)
                if DIS_SHARE and re.match(DIS_SHARE_SRC[0], port):   # the shared image lane: stored when ANY consumer's lane is valid
                    for C, _, cg in DIS_SHARE: gdefs.add('kidin:%s.%s' % (C, cg % w)); gexprs.append('kids.%s.in.%s' % (C, cg % w))
            else:
                gdefs, gexprs = {'kidin:%s.%s' % (tgt, guard)}, ['kids.%s.in.%s' % (tgt, guard)]
            gexpr = gexprs[0] if len(gexprs) == 1 else '(' + ' | '.join(gexprs) + ')'
            n['deps'] |= gdefs; gated[i] = (tgt, w, gexpr, gdefs); gated_fields[(tgt, w)].append(port)
            break
    definer = {}
    for i, n in enumerate(nodes):
        for d in n['defs']:
            assert d not in definer, d
            definer[d] = i
    for i, (tgt, w, gexpr, gdefs) in gated.items():
        for gdef in gdefs: assert gdef in definer, ('gated store: guard not driven', gdef, nodes[i]['code'])
    sources = {n for n, k in KIND.items() if k in ('in', 'reg')}
    indeg = [0] * len(nodes); users = defaultdict(list)
    for i, n in enumerate(nodes):
        for d in n['deps']:
            if d in definer: indeg[i] += 1; users[definer[d]].append(i)
            elif d not in sources: print('WARN: undriven', d, file=sys.stderr)
    order = []
    ready = [i for i in range(len(nodes)) if indeg[i] == 0]
    ready.reverse()
    while ready:
        i = ready.pop(); order.append(i)
        for u in users[i]:
            indeg[u] -= 1
            if indeg[u] == 0: ready.append(u)
    assert len(order) == len(nodes), 'cycle in glue DAG'
    # placement: block b (0..NK) runs before slot b (b < NK); block NK runs after all slots.
    # E = as early as possible (a read of kid output q counts as available after the first slot that makes q fresh);
    # used only to decide whether a kid-input writer can be placed before the slot that needs it.
    E = [0] * len(nodes)
    for i in order:
        n = nodes[i]; e = 0
        for d in n['deps']:
            if d in definer: e = max(e, E[definer[d]])
        if n['rk'] is not None: e = min(fresh_slots(n['rk'], n['port'])) + 1
        E[i] = e
    # E2 = like E but a kid output counts as available only after the kid's FULL slot (no partial-fresh reads): the block
    # STORE_ASAP places a store at, so that it never pulls a read into the checked region (the single-pass argument and the
    # checked-read set stay the parent's, and merge_block's source-constancy rule still sees the reads after the full slot).
    E2 = [0] * len(nodes)
    for i in order:
        n = nodes[i]; e = 0
        for d in n['deps']:
            if d in definer: e = max(e, E2[definer[d]])
        if n['rk'] is not None: e = full_slot[n['rk']] + 1
        E2[i] = e
    # L = as late as possible: L = min(L(users)); kid-input writers: the earliest slot that needs the input final (its
    # full slot if evaluate() reads it, a partial that reads it), else (latch-only) the end of the pass; parent outputs: NK.
    L = [NK] * len(nodes); gaps = []; n_asap = 0
    # plain copies (a store whose value is, through alias wires, a kid-output read or a parent input) stay as late as
    # possible: they are block-move candidates (merge_block) and hold no computed value live; only computed stores move
    _plain = {}
    def is_plain(i):
        if i in _plain: return _plain[i]
        e = nodes[i]['expr'] if nodes[i]['expr'] is not None else None
        r = False
        if nodes[i]['rk'] is not None: r = True
        elif e is not None and e[0] == 'id':
            x = e[1]
            if KIND.get(x) == 'in': r = True
            elif x in definer: r = is_plain(definer[x])
        _plain[i] = r; return r
    for i, n in enumerate(nodes):   # kid-input stores carry no expr: derive from the single dep
        if n['wk'] is not None and n['expr'] is None:
            ds = [d for d in n['deps'] if (d in definer or KIND.get(d) == 'in') and not (i in gated and d in gated[i][3])]   # (not the GATED guard)
            m_ = re.match(r'kids\.\w+\.in\.\w+ = (v_\w+);$', n['code'])
            if m_ and len(ds) == 1: _plain[i] = (KIND.get(ds[0]) == 'in') or (ds[0] in definer and is_plain(definer[ds[0]]))
            else: _plain[i] = False
    for i in reversed(order):
        n = nodes[i]
        l = NK
        for u in users[i]: l = min(l, L[u])
        if n['wk'] is not None:
            req = required_slots(n['wk'], n['port'])
            if req:
                lim = min(req)
                if E[i] > lim: gaps.append('%s.%s needed at slot %d (%s) but computable only from block %d' % (n['wk'], n['port'], lim, slots[lim], E[i]))
                l = min(l, lim)
            elif STORE_ASAP and not is_plain(i): l = min(l, E2[i]); n_asap += 1   # latch-only kid input: stored where its sources are first final (STORE_ASAP)
        elif n['out'] and STORE_ASAP and not n['code'].startswith('//') and not is_plain(i): l = min(l, E2[i]); n_asap += 1   # parent output (STORE_ASAP)
        L[i] = l
    print('STORE_ASAP: %d latch-only kid-input / parent-output stores placed at their earliest block' % n_asap, file=sys.stderr)
    if gaps:
        print('SCHEDULE GAPS (kid inputs written after the slot that needs them):', file=sys.stderr)
        for s in gaps[:40]: print('   ', s, file=sys.stderr)
        raise SystemExit('vgen_sched.py: %d schedule gaps' % len(gaps))
    blocks = [[] for _ in range(NK + 1)]
    for i in order: blocks[L[i]].append(i)
    if BLOCK_DFS_ORDER:
        for b in range(NK + 1):
            inb = set(blocks[b]); done = set(); out_ = []
            def emit_dfs(i):
                if i in done: return
                done.add(i)
                for d in sorted(nodes[i]['deps'], key=lambda d_: (definer.get(d_, -1), d_)):   # sorted: a deterministic emission order (stable PGO function checksums)
                    j = definer.get(d)
                    if j is not None and j in inb and j not in done: emit_dfs(j)
                out_.append(i)
            sinks = [i for i in blocks[b] if not any(u in inb for u in users[i])]
            for i in sinks: emit_dfs(i)
            for i in blocks[b]: emit_dfs(i)
            assert len(out_) == len(blocks[b]) and set(out_) == inb
            blocks[b] = out_
    for i, (tgt, w, gexpr, gdefs) in gated.items():
        assert not users[i] and (nodes[i]['out'] or not required_slots(nodes[i]['wk'], nodes[i]['port'])), ('gated store must be latch-only with no readers in the pass', nodes[i]['code'])
    # ---- kid-to-kid forwarding (KID_FORWARD): plain copies producer.out.Y -> consumer.in.X become producer-side writes
    fwd_map = {}; fwd_drop = set(); fwd_text = {}
    def root_read(i):   # the kid-output read node a plain copy chain (kids.C.in.X = v; v = v'; ...; v' = kids.P.out.Y;) starts from
        n = nodes[i]
        if n['wk'] is None or not re.match(r'kids\.\w+\.in\.\w+ = (v_\w+);$', n['code']): return None
        ds = [d for d in n['deps'] if not (i in gated and d in gated[i][3])]
        if len(ds) != 1 or ds[0] not in definer: return None
        j = definer[ds[0]]
        while nodes[j]['rk'] is None:
            e = nodes[j]['expr']
            if e is None or e[0] != 'id' or e[1] not in definer or nodes[j]['wk'] is not None or nodes[j]['out']: return None
            j = definer[e[1]]
        return j
    for P, C in KID_FORWARD:
        assert P in full_slot and C in full_slot, ('KID_FORWARD: unknown kid', P, C)
        for i, n in enumerate(nodes):
            if n['wk'] != C or i in gated: continue
            j = root_read(i)
            if j is None or nodes[j]['rk'] != P: continue
            Y, X = nodes[j]['port'], n['port']
            assert L[j] > min(fresh_slots(P, Y)) and L[i] >= L[j], (P, Y, C, X)   # the read is fresh (or partial-fresh: checked) where it is placed
            if (P, Y) in fwd_map: continue   # a producer word forwarded once; other copies of it stay copies (read from the forward target)
            fwd_map[(P, Y)] = (C, X); fwd_drop.add(i); fwd_text['kids.%s.out.%s' % (P, Y)] = 'kids.%s.in.%s' % (C, X)
    if fwd_map:
        fwd_rx = re.compile(r'kids\.(\w+)\.out\.(\w+)\b')
        def fwd_sub(t): return fwd_rx.sub(lambda m: fwd_text.get(m.group(0), m.group(0)), t)
        for n in nodes:   # the glue's reads of a forwarded output read the forward target
            if n['rk'] is not None and (n['rk'], n['port']) in fwd_map:
                n['code'] = fwd_sub(n['code'])
                if n.get('fresh_expr'): n['fresh_expr'] = fwd_sub(n['fresh_expr'])
    per_pc = defaultdict(int)
    for (P, Y), (C, X) in fwd_map.items(): per_pc[(P, C)] += 1
    print('KID_FORWARD: %d producer outputs written straight into consumer inputs (%s)' % (len(fwd_map), ', '.join('%s->%s %d' % (P, C, k) for (P, C), k in sorted(per_pc.items()))), file=sys.stderr)
    print('valid-gated stores: %d fields in %d (target, lane) groups' % (len(gated), len(gated_fields)), file=sys.stderr)
    # ---- shared dispatch image (DIS_SHARE): consumer lane stores that duplicate the image lane's stores
    share_drop = set(); dis_share_lanes = []   # node indices not emitted in the timed build; (consumer, lane) pairs aliased
    if DIS_SHARE:
        _canon_memo = {}
        def canon(e):   # the expression with every glue wire expanded to its defining expression (down to kid outputs, inputs, registers, group outputs)
            if e[0] == 'id':
                x = e[1]
                if x in _canon_memo: return _canon_memo[x]
                j = definer.get(x); r = e
                if j is not None and nodes[j]['rk'] is None and nodes[j]['expr'] is not None: r = canon(nodes[j]['expr'])
                _canon_memo[x] = r; return r
            return tuple((canon(c) if isinstance(c, tuple) else (tuple(canon(x) for x in c) if isinstance(c, list) else c)) for c in e)
        _out_w = {x['name']: x['width'] for x in _ospec['outputs']}
        src_rx = re.compile(DIS_SHARE_SRC[0]); src_store = {}   # (lane, field) -> (canonical value, gated?)
        for i, n in enumerate(nodes):
            if n['out'] and n['expr'] is not None:
                m = src_rx.match(n['expr'][1])
                if m: src_store[(m.group(1), m.group(2))] = (canon(n['expr']), i in gated, n['expr'][1])
        for C, rx, cg in DIS_SHARE:
            lanes = defaultdict(list)
            for i, n in enumerate(nodes):
                if n['wk'] == C and i not in fwd_drop:
                    m = re.match(rx, n['port'])
                    if m: lanes[m.group(1)].append((i, m.group(2)))
            assert lanes, ('DIS_SHARE: no lane fields', C)
            for w, lst in sorted(lanes.items()):
                assert ('kidin:%s.%s' % (C, cg % w)) in definer, ('DIS_SHARE: consumer valid not driven', C, w)
                bad = []
                for i, f in lst:
                    sv = src_store.get((w, f))
                    if sv is None: bad.append('%s: not in the image lane' % f); continue
                    if canon(nodes[i]['kexpr']) != sv[0]: bad.append('%s: a different value' % f); continue
                    if specs[C][0][nodes[i]['port']] != _out_w[sv[2]]: bad.append('%s: width differs' % f); continue
                    if sv[1] and i not in gated: bad.append('%s: image store gated, consumer store not' % f); continue
                if bad: raise SystemExit('DIS_SHARE %s lane %s: %s' % (C, w, '; '.join(bad[:8])))
                share_drop |= {i for i, _ in lst}; dis_share_lanes.append((C, w))
        print('DIS_SHARE: %d consumer-lane stores dropped from the timed build (%s read the shared dispatch image)' % (len(share_drop), ', '.join('%s %d lanes' % (C, sum(1 for c, _ in dis_share_lanes if c == C)) for C, _, _ in DIS_SHARE)), file=sys.stderr)
    if copy_report:   # ---- why does each surviving store still copy? (diagnostic, iteration 50)
        def plain_root(i):   # ('kid', P, Y) / ('in', name) / None for a plain-copy chain ending at node i's single source
            n = nodes[i]
            ds = [d for d in n['deps'] if not (i in gated and d in gated[i][3])]
            if n['expr'] is not None and n['expr'][0] == 'id': ds = [n['expr'][1]]
            if len(ds) != 1: return None
            x = ds[0]
            while True:
                if KIND.get(x) == 'in': return ('in', x)
                if x not in definer: return None
                j = definer[x]
                if nodes[j]['rk'] is not None: return ('kid', nodes[j]['rk'], nodes[j]['port'])
                e = nodes[j]['expr']
                if e is None or e[0] != 'id': return None
                x = e[1]
        fwd_producers = {(P, Y) for (P, Y) in fwd_map}
        rows = defaultdict(int); rows_detail = defaultdict(list)
        for i, n in enumerate(nodes):
            if i in fwd_drop: continue
            if n['wk'] is not None: tgt = n['wk']
            elif n['out'] and not n['code'].startswith('//'): tgt = 'ports'
            else: continue
            r = plain_root(i); gk = 'gated' if i in gated else 'always'
            if r is None: cat = 'computed'
            elif r[0] == 'in': cat = 'parent-in copy'
            else:
                P, Y = r[1], r[2]
                if (P, Y) in fwd_producers: cat = 'kid copy, fan-out of a forwarded word (%s)' % P
                elif any(P == a and tgt == b for a, b in KID_FORWARD): cat = 'kid copy, pair in KID_FORWARD but not forwarded (%s)' % P
                else: cat = 'kid copy from %s' % P
            key = (tgt, cat, gk); rows[key] += 1; rows_detail[key].append(n['port'] if n['wk'] is not None else n['expr'][1])
        print('COPY REPORT (surviving stores in gen_eval, per target):', file=sys.stderr)
        for key in sorted(rows, key=lambda k: (-rows[k], k)):
            print('  %5d  %-16s %-8s %s   e.g. %s' % (rows[key], key[0], key[2], key[1], ', '.join(rows_detail[key][:3])), file=sys.stderr)
    # reads of kid outputs: fresh (after the full slot), partial-fresh (after a declaring partial, before the full slot:
    # compared in the check build), or stale (STALE_OK only, compared in every build)
    checked = []; n_fresh = 0; n_pfresh = 0; stale_gaps = []
    for i, n in enumerate(nodes):
        if n['rk'] is None: continue
        k, q = n['rk'], n['port']
        if L[i] > full_slot[k]: n_fresh += 1; continue
        if any(L[i] > b for b in fresh_slots(k, q) if b != full_slot[k]): n_pfresh += 1; n['check'] = 'partial'; checked.append(i); continue
        if any(k == sk and re.search(rx, q) for sk, rx in STALE_OK): n['check'] = 'stale'; checked.append(i); continue
        stale_gaps.append('%s.%s read in block %d (full slot %d, partials %s)' % (k, q, L[i], full_slot[k], [b for b, _ in part_slots[k]]))
    if stale_gaps:
        print('SCHEDULE GAPS (kid outputs read before any slot that makes them fresh):', file=sys.stderr)
        for s in stale_gaps[:60]: print('   ', s, file=sys.stderr)
        raise SystemExit('vgen_sched.py: %d stale reads' % len(stale_gaps))
    print('kid output reads: %d fresh, %d after a declaring partial (checked in the check build), %d stale-ok' % (n_fresh, n_pfresh, sum(1 for i in checked if nodes[i]['check'] == 'stale')), file=sys.stderr)
    n_latch_only = sum(1 for n in nodes if n['wk'] is not None and not required_slots(n['wk'], n['port']))
    print('kid-input writes: %d latch-only (end of pass), %d before a slot' % (n_latch_only, sum(1 for n in nodes if n['wk'] is not None) - n_latch_only), file=sys.stderr)
    regs = [n for n, k in KIND.items() if k == 'reg']
    # ---- in-place register updates in gen_latch (notes.md, protocol rule 2): a register whose pre-edge value no statement
    # reads after a write of it on the same control path is updated directly (`if (c) v_r = d;`), with no n_r temporary
    # and no unconditional copy-back; reads in the writing statement's own right-hand side and in the conditions that
    # enclose the write are evaluated before the store, as in the RTL, and the two branches of an if/else are exclusive.
    # Every other register keeps the two-phase form (n_r computed from pre-edge values, copied back at the end).
    unsafe = set()
    def scan(st, written):   # returns the registers possibly written after st on this path
        if st[0] == 'block':
            for x in st[1]: written = scan(x, written)
            return written
        if st[0] == 'if':
            for d in deps_of(st[1], set()):
                if d in written: unsafe.add(d)
            wt = scan(st[2], set(written)); we = scan(st[3], set(written)) if st[3] is not None else set(written)
            return wt | we
        if st[0] == 'nb':
            for d in deps_of(st[2], set()):
                if d in written: unsafe.add(d)
            return written | {st[1]}
        raise ValueError(st)
    written_regs = set()
    for st in always_stmts: written_regs |= scan(st, set())
    # ---- dead registers (DEAD_REGS, iteration 63): a register that no wire, output, submodule connection, always-block
    # condition or other register's next state reads (only its own next-state expression, e.g. the debug_brs/jals/jalrs
    # commit statistics and the priv/large_0 copies whose only readers were printf/assert statements stripped from the
    # Verilog) influences nothing: no output word, no kid or submodule input, no live register.  Its updates are not
    # emitted (the member stays, holding its reset value).  Exact: the register's value is unobservable (outputs, state
    # the trace records, and every other register are unchanged); the 17 registers found are listed on stderr.
    used_regs = set()
    for _nm, _e in assigns: deps_of(_e, used_regs)
    for _mod, _inst, _conns in instances:
        for _port, _e in _conns: deps_of(_e, used_regs)
    def _scan_used(st):
        if st[0] == 'block':
            for x in st[1]: _scan_used(x)
        elif st[0] == 'if':
            deps_of(st[1], used_regs); _scan_used(st[2])
            if st[3] is not None: _scan_used(st[3])
        elif st[0] == 'nb':
            d = deps_of(st[2], set()); d.discard(st[1]); used_regs.update(d)
    for st in always_stmts: _scan_used(st)
    dead_regs = {r for r in regs if r not in used_regs} if DEAD_REGS else set()
    print('dead registers (updates not emitted): %d %s' % (len(dead_regs), sorted(dead_regs)), file=sys.stderr)
    in_place = {r for r in regs if r in written_regs and r not in unsafe and r not in dead_regs}
    two_phase = [r for r in regs if r in written_regs and r in unsafe and r not in dead_regs]
    print('gen_latch registers: %d in place, %d two-phase (read after a write on the same path), %d never written' % (len(in_place), len(two_phase), len(regs) - len(written_regs)), file=sys.stderr)
    def gst(s, ind):
        pad = '  ' * ind
        if s[0] == 'block': return ''.join(gst(x, ind) for x in s[1])
        if s[0] == 'if':
            c = s[1]
            t = gst(s[2], ind + 1); e = gst(s[3], ind + 1) if s[3] is not None else ''
            if not t and not e: return ''
            r = pad + 'if (%s) {\n' % g(c, swidth(c)) + t + pad + '}'
            if e: r += ' else {\n' + e + pad + '}'
            return r + '\n'
        if s[0] == 'nb':
            if s[1] in dead_regs: return ''
            return pad + '%s = %s;\n' % (ident(s[1]) if s[1] in in_place else 'n_' + s[1], gen_assign_rhs(s[2], WIDTH[s[1]]))
        raise ValueError(s)
    o = ['// GENERATED by gen/vgen_sched.py from BoomCore.sv -- do not edit by hand', '// kid schedule: ' + ','.join(order_kids),
         '#pragma once', '#include <cstddef>', '#include <cstring>', '#include "glue_rt.hh"', '#include "kernel/uop_image.hh"']
    o.extend(unt_structs)
    # owning storage for the kids' port structs, for drivers that default-construct the model (eval_composite);
    # the stitched tree passes its own Kids bundle instead
    o.append('template <class KidsT> struct BoomCoreKidStore {')
    for m, i in vgen.KIDS: o.append('  %sPorts st_%s{};' % (m, i))
    o.append('  KidsT kids_bundle() { return KidsT(' + ', '.join('st_' + i for _, i in vgen.KIDS) + '); }')
    o.append('};')
    # layout of the parent's output struct (spec order, 8 bytes per field): FORWARD ranges must start and end on field boundaries
    _pspec = json.load(open(WS + '/traces/specs/BoomCore.ports.json'))
    _out_fields = []; _o = 0
    for x in _pspec['outputs']: _out_fields.append((x['name'], 8 * _o, 8 * ((x['width'] + 63) // 64))); _o += (x['width'] + 63) // 64
    fwd_asserts = []
    for sib, off, ln in FORWARD:
        f_first = [f for f in _out_fields if f[1] == off]; f_last = [f for f in _out_fields if f[1] + f[2] == off + ln]
        assert f_first and f_last, ('FORWARD range not on field boundaries', sib, off, ln)
        fwd_asserts.append('static_assert(offsetof(BoomCorePorts, out.%s) - offsetof(BoomCorePorts, out) == %d && offsetof(BoomCorePorts, out.%s) - offsetof(BoomCorePorts, out) + 8 == %d, "forwarded range %s");' % (f_first[0][0], off, f_last[0][0], off + ln, sib))
    # stand-in for the stitched tree node: the kid slots are no-ops (the composite driver runs the replay stubs)
    o.append('struct BoomCoreStubKid { struct M { void eval_partial(int) {} } model; void evaluate_first_ranges(const void*, int) {} };')
    o.append('struct BoomCoreStubNode { BoomCoreStubKid %s; };' % ', '.join(KIDS_BUNDLE))
    o.append('template <class Self> struct BoomCoreGlueGen {')
    o.append('  void* kid_ctx = nullptr;   // context of the function-pointer hooks the stitched tree may install (diagnostics)')
    o.append('  static constexpr int N_KIDS = %d;' % NK)
    o.append('  // parent hook (set by the stitched tree): run_parent_hook(h) lets the owner update the inputs listed in')
    o.append('  // PARENT_HOOKS[h] mid-pass from the outputs that are final at that point (see vgen_sched.py).')
    o.append('  void (*parent_hook)(void*, int) = nullptr; void* parent_ctx = nullptr;')
    o.append('  void run_parent_hook(int h) { if (parent_hook) parent_hook(parent_ctx, h); }')
    o.append('  // direct variant through the stitched tree node (Node::parent_hook_direct<H>, harness/gen_merged.py): the parent glue\'s')
    o.append('  // kid_hook with constant arguments, so the partial evaluations it triggers are direct calls; else the function pointer')
    o.append('  template <int H, class Node> void hook(Node& nd) { if constexpr (requires { nd.template parent_hook_direct<H>(); }) nd.template parent_hook_direct<H>(); else run_parent_hook(H); }')
    o.append('  // forwarded parent-output ranges (FORWARD in vgen_sched.py): byte ranges of ports.out written through fwd_[k] instead')
    o.append('  static constexpr int N_FWD = %d;' % len(FORWARD))
    o.append('  static constexpr uint32_t FWD_OFF[N_FWD] = {%s}, FWD_LEN[N_FWD] = {%s};' % (', '.join(str(x[1]) for x in FORWARD), ', '.join(str(x[2]) for x in FORWARD)))
    o.append('  static constexpr int fwd_index(uint32_t off, uint32_t len) { for (int k = 0; k < N_FWD; ++k) if (FWD_OFF[k] == off && FWD_LEN[k] == len) return k; return -1; }')
    o.append('  uint64_t* fwd_[N_FWD] = {};   // word pointers to the forward targets (the owner sets them; fwd_default: ports.out itself)')
    o.append('  template <class P> void fwd_default(P& p) { for (int k = 0; k < N_FWD; ++k) fwd_[k] = reinterpret_cast<uint64_t*>(reinterpret_cast<char*>(&p.out) + FWD_OFF[k]); }')
    o.append('  // refresh ports.out\'s forwarded fields from the forward targets (before a snapshot; a no-op when they point at ports.out)')
    o.append('  template <class P> void fwd_pre_snapshot(P& p) const {')
    for k, (sib, off, ln) in enumerate(FORWARD):
        o.append('    if (reinterpret_cast<const char*>(fwd_[%d]) != reinterpret_cast<const char*>(&p.out) + %d) boomcpp::copy_words<%d>(reinterpret_cast<char*>(&p.out) + %d, fwd_[%d]);   // -> %s' % (k, off, ln, off, k, sib))
    for k, (sib, off, ln) in enumerate(IN_ALIAS):
        o.append('    if (in_src_[%d] != &p.in) boomcpp::copy_words<%d>(reinterpret_cast<char*>(&p.in) + %d, reinterpret_cast<const char*>(in_src_[%d]) + %d);   // aliased parent inputs <- %s (IN_ALIAS)' % (k, ln, off, k, off, sib))
    o.append('    fixup_out(p.out);   // valid-gated parent outputs: the record gets the skipped values (check build)')
    o.append('  }')
    o.append('  // aliased parent-input ranges (IN_ALIAS in vgen_sched.py): byte ranges of ports.in read through in_src_[k] instead')
    o.append('  static constexpr int N_IN_ALIAS = %d;' % len(IN_ALIAS))
    o.append('  static constexpr uint32_t IN_ALIAS_OFF[N_IN_ALIAS] = {%s}, IN_ALIAS_LEN[N_IN_ALIAS] = {%s};' % (', '.join(str(x[1]) for x in IN_ALIAS), ', '.join(str(x[2]) for x in IN_ALIAS)))
    o.append('  const decltype(BoomCorePorts::in)* in_src_[N_IN_ALIAS] = {};   // the owner sets them (alias_in_<sib>); in_alias_default: ports.in itself')
    o.append('  template <class P> void in_alias_default(P& p) { for (int k = 0; k < N_IN_ALIAS; ++k) in_src_[k] = &p.in; }')
    for k, (sib, off, ln) in enumerate(IN_ALIAS):
        o.append('  void alias_in_%s(const void* base, size_t doff, size_t n) {' % sib)
        o.append('    if (doff != %d || n != %d) { fprintf(stderr, "core alias_in_%s: range mismatch (%%zu, %%zu)\\n", doff, n); abort(); }' % (off, ln, sib))
        o.append('    in_src_[%d] = static_cast<const decltype(BoomCorePorts::in)*>(base);' % k)
        o.append('  }')
    # ---- valid-gated stores (GATED): guard flags, shadows and record overlays (check build; no-ops in run_soc)
    gated_tgts = sorted({t for t, _ in gated_fields}); kid_ptype = {i: m + 'Ports' for m, i in vgen.KIDS}
    out_word = {f: off // 8 for f, off, _ in _out_fields}
    def fwd_of_word(wd):
        for k, (_, o_, l) in enumerate(FORWARD):
            if o_ <= 8 * wd < o_ + l: return k
        return -1
    o.append('  // ---- valid-gated stores (GATED in vgen_sched.py): per (target, lane) guard flags and the shadow structs holding the')
    o.append('  // values skipped this cycle (check build only), and the record overlays the check driver applies through')
    o.append('  // LeafNode::in_fixup (kids), pre_snapshot (this module\'s outputs) and the owner (forwarded ranges, fixup_fwd).')
    o.append('#ifndef BOOMCPP_TRUST_SCHEDULE')
    for (t, w) in sorted(gated_fields): o.append('  bool g_%s_%s = false;' % (t, w))
    for t in gated_tgts: o.append('  decltype(BoomCorePorts::out) shadow_out{};' if t == 'ports' else '  decltype(%s::in) shadow_%s{};' % (kid_ptype[t], t))
    o.append('#endif')
    for t in gated_tgts:
        if t == 'ports': continue
        o.append('  void fixup_%s(decltype(%s::in)& t) const {' % (t, kid_ptype[t]))
        o.append('#ifndef BOOMCPP_TRUST_SCHEDULE')
        for (tt, w), fl in sorted(gated_fields.items()):
            if tt == t: o.append('    if (!g_%s_%s) { %s }' % (t, w, ' '.join('t.%s = shadow_%s.%s;' % (f, t, f) for f in fl)))
        o.append('#else'); o.append('    (void)t;'); o.append('#endif'); o.append('  }')
        o.append('  static void fixup_%s_fn(const void* ctx, void* t) { static_cast<const BoomCoreGlueGen*>(ctx)->fixup_%s(*static_cast<decltype(%s::in)*>(t)); }' % (t, t, kid_ptype[t]))
    o.append('  template <class O> void fixup_out(O& out) const {')
    o.append('#ifndef BOOMCPP_TRUST_SCHEDULE')
    for (tt, w), fl in sorted(gated_fields.items()):
        if tt == 'ports': o.append('    if (!g_ports_%s) { %s }' % (w, ' '.join('out.%s = shadow_out.%s;' % (f, f) for f in fl)))
    o.append('#else'); o.append('    (void)out;'); o.append('#endif'); o.append('  }')
    o.append('  // overlay on the words of forward target k (the owner points base at the sibling\'s copy of the forwarded range)')
    o.append('  void fixup_fwd(int k, uint64_t* base) const {')
    o.append('#ifndef BOOMCPP_TRUST_SCHEDULE')
    for (tt, w), fl in sorted(gated_fields.items()):
        if tt != 'ports': continue
        per_k = defaultdict(list)
        for f in fl:
            kk = fwd_of_word(out_word[f])
            if kk >= 0: per_k[kk].append(f)
        for kk, lst in sorted(per_k.items()):
            o.append('    if (k == %d && !g_ports_%s) { %s }' % (kk, w, ' '.join('base[%d] = shadow_out.%s;' % (out_word[f] - FORWARD[kk][1] // 8, f) for f in lst)))
    o.append('#else'); o.append('    (void)k; (void)base;'); o.append('#endif'); o.append('  }')
    o.append('  template <class Node> void fixup_setup(Node& nd) {')
    for t in gated_tgts:
        if t != 'ports': o.append('    nd.%s.in_fixup = &fixup_%s_fn; nd.%s.in_fixup_ctx = static_cast<const BoomCoreGlueGen*>(this);' % (t, t, t))
    o.append('    // kid-to-kid output forwarding (KID_FORWARD): the producer writes these outputs into the consumer\'s input words')
    for (P, Y), (C, X) in sorted(fwd_map.items()):
        o.append('    nd.%s.model.fwd_out(&nd.%s.model.ports.out.%s, &nd.%s.model.ports.in.%s);' % (P, P, Y, C, X))
    # register read's per-lane write generation (kernel/exe_memo.hh): the execution unit fed by lane k of io_exe_reqs_<k>
    # tests one counter instead of comparing its request words
    lane_of = {}
    for (P, Y), (C, X) in sorted(fwd_map.items()):
        m_ = re.match(r'io_exe_reqs_(\d+)_', Y)
        if P == 'iregister_read' and m_: lane_of.setdefault(C, int(m_.group(1)))
    for C, k in sorted(lane_of.items()):
        o.append('    [&](auto& d, auto& s) { if constexpr (requires { d.bind_req_gen(s.exe_gen_ptr(0)); }) d.bind_req_gen(s.exe_gen_ptr(%d)); }(nd.%s.model, nd.iregister_read.model);   // lane %d write generation (exe_memo)' % (k, C, k))
    if DIS_SHARE:
        o.append('    // shared dispatch image (DIS_SHARE): the consumers read their dispatch lanes from the image lane io_lsu_dis_uops_<w>_bits_*')
        img_fields = []
        for x in _ospec['outputs']:
            m = src_rx.match(x['name'])
            if m and m.group(1) == '0': img_fields.append(m.group(2))
        o.append('    static_assert(sizeof(boomcpp::UopImage) == %d * 8, "UopImage: the image lane has %d fields");' % (len(img_fields), len(img_fields)))
        for w in sorted({w for _, w in dis_share_lanes}, key=int):
            base = DIS_SHARE_SRC[0].replace('(\\d+)', w, 1)   # (unused: documentation)
            base_f = 'io_lsu_dis_uops_%s_bits_%s' % (w, img_fields[0]); off = _ooff[base_f]; k = fwd_of_word(off // 8)
            assert k >= 0 and fwd_of_word(_ooff['io_lsu_dis_uops_%s_bits_%s' % (w, img_fields[-1])] // 8) == k, ('DIS_SHARE: image lane not inside one forwarded range', w)
            for f in img_fields:
                o.append('    static_assert(offsetof(BoomCorePorts, out.io_lsu_dis_uops_%s_bits_%s) - offsetof(BoomCorePorts, out.%s) == offsetof(boomcpp::UopImage, %s), "UopImage layout");' % (w, f, base_f, f))
            for C, cw in dis_share_lanes:
                if cw == w: o.append('    nd.%s.model.alias_dis(%s, &this->fwd_[%d], %d);   // lane %s of the image: fwd_[%d] word %d' % (C, w, k, (off - FORWARD[k][1]) // 8, w, k, (off - FORWARD[k][1]) // 8))
    o.append('    (void)nd;'); o.append('  }')
    for n, k in KIND.items():
        if k == 'in' or n in reg_alias: continue   # (aliased registers live in ports.out)
        o.append('  %s %s = 0;' % (ctype(WIDTH[n]), ident(n)))
    def inputs_decl(hooked=(), refs=False):
        r = []
        for n, k in KIND.items():
            if k == 'in' and n != 'clock':
                if WIDTH[n] > 64: r.append('    [[maybe_unused]] const u128 %s = get_arr(ports.in.%s);' % (ident(n), n))
                elif n in hooked: r.append('    [[maybe_unused]] uint64_t %s = ports.in.%s;   // re-read after the parent hook' % (ident(n), n))
                elif refs: r.append('    [[maybe_unused]] const uint64_t& %s = ports.in.%s;   // reference: ports.in is not written during a pass except through the parent hooks (hooked inputs are locals)' % (ident(n), n))
                else: r.append('    [[maybe_unused]] const uint64_t %s = ports.in.%s;' % (ident(n), n))
        return r
    # wires used by gen_latch (always-block conditions / next-state expressions) must survive in the
    # members; every other wire is a local of gen_eval (no aliasing with the kids' port fields).
    latch_needed = set()
    def walk(st):
        if st[0] == 'block':
            for x in st[1]: walk(x)
        elif st[0] == 'if':
            deps_of(st[1], latch_needed); walk(st[2])
            if st[3] is not None: walk(st[3])
        elif st[0] == 'nb': deps_of(st[2], latch_needed)
        else: raise ValueError(st)
    for st in always_stmts: walk(st)
    locals_ = [n for n, k in KIND.items() if k in ('wire', 'out')]
    copy_out = [n for n in locals_ if n in latch_needed]
    # ---- direct reads in gen_latch (LATCH_DIRECT_READS): a latch-needed wire that is a plain read of a kid output
    # (`v = kids.k.out.p;`) or of an untapped submodule's group output (`v = u_x.io.out.p;`) is not copied out to its
    # member at the end of the pass; gen_latch reads the source itself.  Exact: the tree latches the glue BEFORE its kids
    # (harness/gen_merged.py: model.latch() then <kid>.latch()), and the untapped submodules' latch() calls come last in
    # gen_latch, so at the point of the read every kid output and group output still holds the value the pass read
    # (nothing writes a kid's outputs between the end of the pass and the kid's own latch; the tile's end-of-cycle feeds
    # write inputs only), and reads placed after a declaring partial equal the full evaluation's value (checked).
    latch_direct = {}   # wire -> source expression usable in gen_latch
    if LATCH_DIRECT_READS:
        for n in nodes:
            if n['rk'] is not None and n.get('var') and WIDTH.get(next(iter(n['defs'])), 65) <= 64:
                m_ = re.match(r'(v_\w+) = (kids\.\w+\.(?:out|in)\.\w+);$', n['code'])   # (.in.: a forwarded output, KID_FORWARD)
                if m_ and next(iter(n['defs'])) in latch_needed: latch_direct[next(iter(n['defs']))] = m_.group(2)
            elif n['code'].startswith('u_'):
                for m_ in re.finditer(r'(v_\w+) = u_(\w+)\.io\.out\.(\w+);', n['code']):
                    w_ = [d for d in n['defs'] if ident(d) == m_.group(1)]
                    if w_ and w_[0] in latch_needed and WIDTH[w_[0]] <= 64: latch_direct[w_[0]] = 'self.u_%s.io.out.%s' % (m_.group(2), m_.group(3))
        copy_out = [n for n in copy_out if n not in latch_direct]
    print('gen_latch direct reads: %d wires read from their source in gen_latch (no copy-out), %d copied out' % (len(latch_direct), len(copy_out)), file=sys.stderr)
    # ---- recomputed wires (LATCH_RECOMPUTE): a remaining latch-needed wire whose expression cone (through other glue
    # wires) bottoms out in sources available at the top of gen_latch (direct reads above, parent inputs: ports.in holds
    # the cycle's final values, the hook-provided ones included (the owner re-feeds them from the sibling's full
    # evaluation, which equals the partial's value: checked), and registers, which hold their pre-edge values until the
    # register updates below) is recomputed there instead of copied out, when the cone is small (LATCH_RECOMPUTE_MAX
    # nodes).  Exact: the same expressions of the same values (the cone is emitted before any register update).
    latch_recomp = []   # node indices, in schedule order
    if LATCH_RECOMPUTE:
        node_of = {}
        for i, n in enumerate(nodes):
            if n['expr'] is not None and n['rk'] is None and n['wk'] is None and not n['out']:
                for d in n['defs']: node_of[d] = i
        pos = {i: p for p, i in enumerate(order)}
        chosen = set()
        def cone(w, acc, seen):
            if w in latch_direct or KIND.get(w) in ('in', 'reg'): return True
            if w not in node_of: return False
            i = node_of[w]
            if i in seen or i in chosen: return True
            seen.add(i)
            for d in nodes[i]['deps']:
                if not cone(d, acc, seen): return False
            acc.append(i); return True
        still = []
        for w in copy_out:
            acc = []
            if WIDTH[w] <= 64 and cone(w, acc, set()) and len(acc) <= LATCH_RECOMPUTE_MAX: chosen |= set(acc)
            else: still.append(w)
        latch_recomp = sorted(chosen, key=lambda i: pos[i])
        print('gen_latch recomputed wires: %d of the remaining %d copy-outs recomputed from %d cone nodes; %d still copied out' % (len(copy_out) - len(still), len(copy_out), len(latch_recomp), len(still)), file=sys.stderr)
        copy_out = still
    o.append('  // One scheduled pass inside the stitched tree: `nd` is the tree node owning this glue (harness/gen_merged.py), whose')
    o.append('  // members are the kids\' nodes under their instance names, so the slots call the kids directly (inlinable).')
    o.append('  // Returns true when a checked read (a read placed after a declaring partial, before the kid\'s full slot) differed')
    o.append('  // from the full evaluation\'s value: another pass is needed (check build only; run_soc compiles the compares out).')
    o.append('  template <class Node> bool gen_eval(Node& nd) {')
    o.append('    auto& self = *static_cast<Self*>(this); auto& ports = self.ports; auto& kids = self.kids; (void)kids; (void)nd;')
    for a_ in fwd_asserts: o.append('    ' + a_)
    o.extend(inputs_decl(hooked_ins, refs=True))   # gen_eval: the input words are read where they are used (no copies at entry)
    o.append('    // glue wires as locals (shadowing the members; the ones gen_latch reads are copied out at the end)')
    for n in locals_: o.append('    %s %s = 0;' % (ctype(WIDTH[n]), ident(n)))
    # ---- block moves: a kid input (or parent output) that is a plain copy of a kid output or parent input
    # (possibly through alias wires, e.g. the dispatcher pass-throughs) is a load + store per field; runs of
    # consecutive fields copied between consecutive fields of the same two port structs (uop bundles) become
    # one memcpy.  Exact: the fields are 64-bit words copied unchanged (no masking: only plain `a = b;` chains
    # qualify), the source struct is constant across the block (no kid is evaluated inside a block, and a kid
    # read is only used when none of that kid's slots lies between the read's block and the write's block, so
    # the memcpy sees the very value the local holds), nothing inside a block reads a kid's inputs, and parent
    # outputs are stored earlier than before (at the run's first statement), which only matters for the parent
    # hooks, which need them stored before, not after.  Layout: spec order, 8 bytes per field (gen_ports.py),
    # verified by static_asserts on the first and last field of every run.
    pspec = json.load(open(WS + '/traces/specs/BoomCore.ports.json'))
    def woffs(lst):
        r = {}; o_ = 0
        for x in lst: r[x['name']] = (o_, (x['width'] + 63) // 64); o_ += (x['width'] + 63) // 64
        return r
    layout = {'ports': {'in': woffs(pspec['inputs']), 'out': woffs(pspec['outputs'])}}
    ptype = {'ports': 'BoomCorePorts'}
    for mod, inst, conns in instances:
        if mod in vgen.TAPPED:
            d = json.load(open(WS + '/traces/specs/%s.ports.json' % mod))
            layout[inst] = {'in': woffs(d['inputs']), 'out': woffs(d['outputs'])}; ptype[inst] = mod + 'Ports'
    roots = {}   # local -> ((struct, side, field), block of the root read)
    for n, k in KIND.items():
        if k == 'in' and n != 'clock' and n not in hooked_ins and WIDTH[n] <= 64: roots[ident(n)] = (('ports', 'in', n), 0)
    MIN_RUN = 3; n_merged = [0, 0]
    def merge_block(b, stmts):
        writes = {}   # stmt index -> (dst struct, dst side, dst field, root)
        for si, t in enumerate(stmts):
            m = re.match(r'(v_\w+) = kids\.(\w+)\.(out|in)\.(\w+);$', t)   # (.in.: a forwarded output, KID_FORWARD)
            if m: roots[m.group(1)] = ((m.group(2), m.group(3), m.group(4)), b); continue
            m = re.match(r'(v_\w+) = (v_\w+);$', t)
            if m:
                if m.group(2) in roots: roots[m.group(1)] = roots[m.group(2)]
                continue
            m = re.match(r'kids\.(\w+)\.in\.(\w+) = (v_\w+);$', t) or re.match(r'(ports)\.(out)\.(\w+) = (v_\w+);$', t)
            if not m: continue
            if m.lastindex == 4: dst, dside, df, src = 'ports', 'out', m.group(3), m.group(4)
            else: dst, dside, df, src = m.group(1), 'in', m.group(2), m.group(3)
            if src not in roots: continue
            (sk, sside, sf), rb = roots[src]
            if layout[dst][dside][df][1] != 1 or layout[sk][sside][sf][1] != 1: continue
            if sk != 'ports' and any(rb <= t < b for t in kslots_all[sk]): continue
            writes[si] = (dst, dside, df, sk, sside, sf)
        groups = defaultdict(list)
        for si, (dst, dside, df, sk, sside, sf) in writes.items():
            groups[(dst, dside, sk, sside)].append((layout[dst][dside][df][0], layout[sk][sside][sf][0], si, df, sf))
        drop = set(); emit_at = {}
        for (dst, dside, sk, sside), lst in groups.items():
            lst.sort(); i = 0
            while i < len(lst):
                j = i
                while j + 1 < len(lst) and lst[j + 1][0] == lst[j][0] + 1 and lst[j + 1][1] == lst[j][1] + 1: j += 1
                if j - i + 1 >= MIN_RUN:
                    run = lst[i:j + 1]; first = min(x[2] for x in run)
                    dref = 'ports.%s' % dside if dst == 'ports' else 'kids.%s.in' % dst
                    sref = 'ports.%s' % sside if sk == 'ports' else 'kids.%s.out' % sk
                    def sa(T, side, f0, o0, f1, o1):   # offsets within the side struct (offsetof counts from the Ports struct)
                        return 'static_assert(offsetof(%s, %s.%s) - offsetof(%s, %s) == %d && offsetof(%s, %s.%s) - offsetof(%s, %s) == %d, "port layout");' % (T, side, f0, T, side, o0, T, side, f1, T, side, o1)
                    code = [sa(ptype[dst], dside, run[0][3], 8 * run[0][0], run[-1][3], 8 * run[-1][0]),
                            sa(ptype[sk], sside, run[0][4], 8 * run[0][1], run[-1][4], 8 * run[-1][1]),
                            'boomcpp::copy_words<%d>(reinterpret_cast<char*>(&%s) + %d, reinterpret_cast<const char*>(&%s) + %d);   // %s.%s..%s <- %s.%s..%s (%d fields)' % (8 * len(run), dref, 8 * run[0][0], sref, 8 * run[0][1], dref, run[0][3], run[-1][3], sref, run[0][4], run[-1][4], len(run))]
                    emit_at.setdefault(first, []).extend(code)
                    for x in run: drop.add(x[2])
                    n_merged[0] += len(run); n_merged[1] += 1
                i = j + 1
        out = []
        for si, t in enumerate(stmts):
            if si in emit_at: out.extend(emit_at[si])
            if si not in drop: out.append(t)
        return out
    copy_out_set = set(copy_out)
    # checked reads of kid k, compared right after its full slot (its outputs are final from there on)
    checked_idx = {i: j for j, i in enumerate(checked)}
    def check_lines(k):
        r = []
        for i in checked:
            n = nodes[i]
            if n['rk'] != k: continue
            cmp_ = '(%s != %s)' % (n['var'], n['fresh_expr'])
            line = ('      if %s { again = true; ++stale_hits[%d]; }' % (cmp_, checked_idx[i])) if stats else ('      again |= %s;' % cmp_)
            if n['check'] == 'partial': r.append(('#ifndef BOOMCPP_TRUST_SCHEDULE', line, '#endif'))
            else: r.append((None, line, None))
        if not r: return []
        out = ['    // ---- checked reads of %s: placed after a declaring partial, verified against the full evaluation' % k]
        pf = [l for g_, l, _ in r if g_]; st_ = [l for g_, l, _ in r if not g_]
        if pf: out += ['#ifndef BOOMCPP_TRUST_SCHEDULE'] + pf + ['#endif']
        if st_: out += ['    // stale reads (STALE_OK): compared in every build'] + st_
        return out
    o.append('    bool again = false;')
    if stats:
        o.append('    static uint64_t stale_hits[%d]; static const char* stale_names[%d] = {%s};' % (max(1, len(checked)), max(1, len(checked)), ', '.join('"%s<-%s"' % (nodes[i]['var'], nodes[i]['rk']) for i in checked) or '""'))
        o.append('    static uint64_t passes = 0; ++passes;')
        o.append('    static bool reg = (atexit([] { fprintf(stderr, "passes %llu\\n", (unsigned long long)passes); for (int i = 0; i < ' + str(len(checked)) + '; ++i) if (stale_hits[i]) fprintf(stderr, "stale %8llu %s\\n", (unsigned long long)stale_hits[i], stale_names[i]); }), true); (void)reg;')
    def tsec(name, lines):
        if not timing: return lines
        return ['#ifdef BOOMCPP_TIMING', '    { static uint64_t& cs__ = boomcpp::iter_stats()["core %s"]; const uint64_t tb__ = __rdtsc();' % name, '#endif'] + lines + ['#ifdef BOOMCPP_TIMING', '    cs__ += __rdtsc() - tb__; }', '#endif']
    # ---- zero-guarded groups (ZERO_GUARDS): wires that are provably zero whenever every seed wire of a guard is zero.
    def is_zero(e, Z):
        k = e[0]
        if k == 'id': return e[1] in Z
        if k == 'num': return e[1] == 0
        if k in ('bit', 'slice', 'islice'): return is_zero(e[1], Z)
        if k == 'cat': return all(is_zero(x, Z) for x in e[1])
        if k == 'rep': return is_zero(e[2], Z)
        if k == 'un': return e[1] in ('-', '+', '|', '^') and is_zero(e[2], Z)
        if k == 'bin':
            op, a, b = e[1], e[2], e[3]
            if op in ('&', '*', '&&'): return is_zero(a, Z) or is_zero(b, Z)
            if op in ('|', '^', '+', '-', '||', '!=', '<', '>'): return is_zero(a, Z) and is_zero(b, Z)
            if op in ('<<', '>>'): return is_zero(a, Z)
            return False
        if k == 'tern': return is_zero(e[2], Z) and is_zero(e[3], Z)
        return False
    guard_groups = {}   # block -> list of (guard name, seed wires, [node indices in block order])
    def zero_closure(Z):
        Z = set(Z); changed = True
        while changed:
            changed = False
            for n in nodes:
                if n['expr'] is not None and not (n['defs'] <= Z) and n['wk'] is None and is_zero(n['expr'], Z): Z |= n['defs']; changed = True
        return Z
    Z0 = zero_closure(set())   # constant-zero wires: they propagate zeros but belong to no guard's cone (several guards would share them)
    for gname, gpat in ZERO_GUARDS:
        seeds = [n for n in KIND if re.match(gpat, n)]
        if not seeds: print('zero guard %s: no seed wires' % gname, file=sys.stderr); continue
        Z = zero_closure(set(seeds) | Z0)
        cone = [i for i, n in enumerate(nodes) if n['expr'] is not None and n['defs'] <= Z and not (n['defs'] & set(seeds)) and not (n['defs'] <= Z0)]
        per_block = defaultdict(list)
        for i in cone: per_block[L[i]].append(i)
        for b, grp in sorted(per_block.items()):
            if len(grp) < ZERO_GUARD_MIN: continue
            pos = {i: p for p, i in enumerate(blocks[b])}; G = set(grp)
            last_dep = max([pos[definer[d]] for i in grp for d in nodes[i]['deps'] if d in definer and definer[d] in pos and definer[d] not in G] + [-1])
            first_user = min([pos[u] for i in grp for u in users[i] if u in pos and u not in G] + [len(blocks[b])])
            if last_dep >= first_user: print('zero guard %s: block %d group of %d nodes not separable (last dep %d >= first user %d)' % (gname, b, len(grp), last_dep, first_user), file=sys.stderr); continue
            guard_groups.setdefault(b, []).append((gname, seeds, [i for i in blocks[b] if i in G], last_dep))
            print('zero guard %s: block %d, %d of %d nodes (cone %d nodes over all blocks), emitted after statement %d' % (gname, b, len(grp), len(blocks[b]), len(cone), last_dep), file=sys.stderr)
    out_layout = layout['ports']['out']
    def fwd_of(off):   # index of the forwarded range containing byte offset off of ports.out, else -1
        for k, (_, o_, l) in enumerate(FORWARD):
            if o_ <= off < o_ + l: return k
        return -1
    n_fwd = [0, 0]
    def forward_stmt(st):
        m = re.match(r'(\s*)ports\.out\.(\w+) = (.*);$', st)
        if m:
            off, nw = out_layout[m.group(2)]; k = fwd_of(8 * off)
            if k < 0: return st
            assert nw == 1 and fwd_of(8 * (off + nw) - 8) == k, st
            n_fwd[0] += 1
            return '%sfwd_[%d][%d] = %s;   // ports.out.%s (forwarded, see FORWARD)' % (m.group(1), k, off - FORWARD[k][1] // 8, m.group(3), m.group(2))
        m = re.match(r'(\s*)set_arr\(ports\.out\.(\w+), ', st)
        if m: assert fwd_of(8 * out_layout[m.group(2)][0]) < 0, 'u128 output in a forwarded range: ' + st
        m = re.match(r'(\s*)boomcpp::copy_words<(\d+)>\(reinterpret_cast<char\*>\(&ports\.out\) \+ (\d+), (reinterpret_cast<const char\*>\(&[\w.]+\) \+ )(\d+)\);(.*)$', st)
        if m:
            n = int(m.group(2)); d0 = int(m.group(3)); s0 = int(m.group(5)); r = []; d = d0
            while d < d0 + n:   # split the move at forwarded-range boundaries
                k = fwd_of(d); end = d0 + n
                if k >= 0: end = min(end, FORWARD[k][1] + FORWARD[k][2])
                else:
                    for (_, o_, l) in FORWARD:
                        if o_ > d: end = min(end, o_)
                dst = ('reinterpret_cast<char*>(fwd_[%d]) + %d' % (k, d - FORWARD[k][1])) if k >= 0 else ('reinterpret_cast<char*>(&ports.out) + %d' % d)
                r.append('%sboomcpp::copy_words<%d>(%s, %s%d);%s%s' % (m.group(1), end - d, dst, m.group(4), s0 + (d - d0), m.group(6), '   // forwarded, see FORWARD' if k >= 0 else ''))
                if k >= 0: n_fwd[1] += 1
                d = end
            return '\n'.join(r)
        return st
    def node_stmts(i):
        r = [re.sub(r'\bu_(\w+)\.', r'self.u_\1.', nodes[i]['code'])]
        for n in sorted(nodes[i]['defs'] & copy_out_set): r.append('this->%s = %s;   // read by gen_latch' % (ident(n), ident(n)))
        return r
    def shadow_stmt(st, tgt):   # the same store into the shadow struct (check build: the record's copy of a skipped value)
        if tgt == 'ports': return st.replace('ports.out.', 'shadow_out.').replace('&ports.out)', '&shadow_out)')
        return st.replace('kids.%s.in.' % tgt, 'shadow_%s.' % tgt).replace('&kids.%s.in)' % tgt, '&shadow_%s)' % tgt)
    def emit_stmts(b, tag, idxs):
        stmts = []; stmts_chk = []   # stmts_chk: consumer stores the timed build omits (DIS_SHARE); the check build keeps them for the records
        for i in idxs:
            if i in gated or i in fwd_drop: continue
            (stmts_chk if i in share_drop else stmts).extend(node_stmts(i))
        blk_lines = ['    ' + forward_stmt(st) for st in merge_block(b, stmts)]
        if timing_fine and len(blk_lines) > timing_fine:
            for j in range(0, len(blk_lines), timing_fine): o.extend(tsec('blk %s.%03d' % (tag, j // timing_fine), blk_lines[j:j + timing_fine]))
        else: o.extend(tsec('blk %s' % tag, blk_lines))
        if stmts_chk:
            o.append('#ifndef BOOMCPP_TRUST_SCHEDULE   // DIS_SHARE: the consumer reads the shared dispatch image; stored for the record only')
            o.extend('    ' + forward_stmt(st) for st in merge_block(b, stmts_chk))
            o.append('#endif')
        # valid-gated stores (GATED), grouped per (target, lane) after the block's other statements: they have no readers
        # in the pass and their sources are final, so moving them later within the block changes no value
        groups = {}
        for i in idxs:
            if i in gated: groups.setdefault(gated[i][:2], []).append(i)
        for (tgt, w), gi in groups.items():
            gexpr = gated[gi[0]][2]; stm = []
            for i in gi: stm.extend(node_stmts(i))
            merged = merge_block(b, stm)
            chk_only = all(i in share_drop for i in gi)
            assert chk_only or not any(i in share_drop for i in gi), (tgt, w)
            if chk_only: o.append('#ifndef BOOMCPP_TRUST_SCHEDULE   // DIS_SHARE: the consumer reads the shared dispatch image; stored for the record only')
            o.append('    { const bool g_ = %s != 0;   // %s lane %s: payload stored only when the lane is valid (GATED)' % (gexpr, tgt, w))
            o.append('#ifndef BOOMCPP_TRUST_SCHEDULE'); o.append('      this->g_%s_%s = g_;' % (tgt, w)); o.append('#endif')
            o.append('      if (g_) {')
            o.extend(tsec('gated %s.%s' % (tgt, w), ['      ' + forward_stmt(st) for st in merged]))
            o.append('      }')
            o.append('#ifndef BOOMCPP_TRUST_SCHEDULE')
            o.append('      else {   // check build: keep the skipped values for the record (fixup_*)')
            o.extend('      ' + shadow_stmt(st, tgt) for st in merged)
            o.append('      }')
            o.append('#endif')
            o.append('    }')
            if chk_only: o.append('#endif')
    for b in range(NK + 1):
        o.append('    // ---- block %d%s' % (b, (': before slot %d (%s)' % (b, slots[b])) if b < NK else ': after all kids (latch-only kid inputs, parent outputs)'))
        # zero-guarded groups of this block, each emitted right after its last dependency (groups are pairwise disjoint
        # cones; a group that depends on a node of another group has a later last_dep, so the order below is topological)
        groups = sorted(guard_groups.get(b, []), key=lambda gg: gg[3])
        if not groups: emit_stmts(b, '%02d' % b, blocks[b])
        else:
            Gall = set()
            for gg in groups:
                ov = Gall & set(gg[2])
                if ov:
                    for i in sorted(ov): print('OVERLAP %s block %d: %s' % (gg[0], b, nodes[i]['code'][:300]), file=sys.stderr)
                    raise SystemExit('zero-guarded groups overlap')
                Gall |= set(gg[2])
            pos0 = 0; seg = 0
            for gname, seeds, grp, last_dep in groups:
                if last_dep + 1 > pos0:
                    emit_stmts(b, '%02d%s' % (b, chr(ord('a') + seg)), [i for i in blocks[b][pos0:last_dep + 1] if i not in Gall]); seg += 1
                    pos0 = last_dep + 1
                o.append('    const bool zg_%s = (%s) != 0;' % (gname, ' | '.join(ident(x) for x in seeds)))
                o.append('    if (zg_%s) {' % gname)
                zero_lines = []
                for i in grp:
                    c = nodes[i]['code']
                    m = re.match(r'ports\.out\.(\w+) = ', c)
                    if m: zero_lines.append('ports.out.%s = 0;' % m.group(1))
                    m = re.match(r'set_arr\(ports\.out\.(\w+), ', c)
                    if m: zero_lines.append('set_arr(ports.out.%s, 0);' % m.group(1))
                    for n in sorted(nodes[i]['defs'] & copy_out_set): zero_lines.append('this->%s = 0;' % ident(n))
                stmts = []
                for i in grp: stmts.extend(node_stmts(i))
                o.extend(tsec('zg %s' % gname, ['      ' + st for st in stmts]))
                o.append('    } else {')
                o.extend('      ' + forward_stmt(z) for z in zero_lines)
                o.append('    }')
            emit_stmts(b, '%02d%s' % (b, chr(ord('a') + seg)), [i for i in blocks[b][pos0:] if i not in Gall])
        if b < NK:
            k = kid_of[b]
            if part_of[b] is not None:
                o.extend(tsec('slot %s' % slots[b], ['    nd.%s.model.eval_partial(%d);   // partial %d of %s: %s' % (k, part_of[b], part_of[b], k, PARTIALS[(k, part_of[b])][0])]))
            else:
                o.extend(tsec('slot %s' % slots[b], ['    nd.%s.evaluate_first_ranges(nullptr, 0);   // %s: its single full evaluation of the cycle' % (k, k)]))
                o.extend(tsec('check %s' % k, check_lines(k)))
    o.append('    return again;')
    o.append('  }')
    o.append('  void gen_latch() {')
    o.append('    auto& self = *static_cast<Self*>(this); auto& ports = self.ports; auto& kids = self.kids; (void)kids;')
    # gen_latch reads its parent inputs and the kids' outputs through references (iteration 63): nothing writes ports.in,
    # the aliased sibling outputs or a kid's output words during gen_latch (it writes glue members, its own non-forwarded
    # ports.out fields and the submodules' state; the tree latches the kids after the glue), so a read at the use site
    # sees the same value as a copy taken at the top, without the ~400 up-front loads and their spills (measured 758 ->
    # 612 tsc/cycle on tb_filterbank, 730 -> 551 on MCS).
    o.extend(inputs_decl(refs=True))
    for n_ in sorted(latch_direct): o.append('    const uint64_t& %s = %s;   // direct read (LATCH_DIRECT_READS), by reference' % (ident(n_), latch_direct[n_]))
    if latch_recomp:
        o.append('    // recomputed wires (LATCH_RECOMPUTE): the same expressions as in the pass, from sources still holding the cycle\'s values')
        for i_ in latch_recomp:
            for d_ in sorted(nodes[i_]['defs']): o.append('    %s %s = 0;' % (ctype(WIDTH[d_]), ident(d_)))
        for i_ in latch_recomp: o.append('    ' + nodes[i_]['code'])
    for r in two_phase: o.append('    %s n_%s = %s;' % (ctype(WIDTH[r]), r, ident(r)))
    for s in always_stmts: o.append(gst(s, 2).rstrip('\n'))
    for r in two_phase: o.append('    %s = n_%s;' % (ident(r), r))
    for l in latch_calls: o.append('    self.' + l)
    o.append('  }')
    o.append('};')
    # ---- aliased parent inputs (IN_ALIAS): every read of ports.in in the range goes through in_src_[k]
    text = '\n'.join(o) + '\n'
    in_layout = layout['ports']['in']; n_alias_subs = [0, 0]
    for k, (sib, off, ln) in enumerate(IN_ALIAS):
        names = [nm for nm, (wo, nw) in in_layout.items() if off <= 8 * wo and 8 * (wo + nw) <= off + ln]
        assert sum(in_layout[nm][1] for nm in names) * 8 == ln, ('IN_ALIAS range must be whole fields', sib, off, ln)
        rx = re.compile(r'\bports\.in\.(%s)\b' % '|'.join(re.escape(nm) for nm in names))
        text, c = rx.subn(lambda m: 'in_src_[%d]->%s' % (k, m.group(1)), text); n_alias_subs[0] += c
        def blk(m):
            a = int(m.group(1))
            if off <= a < off + ln: n_alias_subs[1] += 1; return 'reinterpret_cast<const char*>(in_src_[%d]) + %d' % (k, a)
            return m.group(0)
        text = re.sub(r'reinterpret_cast<const char\*>\(&ports\.in\) \+ (\d+)', blk, text)
        assert not re.search(r'[^.\w]&ports\.in\.(%s)\b' % '|'.join(re.escape(nm) for nm in names), text)
    print('IN_ALIAS: %d field reads and %d block-move sources rewritten to the alias (%s)' % (n_alias_subs[0], n_alias_subs[1], IN_ALIAS), file=sys.stderr)
    open(out_path, 'w').write(text)
    nreads = sum(1 for n in nodes if n['rk'] is not None)
    print('nodes', len(nodes), 'regs', len(regs), 'kid reads', nreads, 'checked', len(checked), 'blocks', [len(b) for b in blocks], 'locals', len(locals_), 'latch-read wires (next state computed in the pass)', len(copy_out), file=sys.stderr)
    per = defaultdict(int)
    for i in checked: per[nodes[i]['rk']] += 1
    print('checked reads per kid:', dict(per), file=sys.stderr)
    print('block moves: %d copied fields merged into %d memcpys' % tuple(n_merged), file=sys.stderr)
    print('forwarded parent-output stores: %d scalar, %d block moves (FORWARD ranges: %s)' % (n_fwd[0], n_fwd[1], FORWARD), file=sys.stderr)

if __name__ == '__main__':
    main()

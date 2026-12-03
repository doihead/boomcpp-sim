#!/usr/bin/env python3
"""Split wiring.inc (flat child/port wiring generated from BoomTile.sv by gen_wiring.py) into per-child,
per-source feed functions for the scheduled glue in model.hh:
  feed_<inst>_<src>()  writes the inputs of child <inst> that come from <src> (another child's outputs, or
                       'glue' = the parent's inputs / glue wires / constants)
  feed_<inst>()        all inputs of child <inst>;  feed_all()  every child;  wire_outputs()  parent outputs
Run from anywhere: python3 split_wiring.py  -> writes wiring_sched.inc next to wiring.inc."""
import os, re
HERE = os.path.dirname(os.path.abspath(__file__)); D = os.path.join(HERE, '..')
lines = open(os.path.join(D, 'wiring.inc')).read().splitlines()
feeds = {}; outs = []
for l in lines:
    s = l.strip()
    if not s: continue
    m = re.match(r'kids\.(\w+)\.in\.\w+ = (.*);$', s)
    if m:
        src = re.match(r'kids\.(\w+)\.out\.', m.group(2))
        feeds.setdefault(m.group(1), {}).setdefault(src.group(1) if src else 'glue', []).append(s)
    elif s.startswith('ports.out.'): outs.append(s)
    else: raise SystemExit('unexpected line: ' + s)
# ---- block moves: runs of consecutive fields copied between consecutive fields of two port structs (uop
# bundles, TileLink channels) become one memcpy instead of a load + store per field.  Exact: every statement
# of a feed is a plain 64-bit copy whose sources (kid outputs, parent inputs) are not written by any feed, and
# no feed reads a kid input or parent output, so the order of the copies inside a function is irrelevant; the
# layout (spec order, 8 bytes per field, gen_ports.py) is verified by static_asserts on each run's ends.
import json
WS = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
def woffs(lst):
    r = {}; o_ = 0
    for x in lst: r[x['name']] = (o_, (x['width'] + 63) // 64); o_ += (x['width'] + 63) // 64
    return r
def spec(mod):
    d = json.load(open(os.path.join(WS, 'traces', 'specs', mod + '.ports.json'))); return {'in': woffs(d['inputs']), 'out': woffs(d['outputs'])}
layout = {'ports': spec('BoomTile')}; ptype = {'ports': 'BoomTilePorts'}
for mod, inst in re.findall(r'(\w+)Ports& (\w+);', open(os.path.join(WS, 'build', 'tile_composite.hh')).read()):
    layout[inst] = spec(mod); ptype[inst] = mod + 'Ports'
MIN_RUN = 3; n_merged = [0, 0]
def merge(stmts):
    writes = {}
    for si, t in enumerate(stmts):
        m = re.match(r'kids\.(\w+)\.in\.(\w+) = kids\.(\w+)\.out\.(\w+);$', t) or re.match(r'kids\.(\w+)\.in\.(\w+) = (ports)\.(in)\.(\w+);$', t) or re.match(r'(ports)\.(out)\.(\w+) = kids\.(\w+)\.out\.(\w+);$', t)
        if not m: continue
        g = m.groups()
        if len(g) == 4: dst, dside, df, sk, sside, sf = g[0], 'in', g[1], g[2], 'out', g[3]
        elif g[0] == 'ports': dst, dside, df, sk, sside, sf = 'ports', 'out', g[2], g[3], 'out', g[4]
        else: dst, dside, df, sk, sside, sf = g[0], 'in', g[1], 'ports', 'in', g[4]
        if layout[dst][dside][df][1] != 1 or layout[sk][sside][sf][1] != 1: continue
        writes[si] = (dst, dside, df, sk, sside, sf)
    groups = {}
    for si, (dst, dside, df, sk, sside, sf) in writes.items():
        groups.setdefault((dst, dside, sk, sside), []).append((layout[dst][dside][df][0], layout[sk][sside][sf][0], si, df, sf))
    drop = set(); emit_at = {}
    def sa(T, side, f0, o0, f1, o1):
        return 'static_assert(offsetof(%s, %s.%s) - offsetof(%s, %s) == %d && offsetof(%s, %s.%s) - offsetof(%s, %s) == %d, "port layout");' % (T, side, f0, T, side, o0, T, side, f1, T, side, o1)
    for (dst, dside, sk, sside), lst in groups.items():
        lst.sort(); i = 0
        while i < len(lst):
            j = i
            while j + 1 < len(lst) and lst[j + 1][0] == lst[j][0] + 1 and lst[j + 1][1] == lst[j][1] + 1: j += 1
            if j - i + 1 >= MIN_RUN:
                run = lst[i:j + 1]; first = min(x[2] for x in run)
                dref = 'ports.%s' % dside if dst == 'ports' else 'kids.%s.in' % dst
                sref = 'ports.%s' % sside if sk == 'ports' else 'kids.%s.out' % sk
                emit_at.setdefault(first, []).extend([sa(ptype[dst], dside, run[0][3], 8 * run[0][0], run[-1][3], 8 * run[-1][0]), sa(ptype[sk], sside, run[0][4], 8 * run[0][1], run[-1][4], 8 * run[-1][1]),
                    'boomcpp::copy_words<%d>(reinterpret_cast<char*>(&%s) + %d, reinterpret_cast<const char*>(&%s) + %d);   // %s.%s..%s <- %s.%s..%s (%d fields)' % (8 * len(run), dref, 8 * run[0][0], sref, 8 * run[0][1], dref, run[0][3], run[-1][3], sref, run[0][4], run[-1][4], len(run))])
                for x in run: drop.add(x[2])
                n_merged[0] += len(run); n_merged[1] += 1
            i = j + 1
    out = []
    for si, t in enumerate(stmts):
        if si in emit_at: out.extend(emit_at[si])
        if si not in drop: out.append(t)
    return out
# ---- output forwarding (modules/tile.core/gen/vgen_sched.py FORWARD): a feed from the core that is exactly one block move
# is not copied at all; instead fwd_setup() points the core glue's fwd_[k] at the destination fields, so the core's pass
# stores those outputs directly where the sibling reads them.  Both layouts stay pinned by the static_asserts of the move,
# and fwd_index() (a constexpr lookup in the core glue's FORWARD table) fails to compile if the core does not forward
# exactly this range.
FORWARD_FROM = {'core'}
fwd_setup = []; fwd_copies = []   # fwd_copies: the forwarded moves as plain copies (composite driver, no stitched tree)
def forward(inst, src, ls):
    if src not in FORWARD_FROM: return None
    merged = merge(ls); moves = [x for x in merged if x.startswith('boomcpp::copy_words<')]
    if len(moves) != 1 or len(merged) != 3: return None   # exactly: two static_asserts + one block move
    m = re.match(r'boomcpp::copy_words<(\d+)>\(reinterpret_cast<char\*>\(&kids\.(\w+)\.in\) \+ (\d+), reinterpret_cast<const char\*>\(&kids\.(\w+)\.out\) \+ (\d+)\);(.*)$', moves[0])
    assert m and m.group(2) == inst and m.group(4) == src, moves[0]
    n, doff, soff = int(m.group(1)), int(m.group(3)), int(m.group(5))
    fwd_setup.extend(['    ' + x for x in merged if x.startswith('static_assert')])
    fwd_copies.extend(merged)
    fwd_setup.append('    static_assert(FwdSrc::fwd_index(%d, %d) >= 0, "the core glue must forward exactly this output range");' % (soff, n))
    fwd_setup.append('    nd.%s.model.fwd_[FwdSrc::fwd_index(%d, %d)] = reinterpret_cast<uint64_t*>(reinterpret_cast<char*>(&nd.%s.model.ports.in) + %d);%s' % (src, soff, n, inst, doff, m.group(6)))
    return ['// forwarded: the core glue stores these outputs directly into kids.%s.in (fwd_setup below)' % inst]
# ---- input aliasing (iteration 49).  A feed that is exactly one block move from a sibling's outputs is not copied in the
# timed build: alias_setup (inside fwd_setup below) hands the consumer model a pointer to the producer's output struct,
# shifted so that the consumer's own input offsets land on the producer's output words (alias_in_<src>(base, doff, n):
# the model checks doff / n against the range it reads through the pointer and reads that range through it instead of
# ports.in, in every build).  Exact: every read of the range by the consumer (full evaluation, partials, latch) happened
# right after a copy of the whole range or after a copy with no intervening write of the range by the producer (the
# feeds below are called just before the readers, see model.hh eval_pass), so the words read are the ones the copy
# would have stored; the producer's partial evaluations before a reader write only words whose final values they are
# (state-only outputs / explicitly fed words); nothing but the feed wrote the consumer's range.  The check build keeps
# the copies (ports.in holds what it held before: the record overlay, end-of-pass compares and diagnostics are
# unchanged), and the consumer's pre_snapshot() refreshes the range from the alias before a record is packed.
ALIAS = {('dcache', 'lsu'), ('frontend', 'ptw'), ('lsu', 'ptw'), ('lsu', 'dcache'), ('core', 'frontend'), ('core', 'lsu')}
alias_setup = []
def sa_(T, side, f0, o0, f1, o1):
    return 'static_assert(offsetof(%s, %s.%s) - offsetof(%s, %s) == %d && offsetof(%s, %s.%s) - offsetof(%s, %s) == %d, "port layout");' % (T, side, f0, T, side, o0, T, side, f1, T, side, o1)
def alias(inst, src, ls):
    # the feed must be a contiguous constant-offset image: plain copies whose destination fields tile [doff, doff+n) of
    # kids.<inst>.in without gaps and whose source fields sit at the same distances in kids.<src>.out (multi-word fields included)
    if (inst, src) not in ALIAS: return None
    pairs = []
    for t in ls:
        m = re.match(r'kids\.(\w+)\.in\.(\w+) = kids\.(\w+)\.out\.(\w+);$', t)
        assert m and m.group(1) == inst and m.group(3) == src, ('ALIAS: plain copies only', t)
        (do, dn), (so, sn) = layout[inst]['in'][m.group(2)], layout[src]['out'][m.group(4)]
        assert dn == sn, ('ALIAS: width mismatch', t)
        pairs.append((do, so, dn, m.group(2), m.group(4)))
    pairs.sort(); delta = pairs[0][1] - pairs[0][0]
    assert all(so - do == delta for do, so, _, _, _ in pairs), ('ALIAS: not a constant-offset image', inst, src)
    assert all(pairs[i + 1][0] == pairs[i][0] + pairs[i][2] for i in range(len(pairs) - 1)), ('ALIAS: not contiguous', inst, src)
    doff, soff, n = 8 * pairs[0][0], 8 * pairs[0][1], 8 * sum(x[2] for x in pairs)
    alias_setup.append('    ' + sa_(ptype[inst], 'in', pairs[0][3], doff, pairs[-1][3], 8 * pairs[-1][0]))
    alias_setup.append('    ' + sa_(ptype[src], 'out', pairs[0][4], soff, pairs[-1][4], 8 * pairs[-1][1]))
    alias_setup.append('    nd.%s.model.alias_in_%s(reinterpret_cast<const void*>(reinterpret_cast<uintptr_t>(&nd.%s.model.ports.out) + %d - %d), %d, %d);   // kids.%s.in.%s..%s <- kids.%s.out.%s..%s (%d fields)' % (inst, src, src, soff, doff, doff, n, inst, pairs[0][3], pairs[-1][3], src, pairs[0][4], pairs[-1][4], len(pairs)))
    return ['#ifndef BOOMCPP_TRUST_SCHEDULE   // aliased (ALIAS above): the model reads this range through alias_in_%s; the check build keeps the copy' % src] + merge(ls) + ['#endif']
o = ['// GENERATED by gen/split_wiring.py from wiring.inc -- do not edit by hand']
for inst, bysrc in feeds.items():
    for src, ls in bysrc.items():
        o.append('  void feed_%s_%s() {' % (inst, src)); body = forward(inst, src, ls)
        if body is None: body = alias(inst, src, ls)
        o += ['    ' + x for x in (body if body is not None else merge(ls))]; o.append('  }')
    o.append('  void feed_%s() { %s }' % (inst, ' '.join('feed_%s_%s();' % (inst, src) for src in bysrc)))
o.append('  void feed_all() { %s }' % ' '.join('feed_%s();' % inst for inst in feeds))
o.append('  // forwarded feeds as copies: the composite driver (BoomTileModel::evaluate) has no stitched tree, so no fwd_setup')
o.append('  void feed_forwarded() {'); o += ['    ' + x for x in fwd_copies]; o.append('  }')
o.append('  void wire_outputs() {'); o += ['    ' + x for x in merge(outs)]; o.append('  }')
o.append('  // output forwarding (see FORWARD_FROM above): called once by the stitched tree node\'s constructor (harness/gen_merged.py)')
o.append('  template <class Node> void fwd_setup(Node& nd) {')
o.append('    using FwdSrc = std::remove_reference_t<decltype(nd.core.model)>;')
o += fwd_setup
o.append('    // input aliasing (see ALIAS above)')
o += alias_setup
o.append('  }')
# ---- input byte ranges written by each feed (range-limited change checks in model.hh eval_pass, see
# NodeBase::evaluate_if_ranges_changed): pairs (byte offset into kids.<inst>.in, byte length), merged.  A kid's
# inputs are written only by its feed functions (and, for the core, the kid_hook in model.hh, which refreshes the
# core's snapshot itself), so a check limited to the feeds run since the kid's previous evaluation is complete.
def merge_ranges(rs):
    rs = sorted(set(rs)); out = []
    for o_, l in rs:
        if out and out[-1][0] + out[-1][1] >= o_: out[-1] = (out[-1][0], max(out[-1][1], o_ + l - out[-1][0]))
        else: out.append((o_, l))
    return out
feed_ranges = {}
for inst, bysrc in feeds.items():
    for src, ls in bysrc.items():
        rs = []
        for t in ls:
            m = re.match(r'kids\.(\w+)\.in\.(\w+) = ', t); assert m and m.group(1) == inst, t
            off, nw = layout[inst]['in'][m.group(2)]; rs.append((8 * off, 8 * nw))
        feed_ranges[(inst, src)] = merge_ranges(rs)
UNIONS = {'dcache_glue': [('dcache', 'glue')], 'frontend_glue': [('frontend', 'glue')],
          'core_end': [('core', 'glue'), ('core', 'lsu'), ('core', 'ptw')],
          'lsu_end': [('lsu', 'glue'), ('lsu', 'ptw')], 'lsu_first': [('lsu', 'glue'), ('lsu', 'ptw')],
          'ptw_end': [('ptw', 'glue'), ('ptw', 'lsu')]}
o.append('  // input byte ranges (offset, length) written by the feeds named in the table name (see split_wiring.py)')
for name, parts in UNIONS.items():
    rs = merge_ranges(sum((feed_ranges[k] for k in parts), []))
    o.append('  static constexpr uint32_t rng_%s[] = {%s}; static constexpr int n_rng_%s = %d;   // %d bytes' % (name, ', '.join('%d, %d' % x for x in rs), name, len(rs), sum(l for _, l in rs)))
open(os.path.join(D, 'wiring_sched.inc'), 'w').write('\n'.join(o) + '\n')
print({k: {s: len(v) for s, v in d.items()} for k, d in feeds.items()}, 'outputs', len(outs))
print('block moves: %d copied fields merged into %d memcpys' % tuple(n_merged)); print('forwarded feeds:', len(fwd_setup) // 4, 'aliased feeds:', len(alias_setup) // 3)

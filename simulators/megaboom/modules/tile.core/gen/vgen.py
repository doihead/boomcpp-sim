#!/usr/bin/env python3
"""Translate BoomCore.sv (firtool output) glue logic into C++ (glue_gen.hh)."""
import re, sys, json, os
from collections import defaultdict

HERE = os.path.dirname(os.path.abspath(__file__))
WS = os.path.abspath(os.path.join(HERE, '..', '..', '..'))
SV = WS + '/rtl/verilog/BoomCore.sv'
OUT = os.path.join(HERE, '..', 'glue_gen.hh')

# configuration constants: the single source is ../params.hh (constexpr int name = value;)
PARAMS = {m.group(1): int(m.group(2)) for m in
          re.finditer(r'constexpr\s+int\s+(\w+)\s*=\s*(\d+)\s*;', open(os.path.join(HERE, '..', 'params.hh')).read())}
D = PARAMS['decodeWidth']; NIQ = PARAMS['numIssueQueues']
# tapped children: (module, instance) in Kids-bundle order, from the generated composite header
KIDS = re.findall(r'^\s+(\w+)Ports& (\w+);', open(WS + '/build/tile.core_composite.hh').read(), re.M)
TAPPED = {m for m, _ in KIDS}
UNTAPPED_GROUPS = {
    'dec_brmask_logic': [('eval', ['io_is_branch_%d' % w for w in range(D)] + ['io_brupdate_b1_resolve_mask']), ('eval_mask', None)],
    'dispatcher': [('eval_ready', ['io_dis_uops_%d_%d_ready' % (a, b) for a in range(NIQ) for b in range(D)]), ('eval', None)],
    'll_wbarb': [('eval_ready', ['io_in_0_valid']), ('eval', None)],   # in_1_ready = !in_0_valid: final once the memory unit has run
    'ftq_arb': [('eval', None)],
    'csr': [('eval_state', []),   # outputs that are pure functions of the CSR registers (CSRFileModel::write_state_outputs): block 0
            ('eval_decode', ['io_decode_%d_inst' % w for w in range(D)]),
            ('eval_rdata', ['io_rw_addr']),
            ('eval_main', None)],
}
GROUP_OUTS = {
    ('ll_wbarb', 'eval_ready'): ['io_in_1_ready'],
    ('csr', 'eval_state'): re.compile(r'^io_(csr_stall|singleStep|status_(debug|dprv|prv|mxr|sum)|ptbr_(mode|ppn)|fcsr_rm|pmp_\d+_(cfg_[laxwr]|addr|mask)|counters_\d+_eventSel|customCSRs_0_value)$'),
    ('csr', 'eval_decode'): ['io_decode_%d_%s' % (w, f) for w in range(D)
                             for f in ('fp_illegal', 'read_illegal', 'write_illegal', 'write_flush', 'system_illegal')],
    ('csr', 'eval_rdata'): ['io_rw_rdata'],
    ('dec_brmask_logic', 'eval'): ['io_br_tag_%d' % w for w in range(D)] + ['io_br_mask_0'] + ['io_is_full_%d' % w for w in range(D)],
    ('dispatcher', 'eval_ready'): ['io_ren_uops_%d_ready' % w for w in range(D)],
}

def preprocess(text):
    defined = {'SYNTHESIS'}
    out = []; stack = []; active = True
    for line in text.split('\n'):
        s = line.strip()
        m = re.match(r'`(ifdef|ifndef)\s+(\w+)', s)
        if m:
            cond = (m.group(2) in defined) if m.group(1) == 'ifdef' else (m.group(2) not in defined)
            stack.append((active, cond)); active = active and cond; continue
        if s.startswith('`else'):
            pa, cond = stack[-1]; active = pa and not cond; continue
        if s.startswith('`endif'):
            active, _ = stack.pop(); continue
        if not active: continue
        m = re.match(r'`define\s+(\w+)', s)
        if m: defined.add(m.group(1)); continue
        if s.startswith('`'): continue
        out.append(re.sub(r'//.*', '', re.sub(r'/\*.*?\*/', '', line)))
    return '\n'.join(out)

TOK = re.compile(r"""\s*(?:
 (?P<num>\d+'[sS]?[hHdDbBoO][0-9a-fA-FxXzZ_]+|\d+)|
 (?P<id>[A-Za-z_$][A-Za-z0-9_$]*)|
 (?P<op><<<|>>>|===|!==|==|!=|<=|>=|&&|\|\||<<|>>|~&|~\||~\^|\^~|[-+*/%&|^~!<>?:;,()\[\]{}=.@#])
)""", re.X)

def lex(s):
    toks = []; pos = 0; n = len(s)
    while pos < n:
        m = TOK.match(s, pos)
        if not m or m.end() == pos:
            if s[pos:].strip() == '': break
            raise SyntaxError('lex error at: ' + s[pos:pos + 80])
        pos = m.end()
        if m.group('num'): toks.append(('num', m.group('num')))
        elif m.group('id'): toks.append(('id', m.group('id')))
        elif m.group('op'): toks.append(('op', m.group('op')))
    return toks

class P:
    def __init__(self, toks): self.t = toks; self.i = 0
    def peek(self, k=0):
        j = self.i + k
        return self.t[j] if j < len(self.t) else ('eof', '')
    def next(self):
        t = self.t[self.i]; self.i += 1; return t
    def expect(self, v):
        t = self.next()
        if t[1] != v: raise SyntaxError('expected %s got %s near %s' % (v, t, self.t[self.i:self.i + 10]))
        return t
    def accept(self, v):
        if self.peek()[1] == v: self.i += 1; return True
        return False

BINPREC = [['||'], ['&&'], ['|'], ['^', '~^', '^~'], ['&'], ['==', '!=', '===', '!=='],
           ['<', '<=', '>', '>='], ['<<', '>>', '>>>', '<<<'], ['+', '-'], ['*', '/', '%']]

def parse_num(s):
    if "'" not in s: return ('num', int(s), 32)
    w, rest = s.split("'"); rest = rest.lstrip('sS')
    base = {'h': 16, 'd': 10, 'b': 2, 'o': 8}[rest[0].lower()]
    v = re.sub('[xXzZ]', '0', rest[1:].replace('_', ''))
    return ('num', int(v, base), int(w))

def parse_expr(p):
    c = parse_bin(p, 0)
    if p.accept('?'):
        a = parse_expr(p); p.expect(':'); b = parse_expr(p)
        return ('tern', c, a, b)
    return c

def parse_bin(p, lvl):
    if lvl == len(BINPREC): return parse_unary(p)
    a = parse_bin(p, lvl + 1)
    while p.peek()[0] == 'op' and p.peek()[1] in BINPREC[lvl]:
        op = p.next()[1]; b = parse_bin(p, lvl + 1); a = ('bin', op, a, b)
    return a

def parse_unary(p):
    t = p.peek()
    if t[0] == 'op' and t[1] in ('~', '!', '&', '|', '^', '-', '+', '~&', '~|', '~^'):
        p.next(); e = parse_unary(p); return ('un', t[1], e)
    return parse_primary(p)

def parse_primary(p):
    t = p.next()
    if t[0] == 'num': return parse_num(t[1])
    if t[1] == '(':
        e = parse_expr(p); p.expect(')'); return e
    if t[1] == '{':
        first = parse_expr(p)
        if p.peek()[1] == '{':
            p.next(); inner = [parse_expr(p)]
            while p.accept(','): inner.append(parse_expr(p))
            p.expect('}'); p.expect('}')
            e = inner[0] if len(inner) == 1 else ('cat', inner)
            assert first[0] == 'num'
            return ('rep', first[1], e)
        items = [first]
        while p.accept(','): items.append(parse_expr(p))
        p.expect('}')
        return ('cat', items)
    if t[0] == 'id':
        node = ('id', t[1])
        while p.peek()[1] == '[':
            p.next(); a = parse_expr(p)
            if p.accept(':'):
                b = parse_expr(p); p.expect(']')
                node = ('slice', node, a[1], b[1])
            else:
                p.expect(']')
                if node[0] == 'id' and node[1] in ELEM: node = ('islice', node, a, ELEM[node[1]])   # packed-array element
                else: node = ('bit', node, a)
        return node
    raise SyntaxError('unexpected %s near %s' % (t, p.t[p.i:p.i + 10]))

WIDTH = {}; KIND = {}; DRIVEN = set(); ELEM = {}   # ELEM: element width of packed 2-D arrays (wire [n-1:0][w-1:0])
assigns = []; always_stmts = []; instances = []

def parse_range(p):
    if p.peek()[1] == '[':
        p.next(); hi = parse_expr(p); p.expect(':'); lo = parse_expr(p); p.expect(']')
        return hi[1] - lo[1] + 1
    return 1

def parse_stmt(p):
    t = p.peek()
    if t[1] == 'begin':
        p.next(); body = []
        while p.peek()[1] != 'end': body.append(parse_stmt(p))
        p.next(); return ('block', body)
    if t[1] == 'if':
        p.next(); p.expect('('); c = parse_expr(p); p.expect(')')
        a = parse_stmt(p); b = None
        if p.peek()[1] == 'else': p.next(); b = parse_stmt(p)
        return ('if', c, a, b)
    name = p.next()[1]
    p.expect('<='); e = parse_expr(p); p.expect(';')
    return ('nb', name, e)

def parse_module(text):
    toks = lex(text); p = P(toks)
    while p.peek()[1] != 'module': p.next()
    p.next(); p.next(); p.expect('(')
    while not p.accept(')'):
        d = p.next()[1]
        if d == ',': continue
        w = parse_range(p); name = p.next()[1]
        WIDTH[name] = w; KIND[name] = 'in' if d == 'input' else 'out'
    p.expect(';')
    while True:
        t = p.peek()
        if t[1] == 'endmodule': break
        if t[1] in ('wire', 'reg', 'logic'):
            p.next(); w = parse_range(p)
            if p.peek()[1] == '[': ew = parse_range(p); w *= ew
            else: ew = None
            name = p.next()[1]
            if ew is not None: ELEM[name] = ew
            WIDTH[name] = w; KIND[name] = 'reg' if t[1] == 'reg' else 'wire'
            if p.peek()[1] == '[': raise SyntaxError('memory not supported: ' + name)
            if p.accept('='):
                e = parse_expr(p); assigns.append((name, e)); DRIVEN.add(name)
            p.expect(';'); continue
        if t[1] == 'assign':
            p.next(); name = p.next()[1]; p.expect('='); e = parse_expr(p); p.expect(';')
            assigns.append((name, e)); DRIVEN.add(name); continue
        if t[1] == 'always':
            p.next(); p.expect('@'); p.expect('(')
            while not p.accept(')'): p.next()
            always_stmts.append(parse_stmt(p)); continue
        if t[0] == 'id' and p.peek(1)[0] == 'id' and p.peek(2)[1] == '(':
            mod = p.next()[1]; inst = p.next()[1]; p.expect('(')
            conns = []
            while not p.accept(')'):
                if p.accept(','): continue
                p.expect('.'); port = p.next()[1]; p.expect('(')
                if p.peek()[1] == ')': p.next(); continue
                e = parse_expr(p); p.expect(')')
                conns.append((port, e))
            p.expect(';'); instances.append((mod, inst, conns)); continue
        raise SyntaxError('top-level unexpected %s %s' % (t, toks[p.i:p.i + 12]))

def mask(w): return (1 << w) - 1
def ctype(w): return 'u128' if w > 64 else 'uint64_t'

def swidth(e):
    k = e[0]
    if k == 'id': return WIDTH[e[1]]
    if k == 'num': return e[2]
    if k == 'bit': return 1
    if k == 'slice': return e[2] - e[3] + 1
    if k == 'islice': return e[3]
    if k == 'cat': return sum(swidth(x) for x in e[1])
    if k == 'rep': return e[1] * swidth(e[2])
    if k == 'un': return swidth(e[2]) if e[1] in ('~', '-', '+') else 1
    if k == 'bin':
        op = e[1]
        if op in ('+', '-', '*', '/', '%', '&', '|', '^', '~^', '^~'): return max(swidth(e[2]), swidth(e[3]))
        if op in ('<<', '>>', '>>>', '<<<'): return swidth(e[2])
        return 1
    if k == 'tern': return max(swidth(e[2]), swidth(e[3]))
    raise ValueError(e)

def lit(v, w):
    if w > 64 or v >= (1 << 64):
        return '(((u128)0x%xUL << 64) | (u128)0x%xUL)' % (v >> 64, v & mask(64))
    return '0x%xUL' % v

def M(s, w, W=None):
    if w >= 128: return s
    if w == 64 and (W is None or W <= 64): return '(uint64_t)(%s)' % s
    return '((%s) & %s)' % (s, lit(mask(w), w))

def ident(name): return 'v_' + name

def deps_of(e, acc):
    k = e[0]
    if k == 'id': acc.add(e[1])
    elif k == 'bit': deps_of(e[1], acc); deps_of(e[2], acc)
    elif k == 'slice': deps_of(e[1], acc)
    elif k == 'islice': deps_of(e[1], acc); deps_of(e[2], acc)
    elif k == 'cat': [deps_of(x, acc) for x in e[1]]
    elif k == 'rep': deps_of(e[2], acc)
    elif k == 'un': deps_of(e[2], acc)
    elif k == 'bin': deps_of(e[2], acc); deps_of(e[3], acc)
    elif k == 'tern': deps_of(e[1], acc); deps_of(e[2], acc); deps_of(e[3], acc)
    return acc

def g(e, W):
    k = e[0]; big = W > 64
    if k == 'id':
        s = ident(e[1])
        if big and WIDTH[e[1]] <= 64: s = '(u128)' + s
        return s
    if k == 'num': return lit(e[1] & mask(W), W)
    if k == 'bit':
        base = e[1]; bw = swidth(base); b = g(base, bw)
        if e[2][0] == 'num': return '((uint64_t)(%s >> %d) & 1UL)' % (b, e[2][1])
        return 'bitsel(%s, %s)' % (b, g(e[2], swidth(e[2])))
    if k == 'slice':
        base = e[1]; bw = swidth(base); b = g(base, bw)
        hi, lo = e[2], e[3]; w = hi - lo + 1
        s = '(%s >> %d)' % (b, lo) if lo else b
        if bw > 64 and w <= 64:
            s = '(uint64_t)(%s)' % s
            if w < 64: s = M(s, w)
            if big: s = '(u128)' + s
            return s
        if hi != bw - 1: s = M(s, w, bw)
        if big and bw <= 64: s = '(u128)' + s
        return s
    if k == 'islice':
        base = e[1]; bw = swidth(base); ew = e[3]
        s = 'shr(%s, %s * %d)' % (g(base, bw), g(e[2], swidth(e[2])), ew)
        if bw > 64: s = '(uint64_t)(%s)' % s
        s = M(s, ew)
        if big: s = '(u128)' + s
        return s
    if k == 'cat':
        parts = []; sh = 0
        for x in reversed(e[1]):
            w = swidth(x); s = g(x, w)
            if big and w <= 64: s = '(u128)' + s
            parts.append('(%s << %d)' % (s, sh) if sh else s)
            sh += w
        return '(' + ' | '.join(reversed(parts)) + ')'
    if k == 'rep':
        n, x = e[1], e[2]; w = swidth(x); s = g(x, w)
        if w == 1: return '(%s ? %s : 0)' % (s, lit(mask(n), W))
        parts = []
        for i in range(n):
            ss = ('(u128)' + s) if big and w <= 64 else s
            parts.append('(%s << %d)' % (ss, i * w) if i else ss)
        return '(' + ' | '.join(parts) + ')'
    if k == 'un':
        op, x = e[1], e[2]
        if op == '~': return M('~' + g(x, W), W)
        if op == '-': return M('-' + g(x, W), W)
        if op == '+': return g(x, W)
        w = swidth(x); s = g(x, w)
        if op == '!': return '(uint64_t)(%s == 0)' % s
        if op == '&': return '(uint64_t)(%s == %s)' % (s, lit(mask(w), w))
        if op == '|': return '(uint64_t)(%s != 0)' % s
        if op == '^': return 'parity(%s)' % s
        if op == '~&': return '(uint64_t)(%s != %s)' % (s, lit(mask(w), w))
        if op == '~|': return '(uint64_t)(%s == 0)' % s
        raise ValueError(op)
    if k == 'bin':
        op, a, b = e[1], e[2], e[3]
        if op in ('+', '-', '*'): return M('%s %s %s' % (g(a, W), op, g(b, W)), W)
        if op in ('&', '|', '^'): return '(%s %s %s)' % (g(a, W), op, g(b, W))
        if op in ('==', '!=', '<', '<=', '>', '>='):
            wc = max(swidth(a), swidth(b))
            return '(uint64_t)(%s %s %s)' % (g(a, wc), op, g(b, wc))
        if op in ('&&', '||'):
            return '(uint64_t)((%s != 0) %s (%s != 0))' % (g(a, swidth(a)), op, g(b, swidth(b)))
        if op == '<<': return M('shl(%s, %s)' % (g(a, W), g(b, swidth(b))), W)
        if op == '>>': return 'shr(%s, %s)' % (g(a, W), g(b, swidth(b)))
        raise ValueError(op)
    if k == 'tern':
        c = e[1]
        return '(%s ? %s : %s)' % (g(c, swidth(c)), g(e[2], W), g(e[3], W))
    raise ValueError(e)

def gen_assign_rhs(e, w):
    sw = swidth(e); W = max(w, sw); s = g(e, W)
    if W > w: s = M(s, w, W)
    if w > 64 and W <= 64: s = '(u128)' + s
    return s

def main():
    text = preprocess(open(SV).read())
    parse_module(text)
    specs = {}
    for mod, inst, conns in instances:
        if mod in TAPPED:
            d = json.load(open(WS + '/traces/specs/%s.ports.json' % mod))
            specs[inst] = ({x['name']: x['width'] for x in d['inputs']}, {x['name']: x['width'] for x in d['outputs']})
    nodes = []
    for name, e in assigns:
        nodes.append(({name}, deps_of(e, set()), '%s = %s;' % (ident(name), gen_assign_rhs(e, WIDTH[name]))))
    unt_structs = []; latch_calls = []; unt_insts = []
    for mod, inst, conns in instances:
        if mod in TAPPED:
            ins, outs = specs[inst]
            seen = set()
            for port, e in conns:
                if port in ins:
                    seen.add(port)
                    w = ins[port]; rhs = gen_assign_rhs(e, w)
                    code = ('set_arr(kids.%s.in.%s, %s);' if w > 64 else 'kids.%s.in.%s = %s;') % (inst, port, rhs)
                    nodes.append(({'kidin:%s.%s' % (inst, port)}, deps_of(e, set()), code))
                elif port in outs:
                    assert e[0] == 'id', (inst, port, e)
                    w = outs[port]; name = e[1]
                    code = ('%s = get_arr(kids.%s.out.%s);' if w > 64 else '%s = kids.%s.out.%s;') % (ident(name), inst, port)
                    if WIDTH[name] != w: print('WARN width', inst, port, WIDTH[name], w, file=sys.stderr)
                    nodes.append(({name}, set(), code)); DRIVEN.add(name)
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
            sname = 'U_%s_IO' % mod
            unt_insts.append((mod, inst))
            lines = ['struct %s {' % sname, '  struct {']
            for port, e in ins: lines.append('    %s %s;  // %d' % (ctype(swidth(e)), port, swidth(e)))
            lines.append('  } in{};'); lines.append('  struct {')
            for port, n in outs: lines.append('    %s %s;  // %d' % (ctype(WIDTH[n]), port, WIDTH[n]))
            lines.append('  } out{};')
            inn = {p for p, _ in ins}
            if mod == 'BasicDispatcher':
                lines.append('  void copy_bits() {')
                for port, n in outs:
                    m = re.match(r'io_dis_uops_(\d)_(\d)_bits_(\w+)', port)
                    if m:
                        src = 'io_ren_uops_%s_bits_%s' % (m.group(2), m.group(3))
                        lines.append('    out.%s = %s;' % (port, ('in.' + src) if src in inn else '0'))
                lines.append('  }')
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
            lines.append('};')
            unt_structs.append('\n'.join(lines))
            for port, e in ins:
                nodes.append(({'uin:%s.%s' % (inst, port)}, deps_of(e, set()),
                              'u_%s.io.in.%s = %s;' % (inst, port, gen_assign_rhs(e, swidth(e)))))
            outs_left = dict(outs)
            for gname, gdeps in UNTAPPED_GROUPS[inst]:
                if gdeps is None: gd = {'uin:%s.%s' % (inst, p) for p, _ in ins}
                else: gd = {'uin:%s.%s' % (inst, p) for p in gdeps if any(p == q for q, _ in ins)}
                gouts = GROUP_OUTS.get((inst, gname))
                if gouts is None: gouts = list(outs_left.keys())
                code = ['u_%s.%s();' % (inst, gname)]; defs = set()
                for port in gouts:
                    n = outs_left.pop(port)
                    code.append('%s = u_%s.io.out.%s;' % (ident(n), inst, port))
                    defs.add(n); DRIVEN.add(n)
                nodes.append((defs | {'ugrp:%s.%s' % (inst, gname)}, gd, ' '.join(code)))
            latch_calls.append('u_%s.latch();' % inst)
    outlines = []
    for name, k in KIND.items():
        if k == 'out':
            w = WIDTH[name]
            outlines.append(('set_arr(ports.out.%s, %s);' if w > 64 else 'ports.out.%s = %s;') % (name, ident(name)))
    definer = {}
    for i, (defs, deps, code) in enumerate(nodes):
        for d in defs:
            assert d not in definer, d
            definer[d] = i
    sources = {n for n, k in KIND.items() if k in ('in', 'reg')}
    indeg = [0] * len(nodes); users = defaultdict(list)
    for i, (defs, deps, code) in enumerate(nodes):
        for d in deps:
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
    if len(order) != len(nodes):
        left = [i for i in range(len(nodes)) if indeg[i] > 0]
        print('CYCLE among %d nodes' % len(left), file=sys.stderr)
        for i in left[:60]: print('  ', sorted(nodes[i][0]), sorted(nodes[i][1])[:8], file=sys.stderr)
        sys.exit(1)
    regs = [n for n, k in KIND.items() if k == 'reg']
    def gst(s, ind):
        pad = '  ' * ind
        if s[0] == 'block': return ''.join(gst(x, ind) for x in s[1])
        if s[0] == 'if':
            c = s[1]
            r = pad + 'if (%s) {\n' % g(c, swidth(c)) + gst(s[2], ind + 1) + pad + '}'
            if s[3] is not None: r += ' else {\n' + gst(s[3], ind + 1) + pad + '}'
            return r + '\n'
        if s[0] == 'nb': return pad + 'n_%s = %s;\n' % (s[1], gen_assign_rhs(s[2], WIDTH[s[1]]))
        raise ValueError(s)
    o = ['// GENERATED by gen/vgen.py from BoomCore.sv -- do not edit by hand', '#pragma once', '#include "glue_rt.hh"']
    o.extend(unt_structs)
    o.append('template <class Self> struct BoomCoreGlueGen {')
    for n, k in KIND.items():
        if k == 'in': continue
        o.append('  %s %s = 0;' % (ctype(WIDTH[n]), ident(n)))
    def inputs_decl():
        r = []
        for n, k in KIND.items():
            if k == 'in' and n != 'clock':
                if WIDTH[n] > 64: r.append('    [[maybe_unused]] const u128 %s = get_arr(ports.in.%s);' % (ident(n), n))
                else: r.append('    [[maybe_unused]] const uint64_t %s = ports.in.%s;' % (ident(n), n))
        return r
    o.append('  void gen_eval() {')
    o.append('    auto& self = *static_cast<Self*>(this); auto& ports = self.ports; auto& kids = self.kids; (void)kids;')
    o.extend(inputs_decl())
    for i in order:
        o.append('    ' + re.sub(r'\bu_(\w+)\.', r'self.u_\1.', nodes[i][2]))
    for l in outlines: o.append('    ' + l)
    o.append('  }')
    o.append('  void gen_latch() {')
    o.append('    auto& self = *static_cast<Self*>(this); auto& ports = self.ports;')
    o.extend(inputs_decl())
    for r in regs: o.append('    %s n_%s = %s;' % (ctype(WIDTH[r]), r, ident(r)))
    for s in always_stmts: o.append(gst(s, 2).rstrip('\n'))
    for r in regs: o.append('    %s = n_%s;' % (ident(r), r))
    for l in latch_calls: o.append('    self.' + l)
    o.append('  }')
    o.append('};')
    open(OUT, 'w').write('\n'.join(o) + '\n')
    print('nodes', len(nodes), 'regs', len(regs), 'untapped', unt_insts, file=sys.stderr)

if __name__ == '__main__':
    main()

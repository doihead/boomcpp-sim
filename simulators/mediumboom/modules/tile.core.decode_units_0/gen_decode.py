#!/usr/bin/env python3
"""Translate the purely combinational DecodeUnit.sv into C++ (decode_gen.hh).

Supports the Verilog subset firtool emits for this module. Product terms of the
PLA (&{bits of inst / ~inst}) are folded into (inst & MASK) == MATCH tests.
"""
import re, sys

src = open(sys.argv[1]).read()
src = re.sub(r'/\*.*?\*/', '', src, flags=re.S)
src = re.sub(r'//[^\n]*', '', src)

hdr, body = src.split(');', 1)
widths = {}
inputs, outputs = [], []
for m in re.finditer(r'(input|output)\s*(\[(\d+):0\])?\s*([A-Za-z_]\w*)', hdr):
    w = int(m.group(3)) + 1 if m.group(3) else 1
    widths[m.group(4)] = w
    (inputs if m.group(1) == 'input' else outputs).append(m.group(4))

defs = {}
order = []
for stmt in body.split(';'):
    s = stmt.strip()
    if not s or s.startswith('endmodule'):
        continue
    m = re.match(r'wire\s*(\[(\d+):0\])?\s*([A-Za-z_]\w*)\s*(=\s*(.*))?$', s, re.S)
    if m:
        w = int(m.group(2)) + 1 if m.group(2) else 1
        widths[m.group(3)] = w
        if m.group(5) is not None:
            defs[m.group(3)] = m.group(5)
            order.append(m.group(3))
        continue
    m = re.match(r'assign\s+([A-Za-z_]\w*)\s*=\s*(.*)$', s, re.S)
    if m:
        defs[m.group(1)] = m.group(2)
        order.append(m.group(1))
        continue
    raise SystemExit('unparsed: ' + s[:200])

TOK = re.compile(r"\s*(\d+'[hbd][0-9A-Fa-f_]+|\d+|[A-Za-z_]\w*|==|!=|&&|\|\||[{}()\[\]:?,&|^~!+\-])")

def tokenize(s):
    pos, out = 0, []
    s = s.strip()
    while pos < len(s):
        m = TOK.match(s, pos)
        if not m:
            raise SystemExit('tok error at ' + s[pos:pos + 50])
        out.append(m.group(1))
        pos = m.end()
        while pos < len(s) and s[pos].isspace():
            pos += 1
    return out

# AST: ('id',name) ('bit',name,i) ('slice',name,h,l) ('num',w,v) ('cat',[..])
#      ('un',op,x) ('bin',op,a,b) ('tern',c,a,b)
class P:
    def __init__(s, toks): s.t, s.i = toks, 0
    def peek(s): return s.t[s.i] if s.i < len(s.t) else None
    def eat(s, x=None):
        t = s.t[s.i]
        if x is not None and t != x: raise SystemExit(f'expected {x} got {t}')
        s.i += 1; return t
    def expr(s):
        c = s.binop(0)
        if s.peek() == '?':
            s.eat('?'); a = s.expr(); s.eat(':'); b = s.expr()
            return ('tern', c, a, b)
        return c
    PREC = [['||'], ['&&'], ['|'], ['^'], ['&'], ['==', '!=']]
    def binop(s, lvl):
        if lvl == len(s.PREC): return s.unary()
        a = s.binop(lvl + 1)
        while s.peek() in s.PREC[lvl]:
            op = s.eat(); b = s.binop(lvl + 1); a = ('bin', op, a, b)
        return a
    def unary(s):
        t = s.peek()
        if t in ('~', '&', '|', '!', '^'):
            s.eat(); return ('un', t, s.unary())
        return s.primary()
    def primary(s):
        t = s.eat()
        if t == '(':
            e = s.expr(); s.eat(')'); return e
        if t == '{':
            items = [s.expr()]
            while s.peek() == ',':
                s.eat(); items.append(s.expr())
            s.eat('}'); return ('cat', items)
        if "'" in t:
            w, v = t.split("'"); base = {'h': 16, 'b': 2, 'd': 10}[v[0]]
            return ('num', int(w), int(v[1:].replace('_', ''), base))
        if t[0].isdigit():
            return ('num', 32, int(t))
        if s.peek() == '[':
            s.eat('['); h = int(s.eat())
            if s.peek() == ':':
                s.eat(':'); l = int(s.eat()); s.eat(']'); return ('slice', t, h, l)
            s.eat(']'); return ('bit', t, h)
        return ('id', t)

asts = {n: P(tokenize(defs[n])).expr() for n in order}

def width(e):
    k = e[0]
    if k == 'id': return widths[e[1]]
    if k == 'bit': return 1
    if k == 'slice': return e[2] - e[3] + 1
    if k == 'num': return e[1]
    if k == 'cat': return sum(width(x) for x in e[1])
    if k == 'un': return width(e[2]) if e[1] == '~' else 1
    if k == 'bin': return 1 if e[1] in ('==', '!=', '&&', '||') else max(width(e[2]), width(e[3]))
    if k == 'tern': return max(width(e[2]), width(e[3]))

def M(w): return (1 << w) - 1

INST = 'io_enq_uop_inst'
INV = 'cs_decoder_decoded_invInputs'

def inst_bits(e):
    """If e is a concat (or wire defined as a concat) of single inst/~inst bits,
    return list of (bitpos, polarity)."""
    if e[0] == 'id' and e[1] in asts and e[1] not in outputs:
        e = asts[e[1]]
    if e[0] != 'cat': return None
    out = []
    for x in e[1]:
        if x[0] != 'bit': return None
        if x[1] == INST: out.append((x[2], 1))
        elif x[1] == INV: out.append((x[2] + 2, 0))
        else: return None
    return out

def concat_elems(e):
    if e[0] == 'id' and e[1] in asts and e[1] not in outputs and asts[e[1]][0] == 'cat':
        return asts[e[1]][1]
    if e[0] == 'cat': return e[1]
    return None

def red_and(e):
    bits = inst_bits(e)
    if bits is not None:
        mask = match = 0
        for b, p in bits:
            mask |= 1 << b; match |= p << b
        return f'((inst & 0x{mask:X}u) == 0x{match:X}u)'
    el = concat_elems(e)
    if el is not None:
        return '(' + ' & '.join(red_and(x) for x in el) + ')'
    return f'({cg(e)} == 0x{M(width(e)):X}ull)'

def red_or(e):
    el = concat_elems(e)
    if el is not None:
        return '(' + ' | '.join(red_or(x) for x in el) + ')'
    return f'({cg(e)} != 0)'

warn = []
def cg(e):
    """C++ expression (uint64_t value, zero-extended, masked to width(e))."""
    k = e[0]
    if k == 'id':
        n = e[1]
        return f'in.{n}' if n in inputs else n
    if k == 'bit':
        if e[1] == INST: return f'((inst >> {e[2]}) & 1u)'
        if e[1] == INV: return f'((~inst >> {e[2] + 2}) & 1u)'
        return f'(({cg(("id", e[1]))} >> {e[2]}) & 1u)'
    if k == 'slice':
        b = 'inst' if e[1] == INST else cg(('id', e[1]))
        return f'(({b} >> {e[3]}) & 0x{M(e[2] - e[3] + 1):X}ull)'
    if k == 'num': return f'0x{e[2]:X}ull'
    if k == 'cat':
        w = width(e)
        if w > 64: raise SystemExit('wide concat used as value')
        parts, sh = [], w
        for x in e[1]:
            sh -= width(x)
            parts.append(f'((uint64_t){cg(x)} << {sh})' if sh else f'(uint64_t){cg(x)}')
        return '(' + ' | '.join(parts) + ')'
    if k == 'un':
        op, x = e[1], e[2]
        if op == '&': return f'(uint64_t){red_and(x)}'
        if op == '|': return f'(uint64_t){red_or(x)}'
        if op == '!': return f'(uint64_t)!({cg(x)})'
        if op == '~':
            if width(x) != 1: warn.append(str(e)[:100])
            return f'(~{cg(x)} & 0x{M(width(x)):X}ull)'
        raise SystemExit(op)
    if k == 'bin':
        op, a, b = e[1], e[2], e[3]
        if op in ('==', '!='):
            # wide concat compared with 0
            if width(a) > 64 and b[0] == 'num' and b[2] == 0:
                r = red_or(a)
                return f'(uint64_t)!{r}' if op == '==' else f'(uint64_t){r}'
            return f'(uint64_t)({cg(a)} {op} {cg(b)})'
        if op in ('&&', '||'): return f'(uint64_t)({cg(a)} {op} {cg(b)})'
        if width(a) != width(b): warn.append('mixed width ' + op)
        return f'({cg(a)} {op} {cg(b)})'
    if k == 'tern':
        return f'({cg(e[1])} ? {cg(e[2])} : {cg(e[3])})'

# topo order
done, seq = set(), []
def deps(e, acc):
    if isinstance(e, tuple):
        if e[0] in ('id', 'bit', 'slice') and e[1] in asts: acc.add(e[1])
        for x in e[1:]:
            if isinstance(x, (tuple, list)): deps(x, acc)
    elif isinstance(e, list):
        for x in e: deps(x, acc)
    return acc
def visit(n):
    if n in done: return
    done.add(n)
    for d in deps(asts[n], set()): visit(d)
    seq.append(n)
for n in order: visit(n)

lines = []
for n in seq:
    if n == INV: continue
    a = asts[n]
    if n in outputs:
        lines.append(f'  out.{n} = {cg(a)} & 0x{M(widths[n]):X}ull;')
        continue
    # pure product-term concat wires are inlined where used
    if a[0] == 'cat' and inst_bits(('id', n)) is not None:
        continue
    if width(a) > 64:
        continue  # only consumed via reductions (inlined)
    lines.append(f'  const uint64_t {n} = {cg(a)};')

# references to outputs from other wires (none expected)
code = '\n'.join(lines)
code = code.replace('in.io_enq_uop_inst', 'inst')
open(sys.argv[2], 'w').write(
    '// GENERATED by gen_decode.py from rtl/verilog/DecodeUnit.sv (included inside evaluate())\n'
    + code + '\n')
for w in warn: print('WARN', w, file=sys.stderr)

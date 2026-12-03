import re,sys
W=(sys.argv[1] if len(sys.argv) > 1 else '.').rstrip('/')+'/'   # a loop workspace holding rtl/verilog/ and build/
src=open(W+'rtl/verilog/BoomTile.sv').read()
src=re.sub(r'//[^\n]*','',src)
kids={'dcache':'BoomNonBlockingDCache','frontend':'BoomFrontend','core':'BoomCore','lsu':'LSU','ptw':'PTW'}
def fields(f):
    t=open(W+'build/'+f+'_ports.hh').read()
    i=t.index('} in{};')
    fin=re.findall(r'(?:uint64_t|std::array<uint64_t,\d+>) (\w+);',t[:i])
    fout=re.findall(r'(?:uint64_t|std::array<uint64_t,\d+>) (\w+);',t[i:])
    arr=set(re.findall(r'std::array<uint64_t,\d+> (\w+);',t))
    return fin,fout,arr
pin,pout,_=fields('BoomTile')
insts={}
for m in re.finditer(r'\n  (\w+)\s+(?:#\([^;]*?\)\s*)?(\w+) \((.*?)\n  \);',src,re.S):
    insts[m.group(2)]=(m.group(1),re.findall(r'\.(\w+)\s*\(([^)]*)\)',m.group(3)))
# map wire -> source expr
drv={}
for inst,(mod,conns) in insts.items():
    if inst in kids:
        _,fo,_=fields(kids[inst])
        for p,e in conns:
            if p in fo: drv[e.strip()]=f'kids.{inst}.out.{p}'
def expr(e):
    e=e.strip()
    if e in pin: return f'ports.in.{e}'
    if e in drv: return drv[e]
    m=re.fullmatch(r"(\d+)'h([0-9a-fA-F]+)",e)
    if m: return f'0x{m.group(2)}ull'
    if e.startswith('_'): return e   # glue member
    return None
lines=[]; missing=[]
for inst,mod in kids.items():
    fi,fo,arr=fields(mod)
    conns=dict(insts[inst][1])
    for p in fi:
        if p not in conns: missing.append(f'{inst}.{p} unconnected'); continue
        x=expr(conns[p])
        if x is None: missing.append(f'{inst}.{p} <- {conns[p]}'); continue
        lines.append(f'    kids.{inst}.in.{p} = {x};')
# parent outputs
for p in pout:
    if p in drv: lines.append(f'    ports.out.{p} = {drv[p]};')
    else: missing.append(f'out.{p}')
open(W+'modules/tile/wiring.inc','w').write('\n'.join(lines)+'\n')
print('\n'.join(missing),file=sys.stderr)

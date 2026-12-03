#!/usr/bin/env python3
"""Verify the pinned link layout: for each bench, the gem5 and Verilator images
must place every benchmark instruction and data item at the same address with
the same bytes, and enter main() with the same stack pointer.

Usage: check_pinned_layout.py BENCH [BENCH ...]      (run from the ubench dir;
       PINNED_BUILD_DIR=<dir> to check another build tree, e.g. the ports')
Exit status 1 if any bench fails.  Set RISCV_PREFIX to override the toolchain.
"""
import os, re, subprocess, sys, tempfile
from pathlib import Path

PFX = os.environ.get("RISCV_PREFIX", "riscv64-unknown-elf-")
BUILD = Path(os.environ.get("PINNED_BUILD_DIR", "build"))

def run(*cmd):
    return subprocess.run(cmd, capture_output=True, text=True, check=True).stdout

def symbols(elf):
    out = {}
    for line in run(PFX + "nm", "-n", "-S", str(elf)).splitlines():
        p = line.split()
        if len(p) == 4:
            out[p[3]] = (int(p[0], 16), int(p[1], 16), p[2])
        elif len(p) == 3:
            out[p[2]] = (int(p[0], 16), 0, p[1])
    return out

def section_bytes(elf, name):
    with tempfile.NamedTemporaryFile(suffix=".bin") as t:
        subprocess.run([PFX + "objcopy", "-O", "binary", f"--only-section={name}", str(elf), t.name],
                       check=True, capture_output=True)
        return Path(t.name).read_bytes()

def sections(elf):
    out = {}
    for line in run(PFX + "readelf", "-S", "-W", str(elf)).splitlines():
        m = re.match(r"\s*\[\s*\d+\]\s+(\S+)\s+(\S+)\s+([0-9a-f]+)\s+([0-9a-f]+)\s+([0-9a-f]+)", line)
        if m and m.group(1).startswith("."):
            out[m.group(1)] = (int(m.group(3), 16), int(m.group(5), 16), m.group(2))
    return out

def sp_adjust_before_main(dump_text, entry_syms):
    """Sum of `addi sp,sp,imm` executed on the crt path before main is called
    (functions in entry_syms; stops at the call to main).  Returns None if the
    path is not found."""
    total = 0; seen = False
    for fn in entry_syms:
        m = re.search(rf"^[0-9a-f]+ <{fn}>:\n((?:.+\n)+?)(?:\n|\Z)", dump_text, re.M)
        if not m:
            continue
        seen = True
        prev = ""
        for line in m.group(1).splitlines():
            if re.search(r"\t(jal|j|call)\s.*<main>", line):
                return total
            a = re.search(r"\taddi\s+sp,sp,(-?\d+)", line)
            # skip the second half of an `la sp, sym` (auipc sp / addi sp) pair
            if a and not re.search(r"\tauipc\s+sp,", prev):
                total += int(a.group(1))
            prev = line
    return total if seen else None

def disasm(elf, lo, hi):
    out = []
    txt = run(PFX + "objdump", "-d", f"--start-address={lo:#x}", f"--stop-address={hi:#x}", str(elf))
    cur = None
    for line in txt.splitlines():
        m = re.match(r"^([0-9a-f]+) <(\w+)>:", line)
        if m:
            cur = m.group(2); continue
        m = re.match(r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2,8}\s)+)\s*(\S+)\s*(.*)$", line)
        if m:
            out.append((int(m.group(1), 16), m.group(2).strip(), m.group(3), m.group(4), cur))
    return out

def compare_bench_text(g, v, lo, hi):
    dg, dv = disasm(g, lo, hi), disasm(v, lo, hi)
    bad, calls = [], []
    if len(dg) != len(dv):
        return [f"instruction count {len(dg)} vs {len(dv)}"], calls
    for a, b in zip(dg, dv):
        if a[1] == b[1]:
            continue
        if a[0] == b[0] and a[2] == b[2] and a[2] in ("jal", "auipc", "jalr", "j"):
            tgt = re.search(r"<([A-Za-z_]\w*)", b[3])
            calls.append(f"{(tgt.group(1) if tgt else '?')}@{a[4]}")
        elif a[0] == b[0] and a[2] == b[2] and _runtime_data_ref(a[3]) and _runtime_data_ref(b[3]):
            # same load/store/addi, differing only in the offset to a data
            # symbol that lives in the (unpinned) runtime region -- e.g.
            # _sbrk_r's errno.  Reported like a runtime call.
            calls.append(f"{_runtime_data_ref(b[3])}@{a[4]} (data)")
        else:
            bad.append(f"{a[0]:#x}: {a[2]} {a[3]} vs {b[2]} {b[3]}")
    return bad, calls


RUNTIME_END = 0x80020000    # BENCH_TEXT_BASE: everything below is the unpinned runtime


def _runtime_data_ref(operands):
    """Name of the runtime-region symbol an objdump operand comment points at
    ("... # 800003b8 <errno>"), else None."""
    m = re.search(r"#\s*([0-9a-f]+)\s*<([A-Za-z_]\w*)", operands)
    if m and int(m.group(1), 16) < RUNTIME_END:
        return m.group(2)
    return None

def check(bench):
    g, v = BUILD / f"{bench}.gem5.elf", BUILD / f"{bench}.verilator.riscv"
    problems, notes = [], []
    if not g.exists() or not v.exists():
        return [f"missing image(s): {g.exists()=} {v.exists()=}"], notes
    sg, sv = symbols(g), symbols(v)
    secg, secv = sections(g), sections(v)

    # 1. bench text: identical address, size and bytes (includes main)
    for name in (".text.bench",):
        ag, av = secg.get(name), secv.get(name)
        if not ag or not av:
            problems.append(f"{name} missing"); continue
        if ag[0] != av[0]:
            problems.append(f"{name} address {ag[0]:#x} vs {av[0]:#x}")
        bg, bv = section_bytes(g, name), section_bytes(v, name)
        n = sg["__bench_text_end"][0] - sg["__bench_text_start"][0]
        if bg[:n] != bv[:n]:
            # The only tolerated difference: the immediate of a call into the
            # (unpinned) runtime -- malloc, memset, printf... -- whose target
            # address differs between images.  Sizes and addresses still match.
            bad, calls = compare_bench_text(g, v, sg["__bench_text_start"][0], sg["__bench_text_end"][0])
            if bad:
                problems.append("bench text differs beyond runtime-call immediates: " + "; ".join(bad[:3]))
            if calls:
                notes.append("runtime calls from bench code: " + ", ".join(sorted(set(calls))))
        for s in ("__bench_text_start", "__bench_text_end", "__roi_text_start", "__roi_text_end", "__libm_text_end"):
            if sg[s][0] != sv[s][0]:
                problems.append(f"{s} {sg[s][0]:#x} vs {sv[s][0]:#x}")
        # libm text (after the roi slots) must be identical too
        lo, hi = sg["__roi_text_end"][0] - ag[0], sg["__libm_text_end"][0] - ag[0]
        if bg[lo:hi] != bv[lo:hi]:
            bad, calls = compare_bench_text(g, v, sg["__roi_text_end"][0], sg["__libm_text_end"][0])
            if bad:
                problems.append("libm text differs beyond runtime-call immediates: " + "; ".join(bad[:3]))
            if calls:
                notes.append("runtime calls from libm: " + ", ".join(sorted(set(calls))))
    # 1b. pinned libc slots (2026-09-15): same addresses, identical bytes
    #     (call immediates into the unpinned runtime tolerated); the _sbrk
    #     slot is address-only (runtime-provided bodies differ by design).
    for sname in ("__libc_pin_start", "__libc_pin_end", "__sbrk_slot_start", "__sbrk_slot_end"):
        if sname not in sg or sname not in sv:
            problems.append(f"{sname} missing (linker scripts without the pinned-libc block?)")
            break
        if sg[sname][0] != sv[sname][0]:
            problems.append(f"{sname} {sg[sname][0]:#x} vs {sv[sname][0]:#x}")
    else:
        ag = secg.get(".text.bench")
        if ag:
            # Per 2 KiB slot: a member linked into both images must be byte-identical
            # (call immediates into the unpinned runtime tolerated); a member linked
            # into only one image (e.g. memset pulled by libgloss on the RTL side)
            # leaves an empty slot on the other and is only noted.
            bg, bv = section_bytes(g, ".text.bench"), section_bytes(v, ".text.bench")
            base, end = sg["__libc_pin_start"][0], sg["__libc_pin_end"][0]
            SLOT = 2048
            one_sided, calls_all = [], set()
            for k in range((end - base) // SLOT):
                lo, hi = base + k * SLOT - ag[0], base + (k + 1) * SLOT - ag[0]
                cg, cv = bg[lo:hi].rstrip(b"\0"), bv[lo:hi].rstrip(b"\0")
                if not cg and not cv:
                    continue
                if not cg or not cv:
                    one_sided.append(f"slot{k}:{'rtl' if cv else 'gem5'}-only")
                    continue
                if cg != cv:
                    bad, calls = compare_bench_text(g, v, base + k * SLOT, base + k * SLOT + max(len(cg), len(cv)))
                    if bad:
                        problems.append(f"pinned libc slot {k} differs beyond runtime-call immediates: " + "; ".join(bad[:3]))
                    calls_all.update(calls)
            if calls_all:
                notes.append("runtime calls from pinned libc: " + ", ".join(sorted(calls_all)))
            if one_sided:
                notes.append("pinned libc slots linked on one side only: " + ", ".join(one_sided))
        pinned = sorted(n for n, (a, _sz, t) in sg.items()
                        if t in "TtWw" and sg["__libc_pin_start"][0] <= a < sg["__sbrk_slot_end"][0] and n in sv)
        for n in pinned:
            if sg[n][0] != sv[n][0]:
                problems.append(f"pinned libc symbol {n}: {sg[n][0]:#x} vs {sv[n][0]:#x}")
        notes.append(f"pinned libc funcs (both images): {len(pinned)}")

    # 2. bench data sections: same address/size; loaded ones same bytes
    for name in (".sdata.bench", ".sbss.bench", ".rodata.bench", ".data.bench", ".bss.bench"):
        ag, av = secg.get(name), secv.get(name)
        if (ag is None) != (av is None):
            problems.append(f"{name} present on one side only"); continue
        if ag is None:
            continue
        if ag[0] != av[0] or ag[1] != av[1]:
            problems.append(f"{name} addr/size {ag[0]:#x}/{ag[1]:#x} vs {av[0]:#x}/{av[1]:#x}")
        elif ag[2] == "PROGBITS" and section_bytes(g, name) != section_bytes(v, name):
            problems.append(f"{name} bytes differ")
    # 3. every symbol defined by the bench object: same address on both sides
    for o in sorted((BUILD / "obj").glob(f"{bench}.*.gem5.bench.o")):
        for line in run(PFX + "nm", str(o)).splitlines():
            p = line.split()
            if len(p) == 3 and p[1] in "TtDdBbRrSs":
                if p[2] in sg and p[2] in sv and sg[p[2]][0] != sv[p[2]][0]:
                    problems.append(f"symbol {p[2]}: {sg[p[2]][0]:#x} vs {sv[p[2]][0]:#x}")
    # 4. gp, heap base, stack top
    if sg["__global_pointer$"][0] != sv["__global_pointer$"][0]:
        problems.append("gp differs")
    if sg["_end"][0] != sv["_end"][0]:
        problems.append(f"heap base (_end) {sg['_end'][0]:#x} vs {sv['_end'][0]:#x}")
    rtl_sp = sv["__heap_end"][0] + sv["__stack_size"][0]
    if sg["_stack_top"][0] != rtl_sp:
        problems.append(f"stack top gem5 {sg['_stack_top'][0]:#x} vs rtl sp {rtl_sp:#x}")
    # 5. sp adjustment on the crt path before main
    dg = (BUILD / f"{bench}.gem5.dump").read_text(errors="ignore")
    dv = (BUILD / f"{bench}.verilator.dump").read_text(errors="ignore")
    ag, av = sp_adjust_before_main(dg, ["_start"]), sp_adjust_before_main(dv, ["_start", "_start_main"])
    if ag != av:
        problems.append(f"crt sp adjustment before main: gem5 {ag} vs rtl {av}")
    return problems, notes

if __name__ == "__main__":
    benches = sys.argv[1:] or sorted(p.name[:-9] for p in BUILD.glob("*.gem5.elf"))
    bad = 0
    for b in benches:
        probs, notes = check(b)
        if probs:
            bad += 1
            print(f"FAIL {b}: " + "; ".join(probs))
        else:
            print(f"ok   {b}" + (f"   [{'; '.join(notes)}]" if notes else ""))
    print(f"{len(benches) - bad}/{len(benches)} benches pass the pinned-layout check")
    sys.exit(1 if bad else 0)

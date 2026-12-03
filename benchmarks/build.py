#!/usr/bin/env python3
"""Rebuild the 136 benchmark programs from src/ and compare them with the shipped images in bin/.

    python3 benchmarks/build.py                    # build every suite into benchmarks/build/<name>.riscv
    python3 benchmarks/build.py seed generated     # some suites
    python3 benchmarks/build.py --verify-only      # compare benchmarks/build/ with benchmarks/bin/

Suites (sources under src/, see LICENSE.md for each suite's license):
  seed       src/ubench/<B>/bench.c                    36 microbenchmarks
  generated  src/generated_bench/microbench/G_*        50 generated microbenchmarks
  ports      src/val_port/variants/<w>                 22 TACLeBench / LLVM test-suite / BEEBS ports
  embench    src/holdout/microbench/em_*               19 Embench ports
  coremark   src/cmp_port + src/coremark-pro           8 CoreMark-PRO ports
  mibench    src/mibench_port/variants/susan           1 MiBench port

Toolchain: riscv64-unknown-elf-gcc 13.2.0 from Chipyard's riscv-tools (on PATH, or RISCV_BIN=<its bin/>).  The
recipes also produce gem5 images (*.gem5.elf); only the Verilator/Chipyard images (*.verilator.riscv) are used here.

The images in bin/ are the programs the paper's numbers were measured on, with their debug information stripped
(their loaded bytes are unchanged).  A rebuild with the toolchain
above reproduces them: --verify compares the loaded bytes (ELF PT_LOAD segments) of every image in build/ with bin/
and reports, per image, which functions differ.  Whole files are not byte-identical, because the symbol table records
the assembler's temporary file names and a rebuild keeps its debug information.  Two runtimes are used, as when bin/ was built: src/ubench/roi_verilator.c for
most suites and src/ubench/roi_verilator_tma.c (roi_end also prints the TMA counters, which adds cycles after the
measured region) for the 22 ports.
"""
from __future__ import annotations

import argparse, json, os, shutil, subprocess, sys, tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
SRC, BIN, OUT = HERE / "src", HERE / "bin", HERE / "build"
MANIFEST = json.loads((HERE / "manifest.json").read_text())
CMP_VARIANTS = {"cmp_cjpeg_rose64": "cjpeg-rose64", "cmp_core_sml": "core-sml", "cmp_linear_alg_sml": "linear_alg-sml-40x40-sp",
                "cmp_nnet_sml": "nnet-sml", "cmp_parser_12k": "parser-12k", "cmp_radix2_sml": "radix2-sml",
                "cmp_sha_sml": "sha-sml", "cmp_zip_sml": "zip-sml"}
# the seed suite's support files, copied next to the bench dirs of a single-source tree (generated, embench)
UBENCH_SUPPORT = ["Makefile", "common.h", "riscv.h", "riscv_encoding.h", "crt0.S", "syscalls_nosemi.c", "link_gem5.ld", "m5op.S",
                  "gem5", "roi_gem5.c", "roi_verilator.c", "htif.ld", "htif_nano.specs", "check_pinned_layout.py", "port_io.h",
                  "port_io.c", "libgloss_htif.a"]


def names(suite: str) -> list[str]:
    return sorted(n for n, r in MANIFEST["programs"].items() if r["suite"] == suite)


def env() -> dict:
    e = dict(os.environ)
    if os.environ.get("RISCV_BIN"): e["PATH"] = os.environ["RISCV_BIN"] + ":" + e["PATH"]
    return e


def make(cwd: Path, *args: str) -> None:
    cmd = ["make", f"-j{os.cpu_count() or 4}", *args]
    print(f"[build] {cwd.relative_to(HERE) if cwd.is_relative_to(HERE) else cwd}: {' '.join(cmd)}", flush=True)
    p = subprocess.run(cmd, cwd=cwd, env=env(), capture_output=True, text=True)
    if p.returncode: sys.exit(f"[build] make failed in {cwd}:\n{(p.stdout + p.stderr)[-4000:]}")


def take(src: Path, name: str) -> None:
    if not src.exists(): sys.exit(f"[build] {name}: {src} was not produced")
    OUT.mkdir(exist_ok=True); shutil.copy2(src, OUT / f"{name}.riscv")


def single_source_tree(root: Path, benches: list[str]) -> None:
    """The seed recipe applied to <root>/<bench>/bench.c dirs in a scratch copy of the seed runtime."""
    with tempfile.TemporaryDirectory(prefix="bench_build_") as t:
        tree = Path(t)
        for item in UBENCH_SUPPORT:
            s = SRC / "ubench" / item
            (shutil.copytree if s.is_dir() else shutil.copy2)(s, tree / item)
        for b in benches: shutil.copytree(root / b, tree / b)
        make(tree, "all")
        for b in benches: take(tree / "build" / f"{b}.verilator.riscv", b)


def build_seed() -> None:
    make(SRC / "ubench", "all")
    for b in names("seed"): take(SRC / "ubench/build" / f"{b}.verilator.riscv", b)


def build_generated() -> None: single_source_tree(SRC / "generated_bench/microbench", names("generated"))
def build_embench() -> None: single_source_tree(SRC / "holdout/microbench", names("embench"))


def build_ports() -> None:
    ws = names("ports")
    make(SRC / "val_port", f"WORKLOADS={' '.join(ws)}", "MOVED_TO_TRAIN=", "all")
    for w in ws: take(SRC / "val_port/build" / f"{w}.verilator.riscv", w)


def build_coremark() -> None:
    targets = [f"build/{CMP_VARIANTS[n]}.verilator.riscv" for n in names("coremark")]
    make(SRC / "cmp_port", *targets)
    for n in names("coremark"): take(SRC / "cmp_port/build" / f"{CMP_VARIANTS[n]}.verilator.riscv", n)


def build_mibench() -> None:
    ws = [n[3:] for n in names("mibench")]
    make(SRC / "mibench_port", f"WORKLOADS={' '.join(ws)}", "all")
    for w in ws: take(SRC / "mibench_port/build" / f"{w}.verilator.riscv", f"mb_{w}")


SUITES = {"seed": build_seed, "generated": build_generated, "ports": build_ports, "embench": build_embench,
          "coremark": build_coremark, "mibench": build_mibench}


# --- comparison with bin/ ----------------------------------------------------------------------------------------
def tool(t: str) -> str: return (os.environ["RISCV_BIN"] + "/" if os.environ.get("RISCV_BIN") else "") + "riscv64-unknown-elf-" + t


def loaded(path: Path) -> dict[int, int]:
    """address -> byte for every PT_LOAD segment (file-backed part)."""
    out, data = {}, path.read_bytes()
    lines = subprocess.run([tool("readelf"), "-lW", str(path)], capture_output=True, text=True, env=env()).stdout.splitlines()
    for l in lines:
        f = l.split()
        if f and f[0] == "LOAD":
            off, vaddr, filesz = int(f[1], 16), int(f[2], 16), int(f[4], 16)
            for i in range(filesz): out[vaddr + i] = data[off + i]
    return out


def symbols(path: Path) -> list[tuple[int, int, str]]:
    syms = []
    for l in subprocess.run([tool("nm"), "-S", "-n", str(path)], capture_output=True, text=True, env=env()).stdout.splitlines():
        f = l.split()
        if len(f) == 4: syms.append((int(f[0], 16), int(f[1], 16), f[3]))
        elif len(f) == 3: syms.append((int(f[0], 16), 0, f[2]))          # no size (e.g. linker-script markers)
    return syms


def verify() -> int:
    same = roi_only = other = 0
    for n in sorted(MANIFEST["programs"]):
        b, r = OUT / f"{n}.riscv", BIN / f"{n}.riscv"
        if not b.exists(): continue
        if b.read_bytes() == r.read_bytes(): same += 1; continue
        A, B = loaded(b), loaded(r)
        diff = {a for a in A.keys() | B.keys() if A.get(a) != B.get(a)}
        syms = symbols(r); addr = {s: a0 for a0, _, s in syms}
        lo, hi = addr.get("__roi_text_start", 0), addr.get("__roi_text_end", 0)     # the pinned slot holding roi_begin/roi_end
        owners = sorted({"<roi slot>" if lo <= a < hi else next((s for a0, sz, s in syms if a0 <= a < a0 + sz), f"{a:#x}") for a in diff})
        if not diff: same += 1
        elif owners == ["<roi slot>"]: roi_only += 1
        else: other += 1; print(f"[verify] {n}: loaded bytes differ in {owners[:8]}")
    print(f"[verify] {same} identical (loaded bytes), {roi_only} differ only in the ROI marker functions, {other} differ elsewhere")
    return 1 if other else 0


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("suites", nargs="*", help=f"any of {' '.join(SUITES)} (default: all)")
    ap.add_argument("--verify-only", action="store_true")
    a = ap.parse_args()
    if bad := [s for s in a.suites if s not in SUITES]: ap.error(f"unknown suite(s) {bad}")
    if not a.verify_only:
        if shutil.which("riscv64-unknown-elf-gcc", path=env()["PATH"]) is None:
            sys.exit("riscv64-unknown-elf-gcc not found: put Chipyard's riscv-tools bin/ on PATH or set RISCV_BIN")
        for s in a.suites or SUITES: SUITES[s]()
    sys.exit(verify())


if __name__ == "__main__":
    main()

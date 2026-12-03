#!/usr/bin/env python3
"""Co-simulation: a stitched boomcpp SoC checked live against the Verilator trace simulator, no trace files.

The trace simulator (harness/rtl/bct.mk build) streams every tapped module's record per cycle through a FIFO
(+bct_stream=); tools/cosim_main.cc, built against the stitched tree, consumes it in lockstep and stops at the
first divergence (report + ring dump of the last cycles as .bct files).  Storage is O(ring), the RTL run is as
fast as a trace run without the .bct writes.

  python3 harness/cosim.py --tree <stitched tree with build/> --elf <bench.elf> [--sim SIM] [--specs DIR]
         [--kind ubench|ckpt --roi-skip N --roi-insts N] [--out DIR] [--ring N] [--chunk N] [--max-cycles N]
         [--bct-dir DIR] [--only id,id] [--timeout S] [--rebuild]

Defaults: Medium trace sim (sims/verilator/simulator-...-CkptMediumBoomV3HumanCommitLogTMAConfig-trace) and
traces/specs; for Mega pass --sim .../CkptMegaBoomV3HumanCommitLogTMAConfig-trace --specs configs/mega/specs.
Exit code = the cosim driver's (0 MATCH, 1 MISMATCH, 2 setup error, 3 RTL died); result.json in --out."""
import argparse, json, os, re, shutil, subprocess, sys, time
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent          # boomcpp/
CHIPYARD = HERE / "chipyard"
SIM_DEFAULT = CHIPYARD / "sims/verilator/simulator-chipyard.harness-CkptMediumBoomV3HumanCommitLogTMAConfig-trace"
SPECS_DEFAULT = HERE / "traces" / "specs"
ROI_START_PC = "8000052c"
MARK_RE = re.compile(r"ROI_(ARM|START|END) cycle=\s*(\d+)(?:\s+retired_after_arm=\s*(\d+))?")
CYC_RE = re.compile(r"after\s+(\d+)\s+simulation cycles")
STREAM_RE = re.compile(r"\[bct\] (streamed|stream) (\d+|write failed|flush failed)")


def build_cosim(tree: Path, rebuild: bool = False, cxx: str = "g++", portable: bool = False) -> Path:
    """Build build/cosim_merged in a stitched tree (any tree that builds check_bin: the repo's kernel/stream.hh and
    tools/cosim_main.cc are used when the tree predates them, via the include order).  portable=True builds
    build/cosim_merged_portable for the cluster nodes: x86-64-v3, static libstdc++/libgcc and (when available) zstd."""
    b = tree / "build"; out = b / ("cosim_merged_portable" if portable else "cosim_merged")
    src = HERE / "tools" / "cosim_main.cc"; hdr = HERE / "kernel" / "stream.hh"
    if (tree / "tools" / "cosim_main.cc").exists(): src = tree / "tools" / "cosim_main.cc"
    if out.exists() and not rebuild and out.stat().st_mtime > max(src.stat().st_mtime, hdr.stat().st_mtime): return out
    r = subprocess.run(["make", "-C", str(tree), "check_bin"], capture_output=True, text=True)   # merged_tree.hh, port headers, trace.o
    if r.returncode: sys.exit(f"cosim: make check_bin failed in {tree}:\n{(r.stdout + r.stderr)[-3000:]}")
    # portable: fully static.  The worker containers run an older glibc than the head (GLIBC_2.38 not found, 2026-10-13),
    # and the driver needs no dlopen/NSS, so -static is safe.
    zstd_a = Path("/usr/lib/x86_64-linux-gnu/libzstd.a")
    arch = ["-march=x86-64-v3", "-static"] if portable else ["-march=native"]
    zstd = [str(zstd_a)] if portable and zstd_a.exists() else ["-lzstd"]
    cmd = [cxx, "-O3", *arch, "-std=c++20", "-Wall", "-Wextra", f"-I{tree}", f"-I{b}", f"-I{HERE}", '-DMERGED_TREE_HDR="merged_tree.hh"',
           str(src), str(b / "trace.o"), *zstd, "-o", str(out)]
    r = subprocess.run(cmd, cwd=tree, capture_output=True, text=True)
    if r.returncode: sys.exit(f"cosim: build failed:\n{' '.join(cmd)}\n{(r.stdout + r.stderr)[-4000:]}")
    return out


def sim_argv(sim: str, elf: str, specs: str, fifo: str, chunk: int, max_cycles: int, kind: str, warmup: int, roi: int,
             bct_dir: str | None, only: str | None, verbose: bool = False) -> list[str]:
    # no +verbose by default: the commit log roughly halves the RTL speed and cosim does not need it (the ROI_* marks
    # of WithRetireCountStop are unconditional printfs)
    argv = [sim, "+permissive", f"+max-cycles={max_cycles}", f"+bct_specs={specs}", f"+bct_stream={fifo}", f"+bct_stream_chunk={chunk}"]
    if verbose: argv.insert(3, "+verbose")
    if bct_dir: argv.append(f"+bct_dir={bct_dir}")
    if only: argv.append(f"+bct_only={only}")
    if kind == "ckpt": argv += [f"+roi_start_pc={ROI_START_PC}", f"+roi_skip={warmup}", f"+roi_insts={roi}", "+dump-tma-counters"]
    argv += [f"+loadmem={elf}", "+permissive-off", elf]
    return argv


def run(tree: Path, sim: Path, elf: Path, specs: Path, out: Path, kind: str = "ubench", warmup: int = 0, roi: int = 0,
        ring: int = 16384, chunk: int = 1024, max_cycles: int = 400_000_000, cosim_max_cycles: int | None = None,
        bct_dir: Path | None = None, only: str | None = None, timeout_s: int = 7 * 86400, env_sh: Path | None = None,
        progress: int = 1_000_000, rebuild: bool = False, verbose: bool = False, binary: Path | None = None,
        sim_env: dict | None = None, heartbeat=None, heartbeat_s: int = 1800) -> dict:
    """One co-simulation.  `binary` = a prebuilt cosim_merged (cluster workers: no tree/build on the node);
    `sim_env` = environment for the RTL process (e.g. LD_LIBRARY_PATH of shipped conda libs) instead of env.sh;
    `heartbeat()` is called every heartbeat_s seconds while both sides run (cluster workers upload the logs)."""
    out.mkdir(parents=True, exist_ok=True)
    binary = binary or build_cosim(tree, rebuild)
    fifo = out / "bct.fifo"
    if fifo.exists(): fifo.unlink()
    os.mkfifo(fifo)
    dump = out / "dump"; shutil.rmtree(dump, ignore_errors=True)
    cosim_cmd = [str(binary), "--stream", str(fifo), "--ring", str(ring), "--dump-dir", str(dump), "--progress", str(progress), "--json", str(out / "cosim.json")]
    if cosim_max_cycles: cosim_cmd += ["--max-cycles", str(cosim_max_cycles)]
    argv = sim_argv(str(sim), str(elf), str(specs), str(fifo), chunk, max_cycles, kind, warmup, roi, str(bct_dir) if bct_dir else None, only, verbose)
    sim_cmd = ["bash", "-c", f'source "{env_sh}" >/dev/null 2>&1; exec "$@"', "sim", *argv] if env_sh else argv
    res = {"tree": str(tree), "sim": str(sim), "elf": str(elf), "kind": kind, "cosim_cmd": cosim_cmd, "sim_argv": argv, "ring": ring, "chunk": chunk}
    t0 = time.time()
    with open(out / "cosim.log", "w") as cl, open(out / "sim.log", "w") as sl, open(out / "sim.err", "w") as se:
        # the reader first: both sides block in open() until the other end of the FIFO is there
        pc = subprocess.Popen(cosim_cmd, stdout=cl, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
        ps = subprocess.Popen(sim_cmd, cwd=out, stdout=sl, stderr=se, stdin=subprocess.DEVNULL, env=sim_env)
        timed_out = False; last_hb = time.time()
        while True:
            if ps.poll() is not None and pc.poll() is not None: break
            if time.time() - t0 > timeout_s: timed_out = True; break
            if heartbeat and time.time() - last_hb > heartbeat_s:
                last_hb = time.time()
                try: heartbeat()
                except Exception: pass
            if pc.poll() is not None and ps.poll() is None and not (out / "cosim.json").exists(): break   # reader died before any result (e.g. loader error): the RTL would block in open() forever
            if pc.poll() is not None and ps.poll() is None and time.time() - t_after(pc) > 300: break   # RTL did not react to the closed FIFO
            if ps.poll() is not None and pc.poll() is None and time.time() - t_after(ps) > 300: break   # reader stuck after the RTL ended
            time.sleep(0.5)
        for p in (ps, pc):
            if p.poll() is None:
                p.kill(); p.wait()
    res.update(wall_s=round(time.time() - t0, 1), sim_rc=ps.returncode, cosim_rc=pc.returncode, timed_out=timed_out)
    err = (out / "sim.err").read_text(errors="replace") + (out / "sim.log").read_text(errors="replace")   # PASSED goes to stdout without +verbose
    res["rtl_passed"] = "*** PASSED ***" in err
    res["marks"] = {m[1].lower() + "_cycle": int(m[2]) for m in MARK_RE.finditer(err)}
    res["marks"].update({m[1].lower() + "_retired": int(m[3]) for m in MARK_RE.finditer(err) if m[3]})
    m = CYC_RE.search(err); res["harness_cycles"] = int(m[1]) if m else None
    res["bct_log"] = [l for l in err.splitlines() if l.startswith("[bct]")][-6:]
    cj = out / "cosim.json"
    res["cosim"] = json.loads(cj.read_text()) if cj.exists() else None
    tail = (out / "cosim.log").read_text(errors="replace").splitlines()
    res["cosim_result"] = next((l for l in reversed(tail) if l.startswith(("MATCH", "MISMATCH"))), None)
    res["dump"] = str(dump) if dump.exists() else None
    if fifo.exists(): fifo.unlink()
    (out / "result.json").write_text(json.dumps(res, indent=1))
    return res


_ends: dict = {}
def t_after(p) -> float:
    """Wall time at which process p was first seen finished (for the 'other side stuck' timeouts)."""
    if p.pid not in _ends: _ends[p.pid] = time.time()
    return _ends[p.pid]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--tree", required=True, type=Path, help="stitched tree (modules.yaml + modules/ + kernel/ + build/)")
    ap.add_argument("--elf", type=Path, help="program or checkpoint ELF (not needed with --build-only)")
    ap.add_argument("--build-only", action="store_true", help="only build the driver in <tree>/build and print its path")
    ap.add_argument("--portable", action="store_true", help="with --build-only: cosim_merged_portable for the cluster nodes (x86-64-v3, static libstdc++/zstd)")
    ap.add_argument("--sim", type=Path, default=SIM_DEFAULT)
    ap.add_argument("--specs", type=Path, default=SPECS_DEFAULT)
    ap.add_argument("--out", type=Path, default=None, help="output dir (default: tmp/boomcpp_cosim/<elf stem>)")
    ap.add_argument("--kind", choices=["ubench", "ckpt"], default="ubench")
    ap.add_argument("--roi-skip", type=int, default=0); ap.add_argument("--roi-insts", type=int, default=0)
    ap.add_argument("--ring", type=int, default=16384, help="cycles kept for the mismatch dump")
    ap.add_argument("--chunk", type=int, default=1024, help="cycles per stream chunk")
    ap.add_argument("--max-cycles", type=int, default=400_000_000, help="RTL +max-cycles (harness cycles)")
    ap.add_argument("--cosim-max-cycles", type=int, default=None, help="stop the comparison after N core cycles")
    ap.add_argument("--bct-dir", type=Path, default=None, help="also write the .bct files (validation)")
    ap.add_argument("--only", default=None, help="+bct_only subset")
    ap.add_argument("--timeout", type=int, default=7 * 86400)
    ap.add_argument("--progress", type=int, default=1_000_000)
    ap.add_argument("--env", type=Path, default=CHIPYARD / "env.sh", help="chipyard env.sh sourced for the sim (conda libs); '' to skip")
    ap.add_argument("--rebuild", action="store_true")
    ap.add_argument("--verbose", action="store_true", help="RTL +verbose (commit log in sim.err; ~2x slower)")
    a = ap.parse_args()
    if a.build_only:
        print(build_cosim(a.tree.resolve(), a.rebuild, portable=a.portable)); return
    if not a.elf: ap.error("--elf is required (or --build-only)")
    if a.kind == "ckpt" and not a.roi_insts: ap.error("--kind ckpt needs --roi-skip/--roi-insts")
    out = a.out or (HERE.parent / "tmp" / "boomcpp_cosim" / a.elf.stem)
    env_sh = a.env if str(a.env) and Path(a.env).exists() else None
    res = run(a.tree.resolve(), a.sim.resolve(), a.elf.resolve(), a.specs.resolve(), out.resolve(), a.kind, a.roi_skip, a.roi_insts, a.ring, a.chunk,
              a.max_cycles, a.cosim_max_cycles, a.bct_dir.resolve() if a.bct_dir else None, a.only, a.timeout, env_sh, a.progress, a.rebuild, a.verbose)
    c = res["cosim"] or {}
    print(f"cosim {a.elf.name}: {res['cosim_result'] or 'no result'} | rtl rc={res['sim_rc']} passed={res['rtl_passed']} harness_cycles={res['harness_cycles']} "
          f"marks={res['marks']} | wall={res['wall_s']}s | {out}")
    sys.exit(res["cosim_rc"] if res["cosim_rc"] is not None else 2)


if __name__ == "__main__":
    main()

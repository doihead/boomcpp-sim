#!/usr/bin/env python3
"""Local RTL stage for a config that already exists in the local Chipyard tree: elaborate -> hierarchy/manifest/specs ->
inject taps -> tapped Verilator trace simulator.  Same steps as pipeline/run_pipeline.py rtl_stage, WITHOUT
chipyard_state.apply / ckpt_config.ensure (those rewrite the local tree).  Outputs configs/<name>/
{modules.yaml, specs/, hierarchy.json, rtl/verilog/*.sv} and the simulator
sims/verilator/simulator-chipyard.harness-<config>-trace.

  python3 pipeline/build_rtl_local.py --config CkptMegaBoomV3HumanCommitLogTMAConfig --base MegaBoomV3HumanCommitLogTMAConfig --name mega
"""
import argparse, json, shutil, subprocess, sys, time
from pathlib import Path

HERE = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(HERE))
import yaml
from pipeline import hierarchy, manifest, specs

CHIPYARD = HERE / "chipyard"


def sh(cmd: str, cwd: Path, log) -> int:
    log.write(f"\n$ {cmd}\n"); log.flush()
    p = subprocess.run(["bash", "-lc", f"source {CHIPYARD}/env.sh >/dev/null 2>&1; {cmd}"], cwd=cwd, stdout=log, stderr=subprocess.STDOUT)
    return p.returncode


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--config", required=True, help="Chipyard config class (must exist in the local tree)")
    ap.add_argument("--base", required=True, help="base config name the manifest rules key on (e.g. MegaBoomV3HumanCommitLogTMAConfig)")
    ap.add_argument("--name", required=True, help="boomcpp config name -> configs/<name>/")
    ap.add_argument("--jobs", type=int, default=12)
    ap.add_argument("--skip-elab", action="store_true")
    a = ap.parse_args()
    sims = CHIPYARD / "sims/verilator"; out = HERE / "configs" / a.name; out.mkdir(parents=True, exist_ok=True)
    logp = out / "build_rtl.log"; t = {}
    with open(logp, "a") as log:
        t0 = time.time()
        if not a.skip_elab and sh(f"make verilog CONFIG={a.config} -j{a.jobs}", sims, log): sys.exit(f"elaboration failed, see {logp}")
        t["elaborate_s"] = round(time.time() - t0)
        gen = sims / "generated-src" / f"chipyard.harness.TestHarness.{a.config}" / "gen-collateral"
        h = hierarchy.build(gen); (out / "hierarchy.json").write_text(json.dumps(h, indent=1))
        rules = yaml.safe_load((HERE / "pipeline/rules_boom.yaml").read_text())
        man = manifest.derive(h, rules, a.base)
        sd = out / "specs"; shutil.rmtree(sd, ignore_errors=True); specs.generate(gen, man, sd, python=sys.executable)
        man = manifest.derive(h, rules, a.base, specs_dir=sd)
        (out / "modules.yaml").write_text(yaml.safe_dump(man, sort_keys=False, width=200))
        vd = out / "rtl" / "verilog"; vd.mkdir(parents=True, exist_ok=True)
        for e in man["modules"]:
            f = gen / f"{e['module']}.sv"
            if f.exists(): shutil.copy(f, vd / f.name)
        for f in ("TestHarness.sv", "ChipTop.sv", "TestDriver.v", "DigitalTop.sv", "BoomPipelineTraceDevice.sv"):
            if (gen / f).exists(): shutil.copy(gen / f, vd / f)
        # bct.mk re-runs inject_taps with $(BOOMCPP)/modules.yaml and compiles the sampler from $(BOOMCPP): give it a PERSISTENT
        # dir with this config's manifest (the pipeline's /tmp dir vanished and left the generated VTestDriver.mk dangling)
        bc = out / "rtl_build"
        for rel in ("harness/rtl/bct.mk", "harness/rtl/bct_hook.sv", "harness/rtl/bct_sampler.cc", "harness/rtl/bct_main.cc",
                    "harness/rtl/inject_taps.py", "kernel/trace.cc", "kernel/trace.hh", "kernel/bits.hh"):
            (bc / rel).parent.mkdir(parents=True, exist_ok=True); shutil.copy(HERE / rel, bc / rel)
        shutil.copy(out / "modules.yaml", bc / "modules.yaml")
        r = subprocess.run([sys.executable, str(bc / "harness/rtl/inject_taps.py"), str(gen), str(bc / "modules.yaml")], capture_output=True, text=True)
        log.write(r.stdout + r.stderr)
        if r.returncode: sys.exit(f"tap injection failed, see {logp}")
        t1 = time.time()
        if sh(f"make -f Makefile -f {bc}/harness/rtl/bct.mk trace CONFIG={a.config} BOOMCPP={bc} -j{a.jobs}", sims, log):
            sys.exit(f"trace simulator build failed, see {logp}")
        t["verilate_s"] = round(time.time() - t1)
    simp = sims / f"simulator-chipyard.harness-{a.config}-trace"
    print(json.dumps({"ok": simp.exists(), "sim": str(simp), "modules": len(man["modules"]), "timings": t, "out": str(out)}))


if __name__ == "__main__":
    main()

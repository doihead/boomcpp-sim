#!/usr/bin/env python3
"""Pin the Chipyard RTL the golden traces are built from, and bring a Chipyard checkout to it.

The simulators in this repository are cycle-exact against one RTL state: the `chia-fast-sim-artifact` branch of
ucb-bar/chipyard, whose submodules point at the `chia-fast-sim-artifact` branches of riscv-boom/riscv-boom (the BOOM
revision) and ucb-bar/testchipip (SimDRAM with MAP_NORESERVE, so the 64 GiB memory maps on ordinary hosts).  That
branch also defines the Ckpt<Config> variants the trace simulators are built from (pipeline/ckpt_config.py).
configs/chipyard_pin.json records the exact commits:

  load(path) -> dict                   the pin, with "digest" (used to stamp outputs) and the submodule commits
  apply(pin, chipyard_dir)             fetch + check out the pinned commit and its two submodules; idempotent
  check(pin, chipyard_dir) -> list     what differs between a checkout and the pin ([] = matches)

  python -m pipeline.chipyard_state check configs/chipyard_pin.json /path/to/chipyard
  python -m pipeline.chipyard_state apply configs/chipyard_pin.json /path/to/chipyard
"""
from __future__ import annotations
import argparse, json, subprocess, sys
from pathlib import Path


def _git(d, *args, check=True) -> str:
    return subprocess.run(["git", "-C", str(d), *args], capture_output=True, text=True, check=check).stdout


def load(path) -> dict:
    pin = json.loads(Path(path).read_text())
    pin["digest"] = pin["commit"][:16]
    pin["base_commit"] = pin["commit"]                     # names the pipeline's metadata uses
    return pin


def check(pin: dict, chipyard) -> list[str]:
    cy = Path(chipyard); diffs = []
    head = _git(cy, "rev-parse", "HEAD", check=False).strip()
    if head != pin["commit"]: diffs.append(f"chipyard at {head[:12] or '?'}, pin {pin['commit'][:12]}")
    for sm, info in pin["submodules"].items():
        h = _git(cy / sm, "rev-parse", "HEAD", check=False).strip()
        if h != info["commit"]: diffs.append(f"{sm} at {h[:12] or '?'}, pin {info['commit'][:12]}")
    if _git(cy, "status", "--short", "--untracked-files=no", "--", *pin["rtl_paths"], check=False).strip():
        diffs.append(f"local modifications under {' '.join(pin['rtl_paths'])}")
    return diffs


def apply(pin: dict, chipyard, log=print) -> dict:
    cy = Path(chipyard)
    diffs = check(pin, cy)
    if not diffs: return {"applied": False, "reason": "checkout already matches the pin", "digest": pin["digest"]}
    for d in diffs: log(f"[rtl-state] {d}")
    _git(cy, "stash", "--include-untracked", check=False)             # keep the node's own edits out of the way
    _git(cy, "fetch", "--quiet", pin["repo"], pin["branch"])
    _git(cy, "checkout", "--force", pin["commit"])
    _git(cy, "submodule", "sync", "--", *pin["submodules"])
    _git(cy, "submodule", "update", "--init", "--force", "--", *pin["submodules"])
    left = check(pin, cy)
    if left: raise RuntimeError("Chipyard checkout does not match the pin after apply: " + "; ".join(left))
    log(f"[rtl-state] checked out {pin['branch']} @ {pin['commit'][:12]} with {', '.join(pin['submodules'])}")
    return {"applied": True, "digest": pin["digest"]}


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["check", "apply"]); ap.add_argument("pin"); ap.add_argument("chipyard")
    a = ap.parse_args(); pin = load(a.pin)
    if a.cmd == "check":
        d = check(pin, a.chipyard); print("\n".join(d) if d else "matches the pin"); sys.exit(1 if d else 0)
    print(apply(pin, a.chipyard))


if __name__ == "__main__":
    main()

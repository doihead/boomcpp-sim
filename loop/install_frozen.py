#!/usr/bin/env python3
"""Install each module's latest frozen entry from its loop DB into the configuration's modules directory.
  python loop/install_frozen.py --config mega          -> configs/mega/modules/<id>/...
  python loop/install_frozen.py                        -> legacy layout: loops/<id>/loop.db -> modules/<id>/"""
import argparse, glob, shutil, sqlite3, sys
from pathlib import Path
HERE = Path(__file__).resolve().parent.parent; sys.path.insert(0, str(HERE / "loop"))
from db import unpack_module_dir
ap = argparse.ArgumentParser(); ap.add_argument("--config", default=""); ap.add_argument("--allow-unfrozen", action="store_true", help="fall back to the best entry when a module has no frozen one")
a = ap.parse_args()
loops = HERE / "loops" / a.config if a.config else HERE / "loops"; mods = HERE / "configs" / a.config / "modules" if a.config else HERE / "modules"
mods.mkdir(parents=True, exist_ok=True); n = 0; missing = []
for db in sorted(glob.glob(str(loops / "*/loop.db"))):
    mid = Path(db).parent.name
    c = sqlite3.connect(db); c.row_factory = sqlite3.Row
    e = c.execute("select entry_id, iteration, traces_total, source_blob from entries where frozen=1 order by traces_total desc, iteration desc limit 1").fetchone()
    if not e and a.allow_unfrozen: e = c.execute("select entry_id, iteration, traces_total, source_blob from entries where build_ok=1 order by matched_cycles desc, iteration desc limit 1").fetchone()
    if not e: missing.append(mid); continue
    d = mods / mid
    if d.exists(): shutil.rmtree(d)
    unpack_module_dir(e["source_blob"], d); n += 1
    print(f"{mid:50} <- {e['entry_id']} (iter {e['iteration']}, {e['traces_total']} traces)")
print(f"installed {n} modules into {mods}" + (f"; NOT frozen: {missing}" if missing else ""))

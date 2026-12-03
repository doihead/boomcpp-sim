#!/usr/bin/env python3
"""Materialise a speed-loop entry's tree as a donor configuration for conversions.
  python loop/extract_speed_tree.py <entry_id> <config name, e.g. medium_fast> [--base medium]
Creates configs/<name>/tree/ (kernel, harness, tools, tests, docs, Makefile, THREADS, modules) from the entry's blob and
configs/<name>/{modules -> tree/modules, modules.yaml, specs, corpus.json, rtl} pointing at the base configuration's."""
import argparse, base64, io, json, os, shutil, sqlite3, sys, tarfile, time
from pathlib import Path
HERE = Path(__file__).resolve().parent.parent
ap = argparse.ArgumentParser(); ap.add_argument("entry"); ap.add_argument("name"); ap.add_argument("--base", default="medium"); ap.add_argument("--db", default=str(HERE / "loops/speed/loop.db"))
a = ap.parse_args()
c = sqlite3.connect(a.db); c.row_factory = sqlite3.Row
e = c.execute("select * from entries where entry_id=?", (a.entry,)).fetchone()
if not e: sys.exit(f"no entry {a.entry}")
d = HERE / "configs" / a.name; shutil.rmtree(d, ignore_errors=True); (d / "tree").mkdir(parents=True)
with tarfile.open(fileobj=io.BytesIO(base64.b64decode(e["source_blob"])), mode="r:gz") as tf: tf.extractall(d / "tree")
os.symlink("tree/modules", d / "modules")
base = HERE / "configs" / a.base
for fn, target in (("modules.yaml", f"../{a.base}/modules.yaml"), ("specs", f"../{a.base}/specs"), ("rtl", f"../{a.base}/rtl"), ("corpus.json", f"../{a.base}/corpus.json" if (base / "corpus.json").exists() else "../../traces/corpus_v1.json")):
    os.symlink(target, d / fn)
sc = json.loads(e["score_json"] or "{}")
(d / "SOURCE.md").write_text(f"# {a.name}: speed-loop entry {a.entry} (iteration {e['iteration']})\nmean {e['cycles_per_second']:,.0f} cyc/s over {sc.get('t', {}).get('programs')} training programs; G1 {sc.get('g1', {}).get('matched')}/{sc.get('g1', {}).get('traces')} (cap {sc.get('g1', {}).get('cap')}); G2 {sc.get('g2', {}).get('passed')}/{sc.get('g2', {}).get('programs')}; full-length confirmation: {sc.get('g1_full', {}).get('ok', 'not recorded')}.\nExtracted {time.strftime('%Y-%m-%dT%H:%M:%S')} from {a.db}.  modules.yaml/specs/rtl/corpus are the `{a.base}` configuration's.\n\n## Agent note\n{e['changes_summary']}\n")
print(f"{d}: tree with {sum(1 for _ in (d / 'tree').rglob('*'))} files; modules: {len(list((d / 'tree' / 'modules').iterdir()))}; {e['cycles_per_second']:,.0f} cyc/s")

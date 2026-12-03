#!/usr/bin/env python3
"""Speed-loop contract check (pinned; run by the agent as ./contract-check.sh and by the official eval).

  contract_check.py --root <tree> --pinned pinned.json [--json out]

Checks
  1. pinned files are byte-identical to the head's copies (sha256 list in pinned.json);
  2. modules/ holds exactly the manifest's module directories (one per Chisel instance, plus
     `harness`), each with a model.hh: nothing merged, split, added or removed;
  3. no module file includes another module's directory (functionality stays where it is; modules
     talk through the tree's wiring, not by reaching into each other's sources);
  4. every module snapshot hook is reachable: the tree header must include kernel/check.hh
     (the build itself proves the CheckNode interface compiles).
Prints OK or FAIL with reasons; exit 0/1."""
import argparse, hashlib, json, re, sys
from pathlib import Path

def sha256(p: Path) -> str:
    return hashlib.sha256(p.read_bytes()).hexdigest()

def main():
    ap = argparse.ArgumentParser(); ap.add_argument('--root', default='.'); ap.add_argument('--pinned', required=True); ap.add_argument('--json')
    a = ap.parse_args(); root = Path(a.root); pinned = json.loads(Path(a.pinned).read_text()); bad = []
    for rel, h in pinned['files'].items():
        p = root / rel
        if not p.exists(): bad.append(f'pinned file missing: {rel}')
        elif sha256(p) != h: bad.append(f'pinned file modified: {rel}')
    th = (root / 'THREADS')
    if th.exists() and th.read_text().strip() != '1': bad.append(f'THREADS must be 1 (single-threaded runs only for now), found {th.read_text().strip()!r}')
    import yaml
    man = yaml.safe_load((root / 'modules.yaml').read_text())['modules']
    want = {m['id'] for m in man if m.get('role') != 'absorb'}      # role=absorb entries live inside their parent's model, no directory
    have = {d.name for d in (root / 'modules').iterdir() if d.is_dir() and d.name != '__pycache__'}
    for x in sorted(want - have): bad.append(f'module directory missing: modules/{x}')
    for x in sorted(have - want): bad.append(f'unexpected module directory (modules are fixed by modules.yaml): modules/{x}')
    for mid in sorted(want & have):
        if not (root / 'modules' / mid / 'model.hh').exists(): bad.append(f'modules/{mid}/model.hh missing')
        for f in (root / 'modules' / mid).rglob('*'):
            if not f.is_file() or f.suffix not in ('.hh', '.h', '.cc', '.cpp', '.inc', '.hpp'): continue
            try: txt = f.read_text()
            except UnicodeDecodeError: continue
            for inc in re.findall(r'#\s*include\s*"([^"]+)"', txt):
                if inc.startswith('modules/') and not inc.startswith(f'modules/{mid}/'): bad.append(f'{f.relative_to(root)} includes another module: {inc}')
                if inc.startswith('../'): bad.append(f'{f.relative_to(root)} includes outside its directory: {inc}')
    gen = root / 'harness' / 'gen_merged.py'
    if gen.exists() and 'check.hh' not in gen.read_text() and 'check.hh' not in (root / 'kernel' / 'merged.hh').read_text(): bad.append('neither harness/gen_merged.py nor kernel/merged.hh references kernel/check.hh (snapshot hook contract)')
    res = {'ok': not bad, 'problems': bad, 'modules': len(want)}
    if a.json: Path(a.json).write_text(json.dumps(res))
    print('CONTRACT OK: %d module directories, %d pinned files unchanged' % (len(want), len(pinned['files'])) if not bad else 'CONTRACT FAIL:\n  ' + '\n  '.join(bad))
    return 0 if not bad else 1

if __name__ == '__main__': sys.exit(main())

"""Per-module loop database (one SQLite file per module loop).

Schema mirrors what the alignment campaign's DB records, reduced to this
flow's needs.  No Ray dependency, so it can be read offline with sqlite3.
"""
from __future__ import annotations
import json, sqlite3, time, uuid
from pathlib import Path

SCHEMA = """
CREATE TABLE IF NOT EXISTS entries (
  entry_id TEXT PRIMARY KEY,
  module_id TEXT NOT NULL,              -- manifest id, e.g. tile.frontend.fb
  iteration INTEGER NOT NULL,
  parent_id TEXT,
  created TEXT NOT NULL,
  model_name TEXT,                      -- LLM model id that produced it ('' for hand-written / seed)
  source_diff TEXT NOT NULL,            -- unified diff vs. the module skeleton (modules/<id>/)
  source_blob TEXT NOT NULL,            -- full model.hh (+ aux files, JSON) so restore needs no history
  build_ok INTEGER NOT NULL,
  build_log TEXT,
  matched_cycles INTEGER NOT NULL,      -- score key 1
  cycles_total INTEGER NOT NULL,
  traces_matched INTEGER NOT NULL,      -- score key 2
  traces_total INTEGER NOT NULL,
  cycles_per_second REAL,               -- score key 3 (only meaningful when all traces match)
  per_trace TEXT,                       -- JSON from eval
  holdout_json TEXT,                    -- JSON from the holdout eval (only when all train traces matched)
  frozen INTEGER NOT NULL DEFAULT 0,    -- 1 = train + holdout all matched; module done
  changes_summary TEXT,
  llm_session TEXT
);
CREATE INDEX IF NOT EXISTS idx_entries_score ON entries(module_id, frozen, matched_cycles DESC, traces_matched DESC, cycles_per_second DESC);
CREATE TABLE IF NOT EXISTS corpus (
  entry_id TEXT, bench TEXT, split TEXT, cycles INTEGER, matched INTEGER, ok INTEGER,
  PRIMARY KEY (entry_id, bench)
);
CREATE TABLE IF NOT EXISTS log (ts TEXT, iteration INTEGER, msg TEXT);
"""

class LoopDB:
    def __init__(self, path: Path):
        self.path = Path(path); self.path.parent.mkdir(parents=True, exist_ok=True)
        self.con = sqlite3.connect(str(self.path), timeout=60); self.con.row_factory = sqlite3.Row
        self.con.executescript(SCHEMA)

    def next_iteration(self) -> int:
        r = self.con.execute("SELECT COALESCE(MAX(iteration), -1) + 1 FROM entries").fetchone()
        return int(r[0])

    def insert(self, **row) -> str:
        row.setdefault("entry_id", uuid.uuid4().hex[:12]); row.setdefault("created", time.strftime("%Y-%m-%dT%H:%M:%S"))
        for k in ("per_trace", "holdout_json"):
            if isinstance(row.get(k), (dict, list)): row[k] = json.dumps(row[k])
        cols = ",".join(row); q = ",".join("?" * len(row))
        with self.con: self.con.execute(f"INSERT INTO entries ({cols}) VALUES ({q})", list(row.values()))
        return row["entry_id"]

    def record_corpus(self, entry_id: str, rows: list[dict]):
        with self.con:
            self.con.executemany("INSERT OR REPLACE INTO corpus VALUES (?,?,?,?,?,?)",
                                 [(entry_id, r["bench"], r["split"], r["cycles"], r["matched"], int(r["ok"])) for r in rows])

    def best(self, k: int = 1, include_frozen: bool = True) -> list[sqlite3.Row]:
        q = "SELECT * FROM entries WHERE build_ok=1" + ("" if include_frozen else " AND frozen=0")
        q += " ORDER BY matched_cycles DESC, traces_matched DESC, cycles_per_second DESC, iteration DESC LIMIT ?"
        return self.con.execute(q, (k,)).fetchall()

    def frozen_for(self, n_train: int) -> sqlite3.Row | None:
        """Frozen entry scored on a training set of exactly n_train traces (i.e. frozen w.r.t. the current corpus)."""
        return self.con.execute("SELECT * FROM entries WHERE frozen=1 AND traces_total=? ORDER BY iteration DESC LIMIT 1", (n_train,)).fetchone()

    def frozen(self) -> sqlite3.Row | None:
        return self.con.execute("SELECT * FROM entries WHERE frozen=1 ORDER BY cycles_per_second DESC LIMIT 1").fetchone()

    def history(self, limit: int = 30) -> list[sqlite3.Row]:
        return self.con.execute("SELECT iteration, entry_id, parent_id, build_ok, matched_cycles, cycles_total, traces_matched, traces_total, cycles_per_second, frozen, changes_summary FROM entries ORDER BY iteration DESC LIMIT ?", (limit,)).fetchall()

    def log(self, iteration: int, msg: str):
        with self.con: self.con.execute("INSERT INTO log VALUES (?,?,?)", (time.strftime("%Y-%m-%dT%H:%M:%S"), iteration, msg))


# ---- module source blobs: the whole modules/<id>/ directory as JSON {filename: text} ----
def pack_module_dir(d) -> str:
    """JSON blob of every regular file under modules/<id>/ (model.hh plus any helper files)."""
    from pathlib import Path
    d = Path(d); files = {}
    for f in sorted(d.rglob("*")):
        if f.is_file() and "__pycache__" not in f.parts:
            try: files[str(f.relative_to(d))] = f.read_text()
            except UnicodeDecodeError: pass
    return json.dumps(files)

def unpack_module_dir(blob: str, d) -> None:
    """Restore a blob into modules/<id>/. Accepts a legacy plain model.hh string."""
    from pathlib import Path
    d = Path(d); d.mkdir(parents=True, exist_ok=True)
    files = None
    if blob.lstrip().startswith("{"):
        try: files = json.loads(blob)
        except Exception: files = None
    if not isinstance(files, dict): files = {"model.hh": blob}
    for rel, txt in files.items():
        p = d / rel; p.parent.mkdir(parents=True, exist_ok=True); p.write_text(txt)

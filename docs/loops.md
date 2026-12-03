# Rerunning the loops

Two kinds of agent loop built the simulators (paper, section 5.1):

1. **Module loops** (`loop/manager.py`). One CHIA loop per module instance in `configs/<name>/modules.yaml` writes
   a C++ model of that module (`modules/<id>/model.hh`). Its golden trace scores the model, and the module freezes
   when every training and holdout trace matches cycle for cycle. All modules' loops run in one Ray job and share
   the LLM and C++ pools.
2. **Speed loop** (`loop/speed_manager.py`). One agent lineage takes the stitched simulator (all frozen models plus
   the kernel) and makes it faster. A turn is accepted when every module still matches every training trace, every
   holdout program still runs to its RTL cycle count, and the mean simulated cycles per second beat the parent's.

`simulators/megaboom` is Mega speed-loop iteration 78. `simulators/mediumboom` is the medium_v2 lineage: the Mega
tree converted to MediumBoomV3 by module loops (`convert`), then sped up.

## Before you start

- A cluster ([cluster.md](cluster.md)), and golden traces for the configuration in your bucket
  ([pipeline.md](pipeline.md)).
- `configs/<name>/corpus.json`, written by the pipeline's `bundle` stage. `configs/mega` and `configs/medium_v2`
  already have one, with the same 136 programs.
- `export RAY_ADDRESS RAY_DASHBOARD BOOMCPP_CHIPYARD BOOMCPP_TRACE_BUCKET` as in [cluster.md](cluster.md).
  `BOOMCPP_CHIPYARD` lets agents read the BOOM sources while they work.

The loops write their databases to `loops/<name>/` (one SQLite file per module, `speed/loop.db` for the speed
loop). They write accepted speed trees to `snapshots/speed_<name>/`. Both directories are ignored by git.
`python3 loop/export_tree.py --config <name> --out DIR` turns the best accepted speed entry into a standalone tree
like the ones in `simulators/`.

## Module loops

```bash
BOOMCPP_CONFIG=mega python -m loop.manager --plan             # print the modules, corpus and plan; no cluster
python3 loop/submit.py modules mega [--modules tile.frontend.fb ...] [--max-turns 1000]
python3 loop/install_frozen.py --config mega                  # frozen models -> configs/mega/modules/
```

Convert models from a configuration whose models exist (the donor) to another one:

```bash
cp -r simulators/megaboom/modules configs/mega/modules        # the donor's models
BOOMCPP_TRACE_PREFIX=boomcpp-traces/v2/medium python3 loop/submit.py convert medium_v2 mega
```

Defaults: `claude-opus-5-5` at medium effort (`BOOMCPP_MODEL`, `BOOMCPP_EFFORT`), and 6 concurrent sessions
(`BOOMCPP_MAX_LLM`). `python -m loop.local_turn` runs a single module turn on the local machine, without Ray, for
debugging a prompt or a module.

## Speed loop

The seed of a speed lineage is the configuration's frozen models (`configs/<name>/modules/`) on the repository's
kernel, or on the kernel of `BOOMCPP_TREE_OVERLAY`. To continue from a shipped simulator:

```bash
cp -r simulators/megaboom/modules configs/mega/modules
BOOMCPP_TREE_OVERLAY=$PWD/simulators/megaboom python3 loop/submit.py speed mega --seed-only    # record the seed
BOOMCPP_TREE_OVERLAY=$PWD/simulators/megaboom python3 loop/submit.py speed mega --max-turns 40
```

Defaults: `claude-fable-5-1` at high effort (`BOOMCPP_SPEED_MODEL`, `BOOMCPP_SPEED_EFFORT`), and 40 turns or a mean
of 200K cyc/s (`--target`), whichever comes first. Speeds depend on the host: the paper's were measured on
`c7a.4xlarge` workers (AMD Zen 4, which takes the AVX-512 paths).

## Differences from the paper's runs

- **No SPEC.** The paper's corpus also had SPEC CPU2017 checkpoint windows: in training for the module loops, and as
  two holdout windows in the speed loop's G2 gate. This release has none, so a rerun trains and gates on the 136
  bare-metal programs only. Both shipped simulators pass that gate as they are: all 136 programs run to their RTL
  cycle counts.
- **Our loop databases are not included.** A rerun writes its own databases to `loops/<name>/`, as described above.
  What this release leaves out are the databases from the paper's runs, which record every turn, prompt and rejected
  tree behind the shipped simulators. Only the final trees are included (`simulators/`).
- **Models move.** Reruns use whatever model the names above point at today. Agent runs are not deterministic, so a
  rerun reaches a different tree, at a different speed.

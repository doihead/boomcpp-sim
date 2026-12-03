# Sample golden traces

Golden traces of two short training programs, `CF1` and `EM1`, for each shipped simulator. These are the same files
the loops scored against, downloaded from the full trace sets (tens of GB per configuration, not shipped; regenerate
them with [docs/pipeline.md](../../docs/pipeline.md)).

    <config>/<bench>/
        <module id>.bct   per-cycle port values of one module instance (docs/trace_format.md)
        run.json          the trace run: cycle count, modules and record sizes, command line
        bench.elf         the program (identical to benchmarks/bin/<bench>.riscv)

`megaboom/` comes from `MegaBoomV3HumanCommitLogTMAConfig`, `mediumboom/` from `MediumBoomV3HumanCommitLogTMAConfig`.

## Lockstep check

`eval_merged_check` runs the whole simulator and compares every modeled module's ports with its trace, cycle by cycle:

    cd simulators/megaboom
    make -j16 PY=python3 ZSTD_DIR=system check_bin
    ./build/eval_merged_check --bench-dir ../../traces/sample/megaboom/CF1 --check-all
    # ... MATCH matched=37688/37688 ... (27 module traces checked)

| Simulator | CF1 | EM1 | Module traces compared |
|---|---|---|---|
| megaboom | 37,688 / 37,688 cycles | 57,743 / 57,743 cycles | 27 |
| mediumboom | 42,523 / 42,523 cycles | 59,493 / 59,493 cycles | 22 |

The traces also hold submodule traces that the per-module loops score against (`loop/evaluate.py`).

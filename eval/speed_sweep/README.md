# Speed sweep

How the paper compares the simulators' speeds: Figure 4, and the boomcpp vs Verilator numbers in section 5.1.

| File | What |
|---|---|
| `run_sweep.py` | times one simulator on the benchmark programs; a run counts only if its cycle count equals the RTL's |
| `verilate.sh` | builds the Verilator baseline from a Chipyard checkout at the pin (`configs/chipyard_pin.json`) |
| `summarize.py` | mean cyc/s per results file, overall and per train/holdout split |
| `plot_figure4.py` | Figure 4 from `data/figure4_lineage_speed.csv` |
| `data/figure4_lineage_speed.csv` | per speed-loop entry: lineage, loop iteration, plotted iteration, entry id, accepted, mean cyc/s over the 136 programs; plus the reference simulators |
| `data/sweep_programs.csv` | per program: cycles, wall time and cyc/s of the shipped simulators and Verilator 1T/4T on both configurations |

## Metric

Speed is simulated core cycles per wall-clock second, from process start to exit, including program loading. The
reported number is the mean of that speed over the 136 programs of `benchmarks/`. A run counts only if the program
exits 0 after exactly the cycle count the RTL simulator takes (`rtl_cycles` in `benchmarks/manifest.json`). Every run
in the data files passes that check.

The paper's runs used `c7a.4xlarge` instances (16 AMD Zen 4 cores, no SMT), one simulator per instance at a time.
boomcpp and Verilator 1T ran 16 programs at once, one core each, and Verilator 4T ran 4 at once with 4 threads each.
Each run was pinned to its own cores with `taskset`.

## Reproducing

```bash
# boomcpp (build first: see the top-level README)
python3 eval/speed_sweep/run_sweep.py --sim boomcpp --bin simulators/megaboom/build/run_soc --config megaboom --out mega_boomcpp.jsonl

# Verilator: elaborate the Ckpt config in a Chipyard checkout at the pin, then build and run it
source <chipyard>/env.sh
(cd <chipyard>/sims/verilator && make verilog CONFIG=CkptMegaBoomV3HumanCommitLogTMAConfig)
eval/speed_sweep/verilate.sh <chipyard> CkptMegaBoomV3HumanCommitLogTMAConfig 1 build/vmega_t1
eval/speed_sweep/verilate.sh <chipyard> CkptMegaBoomV3HumanCommitLogTMAConfig 4 build/vmega_t4
python3 eval/speed_sweep/run_sweep.py --sim verilator --bin build/vmega_t1/simulator --config megaboom --out mega_v1.jsonl
python3 eval/speed_sweep/run_sweep.py --sim verilator --bin build/vmega_t4/simulator --config megaboom --threads 4 --out mega_v4.jsonl

python3 eval/speed_sweep/summarize.py mega_boomcpp.jsonl mega_v1.jsonl mega_v4.jsonl
```

Use `--config mediumboom` and `CkptMediumBoomV3HumanCommitLogTMAConfig` for MediumBOOM. On one 16-core machine,
Verilator 1T needs about 15 core-hours per configuration (about an hour with 16 slots), and Verilator 4T about
1.5 hours. boomcpp needs a few minutes. `--shard K/N` splits a sweep across N machines. Results files are
appended to, so an interrupted sweep resumes where it stopped.

## The paper's numbers

`python3 eval/speed_sweep/summarize.py --csv eval/speed_sweep/data/sweep_programs.csv`:

| Configuration | boomcpp | Verilator 4T | Verilator 1T | vs 1T |
|---|---|---|---|---|
| MegaBOOM (`simulators/megaboom`) | 210.7K | 5.35K | 1.80K | 117x |
| MediumBOOM (`simulators/mediumboom`) | 289.8K | 6.66K | 3.01K | 96x |

Figure 4 plots each speed-loop entry from a separate pass over the same programs. In that pass, Mega iteration 78
(the same tree as `simulators/megaboom`) averaged 206.9K, the number the paper and the top-level README
quote. The two passes differ by run-to-run noise.

The paper's sweep also covered eight SPEC CPU2017 checkpoint windows. They are not part of this release, so every
number here covers the 136 bare-metal programs only. Figure 4 used those 136 programs in the paper too. The GSIM
reference lines in Figure 4 come from the paper's sweep; this release does not include the GSIM setup.

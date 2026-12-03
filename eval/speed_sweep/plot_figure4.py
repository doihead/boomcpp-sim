#!/usr/bin/env python3
"""Figure 4: speed of the MediumBOOM and MegaBOOM speed lineages per iteration, from data/figure4_lineage_speed.csv.

Each point is one speed-loop entry, scored by the sweep as the mean cyc/s over the 136 programs of benchmarks/. Accepted
entries are joined by the line; rejected entries are hollow. The x axis counts only loop iterations that produced a
simulator (abandoned turns and build failures are skipped; entries of the same iteration share a number). The Mega lineage
starts from the Medium entry it was converted from (Medium loop iteration 9). medium_v2 (the diamond; simulators/mediumboom)
was converted back from Mega loop iteration 78 (simulators/megaboom) and is drawn at Mega 78's position. Horizontal lines
are the reference simulators on the same programs.

  python3 plot_figure4.py [--csv data/figure4_lineage_speed.csv] [--out lineage_speed]     (needs matplotlib)
"""
import argparse, csv
from pathlib import Path
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import ConnectionPatch

HERE = Path(__file__).resolve().parent
ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("--csv", default=str(HERE / "data" / "figure4_lineage_speed.csv")); ap.add_argument("--out", default="lineage_speed")
a = ap.parse_args()
rows = list(csv.DictReader(open(a.csv)))
pts = lambda lin: [(int(r["plot_iteration"]), float(r["mean_cyc_s"]) / 1000, r["accepted"] == "1", int(r["loop_iteration"])) for r in rows if r["lineage"] == lin]
ref = {r["lineage"]: float(r["mean_cyc_s"]) / 1000 for r in rows if ":" in r["lineage"]}
med, mega, v2 = pts("medium"), pts("mega"), pts("medium_v2")[0]
CONV = next(x for x, _, _, it in med if it == 9)            # Medium loop iteration that seeded the Mega conversion
BACK_X = next(x for x, _, _, it in mega if it == 78)        # Mega loop iteration medium_v2 was converted back from

BLUE, ORANGE, INK, MUTED, GRID = "#2a78d6", "#eb6834", "#1f1f1e", "#6b6a64", "#e4e3df"
REFS = [("gsim", "GSIM", (0, (6, 3))), ("verilator4", "Verilator 4T", (0, (3, 2))), ("verilator1", "Verilator 1T", (0, (1, 1.5)))]
FS, FS_SMALL = 7, 6                                         # one 3.5 in column of a two-column paper
plt.rcParams.update({"font.size": FS, "axes.linewidth": 0.6, "xtick.major.width": 0.6, "ytick.major.width": 0.6,
                     "xtick.major.size": 2.5, "ytick.major.size": 2.5, "xtick.major.pad": 1.5, "ytick.major.pad": 1.5,
                     "axes.labelpad": 2, "pdf.fonttype": 42, "ps.fonttype": 42})
fig, (axm, axg) = plt.subplots(2, 1, figsize=(3.5, 2.6), dpi=300, sharex=True)


def panel(ax, p, color, title, cfg):
    ax.set_ylim(0, 350); ax.set_yticks(range(0, 301, 100)); ax.set_yticklabels(["0"] + [f"{t}K" for t in range(100, 301, 100)])
    ax.grid(axis="y", color=GRID, lw=0.5); ax.set_axisbelow(True)
    for sp in ("top", "right"): ax.spines[sp].set_visible(False)
    acc = [(x, y) for x, y, ok, _ in p if ok]
    ax.plot(*zip(*acc), color=color, lw=1.2, marker="o", ms=2.5, label="accepted entry", zorder=3)
    rej = [(x, y) for x, y, ok, _ in p if not ok]
    if rej: ax.plot(*zip(*rej), ls="none", marker="o", ms=3, mfc="white", mec=color, mew=0.8, label="rejected entry", zorder=3)
    for key, name, dash in REFS:
        v = ref[f"{cfg}:{key}"]; ax.axhline(v, color=MUTED, lw=0.8, ls=dash, zorder=2, label=f"{name} ({v:.1f}K)")
    ax.set_ylabel("Speed (cycles/s)"); ax.set_title(title, loc="center", fontsize=FS + 0.5, color=INK, pad=2)


panel(axm, med, BLUE, "MediumBOOM", "medium")
panel(axg, mega, ORANGE, "MegaBOOM", "mega")
axm.plot([v2[0]], [v2[1]], color=BLUE, marker="D", ms=3.5, ls="none", zorder=4)
LEG = dict(frameon=True, fancybox=False, framealpha=1.0, facecolor="white", edgecolor=GRID, fontsize=FS_SMALL, handlelength=1.8,
           handletextpad=0.4, labelspacing=0.15, borderpad=0.35, borderaxespad=0.3, columnspacing=0.9)
for ax in (axm, axg): ax.legend(loc="upper left", bbox_to_anchor=(0.16, 1.0), ncol=2, **LEG)
axg.set_xlim(-2, BACK_X + 3); axg.set_xlabel("Iteration")
fig.tight_layout(pad=0.3, h_pad=0.6)
m9 = next(y for x, y, ok, _ in med if x == CONV and ok); g78 = next(y for x, y, _, _ in mega if x == BACK_X)
for (xa, ya, axa), (xb, yb, axb), text, (lax, ly, side) in [
        ((CONV, m9, axm), (CONV, mega[0][1], axg), f"Medium iter {CONV}\n→ Mega conversion", (axg, 165, "left")),
        ((BACK_X, g78, axg), (v2[0], v2[1], axm), f"Mega iter {BACK_X - CONV}\n→ Medium conversion", (axm, 120, "right"))]:
    fig.add_artist(ConnectionPatch((xa, ya), (xb, yb), "data", "data", axesA=axa, axesB=axb, arrowstyle="-|>", mutation_scale=6,
                                   color=INK, lw=0.8, ls=(0, (3, 1.5)), shrinkA=3, shrinkB=4, zorder=5))
    lax.annotate(text, (xa, ly), xytext=(4 if side == "left" else -4, 0), textcoords="offset points", ha=side, va="center",
                 fontsize=FS_SMALL, color=INK)
for ext in ("png", "pdf"): fig.savefig(f"{a.out}.{ext}")
print(f"wrote {a.out}.png/.pdf; final Mega {g78:.1f}K, medium_v2 {v2[1]:.1f}K cyc/s")

#!/usr/bin/env python3
"""Draw the figures of the study reports from docs/studies/data/*.csv.

    python3 docs/studies/figures.py      # writes docs/img/studies/*.svg

Needs matplotlib. Points are medians of the repeats, bars and bands their range.
"""
import csv
import pathlib

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.ticker import FuncFormatter, NullLocator

HERE = pathlib.Path(__file__).resolve().parent
OUT = HERE.parent / "img" / "studies"
INK, MUTED, GRID, AXIS = "#191919", "#666666", "#e7e7e7", "#c2c2c2"
# One color per machine, the same in every figure.
COLOR = {
    "i7-12700K P-core": "#257de0",
    "i7-12700K E-core": "#f47230",
    "Ryzen 7 8845HS": "#00b894",
    "Ryzen 9 8945HS": "#f2a600",
    "Jetson Orin Nano": "#ee7fac",
    "VENTUNO Q Cortex-A78C": "#6a4ce2",
    "VENTUNO Q Cortex-A55": "#6a4ce2",
    "Mac mini M2 P-core": "#008a17",
}
# The Mac's efficiency cores are in the tables only: macOS held them at 0.91 GHz.
MARK = dict(zip(COLOR, "osD^vPPX"))
DASHED = {"VENTUNO Q Cortex-A55"}  # the slower cores of a machine share its color
KIB, MIB = 1024, 1024 * 1024

plt.rcParams.update({
    "font.family": "sans-serif", "font.size": 10, "text.color": INK,
    "axes.edgecolor": AXIS, "axes.labelcolor": MUTED, "xtick.color": MUTED,
    "ytick.color": MUTED, "axes.grid": True, "grid.color": GRID, "grid.linewidth": 0.8,
    "axes.axisbelow": True, "axes.spines.top": False, "axes.spines.right": False,
    "svg.hashsalt": "ppe", "svg.fonttype": "path", "lines.linewidth": 2,
    "lines.markersize": 5,
})


def rows(name):
    with open(HERE / "data" / f"{name}.csv") as f:
        return list(csv.DictReader(f))


def size(b, _=None):
    if b >= MIB:
        return f"{b / MIB:g} MiB"
    return f"{b / KIB:g} KiB" if b >= KIB else f"{b:g} B"


def series(data, key, **match):
    pts = [(float(r[key]), float(r["median"]), float(r["min"] or r["median"]),
            float(r["max"] or r["median"]))
           for r in data if all(r[k] == str(v) for k, v in match.items())]
    return list(zip(*sorted(pts)))


def line(ax, s, machine, label=None, color=None, band=True, **style):
    c = color or COLOR[machine]
    slow = machine in DASHED
    ax.plot(s[0], s[1], color=c, marker=MARK.get(machine, "o"), label=label or machine,
            ls="--" if slow else "-", markerfacecolor="white" if slow else c, **style)
    if band:
        ax.fill_between(s[0], s[2], s[3], color=c, alpha=0.15, linewidth=0)


def log_axis(axis, ticks, fmt):
    axis.set_ticks(ticks)
    axis.set_major_formatter(FuncFormatter(fmt))
    axis.set_minor_locator(NullLocator())


def save(fig, name):
    OUT.mkdir(parents=True, exist_ok=True)
    fig.savefig(OUT / f"{name}.svg", facecolor="white", bbox_inches="tight", metadata={"Date": None})
    plt.close(fig)


def plain(v, _=None):
    return f"{v:g}"


def latency():
    d = rows("latency-bandwidth-sweep")
    sizes = [4 * KIB * 4**i for i in range(9)]
    fig, ax = plt.subplots(figsize=(8, 4.6))
    for m in COLOR:
        s = series(d, "working_set_bytes", machine=m, probe="latency")
        if s:
            line(ax, s, m)
    ax.set_xscale("log", base=2), ax.set_yscale("log")
    log_axis(ax.xaxis, sizes, size)
    log_axis(ax.yaxis, [1, 3, 10, 30, 100, 300], plain)
    ax.set_xlabel("working set"), ax.set_ylabel("ns per dependent load")
    ax.legend(frameon=False, loc="upper left")
    save(fig, "latency")

    fig, ax = plt.subplots(figsize=(8, 3.8))
    m = "Ryzen 9 8945HS"
    line(ax, series(d, "working_set_bytes", machine=m, probe="latency"), m, "4 KiB pages")
    line(ax, series(d, "working_set_bytes", machine=m + ", 2 MiB pages", probe="latency"), m,
         "2 MiB pages requested", color="#257de0")
    ax.set_xscale("log", base=2), ax.set_xlim(2 * MIB, 300 * MIB)
    log_axis(ax.xaxis, [2 * MIB * 2**i for i in range(8)], size)
    ax.set_ylim(0, 125)
    ax.set_xlabel("working set"), ax.set_ylabel("ns per dependent load")
    ax.legend(frameon=False, loc="upper left")
    save(fig, "latency-page-size")


def bandwidth():
    chains = rows("read-chains")
    d = [r for r in rows("layer-bandwidth") if r["kernel"] == "read" and r["threads"] == "1"]
    layers, ms = ["L1d", "L2", "L3", "DRAM"], [m for m in COLOR if any(r["machine"] == m for r in d)]
    fig, ax = plt.subplots(figsize=(9.5, 4.4))
    w = 0.105
    for i, m in enumerate(ms):
        for j, lay in enumerate(layers):
            r = [r for r in d if r["machine"] == m and r["layer"] == lay]
            if not r:
                continue
            v, lo, hi = (float(r[0][k]) for k in ("median", "min", "max"))
            x = j + (i - (len(ms) - 1) / 2) * w
            ax.bar(x, v, w - 0.015, color="white" if m in DASHED else COLOR[m], edgecolor=COLOR[m],
                   linewidth=1, label=m if j == 0 else None)
            ax.errorbar(x, v, [[v - lo], [hi - v]], color=INK, linewidth=1, capsize=2)
    ax.set_xticks(range(4), layers), ax.grid(axis="x", visible=False)
    ax.set_ylabel("read GB/s, one core"), ax.legend(frameon=False)
    save(fig, "layer-bandwidth")

    fig, ax = plt.subplots(figsize=(8, 3.8))
    for m in ms:
        line(ax, series(chains, "sums", machine=m, layer="L1d"), m)
    ax.set_xscale("log", base=2), ax.set_ylim(0)
    log_axis(ax.xaxis, [1, 2, 4, 8, 12], plain)
    ax.set_xlabel("independent vector sums in the loop"), ax.set_ylabel("L1 read GB/s, one core")
    ax.legend(frameon=False, loc="center left", bbox_to_anchor=(1, 0.5))
    save(fig, "read-chains")


def roofline():
    q = {(r["machine"], r["quantity"]): float(r["median"]) for r in rows("roofline")}
    fig, ax = plt.subplots(figsize=(8, 4.6))
    xs = [2.0**-4, 2.0**6]
    for m in COLOR:
        if (m, "bandwidth") not in q:
            continue
        b, p = q[m, "bandwidth"], q[m, "fp64_peak"]
        line(ax, [[xs[0], p / b, xs[-1]], [b * xs[0], p, p]], m, band=False, markevery=[1],
             markersize=8)
    ax.set_xscale("log", base=2), ax.set_yscale("log", base=2)
    log_axis(ax.xaxis, [2.0**i for i in range(-4, 7, 2)], plain)
    log_axis(ax.yaxis, [2.0**i for i in range(0, 8)], plain)
    ax.set_xlabel("operational intensity, flop per byte"), ax.set_ylabel("attainable fp64 GFLOP/s")
    ax.legend(frameon=False, loc="lower right")
    save(fig, "roofline")


def blocking():
    d = rows("blocking")
    fig, axes = plt.subplots(1, 2, figsize=(9.5, 4.2), sharey=True)
    for ax, n in zip(axes, (1024, 2048)):
        for m in COLOR:
            s = series(d, "tile", machine=m, n=n)
            if not s:
                continue
            base = s[1][-1]  # the tile as large as the matrix: unblocked
            line(ax, [s[0]] + [[v / base for v in k] for k in s[1:]], m, band=False)
        ax.axhline(1, color=MUTED, linewidth=1.5, dashes=(4, 3))
        ax.set_xscale("log", base=2)
        log_axis(ax.xaxis, [8, 32, 128, 512, 2048][: 5 if n == 2048 else 4], plain)
        ax.set_title(f"n = {n}", loc="left", fontsize=10, color=INK), ax.set_xlabel("tile size")
    axes[0].set_ylabel("speed relative to unblocked"), axes[0].set_ylim(0)
    h, l = axes[0].get_legend_handles_labels()
    fig.legend(h, l, frameon=False, loc="upper center", ncol=3, bbox_to_anchor=(0.5, 1.04))
    save(fig, "blocking")


def storage():
    d = rows("storage")
    names = {"i7-12700K P-core": "i7: Seagate hard disk", "Ryzen 7 8845HS": "Ryzen 7: Kingston NVMe",
             "Ryzen 9 8945HS": "Ryzen 9: Crucial NVMe", "Jetson Orin Nano": "Jetson: NVMe",
             "VENTUNO Q Cortex-A78C": "VENTUNO Q: eMMC", "Mac mini M2 P-core": "Mac mini: internal SSD"}
    fig, axes = plt.subplots(1, 2, figsize=(9.5, 4.2))
    for m, label in names.items():
        s = series(d, "block_bytes", machine=m, probe="seq_bandwidth")
        if s:
            line(axes[0], s, m, label)
        s = series(d, "queue_depth", machine=m, probe="rand_bandwidth")
        if s:
            line(axes[1], s, m, label)
    for ax in axes:
        ax.set_yscale("log"), ax.set_xscale("log", base=2)
    log_axis(axes[0].xaxis, [4 * KIB * 4**i for i in range(6)], size)
    log_axis(axes[0].yaxis, [0.01, 0.03, 0.1, 0.3, 1, 3], plain)
    log_axis(axes[1].xaxis, [1, 2, 4, 8, 16, 32], plain)
    log_axis(axes[1].yaxis, [0.001, 0.01, 0.1, 1], plain)
    axes[0].set_xlabel("block size, sequential reads"), axes[0].set_ylabel("GB/s")
    axes[1].set_xlabel("4 KiB random reads in flight"), axes[1].set_ylabel("GB/s")
    h, l = axes[0].get_legend_handles_labels()
    fig.legend(h, l, frameon=False, loc="upper center", ncol=3, bbox_to_anchor=(0.5, 1.04))
    save(fig, "storage")


def network():
    # The 64 KiB rows come from the connection sweep. It times separate sender threads from
    # their common start to the last join, so they do not belong on the message-size curve.
    d = [r for r in rows("network-loopback") if r["message_bytes"] != "65536"]
    names = {"i7-12700K P-core": "i7-12700K", "Ryzen 7 8845HS": "Ryzen 7 (WSL2)",
             "Ryzen 9 8945HS": "Ryzen 9 (WSL2)", "Jetson Orin Nano": "Jetson Orin Nano",
             "VENTUNO Q Cortex-A78C": "VENTUNO Q", "Mac mini M2 P-core": "Mac mini M2"}
    fig, axes = plt.subplots(1, 2, figsize=(9.5, 4.2))
    for m, label in names.items():
        for ax, probe in zip(axes, ("rtt", "stream_bandwidth")):
            s = series(d, "message_bytes", machine=m, probe=probe, connections=1)
            if s:
                line(ax, s, m, label)
    for ax, y in zip(axes, ("round trip, us", "one-way stream, GB/s")):
        ax.set_xscale("log", base=2), ax.set_xlabel("message size"), ax.set_ylabel(y)
        log_axis(ax.xaxis, [64 * 8**i for i in range(5)], size), ax.set_ylim(0)
    h, l = axes[0].get_legend_handles_labels()
    fig.legend(h, l, frameon=False, loc="upper center", ncol=3, bbox_to_anchor=(0.5, 1.04))
    save(fig, "network")


if __name__ == "__main__":
    for draw in (latency, bandwidth, roofline, blocking, storage, network):
        draw()

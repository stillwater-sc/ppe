#!/usr/bin/env python3
"""Draw the figures of the study reports from docs/studies/data/*.csv.

    python3 docs/studies/figures.py      # writes docs/img/studies/*.svg

Needs matplotlib. Points are medians of the repeats, bars and bands their range.
"""
import csv
import math
import pathlib

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D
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


LEVELS = {"L1": "#0b3d78", "L2": "#257de0", "L3": "#6fb0f2", "DRAM": "#a9a9a9"}  # near to far
SHAPES = {"sum": "s", "dot": "^", "axpy": "v", "gemv": "D", "stencil": "P", "fft": "<", "gemm": "o"}


def intensity_axes(ax, lo, hi):
    ax.set_xscale("log", base=2), ax.set_yscale("log", base=2)
    ax.set_xlim(2.0**-4, 2.0**5), ax.set_ylim(lo, hi)
    log_axis(ax.xaxis, [2.0**i for i in range(-4, 6)], lambda v, _: plain(v) if v >= 1 else f"1/{1 / v:g}")
    log_axis(ax.yaxis, [2.0**i for i in range(-2, 8) if lo <= 2.0**i <= hi], lambda v, _: plain(v))


def roof_panel(ax, d, lo, hi):
    """One core: a sloped line per memory level, the calculated peak, and measured operators."""
    peak = next(float(r["median"]) for r in d if r["kind"] == "peak")
    ax.axhline(peak, color=INK, linewidth=1.3)
    ax.text(2.0**-3.9, peak * 1.04, f"calculated peak {peak:.3g}", va="bottom", fontsize=9)
    for level, c in LEVELS.items():
        here = [r for r in d if r["level"] == level]
        if not here:
            continue
        b = next(float(r["median"]) for r in here if r["kind"] == "bandwidth")
        ax.plot([2.0**-4, peak / b], [b * 2.0**-4, peak], color=c, linewidth=1.3,
                label=f"{level}, {b:.3g} GB/s")
        s = [[float(r[k]) for r in here if r["op"] == "fma"] for k in ("flop_per_byte", "median")]
        ax.plot(*s, color=c, ls=":", marker=".", linewidth=1.3, markersize=6)
        for op, mark in SHAPES.items():
            s = [[float(r[k]) for r in here if r["op"] == op] for k in ("flop_per_byte", "median")]
            ax.plot(*s, color=c, ls="", marker=mark, markersize=7, markeredgecolor="white",
                    markeredgewidth=0.7)
    intensity_axes(ax, lo, hi)
    ax.set_xlabel("operational intensity, flop per byte")
    ax.legend(frameon=False, loc="lower right", fontsize=9)


def roofline():
    d = rows("roofline-sweep")
    fig, ax = plt.subplots(figsize=(8, 5))
    for m in COLOR:
        here = [r for r in d if r["machine"] == m]
        peak = next(float(r["median"]) for r in here if r["kind"] == "peak")
        b = next(float(r["median"]) for r in here if r["kind"] == "bandwidth" and r["level"] == "DRAM")
        ax.plot([2.0**-4, peak / b, 2.0**5], [b * 2.0**-4, peak, peak], color=COLOR[m], linewidth=1,
                alpha=0.55)
        pts = [[float(r[k]) for r in here if r["level"] == "DRAM" and r["op"] in ("sum", "fma")]
               for k in ("flop_per_byte", "median")]
        line(ax, pts, m, band=False)
    intensity_axes(ax, 0.25, 128)
    ax.set_xlabel("operational intensity, flop per byte"), ax.set_ylabel("fp64 GFLOP/s, one core")
    ax.legend(frameon=False, loc="lower right")
    save(fig, "roofline")

    machines = {"i7-12700k": ["i7-12700K P-core", "i7-12700K E-core"], "ryzen-7": ["Ryzen 7 8845HS"],
                "ryzen-9": ["Ryzen 9 8945HS"], "jetson": ["Jetson Orin Nano"],
                "ventuno-q": ["VENTUNO Q Cortex-A78C", "VENTUNO Q Cortex-A55"],
                "mac-mini": ["Mac mini M2 P-core"]}
    for name, cores in machines.items():
        here = [r for r in d if r["machine"] in cores]
        rate = [float(r["median"]) for r in here if r["kind"] != "bandwidth"]
        lo, hi = 2.0 ** math.floor(math.log2(min(rate))), 2.0 ** math.ceil(math.log2(max(rate) * 1.1))
        fig, axes = plt.subplots(1, len(cores), figsize=(7.6 if len(cores) == 1 else 11.5, 4.8),
                                 squeeze=False)
        for ax, core in zip(axes[0], cores):
            roof_panel(ax, [r for r in here if r["machine"] == core], lo, hi)
            ax.set_title(core, fontsize=10, loc="left", color=INK)
        axes[0][0].set_ylabel("fp64 GFLOP/s, one core")
        keys = [Line2D([], [], color=MUTED, ls="", marker=v, label=k) for k, v in SHAPES.items()]
        keys.insert(0, Line2D([], [], color=MUTED, ls=":", marker=".", label="synthetic FMA kernel"))
        fig.legend(handles=keys, frameon=False, loc="upper center", ncol=8, fontsize=9,
                   columnspacing=1.0, handletextpad=0.3, bbox_to_anchor=(0.5, 1.02))
        save(fig, f"roofline-{name}")


def blocking():
    d = rows("blocking")
    fig, axes = plt.subplots(2, 2, figsize=(9.5, 7.6), sharex=True, sharey=True)
    for row, kernel in zip(axes, ("packed", "loop")):
        for ax, n in zip(row, (1008, 2040)):
            for m in COLOR:
                s = series(d, "tile", machine=m, n=n, kernel=kernel)
                if s:
                    best = max(v for tile, v in zip(s[0], s[1]) if tile < n)  # not the unblocked one
                    line(ax, [s[0]] + [[v / best for v in k] for k in s[1:]], m, band=False)
            ax.set_xscale("log", base=2)
            log_axis(ax.xaxis, [8, 32, 128, 512, 2048], plain)
            ax.set_title(f"{kernel} kernel, n = {n}", loc="left", fontsize=10, color=INK)
        row[0].set_ylabel("speed relative to the fastest tile"), row[0].set_ylim(0)
    for ax in axes[1]:
        ax.set_xlabel("tile size; the last point is no blocking")
    h, l = axes[0][0].get_legend_handles_labels()
    fig.legend(h, l, frameon=False, loc="upper center", ncol=3, bbox_to_anchor=(0.5, 1.02))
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


def prefetch():
    d = [r for r in rows("jetson-prefetch") if r["test"] != "order"]
    fig, axes = plt.subplots(1, 2, figsize=(9.5, 4.2), sharex=True)
    parts = {"size": ("one copy", "#257de0", "o"), "reuse": ("several copies in turn", "#f47230", "s"),
             "unblocked": ("whole products without blocking", "#6a4ce2", "P"),
             "read": ("plain reads", "#00b894", "D")}
    for test, (label, color, mark) in parts.items():
        s = [(float(r["mib"]) * int(r["copies"]), *(float(r[k]) for k in ("median", "min", "max")))
             for r in d if r["test"] == test]
        x, y, lo, hi = zip(*sorted(s))
        ax = axes[1 if test == "read" else 0]
        ax.errorbar(x, y, [[a - b for a, b in zip(y, lo)], [b - a for a, b in zip(y, hi)]], color=color,
                    marker=mark, label=label, linestyle="-" if test in ("size", "read") else "none",
                    elinewidth=1.2, capsize=2.5)
    for ax, title, y in zip(axes, ("matrix product", "reads without the product"), ("GFLOP/s", "GB/s")):
        ax.set_xscale("log", base=2), log_axis(ax.xaxis, [1, 2, 4, 8, 16, 32], lambda v, _=None: f"{v:g}")
        ax.set_xlabel("MiB read in turn"), ax.set_ylabel(y), ax.set_ylim(0)
        ax.set_title(title, loc="left", fontsize=10, color=INK)
    axes[0].legend(frameon=False, loc="lower left")
    save(fig, "jetson-prefetch")


def simt():
    d = [r for r in rows("jetson-simt") if r["test"] == "stream" and r["mib"] == "32"]

    def curve(order, fma, batch, column):
        return {int(r["warps_per_sm"]): float(r[column]) for r in d
                if (r["order"], r["fma"], r["batch"]) == (order, str(fma), str(batch))}
    fig, axes = plt.subplots(1, 2, figsize=(9.5, 4.2), sharex=True)
    for label, order, batch, color, mark in (
            ("in order, 4 reads at a time", "sequential", 4, "#6a4ce2", "P"),
            ("in order", "sequential", 1, "#257de0", "o"), ("shuffled", "shuffled", 1, "#f47230", "s")):
        c = curve(order, 3, batch, "rate")
        axes[0].plot(list(c), list(c.values()), color=color, marker=mark, label=label,
                     markersize=11 if label == "in order" else None)  # the two orders coincide
    for ops, fma, color, mark in ((48, 96, "#00b894", "D"), (12, 24, "#f2a600", "^"), (1.5, 3, "#257de0", "o")):
        c, free = (curve(order, fma, 1, "gflop_s") for order in ("sequential", "none"))
        axes[1].plot(list(c), [c[w] / free[w] for w in c], color=color, marker=mark,
                     label=f"{ops} operations per byte")
    for ax, y in zip(axes, ("GB/s", "speed relative to no reads")):
        ax.set_xlabel("warps per SM"), ax.set_ylabel(y), ax.set_ylim(0)
        ax.set_xticks([1, 8, 16, 32, 48]), ax.legend(frameon=False, loc="upper left")
    axes[0].set_ylim(0, 130), axes[1].set_ylim(0, 1)  # room for the legend
    save(fig, "jetson-simt")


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
    for draw in (latency, bandwidth, roofline, blocking, prefetch, simt, storage, network):
        draw()

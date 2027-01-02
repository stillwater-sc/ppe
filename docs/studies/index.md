# Studies

A study answers one question about a machine by measurement. This page states what the
studies are for and lists the ones you can run today. Each has its own report: the
question and why it matters, the method, the results, and the conclusions.

## Goals

Software is fast when it fits the machine it runs on. To make it fit, you need to know
what the machine is and what it does, and published specifications answer that only in
part. They give peak rates, not sustained ones, and say little about what happens between
two cache levels or when eight cores share one memory.

The studies therefore have three goals:

1. **Characterize the machine**, from the kind of engine down to the cost of one memory
   access.
2. **Check claims against measurements.** What the operating system reports and what the
   hardware does are kept apart, and every difference is explained or listed as open.
3. **Turn the result into decisions**, such as which tile size to use or whether a kernel
   is limited by arithmetic or by memory.

## The studies

The order matters: each study uses what the ones before it established.

| | Study | Question | Program |
|---|---|---|---|
| 1 | [Identifying the compute engine](compute-engine.md) | What kind of engine is this, and is it a stored-program machine? | `tool_topology` |
| 2 | [The memory hierarchy](memory-hierarchy.md) | How many levels are there, how large are they, and what does an access cost? | `app_memory_hierarchy` |
| 3 | [Bandwidth of each memory level](layer-bandwidth.md) | How fast can each level deliver data, to one core and to all? | `app_layer_bandwidth`, `read_chains` |
| 4 | [Compute peak and machine balance](machine-balance.md) | How much arithmetic must a kernel do per byte before memory stops limiting it? | `app_roofline` |
| 5 | [Cache blocking of matrix multiplication](cache-blocking.md) | Do the cache sizes predict the best tile size? | `app_blocking_study` |
| 6 | [Storage](storage.md) | What do block size and queue depth cost or gain? | `app_storage_hierarchy` |
| 7 | [Network](network.md) | What do message size and connection count cost or gain? | `app_network_hierarchy` |
| 8 | [Hiding memory latency on a GPU](gpu-latency.md) | What hides the memory's latency on the Jetson's GPU, and what does that leave for blocking? | `jetson_simt` |

Studies 2 to 5 apply to stored-program machines with caches. Study 1 says whether the
engine is one. Study 8 is about a GPU.

## Questions without a program yet

These belong in the sequence, but nothing in the repository measures them today:

- **Cache policies:** replacement, write-allocate and write-back behavior, inclusion
  between levels, associativity, and prefetching. Studies 2 and 3 show traces of them, but
  do not isolate them.
- **Address translation:** the reach of the TLB and the cost of a miss. Study 2 has a
  first experiment.
- **Engines other than CPUs:** GPUs, KPUs and Qualcomm's NPUs are identified from what a driver or a
  configuration file says. Of these, only the Jetson's GPU is measured, in study 8. DSPs, TPUs and other NPUs are not detected.

Sustained power and temperature with all engines loaded has its own section,
[Power](../power/index.md).

## Machines

| | Processor | Memory | System |
|---|---|---|---|
| i7 | Intel Core i7-12700K, 8 performance and 4 efficiency cores | 2 x 16 GB DDR5-5600 | Ubuntu 26.04, GCC 15.2 |
| Ryzen 7 | AMD Ryzen 7 8845HS, 8 cores (Zen 4) | 2 x 16 GB DDR5-5600 | Windows 11; Ubuntu 24.04 in WSL2, GCC 13.3 |
| Ryzen 9 | AMD Ryzen 9 8945HS, 8 cores (Zen 4) | 2 x 16 GB DDR5-5600 | Windows 11; Ubuntu 24.04 in WSL2, GCC 13.3 |
| Jetson | NVIDIA Jetson Orin Nano, 6 Cortex-A78AE cores and a GPU | 8 GB LPDDR5, shared with the GPU | Ubuntu 22.04, GCC 11.4, 25 W mode |
| VENTUNO Q | Qualcomm IQ-8275, 4 Cortex-A78C and 4 Cortex-A55 cores, a GPU and an NPU | 16 GB, shared with the GPU | Arduino VENTUNO Q, Ubuntu 24.04, GCC 13.3 |
| Mac mini | Apple M2, 4 performance and 4 efficiency cores, a GPU and an NPU | 8 GB, shared with the GPU | macOS 26.4, Apple Clang 21 |

Each has a reference page under Systems: [i7-12700K](../systems/i7-12700k.md),
[Ryzen 7 8845HS](../systems/ryzen-7-8845hs.md), [Ryzen 9 8945HS](../systems/ryzen-9-8945hs.md),
[Jetson](../systems/jetson-orin-nano.md), [VENTUNO Q](../systems/ventuno-q.md) and
[Mac mini](../systems/mac-mini-m2.md). On the first three
pages, some figures come from earlier runs and can differ from the ones here.

## Common method

Unless a report says otherwise:

- **Build:** `-O3 -march=native`, one binary per machine, from commit `89bde94`. The VENTUNO Q
  and the Mac mini used the code of [#64](https://github.com/stillwater-sc/ppe/pull/64)
  (`fe863ff`), which detects their cores and caches, and `-mcpu=native` on the Mac.
- **Pinning:** single-core runs are pinned to one core with `taskset`: CPU 4 on the i7
  (performance core) and the Ryzens, CPU 16 for the i7's efficiency core, and CPU 2 on the
  Jetson. On the VENTUNO Q it is CPU 2, one of the two faster Cortex-A78C cores, and CPU 7, a
  Cortex-A55.
- **The Mac mini is not pinned,** because macOS has no way to do it. Its scheduler put these
  single-threaded runs on a performance core: every clock measured was 3.50 GHz. Efficiency
  cores were reached with `taskpolicy -b`, which also **holds them at 0.91 GHz**. Those rows
  describe a background process, not what the cores can do, and the figures leave them out.
- **Repetition:** every program ran three times on December 31, 2026, and on January 1, 2027
  on the VENTUNO Q and the Mac mini. Tables give the
  median of the three. Ranges, in tables or as bands and bars in figures, run from the
  lowest to the highest.
- **Warm-up:** each probe runs its loop once before timing it, so that page faults and
  cold caches are not counted.
- **Quiet machine:** all machines but the i7 were idle. The i7 is a workstation, so a
  script waited for it to be idle and repeated any run during which other programs used
  more than 0.6 of a core.

Three runs show gross instability. They do not support a statistical test, so the reports
call two values different only when their ranges do not overlap.

The reduced data are in
[`docs/studies/data`](https://github.com/stillwater-sc/ppe/tree/main/docs/studies/data),
and `docs/studies/figures.py` draws the figures from them. To run a program yourself, see
its page under [Tools](../tools/index.md).

## Adding a study

A study asks one question, varies something, and ends in a conclusion. Its program goes in
`applications/<study>/` and its report here, with the sections the others have. A program that only
measures one value along one axis is a benchmark and goes in `benchmarks/`.

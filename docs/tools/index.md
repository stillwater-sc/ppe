# Tools

Every program in this repository, what it is for, and where it came from. Each has a
page with the reason it exists, what it reports, how to run it, and output from a
real run.

| I want to know | Tool |
|---|---|
| What this machine is: cores, clusters, caches, GPUs, NPUs | [`tool_topology`](topology.md) |
| Latency and bandwidth at every working-set size | [`app_memory_hierarchy`](memory-hierarchy.md) |
| Where a program's time went, and who called what | [`--profile` and speedscope](profiling.md) |
| The bandwidth of L1, L2, L3 and DRAM, as four numbers | [`app_layer_bandwidth`](layer-bandwidth.md) |
| Whether a kernel is limited by compute or by memory | [`app_roofline`](roofline.md) |
| Which tile size a matrix multiply should use | [`app_blocking_study`](blocking-study.md) |
| What a disk does with small blocks and deep queues | [`app_storage_hierarchy`](storage-hierarchy.md) |
| What a network link or the TCP stack delivers | [`app_network_hierarchy`](network-hierarchy.md) |
| How hot a board gets with every engine busy | [Power viruses](power-viruses.md) |
| Whether a header will compile on Windows and macOS | [`platform_includes.py`](platform-includes.md) |

## Build them

```bash
cmake --preset release && cmake --build --preset release
```

`release` compiles for the machine you are on (`-march=native`), which is what a
measurement needs. The programs land in `build-release/tools/` and
`build-release/applications/`. The commands on these pages leave that path out.

The power viruses and the include check are not part of the CMake build. Their pages
say how to run them.

## What they have in common

- **`--help`** lists every option and exits 0. CI checks that on every platform.
- **Each report starts with its provenance**: commit, compiler, flags, instruction set
  and processor. `--csv` files carry the same lines as comments, so a result can be
  traced after it is copied elsewhere. `--json` on the `app_` programs prints only
  this record and exits. `tool_topology --ascii` and `--topo-json` are the exceptions:
  save the output of `tool_topology --csv-header` next to them.
- **Zero or "not detected" means unknown.** It never means the machine has none.
- **Pin the process.** `taskset -c 4 <program>` keeps a single-threaded run on one core.
  Without it, a run on a processor with two kinds of core can measure both and report
  one table. A run with several threads needs one CPU per thread, for example
  `taskset -c 0,2,4,6`, or the threads take turns on one core.
- **CI runs these programs but never judges their timings.** Shared runners are too
  noisy, so every number on these pages comes from a machine we own.

## Where they came from

The repository began on 2026-08-15 with its build, CI and documentation pipeline
ported from [mtl5](https://github.com/stillwater-sc/mtl5), Stillwater's linear algebra
library. mtl5 has a six-step matrix multiply tutorial whose machine model was written
by hand for one processor. Supplying that model by measurement was the first job here,
and the [first application plan](../plans/first-application.md) laid out the order:

| Phase | Tool | First commit |
|---|---|---|
| Scaffold | `tool_topology`, `app_blocking_study` | [`378813e`](https://github.com/stillwater-sc/ppe/commit/378813e) |
| 1 | `app_memory_hierarchy` | [`9ac9122`](https://github.com/stillwater-sc/ppe/commit/9ac9122) |
| 3 | `app_roofline` | [`41830eb`](https://github.com/stillwater-sc/ppe/commit/41830eb) |
| 4 | `app_storage_hierarchy` | [`66a6cb3`](https://github.com/stillwater-sc/ppe/commit/66a6cb3) |
| 4 | `app_network_hierarchy` | [`72225a8`](https://github.com/stillwater-sc/ppe/commit/72225a8) |
| [#5](https://github.com/stillwater-sc/ppe/issues/5) | `app_layer_bandwidth` | [`0bb3bc9`](https://github.com/stillwater-sc/ppe/commit/0bb3bc9) |

Phase 0 was the shared timing code and phase 2 was detection, so neither has a program
of its own. An early `bench_triad` was removed when `app_memory_hierarchy` replaced it.

## About the examples

Unless a page says otherwise, the output is from an AMD Ryzen 7 8845HS running Ubuntu
24.04 under WSL2, at commit `2840765`, on 2026-12-31. The machine was idle. Output is
shortened where marked with `...`.

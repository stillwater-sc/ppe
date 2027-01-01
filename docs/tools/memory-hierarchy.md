# app_memory_hierarchy: latency and bandwidth by working-set size

Reads memory in ever larger working sets and prints the latency and bandwidth at each.
The jumps in latency are the edges of the caches. It then compares those jumps with
the cache sizes the operating system claims.

It is also the program that carries the profiler: see
[Profiling with speedscope](profiling.md) for `--profile` and `--profile-folded`.

## Why

The operating system says what the caches are. It does not say how they behave, and it
is sometimes wrong for the core you are on. A blocking or tiling decision built on a
cache that is smaller, slower or more shared than claimed will be wrong too.

## Provenance

- The first real study here:
  [phase 1](https://github.com/stillwater-sc/ppe/commit/9ac9122), 2026-08-15. It
  replaced an earlier `bench_triad` that gave one bandwidth number at one size.
- Latency comes from a pointer chase, the long-established method also used by
  lmbench's `lat_mem_rd`. The chase order is built with Sattolo's algorithm, which
  guarantees a single cycle through every slot.
- The timing code is ported from mtl5's matrix multiply study.
- Tracing, the schedule page and the profiler were added later the same month, and
  call stacks in [#8](https://github.com/stillwater-sc/ppe/issues/8).

## What it measures

| Part | Method | Answers |
|---|---|---|
| Latency | Each load's address comes from the previous load, so only one is in flight | How long one miss takes |
| Bandwidth | Streaming read of independent values | How the read rate changes with size |
| Threads | The bandwidth read at the largest size, with 1, 2, 4 ... threads | Where shared memory stops scaling |

## How to use it

```
$ taskset -c 4 app_memory_hierarchy --max-mib 64 --no-threads --csv sweep.csv
working set      latency (ns) bandwidth GB/s
4 KiB                    1.10          41.37
...
32 KiB                   1.22          47.91
48 KiB                   3.32          48.47
...
768 KiB                  4.47          49.25
1 MiB                    7.23          49.45
1.5 MiB                 10.18          49.45
...
8 MiB                   13.12          44.17
12 MiB                  25.03          45.80
16 MiB                  43.43          41.51
24 MiB                  70.76          40.39
...
64 MiB                 109.30          28.54

Claimed (sysfs) vs measured:
level         claimed   measured
L1d            32 KiB   consistent: step at 32 KiB -> 48 KiB
L2              1 MiB   NO step bracketing this size
L3             16 MiB   consistent: step at 16 MiB -> 24 MiB
```

**Reading it.** Latency is flat at 1.1 ns while the data fits the 32 KiB L1, about
3.3 ns in L2, 10 to 13 ns in L3 and over 100 ns in DRAM. L1 and L3 are where Linux
says they are. L2 shows no single step because latency rises gradually, from 4.47 ns
at 768 KiB to 10.18 ns at 1.5 MiB. That is a reason to look at the curve, and not
proof that the L2 is a different size.

| Option | Use |
|---|---|
| `--min-kib N`, `--max-mib N` | The range to sweep. Go well past the L3 size to reach DRAM |
| `--no-threads`, `--threads N` | Skip the thread sweep, or limit it |
| `--line-bytes N` | Override the cache line size if detection gets it wrong |
| `--csv PATH` | Every row, with provenance |
| `--trace PATH` | A timeline of the run, for [Perfetto](https://ui.perfetto.dev) or speedscope |
| `--schedule PATH` | A web page with the timeline and how many threads were busy |
| `--profile`, `--profile-folded PATH` | Where the time went: [Profiling](profiling.md) |

### See the run as a timeline

```bash
taskset -c 0,2,4,6,8,10,12,14 app_memory_hierarchy --max-mib 32 --threads 8 \
    --trace sweep.json --schedule schedule.html
```

- `schedule.html` opens in any browser: [see the one from this run](../img/tools/schedule.html).
- `sweep.json` loads in Perfetto. [Download this run's](../img/tools/sweep.json) and drag
  it onto the page. [Tracing](../tracing/index.md) describes the format.

## Limits

- **The bandwidth column is not the cache's peak bandwidth.** This loop adds up one
  value at a time, so on this machine it levels off near 49 GB/s in every cache.
  [`app_layer_bandwidth`](layer-bandwidth.md) keeps twelve vector sums and reaches 271 GB/s in
  L1. Use that for a cache's bandwidth, and this column for the drop towards DRAM.
- **DRAM latency includes address translation.** At large sizes nearly every access
  also misses the TLB.
- **The clock is not controlled.** Pin the process and use a quiet machine.

[The memory hierarchy](../studies/memory-hierarchy.md) is the study done with this program, with
results from four machines.

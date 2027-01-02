# Apple M2 (Mac mini)

A Mac mini with the Apple M2: four performance and four efficiency cores, a 10-core GPU and a
Neural Engine, with 8 GB of memory that they share. Every figure was produced by the tools in this repository on
2027-01-01 and is labelled **measured** or **claimed**. Measured values are medians of three
runs.

The machine runs macOS 26.4. The programs were built with Apple Clang 21 and
`-O3 -mcpu=native`, directly and not through CMake, which is not installed there.

Reproduce with:

```bash
cmake --preset release && cmake --build --preset release
./build-release/tools/tool_topology --ascii
c++ -O2 -std=c++20 -o arm_fma docs/studies/arm_fma.cpp && ./arm_fma
./build-release/applications/app_memory_hierarchy --max-mib 256 --no-threads
./build-release/applications/app_layer_bandwidth --threads 1 --no-storage
./build-release/applications/app_layer_bandwidth --threads 4 --no-storage
./build-release/applications/app_roofline --ghz 3.50 --fma-units 4 --sweep --svg roofline.svg
./build-release/applications/app_blocking_study --kernel packed --size 2040
./build-release/applications/app_storage_hierarchy --dir ~/scratch
# the same on the efficiency cores, at a reduced clock:
taskpolicy -b ./build-release/applications/app_memory_hierarchy --max-mib 256 --no-threads
```

**macOS cannot pin a process to a core.** Without `taskpolicy` the runs landed on the performance
cores: every clock measured was 3.50 GHz. `taskpolicy -b` moves a run to the efficiency cores, but
macOS then **holds them at 0.91 GHz**. Those figures describe a background process and not what the
cores can do.

## Topology

```
Apple M2
  1 package(s), 8 physical cores, 8 logical processors, 1 NUMA domain(s)
  cache line 128 bytes, topology via sysctl

+-- cluster  [performance]
|      4 core(s), 4 thread(s)
|      L1d 128 KiB    (private)
|      L1i 192 KiB
|      L2  16 MiB     (shared by 4 cores)
|      capacity 2 (perflevel)
|
\-- cluster  [efficiency]
       4 core(s), 4 thread(s)
       L1d 64 KiB     (private)
       L1i 128 KiB
       L2  4 MiB      (shared by 4 cores)
       capacity 1 (perflevel)
```

macOS reports no L3.

## Clock and issue width

| | performance core | efficiency core, in the background |
|---|---:|---:|
| clock, measured | **3.50 GHz** | **0.91 GHz** |
| FMA/cycle, 128-bit vectors, measured | **4.00** | **2.00** |

Four 128-bit FMA per cycle are 16 fp64 operations, as many as the
[i7-12700K](./i7-12700k.md)'s performance core and the Ryzens' Zen 4 cores do. macOS publishes no
clock to compare with.

## Memory hierarchy, measured

Latency is a dependent pointer chase.

| level | performance core: working set | latency | efficiency core at 0.91 GHz: working set | latency |
|---|---|---:|---|---:|
| L1d | 4-96 KiB | 1.14 ns | 8-48 KiB | 4.39-4.40 ns |
| L2 | 256 KiB-4 MiB | 5.34-5.52 ns | 128 KiB-2 MiB | 16.0-16.6 ns |
| DRAM | 64-256 MiB | 101-106 ns | 64-256 MiB | 494-500 ns |

- **The performance cores' L2 is level to 4 MiB,** a quarter of its size. An access takes
  6.39 ns at 8 MiB and 15.6 ns at the full 16 MiB.
- **Past L2 the latency climbs over several sizes:** 34.7 ns at 24 MiB, 68.9 ns at
  32 MiB and 97.7 ns at 48 MiB. That could be a further cache that macOS does not report, or
  the cost of address translation.

### Bandwidth, one core

Bytes per cycle use the measured clock. Write and copy count the bytes the program moved
(STREAM convention).

Performance core:

| layer | read GB/s | read B/cycle | write GB/s | copy GB/s |
|---|---:|---:|---:|---:|
| L1d (64 KiB) | 158 | 45.2 | 112 | 208 |
| L2 (8 MiB) | 92.5 | 26.4 | 69.3 | 136 |
| DRAM (64 MiB) | 67.1 | 19.2 | 40.1 | 85.8 |

Efficiency core at 0.91 GHz:

| layer | read GB/s | read B/cycle | write GB/s | copy GB/s |
|---|---:|---:|---:|---:|
| L1d (32 KiB) | 24.7 | 27.2 | 14.6 | 28.9 |
| L2 (2 MiB) | 13.9 | 15.3 | 13.4 | 22.8 |
| DRAM (64 MiB) | 13.9 | 15.3 | 12.2 | 22.8 |

One of the three L1d read runs on the performance core gave 65.6 GB/s, and the program marked it as
unresolved.

### Bandwidth, several cores

Reading, median and range:

| layer | threads | together, GB/s | one core, GB/s | gain |
|---|---|---:|---:|---:|
| L1d | 4 | 546 [546-546] | 158 | 3.5x |
| L2 | 4 | 312 [300-312] | 92.5 | 3.4x |
| DRAM | 4 | 66.5 [65.4-66.7] | 67.1 | 1.0x |
| DRAM | 8 | 66.1 [66.0-66.2] | 67.1 | 1.0x |

**One performance core reads main memory as fast as all eight cores together.** Apple claims
100 GB/s for this memory, and the processor cores reach two thirds of it.

## Roofline, one core

| core | clock | FMA/cycle | fp64 peak | fp32 peak | bandwidth | fp64 ridge point |
|---|---:|---:|---:|---:|---:|---:|
| performance | 3.50 GHz | 4.00 | 56.0 GFLOP/s | 112 GFLOP/s | 65.4 GB/s | 0.86 FLOP/byte |
| efficiency, at 0.91 GHz | 0.91 GHz | 2.00 | 7.27 GFLOP/s | 14.5 GFLOP/s | 13.9 GB/s | 0.52 FLOP/byte |

The peaks are calculated from the clock and the FMA rate, both measured. The bandwidth is that of reading
128 MiB. Medians of three runs on January 1, 2027, as in the graph. The command above draws the graph of
a single run.

![Roofline of a performance core with measured operators](../img/studies/roofline-mac-mini.svg)

Each line is a memory level, and each marker a measured operator with its data in that level. With its
data in main memory, a matrix product in blocks of 24 reaches 30.9 GFLOP/s, and the best block size 53.1,
95% of the peak of a performance core. The efficiency core is left out of the graph, because macOS held it at 0.91 GHz. [The study](../studies/machine-balance.md) explains the
operators and compares the machines.

## Cache blocking

Matrix multiplication on a performance core, GFLOP/s, with the tile size in parentheses:

| kernel | n | L1 tile | L2 tile | fastest tile | no blocking |
|---|---|---:|---:|---:|---:|
| packed | 1008 | 53.5 (72) | 54.2 (834) | 54.4 (576) | 54.0 |
| packed | 2040 | 50.3 (72) | 53.9 (834) | 54.3 (576) | 53.7 |
| loop | 1008 | 17.3 (72) | 13.1 (832) | 17.3 (72) | 14.5 |
| loop | 2040 | 12.1 (72) | 12.4 (832) | 14.9 (64) | 13.9 |

With the packed kernel the tile size hardly matters here, and the product reaches 97% of the calculated peak. See [the study](../studies/cache-blocking.md).

## Storage

Built-in SSD, Apple AP0256Z, 256 GB, cache bypassed (`F_NOCACHE`):

| block | sequential GB/s | random latency |
|---|---:|---:|
| 4 KiB | 0.169 | 91.4 us |
| 64 KiB | 0.403 | 150 us |
| 1 MiB | 1.312 | 815 us |
| 4 MiB | 1.609 | 2.63 ms |

4 KiB random reads with several requests in flight:

| depth | together, MB/s | vs depth 1 |
|---:|---:|---:|
| 1 | 42.6 | 1.0x |
| 2 | 88.7 | 2.1x |
| 4 | 164 | 3.9x |
| 8 | 276 | 6.5x |
| 16 | 381 | 8.9x |

These need the fix in [#66](https://github.com/stillwater-sc/ppe/pull/66). Without it the program
reads its test file from memory on macOS, and shows 0.86 us for a random 4 KiB read.

## Network, loopback

This is the kernel's network stack, not a network adapter.

| message | round trip | stream GB/s |
|---|---:|---:|
| 64 B | 32.0 us | 0.040 |
| 4 KiB | 16.4 us | 2.275 |
| 32 KiB | 22.3 us | 10.814 |
| 256 KiB | 62.6 us | 15.365 |

| connections, 64 KiB messages | together, GB/s |
|---:|---:|
| 1 | 12.2 |
| 2 | 17.1 |
| 4 | 15.2 |
| 8 | 13.1 |
| 16 | 11.3 |

Two connections are the best. More bring the total down again.

## Accelerators

`tool_topology --devices` reports none, because it does not look for GPUs on macOS
([#9](https://github.com/stillwater-sc/ppe/issues/9)). macOS itself lists a 10-core GPU. The Neural
Engine is not looked for either: PPE finds only Qualcomm's NPUs.

## Environment caveats

- **macOS chooses the core and its clock.** In the first of the three runs the small working sets took
  up to four times as long as in the other two. Repeat every measurement.
- **No hardware counters were available,** so clock and FMA rate come from timed loops in
  `arm_fma.cpp`.
- **Pages are 16 KiB and cache lines 128 bytes,** against 4 KiB and 64 bytes on the other machines
  documented here.
- The figures are a property of this machine and configuration, not of the part number.

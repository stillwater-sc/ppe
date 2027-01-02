# Qualcomm IQ-8275 (Arduino VENTUNO Q)

An Arduino VENTUNO Q board with the Qualcomm IQ-8275, also sold as QCS8275: four Cortex-A78C
and four Cortex-A55 cores, an Adreno 623 GPU and a Hexagon NPU, with 16 GB of memory that they
share. Every figure was produced by the tools in this repository on
2027-01-01 and is labelled **measured** or **claimed**. Measured values are medians of three
runs.

The board runs Ubuntu 24.04 with Qualcomm's 6.8 kernel. The programs were built with GCC 13.3
and `-O3 -march=native`. Its throughput, temperatures and power with every engine loaded have
[their own page](../power/iq8275.md).

Reproduce with:

```bash
cmake --preset release && cmake --build --preset release
./build-release/tools/tool_topology --ascii
g++ -O2 -std=c++20 -o arm_fma docs/studies/arm_fma.cpp
# CPU 2 is a fast Cortex-A78C, CPU 7 a Cortex-A55
taskset -c 2 ./arm_fma
taskset -c 2 ./build-release/applications/app_memory_hierarchy --max-mib 256 --no-threads
taskset -c 2 ./build-release/applications/app_layer_bandwidth --threads 1 --no-storage
taskset -c 0-3 ./build-release/applications/app_layer_bandwidth --threads 4 --no-storage
taskset -c 2 ./build-release/applications/app_roofline --ghz 2.346 --fma-units 2 --sweep --svg roofline.svg
taskset -c 2 ./build-release/applications/app_blocking_study --kernel packed --size 2040
```

## Topology

```
Arm Cortex-A78C + Cortex-A55
  1 package(s), 8 physical cores, 8 logical processors, 1 NUMA domain(s)
  cache line 64 bytes, topology via sysfs+table

+-- 2 x cluster  [mid]
|      1 core(s), 1 thread(s)
|      L1d 32 KiB     (private)
|      L2  256 KiB    (private)
|      capacity 915 (cpu_capacity)
|
+-- 2 x cluster  [performance]
|      1 core(s), 1 thread(s)
|      L1d 32 KiB     (private)
|      L2  256 KiB    (private)
|      capacity 1024 (cpu_capacity)
|
+-- 4 x cluster  [efficiency]
|      1 core(s), 1 thread(s)
|      L1d 32 KiB     (private)
|      L2  64 KiB     (private)
|      capacity 446 (cpu_capacity)
|
+-- L3  2 MiB (shared by 4 cores, CPUs 0-3)
\-- L3  512 KiB (shared by 4 cores, CPUs 4-7)
```

- **The cache sizes are not from Linux,** which reports only who shares each cache. The
  L2 sizes and the 512 KiB of L3 are from Qualcomm's documentation. The 2 MiB of L3 combine its
  1 MB per cluster with what Linux reports about sharing. The 32 KiB of L1d is inferred from the
  latency below. See [`tool_topology`](../tools/topology.md).
- **The Cortex-A78C cores come in two speeds.** CPUs 2 and 3 have the higher capacity. The
  figures for one core are from CPU 2.

## Clock and issue width

| | Cortex-A78C, CPU 2 | Cortex-A78C, CPU 0 | Cortex-A55, CPU 7 |
|---|---:|---:|---:|
| clock, measured | **2.35 GHz** | **2.10 GHz** | **1.93 GHz** |
| highest clock, claimed by cpufreq | 2.362 GHz | 2.112 GHz | 1.958 GHz |
| FMA/cycle, 128-bit vectors, measured | **2.00** | **2.00** | **0.98** |

All of them reach their claimed clock to within 2%.

## Memory hierarchy, measured

One pinned core. Latency is a dependent pointer chase.

| level | Cortex-A78C: working set | latency | Cortex-A55: working set | latency |
|---|---|---:|---|---:|
| L1d | 4-24 KiB | 1.69-1.70 ns | 4-24 KiB | 1.53-1.56 ns |
| L2 | 48-128 KiB | 4.98-5.05 ns | 48 KiB | 3.24 ns |
| L3 | 512 KiB-2 MiB | 7.19-7.80 ns | 256 KiB | 15.3 ns |
| DRAM | 64-256 MiB | 162-170 ns | 64-256 MiB | 203-258 ns |

- **The Cortex-A78C's L2 and L3 are close:** L3 takes only about 1.5 times as long. Latency
  stays level up to the full 2 MiB.
- **The Cortex-A55 has little cache.** At 1 MiB it is already out of its L3, and a load takes
  130 ns.

### Bandwidth, one core

Bytes per cycle use the measured clock. Write and copy count the bytes the program moved
(STREAM convention).

Cortex-A78C:

| layer | read GB/s | read B/cycle | write GB/s | copy GB/s |
|---|---:|---:|---:|---:|
| L1d (16 KiB) | 73.6 | 31.4 | 74.4 | 132 |
| L2 (128 KiB) | 48.5 | 20.7 | 73.4 | 71.9 |
| L3 (1 MiB) | 29.2 | 12.5 | 42.4 | 36.9 |
| DRAM (64 MiB) | 21.5 | 9.2 | 34.4 | 26.0 |

Cortex-A55:

| layer | read GB/s | read B/cycle | write GB/s | copy GB/s |
|---|---:|---:|---:|---:|
| L1d (16 KiB) | 9.89 | 5.1 | 25.8 | 17.5 |
| L2 (32 KiB) | 9.87 | 5.1 | 26.0 | 17.4 |
| L3 (256 KiB) | 7.38 | 3.8 | 26.0 | 15.1 |
| DRAM (64 MiB) | 5.01 | 2.6 | 23.7 | 7.74 |

Both kinds of core write to DRAM faster than they read it, the Cortex-A55 almost five times as
fast. The cause was not investigated.

### Bandwidth, several cores

Reading, median and range:

| layer | threads | together, GB/s | one core, GB/s | gain |
|---|---|---:|---:|---:|
| L1d | 4 Cortex-A78C | 267 [267-270] | 73.6 | 3.6x |
| L2 | 4 Cortex-A78C | 136 [134-175] | 48.5 | 2.8x |
| L3 | 2 Cortex-A78C | 48.3 [47.8-48.4] | 29.2 | 1.7x |
| DRAM | 4 Cortex-A78C | 26.2 [26.1-26.2] | 21.5 | 1.2x |
| DRAM | 4 Cortex-A55 | 5.78 [5.78-5.98] | 5.01 | 1.2x |
| DRAM | all 8 | 30.3 [30.0-30.3] | 21.5 | 1.4x |

**DRAM is the shared limit:** all eight cores together read only 1.4 times as fast as one
Cortex-A78C, which is the core that the last row is compared with.

## Roofline, one core

| core | clock | FMA/cycle | fp64 peak | fp32 peak | bandwidth | fp64 ridge point |
|---|---:|---:|---:|---:|---:|---:|
| Cortex-A78C | 2.35 GHz | 2.00 | 18.8 GFLOP/s | 37.5 GFLOP/s | 21.6 GB/s | 0.87 FLOP/byte |
| Cortex-A55 | 1.93 GHz | 0.98 | 7.72 GFLOP/s | 15.4 GFLOP/s | 4.98 GB/s | 1.55 FLOP/byte |

The peaks are calculated from the clock and the FMA rate, both measured. The bandwidth is that of reading
128 MiB. Medians of three runs on January 1, 2027, as in the graph. The command above draws the graph of
a single run.

![Rooflines of a Cortex-A78C and a Cortex-A55 core with measured operators](../img/studies/roofline-ventuno-q.svg)

Each line is a memory level, and each marker a measured operator with its data in that level. With its
data in main memory, a matrix product in blocks of 24 reaches 10.9 GFLOP/s, and the best block size 13.3,
71% of the peak of a Cortex-A78C core. [The study](../studies/machine-balance.md) explains the
operators and compares the machines.

## Cache blocking

Matrix multiplication on the Cortex-A78C, GFLOP/s, with the tile size in parentheses:

| kernel | n | L1 tile | L2 tile | L3 tile | fastest tile | no blocking |
|---|---|---:|---:|---:|---:|---:|
| packed | 1008 | 11.8 (36) | 13.3 (102) | 14.5 (294) | 14.5 (288) | 12.6 |
| packed | 2040 | 11.7 (36) | 13.0 (102) | 14.8 (294) | 14.8 (294) | 12.6 |
| loop | 1008 | 6.11 (32) | 4.68 (104) | 2.95 (288) | 6.11 (32) | 5.11 |
| loop | 2040 | 4.90 (32) | 4.65 (104) | 2.95 (288) | 5.63 (16) | 4.26 |

With the packed kernel, the tile derived from L3 is as good as the fastest, and gains 15% to 17% over no
blocking. See [the study](../studies/cache-blocking.md).

## Storage

Built-in eMMC, 64 GB, cache bypassed (`O_DIRECT`):

| block | sequential GB/s | random latency |
|---|---:|---:|
| 4 KiB | 0.006 | 756 us |
| 64 KiB | 0.057 | 1.45 ms |
| 1 MiB | 0.224 | 4.78 ms |
| 4 MiB | 0.271 | 15.56 ms |

4 KiB random reads with several requests in flight:

| depth | together, MB/s | vs depth 1 |
|---:|---:|---:|
| 1 | 3.59 | 1.0x |
| 2 | 8.71 | 2.4x |
| 4 | 19.4 | 5.4x |
| 8 | 62.2 | 17.3x |
| 16 | 126 | 35.2x |

At depth 16 the gain is larger than the number of requests. A single request therefore pays for
something besides the read, perhaps for leaving a power-saving state. This was not tested.

## Network, loopback

This is the kernel's network stack, not a network adapter.

| message | round trip | stream GB/s |
|---|---:|---:|
| 64 B | 50.2 us | 0.045 |
| 4 KiB | 49.9 us | 0.661 |
| 32 KiB | 167 us | 1.207 |
| 256 KiB | 527 us | 1.396 |

| connections, 64 KiB messages | together, GB/s |
|---:|---:|
| 1 | 1.17 |
| 2 | 1.56 |
| 4 | 1.93 |
| 8 | 2.65 |
| 16 | 3.62 |

The round trips for large messages varied a lot between runs: 270 to 569 us for 256 KiB.

## Accelerators

```
+-- [GPU] Qualcomm Adreno 623  (via msm)
|      capability chip 6.2.3.0
|      clock 877 MHz
|      GMEM           512 KiB
|      note: the driver does not publish the shader-core count

+-- [NPU] Qualcomm Hexagon NPU  (via fastrpc)
|      capability Hexagon V75
|      4 HVX units, 1024-bit
|      VTCM           8 MiB
|      note: the clock and the size of the matrix unit are not published
```

Everything in this box is **claimed**, by Linux, the GPU's driver and Qualcomm's FastRPC library.

- **GMEM** is the GPU's on-chip memory, in which it renders a picture tile by tile.
- **VTCM** is the NPU's tightly coupled memory, which software manages. Work has to be cut into
  pieces that fit it.
- **The NPU is the chip's compute DSP.** Its audio DSP and general-purpose DSP are Hexagon
  processors too, but not NPUs, and are not listed.

The [power virus](../power/iq8275.md) runs on both and reports what they sustain.

## Environment caveats

- **Pin every run.** The three kinds of core differ in clock, caches or both.
- **No hardware counters were available** (`perf_event_paranoid` was 4), so clock and FMA rate
  come from timed loops in `arm_fma.cpp`.
- **The clock governor was not fixed.** It was `schedutil` on CPUs 0 and 4, and `ondemand` on
  CPU 2. The clock was the same before and after the measurements.
- The hottest zone stayed below 40 C.
- The figures are a property of this board and configuration, not of the part number.

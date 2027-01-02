# NVIDIA Jetson Orin Nano

A Jetson Orin Nano Developer Kit Super: six identical Cortex-A78AE cores in two clusters and an
Ampere GPU, with 8 GB of LPDDR5 that they share. Every figure was produced by the tools in this
repository and is labelled **measured** or **claimed**. Measured values are medians of three runs.
The bandwidth per level is from 2027-01-01, the topology too, and everything else from 2026-12-31 except
where noted.

The board runs Ubuntu 22.04 (L4T R36.4.7) in its **25 W power mode**, which caps the CPU clock at
1.344 GHz. The programs were built with GCC 11.4 and `-O3 -march=native`. Its throughput,
temperatures and power with every engine loaded have
[their own page](../power/jetson-orin-nano.md).

Reproduce with:

```bash
nvpmodel -q        # the power mode decides the clock
cmake --preset release && cmake --build --preset release
./build-release/tools/tool_topology --ascii --devices
taskset -c 2 ./build-release/applications/app_memory_hierarchy --max-mib 256 --no-threads
taskset -c 2 ./build-release/applications/app_layer_bandwidth --threads 1 --no-storage
./build-release/applications/app_layer_bandwidth --threads 6 --no-storage
taskset -c 2 ./build-release/applications/app_roofline --sweep --svg roofline.svg
taskset -c 2 ./build-release/applications/app_blocking_study --kernel packed --size 2040
```

## Topology

```
Arm Cortex-A78AE
  2 package(s), 6 physical cores, 6 logical processors, 1 NUMA domain(s)
  cache line 64 bytes, topology via sysfs

+-- 4 x cluster
|      1 core(s), 1 thread(s)
|      L1d 64 KiB     (private)
|      L1i 64 KiB
|      L2  256 KiB    (private)
|      capacity 1024 (cpu_capacity)
|
+-- 2 x cluster
|      1 core(s), 1 thread(s)
|      L1d 64 KiB     (private)
|      L1i 64 KiB
|      L2  256 KiB    (private)
|      capacity 1024 (cpu_capacity)
|
+-- L3  2 MiB (shared by 4 cores, CPUs 0-3)
\-- L3  2 MiB (shared by 2 cores, CPUs 4-5)
```

**The six cores are alike, but they do not share one L3.** Each cluster has its own 2 MiB: one is
shared by four cores, the other by two. Threads that share data are best kept in one cluster.

## Clock and issue width

| | |
|---|---:|
| clock, measured with hardware counters | **1.31-1.32 GHz** |
| clock, measured with a timed loop on 2027-01-01 | **1.34 GHz** |
| highest clock in the 25 W mode | 1.344 GHz, claimed |
| highest clock of the part, claimed by cpufreq | 1.728 GHz, claimed |
| FMA/cycle, 128-bit vectors, measured | **2.00** |

A peak calculated from the 1.728 GHz would be 31% too high. The timed loop is `arm_fma.cpp`, which
also gave the FMA rate. It found the same on CPUs 0, 2 and 5, so on both clusters.

## Memory hierarchy, measured

One pinned core. Latency is a dependent pointer chase.

| level | working set | latency |
|---|---|---:|
| L1d | 8-64 KiB | 2.98 ns |
| L2 | 96-128 KiB | 8.63-8.88 ns |
| L3 | 512 KiB-2 MiB | 12.3-13.4 ns |
| DRAM | 64-256 MiB | 289-301 ns |

- **L1d is level up to its full 64 KiB.** L2 is not: at 256 KiB, its full size, an access takes
  12.1 ns, almost as long as one to L3.
- **Main memory is far away.** At about 300 ns it takes longer than on any other machine documented
  here, leaving out the Mac mini's efficiency cores at their reduced clock.

### Bandwidth, one core

Bytes per cycle use the measured 1.315 GHz. Write and copy count the bytes the program moved (STREAM
convention).

| layer | read GB/s | read B/cycle | write GB/s | copy GB/s |
|---|---:|---:|---:|---:|
| L1d (32 KiB) | 41.9 | 31.9 | 42.3 | 41.5 |
| L2 (128 KiB) | 28.0 | 21.3 | 42.4 | 32.9 |
| L3 (1 MiB) | 18.8 | 14.3 | 24.5 | 21.9 |
| DRAM (64 MiB) | 9.11 | 6.9 | 19.4 | 13.2 |

One core writes to main memory about twice as fast as it reads it. The cause was not investigated.

### Bandwidth, several cores

Median and range. L3 was measured with two threads, because with more, each buffer would fit in its
core's own L2.

| layer | loop | threads | together, GB/s | one core, GB/s | gain |
|---|---|---:|---:|---:|---:|
| L1d | read | 6 | 247 [246-247] | 41.9 | 5.9x |
| L2 | read | 6 | 164 [164-165] | 28.0 | 5.9x |
| L3 | read | 2 | 34.0 [33.6-34.4] | 18.8 | 1.8x |
| DRAM | read | 6 | 28.4 [28.4-28.4] | 9.11 | 3.1x |
| DRAM | write | 6 | 38.5 [38.4-38.6] | 19.4 | 2.0x |

The private caches add up. Main memory does not, but it gains more from extra cores than on most of
the other machines, because one core gets so little of it.

## Roofline, one core

| core | clock | FMA/cycle | fp64 peak | fp32 peak | bandwidth | fp64 ridge point |
|---|---:|---:|---:|---:|---:|---:|
| Cortex-A78AE | 1.32 GHz | 2.00 | 10.6 GFLOP/s | 21.2 GFLOP/s | 8.94 GB/s | 1.19 FLOP/byte |

The peaks are calculated from the clock and the FMA rate, both measured. The bandwidth is that of reading
128 MiB. Medians of three runs on January 1, 2027, as in the graph. The command above draws the graph of
a single run.

![Roofline of a Cortex-A78AE core with measured operators](../img/studies/roofline-jetson.svg)

Each line is a memory level, and each marker a measured operator with its data in that level. With its
data in main memory, a matrix product in blocks of 24 reaches 7.13 GFLOP/s, and the best block size 9.12,
86% of the peak. [The study](../studies/machine-balance.md) explains the
operators and compares the machines.

## Cache blocking

Matrix multiplication on one core, GFLOP/s, with the tile size in parentheses:

| kernel | n | L1 tile | L2 tile | L3 tile | fastest tile | no blocking |
|---|---|---:|---:|---:|---:|---:|
| packed | 1008 | 8.96 (48) | 9.38 (102) | 9.97 (294) | 10.2 (576) | 7.92 |
| packed | 2040 | 5.39 (48) | 7.96 (102) | 9.70 (294) | 9.83 (576) | 10.0 |
| loop | 1008 | 3.59 (48) | 3.01 (104) | 2.33 (288) | 3.66 (64) | 3.13 |
| loop | 2040 | 2.11 (48) | 1.97 (104) | 2.25 (288) | 2.37 (512) | 2.29 |

The tile derived from L3 is within 2% of the fastest with the packed kernel. Without blocking, the
prefetcher most likely hides the memory's latency at *n* = 2040. At 1008 that speed is not stable, and reached up to 9.9
in later runs. See [the study](../studies/cache-blocking.md).

## Storage

Crucial P310 1 TB (CT1000P310SSD8), NVMe, cache bypassed (`O_DIRECT`):

| block | sequential GB/s | random latency |
|---|---:|---:|
| 4 KiB | 0.137 | 64.4 us |
| 64 KiB | 0.889 | 132 us |
| 1 MiB | 1.790 | 613 us |
| 4 MiB | 2.229 | 1.99 ms |

4 KiB random reads with several requests in flight:

| depth | together, MB/s | vs depth 1 |
|---:|---:|---:|
| 1 | 54.5 | 1.0x |
| 2 | 118 | 2.2x |
| 4 | 203 | 3.7x |
| 8 | 218 | 4.0x |
| 16 | 367 | 6.7x |

## Network, loopback

This is the kernel's network stack, not a network adapter.

| message | round trip | stream GB/s |
|---|---:|---:|
| 64 B | 33.1 us | 0.008 |
| 4 KiB | 30.5 us | 0.481 |
| 32 KiB | 50.7 us | 2.454 |
| 256 KiB | 202 us | 2.966 |

| connections, 64 KiB messages | together, GB/s |
|---:|---:|
| 1 | 2.60 |
| 2 | 4.26 |
| 4 | 5.84 |
| 8 | 6.04 |
| 16 | 5.50 |

## Accelerators

```
+-- [GPU] Orin  (via cuda)
|      capability sm_87
|      clock 918 MHz
|      8 SM
|      device memory  7.441 GiB
|      L2             2 MiB
|      shared/block   48 KiB     across 8
|      note: the system limits the clock; the chip's highest is 1020 MHz
```

Everything in this box is **claimed**. The clock limit comes from Linux, and the rest from the CUDA
driver.

- **The clock is the limit of the 25 W mode** ([power page](../power/jetson-orin-nano.md)). CUDA knows
  only the chip's highest, 1020 MHz.
- **The memory bandwidth is unknown.** CUDA's "memory clock" is 918 MHz here, the same as the GPU's
  limit. The 29.4 GB/s calculated from it cannot be right: the six CPU cores alone write to the same
  memory at 38.5 GB/s, measured. Versions before #71 showed both wrong figures. The GPU reads
  it at 93 GB/s once the memory is [up to speed](../studies/gpu-latency.md).

"Device memory" is the same LPDDR5 the CPU uses.

## Environment caveats

- **The power mode decides the clock.** Check `nvpmodel -q` before comparing with these figures. In
  MAXN_SUPER the cap is 1.728 GHz.
- **With the GPU loaded as well, the CPU slows down** to about half its cap, while the system still
  reports the cap. These figures are from an otherwise idle board. See the
  [power page](../power/jetson-orin-nano.md).
- **Large pages are always on** (`transparent_hugepage` is `always`), so large buffers can have 2 MiB
  pages. This lowers the cost of address translation compared with machines that use 4 KiB pages.
- The figures are a property of this board and configuration, not of the part number.

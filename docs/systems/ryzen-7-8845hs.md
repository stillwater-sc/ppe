# AMD Ryzen 7 8845HS

A GEEKOM A8 mini PC with a Ryzen 7 8845HS (Zen 4): eight identical cores with AVX-512,
and 2 x 16 GB of DDR5-5600. Every figure was produced by the tools in this
repository and is labelled **measured** or **claimed**. The bandwidth per level and the
roofline are from 2027-01-01, and everything else from 2026-12-31.

The machine runs Windows 11 Pro. Hardware counters are not available there, so
the processor and memory figures come from **Ubuntu 24.04 under WSL2** (GCC 13.3,
`-O3 -march=native`), and the storage figures from a native Windows build. The
Windows power plan was Balanced. The sister machine is the
[Ryzen 9 8945HS](./ryzen-9-8945hs.md).

Reproduce in WSL with:

```bash
cmake --preset release && cmake --build --preset release
taskset -c 4 ./build-release/tools/tool_topology --ascii --measure
taskset -c 4 ./build-release/applications/app_layer_bandwidth --threads 1 --no-storage
taskset -c 0,2,4,6,8,10,12,14 ./build-release/applications/app_layer_bandwidth --threads 8 --no-storage
taskset -c 4 ./build-release/applications/app_memory_hierarchy --max-mib 256 --no-threads
taskset -c 4 ./build-release/applications/app_roofline --sweep --svg roofline.svg
```

## Topology

```
AMD Ryzen 7 8845HS w/ Radeon 780M Graphics
  1 package(s), 8 physical cores, 16 logical processors, 1 NUMA domain(s)
  cache line 64 bytes, topology via sysfs

+-- 8 x cluster
|      1 core(s), 2 thread(s)
|      L1d 32 KiB     (private)
|      L1i 32 KiB
|      L2  1 MiB      (private)
|
\-- L3  16 MiB (shared by 8 cores)
```

The native Windows build reports the same cores and caches.

## Clock and issue width

| | |
|---|---|
| sustained clock (perf_event), 2026-12-31 and bandwidth runs | **4.62-4.70 GHz**, measured |
| the same, roofline runs of 2027-01-01 | **4.84-4.88 GHz**, measured |
| Windows registry clock | 3.793 GHz, claimed |
| FMA/cycle, 512-bit vectors | **1.00**, measured |
| FMA/cycle, 256-bit vectors | **2.00**, measured |

The core ran about 4% faster during the roofline runs, for a reason that was not looked into. Each
section uses the clock of its own runs.

On 2026-12-31, one run of seven read 4.14 GHz, the first roofline run after the topology sweep. The
other six are in the range above.

**AVX-512 does not raise the FMA peak on this part.** One 512-bit FMA per cycle
does the same arithmetic as two 256-bit ones. A model that pairs the 256-bit unit
count with the 512-bit width reports twice the real peak.

## Memory hierarchy, measured

One pinned core. Latency is a dependent pointer chase, over two sweeps.

| level | working set | latency |
|---|---|---:|
| L1d | 6-24 KiB | 1.06-1.10 ns |
| L2 | 48-256 KiB | 3.2-3.3 ns |
| L3 | 3-8 MiB | 11.4-12.8 ns |
| DRAM | 64-256 MiB | 102-128 ns |

The rise from L2 to L3 is gradual, so the sweep's step detector finds no step at
1 MiB. Latency starts to climb at 12 MiB, before the L3's 16 MiB is full.

### Bandwidth

One pinned core, median of three runs. Bytes per cycle use the measured clock. The
tool's own column is higher, because under WSL2 it falls back to the claimed one.

| layer | read GB/s | read B/cycle | write GB/s | copy GB/s |
|---|---:|---:|---:|---:|
| L1d (16 KiB) | 271 | 58.4 | 155 | 275 |
| L2 (512 KiB) | 154 | 33.2 | 153 | 135 |
| L3 (8 MiB) | 129 | 27.9 | 129 | 80.5 |
| DRAM (64 MiB) | 43.1 | 9.3 | 33.3 | 33.7 |

Write and copy count the bytes the program moved (STREAM convention). The DRAM read row did not
settle within a run: its first samples are slower, because the memory takes about 8 ms of traffic to
reach full speed.

Read bandwidth with one thread per core, over three runs. Eight threads would not measure L3: each
one's share fits in its own L2.

| layer | threads | together, GB/s | one core, GB/s |
|---|---:|---:|---:|
| L1d | 8 | 1840-1910 | 271 |
| L2 | 8 | 1000-1080 | 154 |
| L3 | 4 | 479-502 | 129 |
| DRAM | 8 | 52.6-52.8 | 43.1 |

**DRAM is the shared limit:** eight cores read only about 1.2x as fast as one, and write more
slowly than one (25.2 GB/s against 33.3). The cause of the slower writes is not known.

These figures are from January 1, 2027. Older results from this program are lower, because its loops
were the limit: see [Bandwidth of each memory level](../studies/layer-bandwidth.md).

## Roofline, one core

| core | clock | FMA/cycle | fp64 peak | fp32 peak | bandwidth | fp64 ridge point |
|---|---:|---:|---:|---:|---:|---:|
| Zen 4 | 4.88 GHz | 1.00 | 78.1 GFLOP/s | 156 GFLOP/s | 38.9 GB/s | 2.01 FLOP/byte |

The peaks are calculated from the clock and the FMA rate, both measured. The bandwidth is that of reading
128 MiB. Medians of three runs on January 1, 2027, as in the graph. The command above draws the graph of
a single run.

![Roofline of a Ryzen 7 core with measured operators](../img/studies/roofline-ryzen-7.svg)

Each line is a memory level, and each marker a measured operator with its data in that level. With its
data in main memory, a matrix product in blocks of 24 reaches 28.1 GFLOP/s, and the best block size 66.0,
84% of the peak. Some points lie above the peak, because this core can add beside its FMAs. [The study](../studies/machine-balance.md) explains the
operators and compares the machines.

## Storage, native Windows

Kingston OM8PGP4 1 TB, NVMe, cache bypassed (`NO_BUFFERING`), median of three runs:

| block | sequential GB/s | random latency |
|---|---:|---:|
| 4 KiB | 0.150 | 81 us |
| 64 KiB | 0.937 | 174 us |
| 1 MiB | 2.27 | 461 us |
| 4 MiB | 3.14 | 1353 us |

4 KiB random reads with several requests in flight, median of three runs:

| depth | aggregate GB/s | vs depth 1 |
|---:|---:|---:|
| 1 | 0.054 | 1.0x |
| 2 | 0.116 | 2.1x |
| 4 | 0.209 | 3.8x |
| 8 | 0.345 | 6.4x |
| 16 | 0.522 | 9.6x |
| 32 | 0.642 | 12.0x |

Scaling slows from depth 8 on, and 32 is not yet the limit.

Inside WSL2 the file sits on a virtual disk, which adds overhead: 4 KiB random
latency was 132 us, 4 MiB sequential reads reached 2.27 GB/s, and depth 16 reached
0.35 GB/s.

## Network, loopback in WSL2

One run. This is the WSL2 kernel's network stack, not a network adapter.

| message | round trip | stream GB/s |
|---|---:|---:|
| 64 B | 60.7 us | 0.013 |
| 4 KiB | 59.9 us | 0.547 |
| 256 KiB | 116.8 us | 3.845 |

Eight connections at 64 KiB messages reached 11.6 GB/s, 6.0x one connection.

## Accelerators

`tool_topology --ascii --devices`, native Windows:

```
+-- [GPU] AMD Radeon 780M Graphics  (via dxgi)
|      dedicated      3.911 GiB
|      shared, max    13.89 GiB
|      note: DXGI does not publish the clock or the compute-unit count
```

"Dedicated" is system memory set aside for the GPU, which has none of its own.

- **Under WSL2 the GPU is not found.** It does not appear in `/sys/class/drm`, and the
  tool reports "none detected" and where it looked.
- **Windows also lists an NPU.** PPE finds only Qualcomm's NPUs.

## Environment caveats

- **WSL2 is a virtual machine.** The Windows host sets the clock and shares the
  cores, which adds variance. Native Linux could give other figures.
- **WSL2 is limited to 20 GB** of the 32 GB, and ran kernel 6.18.58.1.
- **The machine also serves as a CI runner.** No job was running at the end of the
  measurements. Check for one before repeating them.
- The figures are a property of this machine and configuration, not of the part
  number.

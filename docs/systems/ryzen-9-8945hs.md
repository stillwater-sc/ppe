# AMD Ryzen 9 8945HS

A GEEKOM A8 mini PC with a Ryzen 9 8945HS (Zen 4): eight identical cores with AVX-512,
and 2 x 16 GB of DDR5-5600. Every figure was produced by the tools in this
repository on 2026-12-31 and is labelled **measured** or **claimed**.

The machine runs Windows 11 Pro. Hardware counters are not available there, so
the processor and memory figures come from **Ubuntu 24.04 under WSL2** (GCC 13.3,
`-O3 -march=native`), and the storage figures from a native Windows build. The
Windows power plan was Balanced. The sister machine is the
[Ryzen 7 8845HS](./ryzen-7-8845hs.md).

Reproduce in WSL with:

```bash
cmake --preset release && cmake --build --preset release
taskset -c 4 ./build-release/tools/tool_topology --ascii --measure
taskset -c 4 ./build-release/applications/app_layer_bandwidth --threads 1 --no-storage
taskset -c 0,2,4,6,8,10,12,14 ./build-release/applications/app_layer_bandwidth --threads 8 --no-storage
taskset -c 4 ./build-release/applications/app_memory_hierarchy --max-mib 256 --no-threads
taskset -c 4 ./build-release/applications/app_roofline
```

## Topology

```
AMD Ryzen 9 8945HS w/ Radeon 780M Graphics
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
| sustained clock (perf_event) | **5.11-5.14 GHz**, measured |
| Windows registry clock | 3.993 GHz, claimed |
| FMA/cycle, 512-bit vectors | **1.00**, measured |
| FMA/cycle, 256-bit vectors | **2.00**, measured |

The same design as the Ryzen 7 8845HS, sustaining a clock about 10% higher.

**AVX-512 does not raise the FMA peak on this part.** One 512-bit FMA per cycle
does the same arithmetic as two 256-bit ones. A model that pairs the 256-bit unit
count with the 512-bit width reports twice the real peak.

## Memory hierarchy, measured

One pinned core. Latency is a dependent pointer chase, over two sweeps.

| level | working set | latency |
|---|---|---:|
| L1d | 6-24 KiB | 0.96 ns |
| L2 | 48-256 KiB | 2.9 ns |
| L3 | 3-8 MiB | 10.2-11.2 ns |
| DRAM | 64-256 MiB | 96-118 ns |

The rise from L2 to L3 is gradual, so the sweep's step detector finds no step at
1 MiB. Latency starts to climb at 12 MiB, before the L3's 16 MiB is full.

### Bandwidth

One pinned core, median of three runs. Bytes per cycle use the measured clock. The
tool's own column is higher, because under WSL2 it falls back to the claimed one.

| layer | read GB/s | read B/cycle | write GB/s | copy GB/s |
|---|---:|---:|---:|---:|
| L1d (16 KiB) | 118.7 | 23.2 | 81.1 | 290.6 |
| L2 (512 KiB) | 108.7 | 21.3 | 63-76 | 135.0 |
| L3 (8 MiB) | 104.2 | 20.4 | 46.3 | 64.2 |
| DRAM (64 MiB) | 31.2 | 6.1 | 10.1 | 29.4 |

L2 write did not settle: its samples spread by up to 21% within a run, so the table gives the
range. Write and copy count the bytes the program moved (STREAM convention).

Read bandwidth with eight threads, one per core, over three runs:

| layer | 8 cores, GB/s | one core, GB/s |
|---|---:|---:|
| L1d | 407-449 | 118.7 |
| L2 | 401-747 | 108.7 |
| L3 | 349-449 | 104.2 |
| DRAM | 48.5-51.1 | 31.2 |

**DRAM is the shared limit:** eight cores read only about 1.6x as fast as one.
The cache rows vary too much between runs to be more than a rough guide.

DRAM write is 10.1 GB/s here against 17.9 on the Ryzen 7 machine, and L3 write 46
against 58, although its cache reads are faster. Both
differences repeat in every run. The cause is not known.

## Roofline, one pinned core

```
clock       : 5.110 GHz (perf_event) -- MEASURED sustained clock
fma units   : 1 (MEASURED: 1.000 FMA/cycle)
bandwidth   : 33.55 GB/s (MEASURED)

type         peak GOP/s    ridge (op/byte)
fp64               81.8               2.44
fp32              163.5               4.87
int32             163.5               4.87
```

## Storage, native Windows

Crucial P3 Plus 2 TB (CT2000P3PSSD8), NVMe, cache bypassed (`NO_BUFFERING`), median of three runs:

| block | sequential GB/s | random latency |
|---|---:|---:|
| 4 KiB | 0.124 | 84 us |
| 64 KiB | 0.461 | 151 us |
| 1 MiB | 2.61 | 405 us |
| 4 MiB | 3.28 | 1302 us |

4 KiB random reads with several requests in flight, median of three runs:

| depth | aggregate GB/s | vs depth 1 |
|---:|---:|---:|
| 1 | 0.050 | 1.0x |
| 2 | 0.107 | 2.1x |
| 4 | 0.202 | 4.1x |
| 8 | 0.367 | 7.4x |
| 16 | 0.633 | 12.7x |
| 32 | 0.999 | 20.1x |

The drive still gains at depth 32, so its limit was not reached.

Inside WSL2 the file sits on a virtual disk, which adds overhead: 4 KiB random
latency was 160 us, 4 MiB sequential reads reached 2.30 GB/s, and depth 16 reached
0.34 GB/s.

## Network, loopback in WSL2

One run. This is the WSL2 kernel's network stack, not a network adapter.

| message | round trip | stream GB/s |
|---|---:|---:|
| 64 B | 62.0 us | 0.014 |
| 4 KiB | 65.7 us | 0.670 |
| 256 KiB | 124.7 us | 4.341 |

Eight connections at 64 KiB messages reached 12.5 GB/s, 5.5x one connection.

## Accelerators

`tool_topology --ascii --devices`, native Windows:

```
+-- [GPU] AMD Radeon 780M Graphics  (via dxgi)
|      dedicated      3.911 GiB
|      shared, max    13.9 GiB
|      note: DXGI does not publish the clock or the compute-unit count
```

"Dedicated" is system memory set aside for the GPU, which has none of its own.

- **Under WSL2 the GPU is not found.** It does not appear in `/sys/class/drm`, and the
  tool reports "none detected" and where it looked.
- **Windows also lists an NPU.** PPE has no NPU detection.

## Environment caveats

- **WSL2 is a virtual machine.** The Windows host sets the clock and shares the
  cores, which adds variance. Native Linux could give other figures.
- **WSL2 is limited to 20 GB** of the 32 GB, and ran kernel 6.6.87.2.
- **The machine also serves as a CI runner.** No job was running at the end of the
  measurements. Check for one before repeating them.
- The figures are a property of this machine and configuration, not of the part
  number.

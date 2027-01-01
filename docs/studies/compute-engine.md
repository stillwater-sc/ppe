# Identifying the compute engine

**Program:** [`tool_topology`](../tools/topology.md)

## Goal

Find out which engines a machine has, what kind each is, and which of the other studies
apply to it.

This comes first because the kind of engine decides which questions make sense. A CPU is
a stored-program machine: it fetches instructions from memory, and a hierarchy of caches
hides most of the distance to that memory. Its performance depends on cache sizes and
latencies. A systolic array has no instruction stream per element and no hardware caches.
Its performance depends on the shape of the array and on how data is scheduled into its
buffers. A cache-latency sweep on such an engine would measure nothing.

## Background

| Engine | How it is controlled | Local memory | What to study |
|---|---|---|---|
| CPU | An instruction stream per core | Caches, managed by hardware | Latency, bandwidth, blocking |
| GPU | One instruction stream per group of lanes | Caches and software-managed shared memory | Occupancy, bandwidth, transfer cost |
| DSP | An instruction stream, often several operations per instruction word | Often software-managed, sometimes with caches | Scheduling, memory placement |
| NPU or TPU | Coarse commands to matrix and vector units | Software-managed buffers | Array utilization, tiling into buffers |
| KPU | Domain flow: operands meet by signature in a fabric of processing elements | Software-managed tiles, banks and scratchpads | Schedules and occupancy |

CPUs, GPUs and most DSPs are stored-program machines. NPU designs differ: many combine a
fixed matrix unit with programmable cores.

## Method

`tool_topology` asks the system instead of timing code:

- **CPU:** the Linux `sysfs` tree gives cores, threads, cache sizes, and which cores share
  each cache. Windows and macOS have equivalents. Cores that share one L2 form a cluster.
- **GPU:** the kernel's DRM list, the CUDA driver and, for Qualcomm, the device tree on Linux.
  DXGI and CUDA on Windows.
- **NPU:** Qualcomm's only. Linux lists the chip's compute DSP, and Qualcomm's FastRPC library
  gives its attributes.
- **KPU:** a kpu-sim system configuration, because KPUs exist today as a simulator and
  RTL.

```bash
./build-release/tools/tool_topology --ascii --devices
./build-release/tools/tool_topology --ascii --devices --kpu-config path/to/system.json
```

The tool has no detection for DSPs, TPUs or other makers' NPUs. Nor does it classify an engine: it
reports a CPU, GPU, NPU or KPU because it looked in a place that lists only that kind. The
last column of the results is our reading of the table above.

## Results

| Machine | Engine found | Found through | Stored program? |
|---|---|---|---|
| i7 | CPU: 8 performance cores, 4 efficiency cores | sysfs | yes |
| i7 | Intel GPU, 8086:4680 | DRM, `i915` driver | yes |
| Ryzen 7, Ryzen 9 | CPU: 8 identical cores | sysfs, Windows API | yes |
| Ryzen 7, Ryzen 9 | AMD Radeon 780M | DXGI, on Windows only | yes |
| Jetson | CPU: 6 identical cores | sysfs | yes |
| Jetson | NVIDIA Orin GPU, 8 streaming multiprocessors | CUDA driver | yes |
| VENTUNO Q | CPU: 4 Cortex-A78C, 4 Cortex-A55 cores | sysfs, and a table for the cache sizes | yes |
| VENTUNO Q | Qualcomm Adreno 623 GPU | device tree, `msm` driver | yes |
| VENTUNO Q | Qualcomm Hexagon V75 NPU, 4 vector units of 1024 bits | device tree, FastRPC library | yes, with a matrix unit |
| Mac mini | CPU: 4 performance cores, 4 efficiency cores | sysctl | yes |
| Simulated edge system | KPU: one 8x8 systolic array, fp16 | kpu-sim configuration | no |

The VENTUNO Q's GPU and NPU were added after the other rows. They come from the version of the tool
that first detects them ([#73](https://github.com/stillwater-sc/ppe/issues/73)), which is later than
the builds listed in the [method](index.md).

The CPUs are organized differently:

| | L1d | L2 | L3 |
|---|---|---|---|
| i7, performance core | 48 KiB | 1.25 MiB, private | 25 MiB, shared by all 12 cores |
| i7, efficiency core | 32 KiB | 2 MiB, shared by 4 cores | the same 25 MiB |
| Ryzen 7 and 9 | 32 KiB | 1 MiB, private | 16 MiB, shared by 8 cores |
| Jetson | 64 KiB | 256 KiB, private | 2 MiB per cluster: one of 4 cores, one of 2 |
| VENTUNO Q, Cortex-A78C | 32 KiB | 256 KiB, private | 2 MiB, shared by the 4 |
| VENTUNO Q, Cortex-A55 | 32 KiB | 64 KiB, private | 512 KiB, shared by the 4 |
| Mac mini, performance core | 128 KiB | 16 MiB, shared by the 4 | none reported |
| Mac mini, efficiency core | 64 KiB | 4 MiB, shared by the 4 | none reported |

The VENTUNO Q's Linux reports which cores share a cache, but no sizes. They come from a table in
the tool: L2 and L3 from Qualcomm's documentation, and L1 from a latency measurement
([details](../tools/topology.md)).

Several engines were missed:

- **The Ryzens' NPU.** Windows lists one on both machines. The tool does not look for AMD's.
- **The Ryzens' GPU under WSL2.** Linux there does not list it, and the tool reports "none
  detected" together with the places it searched.
- **The Mac mini's GPU and NPU.** The tool looks for neither on macOS, and says so.

## Conclusions

1. All six machines have a stored-program CPU with caches, so studies 2 to 5 apply to each of
   them. Five report three cache levels, and the Mac mini two.
2. The i7, the VENTUNO Q and the Mac mini each have to be treated as two machines. Their two kinds
   of core differ in their caches and, as study 4 shows, in arithmetic rate. A result that does
   not name the core type describes neither.
3. An empty list is not evidence that an engine is absent. The same Radeon 780M is found
   from Windows and missed from WSL2.

## Limitations

- All sizes and counts on this page are claims by the operating system, a driver or a
  configuration file. Study 2 tests the cache sizes.
- DSPs, TPUs and the NPUs of other makers than Qualcomm are not detected.
- No GPU, NPU or KPU was measured.

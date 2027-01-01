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
- **GPU:** the kernel's DRM list and the CUDA driver on Linux, DXGI and CUDA on Windows.
- **KPU:** a kpu-sim system configuration, because KPUs exist today as a simulator and
  RTL.

```bash
./build-release/tools/tool_topology --ascii --devices
./build-release/tools/tool_topology --ascii --devices --kpu-config path/to/system.json
```

The tool has no detection for DSPs, NPUs or TPUs. Nor does it classify an engine: it
reports a CPU, GPU or KPU because it looked in a place that lists only that kind. The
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
| Simulated edge system | KPU: one 8x8 systolic array, fp16 | kpu-sim configuration | no |

The CPUs are organized differently:

| | L1d | L2 | L3 |
|---|---|---|---|
| i7, performance core | 48 KiB | 1.25 MiB, private | 25 MiB, shared by all 12 cores |
| i7, efficiency core | 32 KiB | 2 MiB, shared by 4 cores | the same 25 MiB |
| Ryzen 7 and 9 | 32 KiB | 1 MiB, private | 16 MiB, shared by 8 cores |
| Jetson | 64 KiB | 256 KiB, private | 2 MiB per cluster: one of 4 cores, one of 2 |

Two engines were missed:

- **The Ryzens' NPU.** Windows lists one on both machines. The tool does not look for NPUs.
- **The Ryzens' GPU under WSL2.** Linux there does not list it, and the tool reports "none
  detected" together with the places it searched.

## Conclusions

1. All four machines have a stored-program CPU with three cache levels, so studies 2 to 5
   apply to each of them.
2. The i7 has to be treated as two machines. Its two kinds of core differ in L1, L2 and,
   as study 4 shows, arithmetic width. A result that does not name the core type describes
   neither.
3. An empty list is not evidence that an engine is absent. The same Radeon 780M is found
   from Windows and missed from WSL2.

## Limitations

- All sizes and counts on this page are claims by the operating system, a driver or a
  configuration file. Study 2 tests the cache sizes.
- DSPs, NPUs and TPUs are not detected.
- No GPU or KPU was measured.

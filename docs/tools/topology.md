# tool_topology: what is this machine?

Reports the processor's cores, clusters, caches, vector width and clock, and
optionally its GPUs, NPUs and KPUs. It can also measure each kind of core and write the
result as a file that other programs read.

## Why

Every later measurement needs to know what it is measuring. A bandwidth figure means
little without the cache size it was taken against, and a processor with two kinds of
core needs two descriptions, not an average. This tool is the first stage of the
pipeline: the others detect the machine with the same code.

## Provenance

- Part of the [initial scaffold](https://github.com/stillwater-sc/ppe/commit/378813e),
  2026-08-15, as a placeholder.
- Cache and CPUID detection adapted from mtl5's `cache_info`, `system_info` and
  `cpuid` headers, with a Windows backend and cache sharing added.
- Cluster view and reports: [#6](https://github.com/stillwater-sc/ppe/issues/6).
  Machine profile: [#7](https://github.com/stillwater-sc/ppe/issues/7).

## What it reports

| Option | Output |
|---|---|
| none | A text summary of the cores this process may run on |
| `--ascii` | The whole machine as a tree of clusters |
| `--html PATH` | The same as a self-contained web page |
| `--topo-json` | The same as JSON |
| `--measure` | Adds measured latency and bandwidth per cluster to `--ascii` and `--html` |
| `--devices` | Adds GPUs, NPUs and KPUs to `--ascii`. It does nothing without `--ascii` |
| `--kpu-config PATH` | With `--ascii --devices`: a `kpu-sim` system configuration to read the KPU from |
| `--dram-mib N` | Working set for the measured DRAM rows, 64 MiB by default |
| `--profile-json PATH` | Measures each kind of core and writes a machine profile |
| `--json`, `--csv-header` | The text summary's attributes as JSON, or its provenance as CSV comments |

A **cluster** is the set of cores that share one L2 cache. A machine with several L3
caches gets one line for each, with the CPUs under it.

`topology via` names the source of the attributes:

| Source | Meaning |
|---|---|
| `sysfs`, `sysctl`, `win32` | Linux, macOS or Windows reported them |
| `cpuid` | Read from the x86 processor, when Linux has no cache information |
| `sysfs+table` | Linux reported the caches and who shares them, but not every size. At least one of the missing sizes is from a table in `include/ppe/detect/soc_caches.hpp`, which gives the origin of each. A size that the table lacks as well is "not detected" |

The table has one chip so far, the Qualcomm IQ-8275. Qualcomm publishes its L2 sizes and
the 512 KiB L3 of the Cortex-A55 cores. For the Cortex-A78C cores it gives 1 MB of L3 per
cluster. The table has one L3 of 2 MiB instead, because Linux reports that all four cores
share it, and latency stays level up to that size. The L1 data cache size (32 KiB) is not
published and is inferred from a latency measurement. On any
other chip a size that the system does not report stays "not detected".

## How to use it

### See the machine

```
$ tool_topology --ascii --measure
AMD Ryzen 7 8845HS w/ Radeon 780M Graphics
  1 package(s), 8 physical cores, 16 logical processors, 1 NUMA domain(s)
  cache line 64 bytes, topology via sysfs

+-- 8 x cluster
|      1 core(s), 2 thread(s)
|      L1d 32 KiB     (private)
|      L1i 32 KiB
|      L2  1 MiB      (private)
|      capacity 1024 (cpu_capacity)
|      measured (pinned):
|        L1d  @ 16 KiB        1.10 ns    105.14 GB/s
|        L2   @ 512 KiB       4.22 ns     97.19 GB/s
|        DRAM @ 64 MiB      108.82 ns     29.56 GB/s
|        (one cluster of the 8 measured)
|
\-- L3  16 MiB (shared by 8 cores)
```

`--html` draws the same thing as a page: [see one](../img/tools/topology.html).

### List the GPUs, NPUs and KPUs

```
$ tool_topology --ascii --devices
...
Accelerators:

+-- [GPU] Intel GPU [8086:4680]  (via i915)
|      clock 1500 MHz
|      note: GT clock 300-1500 MHz; execution-unit count is not published by this driver (needs Level Zero)
```

(From an i7-12700K on native Linux.)

On an Arduino VENTUNO Q with a Qualcomm IQ-8275:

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

### Give the machine to another program

```
$ tool_topology --profile-json machine.json
8 cores, 16 CPUs (measured on cpu 0)
  clock GHz  4.571 (measured)
  FMA units  1 (measured)
wrote machine.json
```

Each kind of core gets one entry. Every measured value says where it came from:

```json
{
  "schema": "ppe.machine_profile",
  "schema_version": 1,
  "name": "AMD Ryzen 7 8845HS w/ Radeon 780M Graphics",
  "l3_bytes": 16777216,
  "cores": [
    {
      "cpu_ids": [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15],
      "physical_cores": 8,
      "clock_ghz": {"value": 4.57119, "status": "measured", "source": "perf_event", "note": ""},
      "fma_units": {"value": 1, "status": "measured", "source": "perf_event", "note": ""},
      "isa": {"name": "x86-64 AVX-512", "vector_bits": 512, "fma": true},
      "l1d_bytes": 32768,
      "l2_bytes": 1048576
    }
  ]
}
```

(Some fields are left out here.) mtl5's matrix multiply study reads this file with
`--machine machine.json`. The format is described under
[Architecture](../architecture/index.md).

## Limits

- **The plain summary follows the process's CPU mask; the other views do not.** Without
  pinning on a hybrid processor, the summary describes the smaller core type. Use
  `--ascii` for the whole machine.
- **macOS cannot pin a process to a core.** The plain summary describes the performance
  cores. Under `taskpolicy -b`, which keeps a process on the efficiency cores, it
  describes those. macOS also lowers their clock then, to 0.91 GHz on an M2, so a
  measurement made that way does not show what those cores can do.
- **An empty GPU list does not prove there is no GPU**, and the report says where it looked.
  Under WSL2, for example, it does not find a Radeon 780M that Windows lists. On macOS
  GPUs are not looked for.
- **On Windows a GPU other than NVIDIA's has a name and memory sizes only.** DXGI, where
  they come from, does not publish clocks or compute units.
- **An NVIDIA Jetson's GPU has no memory bandwidth.** CUDA does not report the memory's clock
  there. The GPU clock is the lower of the chip's highest, which CUDA reports, and the limit that
  Linux reports for the power mode. If only one of them is known, it is that one. A note gives the
  chip's highest when the limit is lower. Without a limit from Linux, the power mode may allow less
  than the clock shown.
- **Qualcomm is the only maker whose NPUs are found,** and only on Linux. An NPU from Apple, AMD
  or Intel does not appear. The NPU's attributes need Qualcomm's FastRPC library and access to
  `/dev/fastrpc-cdsp`. The GPU's on-chip memory needs access to `/dev/dri/renderD*`. Without them
  both are still listed, with a note. The NPU is then called a compute DSP that is not confirmed as
  an NPU, because older chips have one without a matrix unit.
- **GPU, NPU and KPU figures are claims** from the driver or configuration, not measurements.

# Changelog

All notable changes to this project are documented here.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- A study of how the Jetson's GPU hides the latency of main memory (`docs/studies/gpu-latency.md`). Many threads do it:
  with one read at a time per warp, a read takes 700 ns with 1 or 48 warps per core, and shuffling the reads costs less than 2%. The GPU is
  limited by bandwidth instead. The program is `docs/studies/jetson_simt.cu`.
- The blocking study explains why the Jetson is fast without blocking: its reads are in order, and most likely
  the prefetcher hides the latency of main memory. With the same reads of a 24 MiB copy shuffled, the product is 5.5 times slower. It also shows an
  unexplained dip for copies of 5 to 10 MiB, which makes the earlier result at *n* = 1008 the slow end of a range.
  The experiment is `docs/studies/jetson_prefetch.cpp`.
- `app_blocking_study --kernel packed` runs the sweep with the vectorized matrix product of
  `app_roofline`, 2.4 to 4.2 times as fast as the plain loop.
- The cache blocking study is repeated with it on all six machines, at matrix sizes that are not powers
  of two. One of the tiles derived from the cache sizes is always within 2% of the fastest tile: L2's on the i7,
  the last cache's elsewhere. The earlier finding that blocking does not help on the Jetson and the Mac mini
  came from the plain loop at powers of two.
- `app_roofline --sweep` tests the roofline with measured operators (#74): sum, dot product, AXPY,
  matrix-vector product, stencil, FFT, blocked matrix product and a synthetic FMA kernel, each with
  its data in L1, L2, L3 and DRAM. `--csv` and `--svg` write the data and a graph.
- Roofline graphs with measured operators for all six machines, on their system pages and in the
  machine balance study. The synthetic kernel comes within 11% of the calculated peak on every core,
  and Zen 4 and the i7's performance core exceed it by adding beside their FMAs.
- `tool_topology --ascii --devices` lists Qualcomm's Adreno GPU and Hexagon NPU on Linux (#73).
  On an IQ-8275 it shows the GPU's model, clock and on-chip memory, and the NPU's version, vector
  units and tightly coupled memory. NPUs are a new kind of device. Those of other makers are
  not detected yet.
- System pages for the Arduino VENTUNO Q (Qualcomm IQ-8275), a Mac mini (Apple M2) and the
  Jetson Orin Nano (#68, #69), with topology, clocks, memory hierarchy, roofline, blocking,
  storage and loopback network.
- Seven study reports (`docs/studies/`), each with goal, method, results and conclusions:
  compute engine, memory hierarchy, bandwidth per level, machine balance, cache blocking,
  storage and network. They replace the single Studies page, which is now an introduction
  and index. Measured on an i7-12700K, a Ryzen 7 8845HS, a Ryzen 9 8945HS and a Jetson
  Orin Nano, and since January 1, 2027 on a Qualcomm IQ-8275 (Arduino VENTUNO Q) and an
  Apple M2 (Mac mini). The data and the script that draws the figures are in the same
  directory.
- `docs/studies/arm_fma.cpp` measures the clock and the FMA rate of an AArch64 core without
  hardware counters. It confirms the 2 FMA per cycle that the studies assumed for the Jetson.
- A documentation page for every tool (`docs/tools/`): where it came from, why it
  exists, what it reports, how to run it, and output from a real run. Includes
  [Profiling with speedscope](docs/tools/profiling.md) for `--profile` and
  `--profile-folded`.
- Power viruses (`power/`), one subdirectory per processor. The first,
  `power/iq8275/`, loads the Qualcomm IQ-8275's Cortex-A78C cores (NEON FMA),
  Cortex-A55 cores (DRAM streaming), Adreno 623 GPU (Vulkan FMA) and Hexagon
  NPU (QNN FP16 MatMul) together. It reports each engine's throughput in
  TFLOP/s or GB/s, logs temperatures, clocks and the fan every second, and
  stops at a temperature limit. Results, on an Arduino Ventuno and on
  Qualcomm's IQ-8275 EVK: `docs/power/iq8275.md`.
  `power/iq8275/lm-sensors.conf` labels the board's thermal zones, power
  monitor and fan for lm-sensors.
- Power virus for the NVIDIA Jetson Orin Nano (`power/jetson-orin-nano/`, #41):
  NEON FMA and DRAM streaming on the Cortex-A78AE cores and cuBLAS FP16 matrix
  multiply on the GPU. It also logs the power of each rail, the hardware's
  over-current events, and the CPU's effective clock, which shows throttling
  that cpufreq does not report. Results: `docs/power/jetson-orin-nano.md`.

- Call stacks in the sampling profiler (#8). Each function has self and total
  samples, and `app_memory_hierarchy --profile-folded PATH` writes the stacks for
  speedscope or `flamegraph.pl`. The report says how many stacks stop before
  `main()`. `ppe_enable_call_stacks()` in CMake keeps a target's frame pointers.
- Characterization pages for two Zen 4 machines, the AMD Ryzen 7 8845HS and
  Ryzen 9 8945HS: `docs/systems/ryzen-7-8845hs.md` and
  `docs/systems/ryzen-9-8945hs.md`.
- Machine profile export (#7): `tool_topology --profile-json PATH` measures each
  kind of core and writes its clock, FMA units, vector width and caches as a
  versioned JSON file for other programs to read
  (`include/ppe/report/machine_profile.hpp`). The clock and the unit
  count say whether they were measured, claimed or not detected.

- Schedule and occupancy visualization
  (`include/ppe/report/schedule_report.hpp`): a self-contained HTML page with a
  per-lane span timeline and an occupancy curve, from
  `memory_hierarchy --schedule PATH`. Lanes that registered a name but recorded
  nothing are excluded from the occupancy denominator and reported separately.
- `docs/systems/i7-12700k.md`: full characterization of the development
  machine, every figure labelled measured or claimed.
- `ppe::trace::recorder::snapshot()`, so a consumer can render captured spans
  rather than only serialize them.

- Sampling profiler (`include/ppe/probe/sampler.hpp`) on `perf_event`, with ELF
  `.symtab` symbolization (`elf_symbols.hpp`), ring-buffer wraparound handling,
  lost-sample reporting, and detection of thread migration across PMU domains.
  `memory_hierarchy --profile`. Verified against a workload with a known 4:1
  ratio.

- `include/ppe/probe/fma.hpp`: measures the FMA issue width as instructions per
  cycle from hardware counters, removing the peak model's last assumed factor.
  Verified 2 on Golden Cove and 1 on Gracemont. The probe cross-checks retired
  instructions against the loop it was written to issue and refuses to report
  when the compiler removed work.

- `include/ppe/probe/counters.hpp`: hardware performance counters via
  `perf_event`, giving a MEASURED sustained core clock where the kernel permits
  it. `ppe::best_clock()` labels the figure measured or claimed and states why
  when it fell back. `roofline` and `tool_topology` report the distinction.

- Intel and AMD GPU attributes from vendor sysfs, needing no runtime: Intel GT
  clocks from i915/xe, AMD VRAM from amdgpu plus compute-unit geometry from the
  KFD topology when `amdkfd` is loaded, matched by `location_id`. The KFD
  parser is unit-tested (`tests/kfd.cpp`) since no machine in this project has
  an AMD GPU.
- `tools/lint/platform_includes.py`, run in CI: catches a platform API used
  without the header that declares it. Added after the third occurrence of that
  bug, each of which broke only Windows.

- GPU and KPU detection (`include/ppe/detect/accelerator.hpp`): PCI enumeration
  via DRM with no vendor software required, NVIDIA attributes through the CUDA
  driver API loaded at runtime (no SDK at build time), and KPU attributes read
  from a kpu-sim system configuration. `tool_topology --devices`.
- `include/ppe/json.hpp`, a minimal JSON reader written rather than depended on,
  with `tests/json.cpp`.

- Per-cluster latency and bandwidth (#6): `tool_topology --measure` pins to one
  CPU of each cluster and reports measured figures beside the claimed
  capacities, in ASCII and HTML. Adds `include/ppe/detect/affinity.hpp`
  (pinning, with macOS reporting honestly that it cannot) and
  `include/ppe/probe/memory.hpp` (the shared chase and streaming-read probes,
  now used by `memory_hierarchy` too rather than duplicated).

- `include/ppe/detect/topology.hpp` and `include/ppe/report/topology_report.hpp`
  (#6): cluster topology as a first-class structure -- a cluster being the cores
  sharing one L2 instance -- with Linux/macOS/Windows backends, core-capability
  ranking through cpu_capacity / ACPI CPPC / cpufreq, and ASCII, self-contained
  HTML and JSON renderers. `tool_topology` gains `--ascii`, `--html PATH` and
  `--topo-json`.

- `applications/layer_bandwidth` (#5): achieved read/write/copy bandwidth per
  hierarchy layer -- L1d, L2, L3, DRAM, storage -- as named numbers rather than
  a curve, in GB/s and bytes/cycle, single-thread and aggregate, with shared
  levels dividing their working set between threads. Rows above 20% spread are
  marked UNRESOLVED.

- `blocking_study` now derives its block sizes from the detected cache
  hierarchy (`b = sqrt(S/24)` for a three-tile working set) instead of
  hardcoding them, annotates each block with the level it fits, and reports
  whether the model's prediction survives. It refuses to draw a conclusion when
  the sweep cannot discriminate.
- `ppe::time_with_spread` in the harness: median plus observed spread, so a
  sweep can tell a real peak from a flat region.
- **Trace workstream**: `include/ppe/trace.hpp`, a header-only span recorder
  exporting Chrome Trace Event Format (readable by Perfetto UI,
  `chrome://tracing`, speedscope). No allocation or locks on the hot path,
  bounded buffers with drops counted and reported, and provenance carried
  inside the trace. Measured overhead 0.2 ns per span disabled, 32.3 ns
  enabled. Wired into `memory_hierarchy --trace PATH`.

### Changed

- `docs/power/iq8275.md` now has 30-minute results from the Arduino Ventuno with
  its fan working (#46): 61.4 C peak, against 106.6 C with the fan stopped, at
  the same throughput within 1%. The board was reflashed in between (#44, #45).
- Docs site: Starlight 0.41.7 to 0.42.10 (#40). Astro stays at 7.4.10.

### Fixed

- `app_roofline` measures its bandwidth with the vector loop of `app_layer_bandwidth` (#74). Its old loop
  read 23 GB/s on an i7-12700K where memory gives 33. The published ridge points are corrected.
- Statements that were not true (#60):
  - `app_layer_bandwidth` and `app_roofline` warned on every AVX2 machine with FMA that the
    binary could not reach the machine's speed. They compare vector widths and FMA support
    now, and not names.
  - `app_roofline` says for the clock and the FMA units whether each was measured, claimed,
    assumed or given. A clock from `--ghz` was printed as measured.
  - The help of `tool_topology` no longer calls it a placeholder.
  - "Edit page" on the docs site opens the page's source, not a 404.
- `app_storage_hierarchy` and the storage row of `app_layer_bandwidth` read their test file
  from memory on macOS while reporting the cache as bypassed (#66). `F_NOCACHE` does not drop
  pages that are already cached. They are now dropped first, and the bypass is reported
  only when they are gone.
- CPUID is read without the macro in Clang's `<cpuid.h>`, which could corrupt a register.
  Built with Clang 18, this crashed the machine profile's test.
- Detection on the Qualcomm IQ-8275 (Arduino VENTUNO Q) and the Apple M2:
  - Eight IQ-8275 cores were counted as four, because its clusters number their cores
    from 0 each. A core is now identified by its list of hyperthreads.
  - The IQ-8275's cache sizes, which its kernel does not report, come from a table that
    states the origin of each. The source then reads `sysfs+table`.
  - `tool_topology` lists every L3 cache. It showed only the first, which also hid the
    Jetson Orin Nano's second one. The JSON has them in `l3_caches`.
  - Arm processors without a useful name are named after their cores, such as
    "Arm Cortex-A78C + Cortex-A55".
  - On macOS the L1 and L2 sharing is reported, and under `taskpolicy -b` the
    efficiency cores' caches are.
- `app_layer_bandwidth` measures the memory and not its own loops (#62). Reads and writes
  use explicit vectors, so L1 on an i7-12700K reads at 313 GB/s where the program used to
  show 79 to 162. Samples are longer, because two Ryzens need 8 ms to reach full memory speed.
  The all-core column counts what all threads move in one 50 ms window. For a shared cache it
  is left out, with the reason, when a thread's share is less than twice the level below.
  Read results from older versions are too low, and write results can be; the published
  ones are measured again.
- `tool_topology --ascii --devices` lists AMD and Intel GPUs on Windows, through DXGI
  (#52). An empty list no longer says "no GPU on this machine": it says that nothing was
  detected, and where it looked. Sizes of 1 GiB and more are shown in GiB.
- `app_storage_hierarchy` measures queue depth on Windows (#51). Its readers shared one
  file handle, and Windows runs the reads on such a handle one at a time. Each reader now
  has its own. A depth that could not be measured is reported as that, not as zero.
- Hybrid Intel CPUs have their performance and efficiency labels again on recent
  Linux kernels (#49). Those kernels provide `cpu_capacity` on x86 with the same value
  for every core, and the search stopped there. It now uses the first source whose
  values differ between clusters.
- The sampling profiler reported no loss when its buffer filled and stayed full,
  which any sweep of more than a few seconds could cause. It now reports the loss,
  and `memory_hierarchy` empties the buffer between working sets.
- `roofline` could take a disturbed FMA reading, such as 1.36 per cycle on a core
  that issues 2, and round it to the wrong unit count. It now keeps the best of
  five runs and refuses a ratio that is not close to a whole number.
- A hardware counter that shared the core's counters with other events returned a
  count for part of the run as if it covered all of it. It is now refused.
- Without counters and `cpufreq`, and always on Windows, the claimed clock was
  processor 0's whichever core asked. It is now the current core's.
- The FMA probe read 1.82 per cycle instead of 2.00 when built with GCC 15, which
  folded the loop's operands into constants and reloaded them on every pass. An
  unoptimized build now reports that it cannot measure, instead of 0.02.
- The IQ-8275 power virus's Cortex-A78C FMA loop ran at 76% of peak, because GCC
  spilled its accumulators to the stack. It is now in assembly and runs at 99%:
  0.142 TFLOP/s on four cores against 0.108, and 0.132 against 0.101 with every
  engine loaded.
- The IQ-8275 power virus's NPU load could hang when stopped on the IQ-8275 EVK,
  because the stop signal interrupted a running NPU call. It now stops between
  calls. `heat_all.sh` no longer returns 1 after a successful run.
- `tool_topology` shows a Jetson's GPU clock as the limit its power mode sets, 918 MHz and not
  1020 MHz on an Orin Nano at 25 W (#71). It no longer shows a memory bandwidth for that GPU,
  because CUDA does not report the memory's clock there. Discrete GPUs are unchanged.
- Docs builds of different pull requests no longer cancel each other, or a deployment from
  `main`. Each branch, tag and pull request has its own queue.
- Docs build: Astro 7.4 no longer installs `@astrojs/markdown-remark`, which
  runs the site's `remark-math` and `rehype-katex` plugins, so it is now a
  direct dependency of `docs-site/`.

- `memory_hierarchy` took its pointer-chase slot spacing from a hardcoded
  64-byte cache line; it now uses `detect_cpu().cache_line_bytes`, with
  `--line-bytes` to override and a fallback that announces itself. An
  undersized line makes consecutive slots share a line, biasing the reported
  latency low (measured: 15.02 ns -> 13.12 ns at half the true size) and moving
  the inferred level boundaries. Apple silicon's 128-byte lines made the old
  constant wrong on every M-series machine.

### Added

- **Phase 4, network half** (#4): `applications/network_hierarchy` sweeps
  message size and concurrent connections against round-trip latency and
  streaming bandwidth, via `include/ppe/detect/net.hpp`. Loopback by default;
  `--server` / `--connect` for cross-host. Sets `TCP_NODELAY` on every socket
  and reports which level it measured.
- **Phase 4, storage half** (#4): `applications/storage_hierarchy` sweeps block
  size and queue depth against bandwidth and latency, with cache bypass
  (`O_DIRECT` / `F_NOCACHE` / `FILE_FLAG_NO_BUFFERING`) via
  `include/ppe/detect/fileio.hpp`. Reports which IO mode it actually got and
  refuses to present a buffered result as a device characterization. The
  network half is not started.
- **Phase 3** (#4): peak model and roofline. `include/ppe/peak.hpp` derives
  ops/cycle from runtime-detected vector width instead of hardcoding one
  microarchitecture, `include/ppe/detect/isa.hpp` detects SIMD capability
  (including the XGETBV check for OS register-state enablement), and
  `applications/roofline` reports modelled compute peak against measured
  bandwidth to give the ridge point. The FMA-unit count is an input, not a
  detection: no instruction reports it.
- `tests/` — assertions about the model layer, with `test_peak_model`
  verifying the derived model reproduces the hand-written constants it
  generalizes.
- **Phase 2** (#4): real CPU detection backends (`include/ppe/detect/`). Linux
  sysfs scanned over the affinity mask, macOS `sysctl`, and a Windows
  `GetLogicalProcessorInformationEx` backend — the last covering a
  configuration the adapted-from library could not reach at all (Windows
  ARM64). Detects cache sizes, associativity, per-level sharing in physical
  cores, physical core count, NUMA domains, vendor and brand.
  `memory_hierarchy` now reports claimed vs. measured side by side.
- **Phase 1** (#4): `applications/memory_hierarchy` — the first real study.
  Dependent pointer-chase latency and streaming-read bandwidth against
  working-set size, plus a thread-scaling sweep. Emits CSV with provenance
  carried in the file. Resolves the real cache hierarchy: verified against
  `lscpu` on an i7-12700K (48 KiB L1d, 1.25 MiB L2, 25 MiB L3).
- **Phase 0** (#4): measurement substrate (`include/ppe/harness.hpp`) ported
  from `mtl5/ppe` with attribution, and build provenance
  (`cmake/GitInfo.cmake`, `include/ppe/{build_info.hpp.in,provenance.hpp}`)
  regenerated at build time so a recorded commit follows the working tree.

### Removed

- `benchmarks/triad.cpp` — subsumed by `memory_hierarchy`, whose bandwidth
  sweep produces the full curve rather than one sample of it.

### Earlier scaffolding

- Repository scaffolding ported from the sibling `mtl5` project: CMake build
  with presets, GitHub Actions CI, and the Astro/Starlight documentation
  publishing workflow.
- `applications/`, `benchmarks/` and `tools/` directory structure, each globbing
  its sources so new targets need no CMake edit.
- Placeholder targets exercising the build and CI end to end: `tool_topology`
  (report platform attributes), `bench_triad` (memory bandwidth),
  `app_blocking_study` (GEMM blocking sweep). All three are scaffolding and say
  so in their own output.
- `include/ppe/platform.hpp` — the attribute schema the rest of the pipeline
  depends on, with a portable placeholder backend.

# Power viruses

This directory holds power viruses: programs that drive a processor's engines
(CPU cores, GPU, NPU, memory system) as hard as they can at the same time, so
the chip and its cooling reach their highest sustained power and temperature.
They answer questions a benchmark does not: how hot the part gets under the
worst load software can give it, whether and when it throttles, and how much
throughput each engine keeps while all of them are loaded together.

Each processor gets its own subdirectory, named for the part, because a power
virus is specific to one processor. The kernels have to match its engines
(core types, SIMD width, GPU API, NPU runtime), and so do the thermal zones and
clocks it watches.

| Directory | Processor | Engines loaded |
|---|---|---|
| [`iq8275/`](iq8275/README.md) | Qualcomm IQ-8275 (QCS8275) | 4x Cortex-A78C (FMA), 4x Cortex-A55 (DRAM streaming), Adreno 623 (Vulkan FMA), Hexagon NPU (QNN FP16 MatMul) |
| [`jetson-orin-nano/`](jetson-orin-nano/README.md) | NVIDIA Jetson Orin Nano (Tegra234) | 6x Cortex-A78AE (FMA and DRAM streaming), Ampere GPU (cuBLAS FP16 matrix multiply on the tensor cores) |

## What each power virus provides

- **A kernel per engine** that keeps that engine's widest datapath busy:
  multiply-adds for compute engines, streaming copies for memory engines.
- **A throughput counter per engine**, so a run shows what each engine
  delivered under the combined load: TFLOP/s for compute engines, GB/s for
  memory engines.
- **A monitor** that samples the thermal zones and clocks every second, writes
  them to CSV, and stops the run at a temperature limit.
- **A summary** of each engine's mean, sustained and best throughput.

Results are published under [`docs/power/`](../docs/power/index.md).

## Safety

A power virus runs the part at its thermal design limits on purpose. Each one
stops at a temperature limit (`--limit-c`) that defaults below the part's
critical trip points, and after a fixed duration. The silicon's own thermal
management still applies. Watch the first run on a new board, and don't run
one on a board without its heatsink.

These programs are not built by the repository's CMake build or by CI: they
target one processor and its vendor runtimes, and run on that board.

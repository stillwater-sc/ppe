# Power viruses

A power virus drives every engine of a processor (CPU cores, GPU, NPU, memory
system) as hard as it can at the same time, so the chip and its cooling reach
their highest sustained power and temperature. It answers what a benchmark does
not: how hot the part gets under the worst load software can give it, whether
and when it throttles, and how much throughput each engine keeps while all of
them run together.

The programs live in the repository's
[`power/`](https://github.com/stillwater-sc/ppe/tree/main/power) directory, one
subdirectory per processor, because the kernels, the vendor runtimes and the
thermal zones differ from part to part. They are not part of the CMake build or
CI: each one targets one processor and runs on that board.

Every power virus reports each engine's throughput under the combined load:
TFLOP/s for compute engines, GB/s for memory engines. It samples the thermal
zones and clocks every second, and stops at a temperature limit.

| Processor | Board | Engines | Results |
|---|---|---|---|
| Qualcomm IQ-8275 (QCS8275) | Arduino Ventuno, Qualcomm IQ-8275 EVK | 4x Cortex-A78C, 4x Cortex-A55, Adreno 623, Hexagon NPU | [IQ-8275](iq8275.md) |
| NVIDIA Jetson Orin Nano (Tegra234) | Orin Nano Developer Kit Super | 6x Cortex-A78AE, Ampere GPU | [Jetson Orin Nano](jetson-orin-nano.md) |

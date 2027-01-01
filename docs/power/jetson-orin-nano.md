# NVIDIA Jetson Orin Nano

The power virus in
[`power/jetson-orin-nano/`](https://github.com/stillwater-sc/ppe/tree/main/power/jetson-orin-nano),
run on a Jetson Orin Nano Developer Kit Super (8 GB, L4T R36.4.7) with its stock
heatsink and fan, on 2026-12-28. It loads every programmable engine at once:

| Engine | Load |
|---|---|
| 4 x Cortex-A78AE (cpu0-3) | NEON FP32 FMA on L1-resident operands |
| 2 x Cortex-A78AE (cpu4-5) | NEON streaming copy, 2 x 256 MiB per core, from DRAM |
| Ampere GPU, tensor cores | cuBLAS FP16 matrix multiply, 2048 x 2048 |

The caches, memory and clocks of the board are on
[its system page](../systems/jetson-orin-nano.md).

Reproduce on the board with:

```bash
cd power/jetson-orin-nano
./build.sh
./heat --seconds 1800 --csv run.csv --report run.md
./survey.sh
```

**This part is not limited by temperature, and the evidence points to power.**
Within two seconds of the full load, at 55 C, the CPU's effective clock falls to
about half its cap, and it stays there for the rest of the run (**measured**).
The hardware's over-current counters rise throughout. That the power limit is
what holds the clock down is an inference from the two together.

## Throughput of each engine under the combined load

30 minutes, all engines loaded together, **measured**. "Sustained" is the mean
over the last 60 seconds.

| Engine | Load | Unit | 25 W: mean | 25 W: sustained | MAXN_SUPER: mean | MAXN_SUPER: sustained |
|---|---|---|---:|---:|---:|---:|
| GPU tensor cores | cuBLAS FP16 matrix multiply | TFLOP/s | 6.755 | 6.737 | 7.511 | 7.512 |
| 4 x Cortex-A78AE | NEON FP32 FMA | TFLOP/s | 0.042 | 0.041 | 0.053 | 0.053 |
| 2 x Cortex-A78AE | DRAM streaming copy | GB/s | 17.53 | 17.58 | 18.23 | 18.13 |

MAXN_SUPER draws 17% more power for 11% more GPU throughput. The CPU cores run
at about half their clock in both modes.

## Each load alone and in combination

Medians of 7-second runs, **measured**, from `survey.sh`. "All" is FMA on
cpu0-3, streaming on cpu4-5 and the GPU load named.

| Load | 25 W mode: power | Throughput | MAXN_SUPER: power | Throughput |
|---|---:|---|---:|---|
| CPU FMA, 6 cores | 8.5 W | 0.127 TFLOP/s | 10.5 W | 0.164 TFLOP/s |
| CPU streaming, 6 cores | 13.1 W | 47.0 GB/s | 14.5 W | 49.9 GB/s |
| GPU FP32 FMA | 11.1 W | 1.79 TFLOP/s | 12.4 W | 2.00 TFLOP/s |
| GPU FP16 matrix multiply | 23.8 W | 7.83 TFLOP/s | 24.5 W | 7.83 TFLOP/s |
| GPU DRAM copy | 17.0 W | 94.0 GB/s | 17.6 W | 94.0 GB/s |
| GPU matrix multiply and copy | 19.2 W | 2.17 TFLOP/s, 67.1 GB/s | 20.0 W | 2.22 TFLOP/s, 69.8 GB/s |
| GPU FP32 FMA and copy | 13.6 W | 1.41 TFLOP/s, 22.0 GB/s | 14.8 W | 1.51 TFLOP/s, 23.6 GB/s |
| CPU FMA, 6 cores, and GPU matrix multiply | 24.5 W | 7.22 TFLOP/s, 0.077 TFLOP/s | 26.6 W | 7.56 TFLOP/s, 0.081 TFLOP/s |
| All, GPU FP32 FMA | 18.2 W | 1.79 TFLOP/s, 0.085 TFLOP/s, 25.9 GB/s | 21.1 W | 1.99 TFLOP/s, 0.109 TFLOP/s, 26.3 GB/s |
| **All, GPU matrix multiply (default)** | 24.5 W | 6.74 TFLOP/s, 0.043 TFLOP/s, 17.8 GB/s | 28.1 W | 7.56 TFLOP/s, 0.054 TFLOP/s, 18.5 GB/s |

Where a row has several figures, the GPU loads come first, then CPU FMA, then
CPU streaming.

- **The FP16 matrix multiply is what makes this a power virus.** On its own it
  draws more than twice what FP32 FMA does on the same GPU, and reaches the
  power limit without any help from the CPU.
- **Adding the GPU copy to it lowers the power**, because the copy takes GPU
  time from the matrix multiply.
- **The default mix draws the most of those tried.** In the 25 W mode it ties with CPU FMA plus
  the matrix multiply, because both sit at the limit. MAXN_SUPER separates them:
  28.1 W against 26.6 W.
- **CPU FMA alone reaches 99% of its peak** of 2 x 128-bit FMAs per cycle on six
  cores (129 GFLOP/s at 1344 MHz), and **GPU FP32 FMA 95%** of its own (1024
  CUDA cores, **claimed**, 1.88 TFLOP/s at 918 MHz).

## Power and throttling

| | 25 W mode | MAXN_SUPER |
|---|---:|---:|
| Module power (`VDD_IN`), mean | 24.57 W | 28.75 W |
| Module power, highest sample | 24.75 W | 29.10 W |
| CPU and GPU (`VDD_CPU_GPU_CV`), mean | 10.75 W | 13.91 W |
| SoC (`VDD_SOC`), mean | 6.19 W | 6.64 W |
| CPU clock cap, and what cpufreq reported | 1344 MHz | 1728 MHz |
| **Effective CPU clock**, FMA cores, mean | **654 MHz** | **834 MHz** |
| GPU clock cap, and what devfreq reported | 918 MHz | 1020 MHz |
| Over-current events: average power | 20,088 | 1 |
| Over-current events: instantaneous power | 522,261 | 12,307 |
| Under-voltage events | 0 | 0 |

- **The reported clocks hide the throttling.** cpufreq and devfreq showed every
  clock at its cap for the whole of both runs. The effective clock, cycles the
  CPU loads really ran per second, was about half of that. Time off the CPU
  would lower this figure too, but explains little of it: in a separate 25 s run
  in 25 W mode, each load thread was on its core at least 89% of the time, while
  the effective clock was 56% of the cap.
- **The clock falls only when the power is high.** In a 3-second-per-load survey
  in 25 W mode, the same CPU loads beside the lighter GPU load (`fma`) drew
  17.9 W, caused no over-current events and kept an effective 1327 MHz. Beside
  the matrix multiply they drew 24.5 W, with over-current events throughout, and
  fell to 753 MHz.
- **Which limit it probably is:** NVIDIA's
  [guide](https://docs.nvidia.com/jetson/archives/r36.4.4/DeveloperGuide/SD/PlatformPowerAndPerformance/JetsonOrinNanoSeriesJetsonOrinNxSeriesAndJetsonAgxOrinSeries.html)
  gives this module, flashed as Super, a `VDD_IN` limit of 25 W, average and
  instantaneous, enforced by throttling the CPU and GPU clocks at a level of 50%
  (**claimed**). The 25 W run sat just under that limit, with the CPU at 49% of
  its clock, which fits. The under-voltage event never fired, so nothing points
  to the supply.
- **MAXN_SUPER goes past 25 W, but its CPU clock still falls**, to 48% of the
  cap. The guide lists no limit for this mode, so which one applies is not known.
- **Event counts are not throttling time.** The counters count how often a
  limit is crossed, not how long the clocks stay reduced. Compare modes by the
  effective clock, not by the counts.

## Temperature

The hottest zone of each block, in degrees C, **measured**. Both runs started
at 52 to 53 C.

| Minute | CPU, 25 W | GPU, 25 W | SoC, 25 W | CPU, MAXN_SUPER | GPU, MAXN_SUPER | SoC, MAXN_SUPER |
|---:|---:|---:|---:|---:|---:|---:|
| 0 | 54.7 | 54.9 | 52.9 | 55.5 | 56.1 | 53.6 |
| 3 | 74.6 | 75.1 | 73.2 | 80.3 | 80.9 | 78.5 |
| 6 | 77.9 | 78.1 | 76.2 | 84.6 | 85.4 | 82.7 |
| 9 | 79.8 | 80.1 | 78.0 | 86.3 | 87.0 | 84.3 |
| 12 | 79.6 | 80.0 | 77.9 | 87.3 | 87.8 | 85.4 |
| 15 | 79.9 | 80.1 | 78.3 | 88.4 | 89.2 | 86.5 |
| 18 | 79.9 | 80.1 | 78.2 | 89.8 | 90.3 | 87.6 |
| 21 | 79.9 | 79.9 | 78.1 | 89.1 | 89.9 | 86.9 |
| 24 | 80.2 | 80.5 | 78.6 | 88.9 | 89.7 | 87.1 |
| 27 | 80.8 | 80.9 | 79.1 | 89.1 | 89.7 | 87.1 |
| 30 | 81.1 | 81.4 | 79.6 | 89.0 | 89.8 | 87.0 |
| **Peak** | 81.4 | 81.8 | 79.7 | 90.0 | 90.8 | 87.8 |

- **Both modes level off**: 25 W after about 9 minutes, near 80 C, and
  MAXN_SUPER after about 18, near 90 C.
- **Neither reached the 99 C passive trip**, and the thermal framework never
  reduced a clock. That leaves 17 C in the 25 W mode and 8 C in MAXN_SUPER, at
  this room temperature, which was not recorded.
- **The fan** ran at about 4000 RPM from the third minute on, in both modes.

## Data

In [`results/`](https://github.com/stillwater-sc/ppe/tree/main/power/jetson-orin-nano/results):
`2026-12-28-all-1800s` (25 W) and `2026-12-28-all-1800s-maxn` (MAXN_SUPER), each
a CSV with one row per second and the summary `heat` printed, and the two
`survey` outputs.

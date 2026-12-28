# Jetson Orin Nano power virus

A power virus for the NVIDIA Jetson Orin Nano (Tegra234), written and measured
on the Orin Nano Developer Kit Super (8 GB). By default it loads every
programmable engine at once:

| Engine | Load | Reported as |
|---|---|---|
| Cortex-A78AE, cpu0-3 | NEON FP32 FMA on L1-resident operands, 2 per cycle | TFLOP/s |
| Cortex-A78AE, cpu4-5 | NEON streaming copy, 2 x 256 MiB per core, from DRAM | GB/s (read + write) |
| GPU tensor cores | cuBLAS FP16 matrix multiply, 2048 x 2048 | TFLOP/s |

Two more GPU loads can be chosen with `--gpu`: `fma` (FP32 FMA on the CUDA
cores) and `copy` (DRAM copy). They are not in the default because the matrix
multiply draws the most power, and the others take GPU time away from it. The
part has no NPU.

## Files

| File | What it is |
|---|---|
| `heat.cpp` | The CPU loads, the GPU load drivers, the counters, the monitor, the CSV and the summary |
| `kernels.cu` | The two CUDA kernels, apart because nvcc cannot parse GCC's `arm_neon.h` |
| `build.sh` | Builds `heat` on the board |
| `survey.sh` | Runs each load alone and in combinations, and prints the power and throughput of each |

## Requirements

On the board: `g++` and CUDA 12 with cuBLAS (`CUDA=`, default
`/usr/local/cuda`), and `python3` for `survey.sh`. No root access is needed.
Counting CPU cycles needs `kernel.perf_event_paranoid` at 2 or lower; without
it the effective clocks are reported as 0, meaning not measured.

## Run

```bash
./build.sh
./heat --seconds 1800 --csv run.csv --report run.md            # everything
./heat --seconds 60 --gpu none --fma-cpus 0-5 --mem-cpus none  # CPU FMA only
./heat --seconds 60 --fma-cpus none --mem-cpus none            # GPU only
./survey.sh                                                    # compare the loads, about 2 minutes
```

| Option | Default | Meaning |
|---|---|---|
| `--seconds N` | 600 | Run length |
| `--limit-c T` | 95 | Stop when any thermal zone reaches `T` degrees C. The part starts throttling at 99 C |
| `--fma-cpus A-B\|none` | `0-3` | Cores that run the FMA load |
| `--mem-cpus A-B\|none` | `4-5` | Cores that run the streaming load |
| `--mem-mib M` | 256 | Size of each streaming and copy buffer |
| `--gpu none\|LOAD[,LOAD]` | `gemm` | GPU loads: `gemm`, `fma`, `copy` |
| `--gemm-n N` | 2048 | Matrix size of `gemm` |
| `--csv FILE` | | One row per second: temperatures, clocks, fan, power, over-current events, throughput |
| `--report FILE` | | The summary, in Markdown |

## Power and throttling

The summary records the `nvpmodel` power mode, because it sets the clock caps
and the power limit, and results from different modes cannot be compared.
`heat` does not change the mode.

- **Power** comes from the board's INA3221: `VDD_IN` is the whole module. It is
  read five times a second and averaged.
- **Over-current events** are counted by the hardware (`soctherm_oc`): OC1 is
  under-voltage, OC2 average and OC3 instantaneous `VDD_IN` power. They
  throttle the CPU and GPU clocks. The count is of events, not of the time spent
  throttled.
- **Effective clock** is the cycles each CPU load thread ran per second. It
  shows that throttling. The clock cpufreq and devfreq report does not: it
  stays at the cap. The GPU has no such counter here, so its throttling shows
  only in its throughput.

## Counting

- **CPU FMA:** 32 NEON FMAs (4 lanes, 2 flops each) per step.
- **CPU streaming and GPU copy:** bytes read plus bytes written. Write-allocate
  traffic is not counted.
- **GPU:** `2 n^3` flops per matrix multiply, and 64 flops per thread and
  iteration of the FMA kernel, counted when a batch (about 30 ms) completes.
  The matrix multiply's output is checked against its expected size at the end.

Results: [`docs/power/jetson-orin-nano.md`](../../docs/power/jetson-orin-nano.md).

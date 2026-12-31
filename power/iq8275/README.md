# IQ-8275 power virus

A power virus for the Qualcomm IQ-8275 (QCS8275), written on an Arduino Ventuno
board and measured on it and on Qualcomm's IQ-8275 EVK. It loads all four kinds
of engine at once:

| Engine | Cores | Load | Reported as |
|---|---|---|---|
| Cortex-A78C | cpu0-3 (two frequency policies: cpu0-1, cpu2-3) | NEON FP32 FMA on L1-resident operands, 2 per cycle | TFLOP/s |
| Cortex-A55 | cpu4-7 | NEON streaming copy, 2 x 256 MiB per core, from DRAM | GB/s (read + write) |
| Adreno 623 | GPU | Vulkan compute (`burn.comp`), 8 independent vec4 FMA chains per invocation, FP32 | TFLOP/s |
| Hexagon NPU | HTP | `npu_burn.py`: a chain of 16 FP16 2048 x 2048 MatMuls through onnxruntime's QNN execution provider | TFLOP/s |

## Files

| File | What it is |
|---|---|
| `heat.cpp` | The CPU and GPU loads, the per-engine counters, the thermal monitor, the CSV and the summary |
| `burn.comp` | The GPU shader |
| `npu_burn.py` | The NPU load; reports its cumulative FLOP count to `heat` through a file |
| `make_npu_model.py` | Writes `npu_chain_<n>_<k>.onnx`: `k` chained `n x n` MatMuls with one shared weight `W ~ N(0, 1/n)`, so values keep their size in FP16 |
| `heat_all.sh` | Starts the NPU load, waits for its session, runs `heat`, and stops the NPU load when `heat` exits |
| `build.sh` | Builds `heat` and `burn.spv` on the board, and the model if it is missing |
| `lm-sensors.conf` | lm-sensors labels for the board's thermal zones, power monitor and fan (see below) |

## Requirements

On the board: `g++`, `glslc`, the Vulkan headers and loader (Mesa Turnip
and Qualcomm's Adreno driver both work), and Qualcomm's QAIRT runtime in
`/usr/lib` (`libQnnHtp.so`). For the NPU, a Python with `onnxruntime-qnn` and `numpy` (`PYTHON=`, default
`~/drone-bench-qnn-venv/bin/python`). `make_npu_model.py` needs the `onnx`
package; if the board lacks it, run it on another machine and copy the model.
No root access is needed: the thermal zones and clocks are read from sysfs.

### On a board without a compiler

The EVK's Qualcomm Linux image has no compiler and no `pip`. Build on another
AArch64 board with `./build.sh` and copy this directory over, with `heat`,
`burn.spv` and the model. The build board's glibc and libstdc++ must be no newer
than the target's, or `heat` may not start there; `objdump -T heat` lists the
`GLIBC_` and `GLIBCXX_` versions it needs. Unpack the AArch64 wheels of
`onnxruntime` and `onnxruntime-qnn`, and of any dependency the import reports
missing, into `py/`, for the board's Python version. The pair tested on the EVK
(Python 3.14) is `onnxruntime` 1.31.1 with `onnxruntime-qnn` 2.5.0; older
`onnxruntime` releases lack the plugin provider calls that `npu_burn.py` uses.
Then:

```bash
PYTHONPATH=$PWD/py PYTHON=python3 ./heat_all.sh --seconds 600 --csv run.csv --report run.md
```

The image ends a user's programs at logout (`KillUserProcesses=yes`), so keep
the SSH connection open for the whole run.

## Run

```bash
./build.sh
./heat_all.sh --seconds 600 --csv run.csv --report run.md      # everything
./heat --seconds 60 --no-gpu --mem-cpus none                   # A78C FMA only
./heat --seconds 60 --fma-cpus none --mem-cpus none            # GPU only
```

`heat` options:

| Option | Default | Meaning |
|---|---|---|
| `--seconds N` | 600 | Run length |
| `--limit-c T` | 120 | Stop when any thermal zone reaches `T` degrees C. The part's passive trip points are 115 C (GPU) to 135 C |
| `--fma-cpus A-B\|none` | `0-3` | Cores that run the FMA load |
| `--mem-cpus A-B\|none` | `4-7` | Cores that run the streaming load |
| `--mem-mib M` | 256 | Size of each of a streaming core's two buffers |
| `--no-gpu` | | Leave the GPU idle |
| `--npu-stats FILE` | | Read the NPU's FLOP count from `FILE` (`heat_all.sh` sets it) |
| `--csv FILE` | | One row per second: temperatures, clocks, each engine's throughput |
| `--report FILE` | | The summary table, in Markdown |

Every second it prints the hottest CPU, GPU, DDR and NPU zones, the clocks of
cpu0, cpu2, cpu4 and the GPU, the fan speed (RPM) and its cooling state, and
each engine's throughput over that second.
The summary gives each engine's mean over the run, its mean over the last 60
seconds (sustained) and its best second.

## Counting

- **A78C:** 32 NEON FMAs (4 lanes, 2 flops each) per step, counted per pass
  of 65536 steps. The loop is in assembly, because GCC spills the accumulators
  to the stack when it is written with intrinsics. The accumulators add
  `p * 0.5` and then `p * -0.5`, so they stay bounded without denormals.
- **A55:** bytes read plus bytes written by the copy, counted per 1 MiB. Write
  allocation traffic is not counted.
- **GPU:** 16 vec4 FMAs per invocation and loop iteration, counted per
  completed dispatch. The loop count is calibrated at start so a dispatch takes
  about 100 ms (the Adreno driver kills a dispatch that runs near 1 s).
- **NPU:** `2 n^3 k` flops per model call, 275 GFLOP for the default model.

## Sensor labels

The SoC's thermal zones appear to lm-sensors as one hwmon device each, with a
single unlabelled channel, so `sensors` lists 42 readings all called `temp1`.
`lm-sensors.conf` names them, along with the Wi-Fi chip, the INA232 power
monitor on the board's input (about 20 V) and the EMC2305 fan controller:

```bash
sudo cp lm-sensors.conf /etc/sensors.d/iq8275.conf
sensors
```

The CPU zones `cpu_0_*` are cpu0-3 (Cortex-A78C) and `cpu_1_*` are cpu4-7
(Cortex-A55), as their idle-injection cooling devices show. Six PMIC zones have
no hwmon device, so lm-sensors cannot show them; their temperatures are in
`/sys/class/thermal/thermal_zone{10,11,13,15,18,19}/temp`.

On the board this was written on, the fan stopped for a time: it read 0 RPM
during the 2026-12-28 run and still did on 2026-12-29, even at cooling state 10.
It has worked since the board was reflashed on 2026-12-30, at about 5000 RPM at
state 10 and 2300 to 2540 RPM at state 4 under full load. It is off when the
board is cool, so check `fan1_input` once a load has warmed it.

### In the sensor apps

`/etc/sensors.d` labels only the `sensors` command and other programs outside a
snap. A snap's `/etc` is its base snap's, not the board's, so a sensor GUI
installed as a snap never sees it. Run these steps as the desktop's own user,
which on the Ventuno is `arduino`, not the account you ssh in with.

**Sensor Monitor (`sensors-unity`).** It needs its `hardware-observe` interface,
which the store does not connect:

```bash
sudo snap connect sensors-unity:hardware-observe
```

It reads one libsensors file, `$XDG_CONFIG_HOME/sensors3.conf`, which its
launcher sets to the snap's per-revision data directory
(`~/snap/sensors-unity/<revision>/.config`), and no `sensors.d`. So give it the
stock file with the labels appended:

1. Start Sensor Monitor once, so snapd creates `~/snap/sensors-unity/<revision>`
   and the `current` symlink to it, and quit it.
2. Check that `current` is a symlink (`ls -l ~/snap/sensors-unity` shows
   `current -> <revision>`). If an earlier `mkdir -p` made it a plain
   directory, the app reads another one: `rm -r ~/snap/sensors-unity/current`
   and start the app once more.
3. Write the file into the revision directory:

   ```bash
   d=~/snap/sensors-unity/$(readlink ~/snap/sensors-unity/current)/.config
   mkdir -p "$d"
   cat /etc/sensors3.conf lm-sensors.conf > "$d/sensors3.conf"
   ```

4. Quit the app completely and start it again: it reads the file once, at
   start.

With the file in place, libsensors inside the snap returned the labels for
all 50 of the board's readings (tested 2026-12-29).

**Hardware Sensors Indicator (`indicator-sensors`).** It bundles its own
libsensors, which sees the snap's `/etc`, so `/etc/sensors.d` does not label
it. It shows "No sensors enabled for monitoring" until sensors are enabled in
its Preferences.

Results: [`docs/power/iq8275.md`](../../docs/power/iq8275.md).

# Power viruses: how hot does the board get?

A power virus keeps every engine of a processor busy at once, so the chip reaches its
highest sustained power and temperature. It reports what each engine still delivers while
all the others run.

## Why

A benchmark loads one engine for a short time. A board in the field may run its CPU, GPU
and NPU together for hours in a small enclosure. The questions are whether it slows down,
when, and whether the cooling is enough.

## Provenance

- Written here in December 2026, one program for each of two processors:
  [`power/iq8275`](https://github.com/stillwater-sc/ppe/tree/main/power/iq8275) and
  [`power/jetson-orin-nano`](https://github.com/stillwater-sc/ppe/tree/main/power/jetson-orin-nano)
  ([#41](https://github.com/stillwater-sc/ppe/issues/41)).
- Each is specific to its processor and is built on the board, outside CMake and CI.

## What is there

| Program | Does |
|---|---|
| `iq8275/heat_all.sh` | Everything: starts the NPU load, then `heat`, and stops both |
| `iq8275/heat` | CPU and GPU loads, the temperature monitor, the CSV and the summary |
| `iq8275/npu_burn.py` | The NPU load, through onnxruntime |
| `iq8275/make_npu_model.py` | Writes the matrix multiply model the NPU load runs |
| `iq8275/lm-sensors.conf` | Names the board's sensors for `sensors` and similar programs |
| `jetson-orin-nano/heat` | CPU, memory and GPU loads, power rails, monitor and summary |
| `jetson-orin-nano/survey.sh` | Runs each load alone and together, and compares their power |

## How to use them

On the IQ-8275 board:

```bash
cd power/iq8275
./build.sh
./heat_all.sh --seconds 1800 --csv run.csv --report run.md
```

On the Jetson Orin Nano:

```bash
cd power/jetson-orin-nano
./build.sh
./heat --seconds 1800 --csv run.csv --report run.md
```

Start with `--seconds 60`. Each prints temperatures, clocks and throughput every second,
and stops by itself at a temperature limit (`--limit-c`). The README in each directory
lists the packages needed and all options.

## Example: does the fan matter?

Thirty-minute runs on the IQ-8275, from the [results page](../power/iq8275.md):

| Board | Cooling | Hottest zone |
|---|---|---:|
| Qualcomm IQ-8275 EVK | Fan running | 65.6 C |
| Arduino Ventuno | Fan running | 61.4 C |
| Arduino Ventuno | **Fan not turning** | 106.6 C |

None of the three throttled. The Jetson leveled off near 80 C in its 25 W mode and 90 C in
MAXN_SUPER: [Jetson results](../power/jetson-orin-nano.md).

## Limits

- **These run hardware at its limit.** Check that the fan turns and stay with the board
  for a first run.
- **One processor each.** The kernels and sensor names do not carry over to other parts.

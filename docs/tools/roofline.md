# app_roofline: compute or memory bound?

Prints the highest arithmetic rate one core could reach for each number type, the
measured memory bandwidth, and the point where one limit takes over from the other.

## Why

Before optimizing a kernel you need to know what holds it back. Faster arithmetic does
not help code that waits for memory. The roofline gives one number to compare with,
the **ridge**: operations performed per byte moved. Below the ridge the memory bandwidth
is the lower ceiling, and above it the compute peak is. A kernel can still run below its
ceiling for other reasons, such as dependencies between operations or scalar code.

## Provenance

- [Phase 3](https://github.com/stillwater-sc/ppe/commit/41830eb), 2026-08-15.
- The model is from Williams, Waterman and Patterson, "Roofline: An Insightful Visual
  Performance Model for Multicore Architectures", Communications of the ACM, 2009.
- The peak calculation is adapted from mtl5's `peak.hpp`, which had one processor's
  constants written in. Here the instruction set is detected, and the clock and the
  number of FMA units are measured where the system allows it.

## What it reports

| Value | Source |
|---|---|
| Vector width, FMA support | Detected |
| Clock, FMA units | Measured with cycle counters on Linux. Otherwise the claimed clock and 2 units. If the system claims no clock either, as on Apple silicon, the program stops and asks for `--ghz` |
| Bandwidth | Measured, one thread, 128 MiB |
| Peak and ridge | Calculated from the above |

## How to use it

```
$ taskset -c 4 app_roofline
clock       : 4.581 GHz (perf_event) -- MEASURED sustained clock
fma units   : 1 (MEASURED: 1.000 FMA/cycle over 24002927 cycles)

Measuring streaming bandwidth at 128 MiB ...
bandwidth   : 30.92 GB/s (MEASURED, single thread, unpinned unless you pinned it)

type         peak GOP/s    ridge (op/byte)
fp64               73.3               2.37
fp32              146.6               4.74
int32             146.6               4.74
int16             293.2               9.48
int8              293.2               9.48
int64              73.3               2.37

peak model: 1 units x 512-bit vectors with FMA at 4.580587 GHz
```

**Reading it.** Take a double-precision dot product. Each step does 2 operations (multiply
and add) on 16 bytes, or 0.125 operations per byte. That is far below the fp64 ridge of
2.37, so in DRAM it is limited to about 0.125 x 30.92 = 3.9 GOP/s, not 73.3. A blocked
matrix multiply reuses its data enough to pass the ridge, and there vector code pays off.

| Option | Use |
|---|---|
| `--fma-units N` | Set the FMA units when they cannot be measured |
| `--ghz X` | Set the clock when it cannot be measured |
| `--mib N` | Working set for the bandwidth. Keep it well above the L3 size |

## Limits

- **One core and one thread.** With more cores both the compute peak and the bandwidth
  change. The ridge moves up when compute grows faster, as it does when one core already
  uses most of the memory bandwidth.
- **The peak is calculated, not reached.** If a kernel measures above it, the model is wrong.
- **Parts of the text are older than the measurements.** `--help` and the closing note
  still call the clock claimed and the FMA units assumed. The `clock` and `fma units`
  lines say what happened in your run.
- **The same false instruction-set warning** as
  [`app_layer_bandwidth`](layer-bandwidth.md) appears on AVX2 machines with FMA.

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
| Operators, with `--sweep` | Measured, fp64, one thread. Operations and bytes are counted exactly and covered by a test |

## How to use it

```
$ taskset -c 4 app_roofline
clock       : 4.955 GHz (perf_event) -- MEASURED sustained clock
fma units   : 2 (MEASURED: 2.000 FMA/cycle over 12001199 cycles)

Measuring streaming bandwidth at 128 MiB ...
bandwidth   : 32.13 GB/s (MEASURED, single thread, unpinned unless you pinned it)

type         peak GOP/s    ridge (op/byte)
fp64               79.3               2.47
fp32              158.6               4.94
int32              79.3               2.47
int16             158.6               4.94
int8              158.6               4.94
int64              39.6               1.23
```

(From a performance core of an i7-12700K.)

**Reading it.** Take a double-precision dot product. Each step does 2 operations (multiply
and add) on 16 bytes, or 0.125 operations per byte. That is far below the fp64 ridge of
2.47, so in DRAM it is limited to about 0.125 x 32.1 = 4.0 GOP/s, not 79.3. A blocked
matrix multiply reuses its data enough to pass the ridge, and there vector code pays off.

### Test the model with real operators

`--sweep` runs operators from a sum to a blocked matrix product, with their data in each cache and
in DRAM. Each gives one measured point, next to what the model allows. `--svg` draws them:

```
$ taskset -c 4 app_roofline --sweep --svg roofline.svg
...
level     best GB/s
L1            553.5
L2            216.2
L3             95.8
DRAM           45.2

level  operator  k, b     size KiB  FLOP/byte    GFLOP/s   of bound
...
DRAM   sum                  131071      0.125       4.08        72%
DRAM   dot                  131071      0.125       4.58        81%
DRAM   axpy                 131071      0.083       3.77       100%
DRAM   fma          1       131071      0.375      11.09        65%
DRAM   fma          2       131071      0.625      17.24        61%
DRAM   fma          4       131071      1.125      29.08        57%
DRAM   fma          8       131071      2.125      51.48        66%
DRAM   fma         16       131071      4.125      73.90        94%
DRAM   fma         32       131071      8.125      77.13        98%
DRAM   fma         64       131071     16.125      79.61       101%
DRAM   gemv                 131071      0.249       7.65        68%
DRAM   stencil              131070      0.372      10.46        62%
DRAM   fft                   98304      0.153       5.59        81%
DRAM   gemm        24       129654      1.993      29.66        38%
DRAM   gemm        48       129654      3.973      50.25        64%
DRAM   gemm        96       124416      7.890      66.76        85%
DRAM   gemm       192       124416     15.568      72.98        93%
```

![The graph that --svg writes, from an i7-12700K performance core](../img/tools/roofline.svg)

*k* is the number of FMAs per element of a synthetic kernel, which fills the gaps between the real
operators. *b* is the block size of the matrix product. Its speed in DRAM rises with the block,
because each byte is used for more operations. The dot product measures 4.58 GFLOP/s, more than the 4.0
estimated above: it reads two arrays at once, which gets more from this memory than reading one. The
[study](../studies/machine-balance.md) defines the
operators and compares six machines.

| Option | Use |
|---|---|
| `--fma-units N` | Set the FMA units when they cannot be measured |
| `--ghz X` | Set the clock when it cannot be measured |
| `--mib N` | Working set for the bandwidth. Keep it well above the L3 size |
| `--sweep` | Also run the operators. Takes about half a minute, and up to ten minutes on a small core |
| `--csv FILE`, `--svg FILE` | Write the sweep as data or as a graph. Both imply `--sweep`. The data includes the clock and the FMA rate, and says where each came from |

## Limits

- **One core and one thread.** With more cores both the compute peak and the bandwidth
  change. The ridge moves up when compute grows faster, as it does when one core already
  uses most of the memory bandwidth.
- **The peak is that of FMAs.** A core that can add beside its FMAs exceeds it: Zen 4 by up to 23% and
  the i7's performance core by 13%.
- **A cache level is left out of the sweep** when it is less than four times the size of the level below,
  because that level would then serve part of the data.
- **The operators are limited by the build.** Without the `release` preset they use narrower vectors, and
  stay well below the machine's peak.

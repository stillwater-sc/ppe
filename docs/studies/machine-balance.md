# Compute peak and machine balance

**Program:** [`app_roofline`](../tools/roofline.md)

## Goal

Determine the highest arithmetic rate of one core, and how much arithmetic a kernel has to
do per byte of data before memory stops being its limit.

That second number, the machine balance, tells you which optimization can help. Below it,
memory sets the upper bound, so the largest gains come from moving less data. Above it, the
arithmetic does, and better use of vector instructions pays off. This is an estimate from a model.
Only a measurement of the kernel itself shows what limits it.

## Method

The roofline model [1] bounds the speed of a kernel by the smaller of two limits:

```
attainable GFLOP/s = min(peak GFLOP/s, bandwidth GB/s x operational intensity)
```

Operational intensity is the number of operations per byte moved to or from main memory.
The limits meet at the *ridge point*, peak divided by bandwidth.

The peak of one core is a product of four factors:

| Factor | Source |
|---|---|
| Elements per vector | The detected instruction set |
| Operations per instruction | 2, for a fused multiply-add (FMA) |
| FMA instructions per cycle | **Measured** with hardware counters on x86, and with a timed loop on ARM |
| Clock | **Measured** while the core is busy, with hardware counters or, on the VENTUNO Q and the Mac mini, a timed loop |

The FMA rate is measured with twelve independent chains of FMA instructions, enough to keep
every unit busy. Dividing instructions by cycles makes the result independent of the clock.

The VENTUNO Q and the Mac mini gave the program no access to hardware counters. A second program,
[`arm_fma.cpp`](https://github.com/stillwater-sc/ppe/blob/main/docs/studies/arm_fma.cpp), times a
chain of dependent additions, one per cycle, for the clock, and sixteen independent chains of FMA
instructions for their rate. `app_roofline` was given the results. The Jetson's FMA rate was checked
the same way.

Bandwidth is a timed read of a 128 MiB buffer, with the vector loop of
[Study 3](layer-bandwidth.md).

**The test.** The model says what a kernel can reach at most. To see whether kernels get there, the
program runs operators of increasing intensity, each with its data in L1, in L2, in L3 and in main
memory:

| Operator | Operations | Bytes | FLOP per byte |
|---|---|---|---|
| AXPY, *y* = *y* + *ax* | 2 per element | 24 | 0.083 |
| Sum | 1 per element | 8 | 0.125 |
| Dot product | 2 per element | 16 | 0.125 |
| FFT, radix 2 | 5 per point and pass | 32 | 0.15 |
| Matrix-vector product | 2 per matrix element | 8 | 0.25 |
| 5-point stencil | 6 per point | 16, and 8 per point of the edges | 0.31 to 0.37 |
| Synthetic: *k* FMAs and an addition | 2*k* + 1 per element | 8 | 0.375 to 16 |
| Matrix product, blocks of *b* = 24 to 192 | 2 per multiply-add | For each block of *B*: 8 per element of *B* and *A*, 16 per element of *C* | 0.9 to 16 |

An element counts again each time a loop returns to it after the rest of the data. A store that
misses the cache also reads the line first. That read is not counted.

The matrix product works on a copy of each block of *B*, and reads it many times. Those reads count only
where the copy is too large for the next smaller cache, because then the level under test serves them.
What a loop keeps in L1 is not counted again, and that also holds when all the data is in L1.
This lowers the intensity of the largest blocks in L2 to about 1.

The line of each memory level uses the highest bandwidth that the sum, the dot product or AXPY
reached there. One of them therefore lies on the line by definition. The other operators are the
test. Every point is the median of three runs, and each run takes the median of seven samples.

```bash
taskset -c 4 ./build-release/applications/app_roofline --csv sweep.csv --svg roofline.svg
```

One such run gives one sweep and its graph. The figures here show the median of three sweeps per core.
[`figures.py`](https://github.com/stillwater-sc/ppe/blob/main/docs/studies/figures.py) draws them from
[`roofline-sweep.csv`](https://github.com/stillwater-sc/ppe/blob/main/docs/studies/data/roofline-sweep.csv).

## Results

![Rooflines of eight cores and the measured speed of a synthetic kernel in main memory](../img/studies/roofline.svg)

*Figure 1. 64-bit floating point, one core, data in main memory. Thin lines: the model. Markers:
the synthetic kernel, measured.*

![Roofline of the i7's two kinds of core with four memory levels and all operators](../img/studies/roofline-i7-12700k.svg)

*Figure 2. All operators on the i7. The page of each machine has its own graph:
[i7](../systems/i7-12700k.md), [Ryzen 7](../systems/ryzen-7-8845hs.md),
[Ryzen 9](../systems/ryzen-9-8945hs.md), [Jetson](../systems/jetson-orin-nano.md),
[VENTUNO Q](../systems/ventuno-q.md), [Mac mini](../systems/mac-mini-m2.md).*

| Core | Clock, GHz | FMA per cycle | Peak, GFLOP/s | Bandwidth, GB/s | Ridge point, FLOP/byte |
|---|---|---|---|---|---|
| i7, P-core | 4.96 [4.95-4.96] | 2.00 | 79.3 | 32.6 | 2.43 |
| i7, E-core | 3.75 [3.75-3.77] | 1.00 | 30.0 | 19.4 | 1.55 |
| Ryzen 7 | 4.88 [4.87-4.88] | 1.00 | 78.1 | 38.9 | 2.01 |
| Ryzen 9 | 5.14 [5.12-5.14] | 1.00 | 82.2 | 40.4 | 2.04 |
| Jetson | 1.32 [1.32-1.34] | 2.00 | 10.6 | 8.94 | 1.19 |
| VENTUNO Q, Cortex-A78C | 2.35 [2.35-2.35] | 2.00 | 18.8 | 21.6 | 0.87 |
| VENTUNO Q, Cortex-A55 | 1.93 [1.93-1.93] | 0.98 | 7.72 | 4.98 | 1.55 |
| Mac mini, P-core | 3.50 [3.50-3.50] | 4.00 | 56.0 | 65.4 | 0.86 |
| Mac mini, E-core at 0.91 GHz | 0.91 [0.91-0.91] | 2.00 | 7.27 | 13.9 | 0.52 |

*Table 1. Inputs and results, median of three runs. The range of the clock is in
brackets. The peak uses the FMA rate rounded to a whole number.*

**The peak can be reached.** On every core the synthetic kernel comes within 11% of the calculated
peak or exceeds it:

| Core | Calculated peak | Synthetic kernel, best | Matrix product, DRAM, best | of peak | Dot product, DRAM |
|---|---|---|---|---|---|
| i7, P-core | 79.3 | 89.7 | 72.9 | 92% | 4.56 |
| i7, E-core | 30.0 | 29.8 | 25.9 | 86% | 2.85 |
| Ryzen 7 | 78.1 | 96.1 | 66.0 | 84% | 5.08 |
| Ryzen 9 | 82.2 | 100 | 69.4 | 84% | 5.66 |
| Jetson | 10.6 | 10.6 | 9.12 | 86% | 1.11 |
| VENTUNO Q, Cortex-A78C | 18.8 | 18.5 | 13.3 | 71% | 2.95 |
| VENTUNO Q, Cortex-A55 | 7.72 | 7.07 | 2.31 | 30% | 0.551 |
| Mac mini, P-core | 56.0 | 50.1 | 53.1 | 95% | 8.20 |
| Mac mini, E-core at 0.91 GHz | 7.27 | 7.05 | 6.56 | 90% | 1.73 |

*Table 2. Measured speed in GFLOP/s. The synthetic kernel's best is over all sizes and values of k.*

**Blocking moves a kernel up the roof.** A matrix product in main memory with blocks of 24 does
about 2 operations per byte, and reaches 30 GFLOP/s on the i7's performance core. With blocks of 192 it
does 16, and reaches 73.

**Between the two limits the model is too generous.** Near the ridge point, kernels in main memory
stay well below both lines: the i7's performance core reaches 58% of the bound at 1.1 operations per byte. The
model assumes that loading and computing overlap perfectly.

**Two kinds of core exceed the calculated peak.** The peak counts FMAs only. If the core has other units for
plain additions, a kernel with *k* FMAs and one addition per element can reach (2*k* + 1) / 2*k* of
the peak. With the data in L2:

| k | Predicted, of the peak | Ryzen 9 | i7, P-core |
|---|---|---|---|
| 2 | 125% | 122% | 113% |
| 4 | 112% | 111% | 113% |
| 8 | 106% | 105% | 107% |
| 16 | 103% | 102% | 104% |
| 64 | 101% | 100% | 101% |

*Table 3. Speed relative to the calculated peak.*

From *k* = 4 on, the measurements are within 2 points of the prediction. So Zen 4 and the i7's performance
core add beside their FMAs, and the peak of the model is that of FMAs, not of the core. At *k* = 2 the
i7 falls short, for a reason that was not looked into.

**Arithmetic.** The i7's performance core, the Zen 4 cores and the Mac mini's performance core reach
the same 16 operations per cycle in different ways: two 256-bit FMA instructions per cycle in the
first, one of 512 bits in the second, and four of 128 bits in the third. Their peaks differ only through the clock. The i7's efficiency core does half as much per
cycle.

**Clock.** The Jetson runs at 1.32 GHz, although its operating system claims 1.728 GHz. Its 25 W
power mode limits the clock to 1.344 GHz. A peak calculated from the claim would be 30% too high.

**Balance.** The ridge points lie between 0.86 and 2.4 operations per byte, leaving out the Mac mini's
throttled efficiency core. For comparison, a dot
product of two long vectors does 2 operations per 16 bytes, or 0.125 per byte. On these cores
memory holds it to between 5% and 15% of the peak.

## Conclusions

1. Kernels that do less than about 0.5 operations per byte have memory as their upper bound
   on every core here. Wider vectors or more FMA units do not raise that bound. Moving less data
   does.
2. The i7's performance core needs the most arithmetic per byte, 2.4 operations, because its peak
   is high and its measured one-core bandwidth is not. It gains most from keeping data in the
   caches.
3. Measure the clock. The claimed one was wrong by 30% on one of the machines, and no other
   output showed it.
4. The model holds as an upper bound for memory, and nearly for arithmetic. The synthetic kernel
   came within 11% of the calculated peak on every core. Two kinds of core exceeded it, by up to 23%,
   because they add beside their FMAs.
5. Near the ridge point, expect clearly less than the model says.

## Limitations

- **The operators are this program's own.** They are written with vector instructions, but a tuned
  library can be faster, above all for the FFT. Points far below a line show what this code
  reaches, not what the core can.
- The compiler matters. GCC 13 on the VENTUNO Q adds 4 register copies to every 36 FMAs of the matrix
  product, and GCC 11 on the Jetson none. The Jetson's product reaches a larger share of the peak.
- On the VENTUNO Q's Cortex-A55, L2 was left out: it is only twice the size of L1, so no working set
  belongs to it alone.
- macOS chooses the core and its clock. On its efficiency cores single points varied by up to 120%
  between runs.
- On the Ryzen 9, the matrix-vector product in main memory varied by 24% between runs.
- One core was measured. With all cores active the clock can drop, and the cores share the
  memory bandwidth, so the ridge point moves to the right.

## References

1. S. Williams, A. Waterman and D. Patterson, "Roofline: an insightful visual performance
   model for multicore architectures," *Communications of the ACM* 52(4), 2009.
   [doi.org/10.1145/1498765.1498785](https://doi.org/10.1145/1498765.1498785)

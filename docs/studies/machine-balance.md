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
| FMA instructions per cycle | **Measured** with hardware counters on x86; assumed to be 2 on ARM |
| Clock | **Measured** with hardware counters while the core is busy |

The FMA rate is measured with twelve independent chains of FMA instructions, enough to keep
every unit busy. Dividing instructions by cycles makes the result independent of the clock.

Bandwidth is a timed read of a 128 MiB buffer.

```bash
taskset -c 4 ./build-release/applications/app_roofline
```

## Results

![Roofline of five cores: attainable speed against operational intensity](../img/studies/roofline.svg)

*Figure 1. Rooflines for 64-bit floating point, one core. Each marker is a ridge point. The
peak is calculated and the bandwidth is measured.*

| Core | Clock, GHz | FMA per cycle | Peak, GFLOP/s | Bandwidth, GB/s | Ridge point, FLOP/byte |
|---|---|---|---|---|---|
| i7, P-core | 4.61 [4.60-4.63] | 2.00 | 73.8 | 23.2 | 3.19 |
| i7, E-core | 3.55 [3.52-3.56] | 1.00 | 28.4 | 16.5 | 1.72 |
| Ryzen 7 | 4.99 [4.87-5.02] | 1.00 | 79.9 | 35.2 | 2.27 |
| Ryzen 9 | 5.14 [5.14-5.14] | 1.00 | 82.2 | 38.9 | 2.11 |
| Jetson | 1.31 [1.31-1.32] | 2.00 (assumed) | 10.5 | 8.84 | 1.19 |

*Table 1. Inputs and results, median of three runs. The range of the clock is in
brackets.*

**Arithmetic.** The i7's performance core and the Zen 4 cores reach the same 16 operations per
cycle in different ways: two 256-bit FMA units in the first, and one 512-bit FMA per cycle in the
second. Their peaks differ only through the clock. The i7's efficiency core does half as much per
cycle.

**Clock.** The Jetson runs at 1.31 GHz, although its operating system claims 1.728 GHz. Its 25 W
power mode limits the clock to 1.344 GHz. A peak calculated from the claim would be 31% too high.

**Balance.** The ridge points lie between 1.2 and 3.2 operations per byte. For comparison, a dot
product of two long vectors does 2 operations per 16 bytes, or 0.125 per byte. On these cores
memory holds it to between 4% and 11% of the peak.

## Conclusions

1. Kernels that do less than about one operation per byte have memory as their upper bound
   on every core here. Wider vectors or more FMA units do not raise that bound. Moving less data
   does.
2. The i7's performance core needs the most arithmetic per byte, 3.2 operations, because its peak
   is high and its measured one-core bandwidth is not. It gains most from keeping data in the
   caches.
3. Measure the clock. The claimed one was wrong by 31% on one of the four machines, and no other
   output showed it.

## Limitations

- The peak is a calculation from measured factors. No kernel was run to confirm that it can
  be reached.
- **The bandwidth is that of this program's loop.** The loop of [Study 3](layer-bandwidth.md)
  reads main memory faster, at 31.2 GB/s on the i7's performance core. That would put its ridge
  point at 2.4 instead of 3.2.
- The Jetson's FMA rate is an assumption. If it were 1, its peak and ridge point would
  halve.
- One core was measured. With all cores active the clock can drop, and the cores share the
  memory bandwidth, so the ridge point moves to the right.

## References

1. S. Williams, A. Waterman and D. Patterson, "Roofline: an insightful visual performance
   model for multicore architectures," *Communications of the ACM* 52(4), 2009.
   [doi.org/10.1145/1498765.1498785](https://doi.org/10.1145/1498765.1498785)

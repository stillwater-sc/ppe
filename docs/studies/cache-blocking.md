# Cache blocking of matrix multiplication

**Program:** [`app_blocking_study`](../tools/blocking-study.md)

## Goal

Test whether the detected cache sizes predict the best tile size for a blocked matrix
multiplication.

Blocking is the standard way to fit a computation to a cache [1]: the matrices are cut into
tiles, and the work on one set of tiles finishes before the next set is loaded. If the best
tile size follows from the cache sizes, software can choose it from the detected attributes.
If not, every machine has to be tuned by experiment.

## Hypothesis

Multiplying tiles of *b* x *b* elements uses three tiles at a time, one per matrix, of 8
bytes per element. The largest tile that fits a cache of *S* bytes is therefore

```
b = sqrt(S / 24)
```

The hypothesis is that one of the tiles derived this way, for L1, L2 or L3, is among the
fastest.

## Method

The program multiplies two square matrices of 64-bit floating-point numbers with one thread. It tries
the derived tiles, a series of other sizes, and one tile as large as the matrix, which means no blocking.
It has two kernels:

- **`packed`** copies each tile of *B* into contiguous memory and computes a small part of *C* at a time
  in registers, with vector instructions. It is the matrix product of [Study 4](machine-balance.md).
- **`loop`** is the plain loop nest as the compiler vectorizes it. It loads and stores an element of *C*
  for every multiply-add.

The rest is the same for both:

- Each tile size is timed five times after a warm-up run, and its median is used.
- Every result is compared with the unblocked product of the plain loop, so that a faulty tile size
  cannot win.

The matrix sizes are 1008 and 2040. At *n* = 1008 the three matrices take 23 MiB, and at *n* = 2040
95 MiB, more than any cache here. On the VENTUNO Q a Cortex-A78C core ran the program, and on the Mac
mini a performance core, which reports no L3. An earlier version of this study used the plain loop
only, with *n* = 1024 and 2048. Those results are included, because powers of two turned out to matter.

```bash
taskset -c 4 ./build-release/applications/app_blocking_study --kernel packed --size 2040
```

## Results

![Speed of each tile size relative to the fastest, for two kernels and two matrix sizes](../img/studies/blocking.svg)

*Figure 1. Median speed of each tile size divided by that of the fastest, three runs each.
The unblocked result does not count as a tile, so it can exceed 1.*

| n | Machine | L1 tile | L2 tile | L3 tile | Fastest tile | No blocking | Gain | Fastest, of the peak |
|---|---|---|---|---|---|---|---|---|
| 1008 | i7 | 55.7 (36) | 72.1 (228) | - | 72.8 (288) | 62.3 | 1.17x | 92% |
| 1008 | Ryzen 7 | 46.3 (24) | 66.4 (192) | 69.6 (816) | 69.7 (576) | 69.4 | 1.01x | 89% |
| 1008 | Ryzen 9 | 50.0 (24) | 73.2 (192) | 75.9 (816) | 76.2 (576) | 76.6 | 0.99x | 93% |
| 1008 | Jetson | 8.96 (48) | 9.38 (102) | 9.97 (294) | 10.2 (576) | 7.92 [a] | 1.28x [a] | 96% |
| 1008 | VENTUNO Q | 11.8 (36) | 13.3 (102) | 14.5 (294) | 14.5 (288) | 12.6 | 1.15x | 77% |
| 1008 | Mac mini | 53.5 (72) | 54.2 (834) | - | 54.4 (576) | 54.0 | 1.01x | 97% |
| 2040 | i7 | 38.2 (36) | 72.2 (228) | 62.1 (1044) | 72.7 (288) | 26.1 | 2.79x | 92% |
| 2040 | Ryzen 7 | 26.6 (24) | 64.4 (192) | 70.4 (816) | 70.5 (768) | 50.0 | 1.41x | 90% |
| 2040 | Ryzen 9 | 28.7 (24) | 70.5 (192) | 76.4 (816) | 76.9 (768) | 53.5 | 1.44x | 94% |
| 2040 | Jetson | 5.39 (48) | 7.96 (102) | 9.70 (294) | 9.83 (576) | 10.0 | 0.98x | 93% |
| 2040 | VENTUNO Q | 11.7 (36) | 13.0 (102) | 14.8 (294) | 14.8 (294) | 12.6 | 1.17x | 79% |
| 2040 | Mac mini | 50.3 (72) | 53.9 (834) | - | 54.3 (576) | 53.7 | 1.01x | 97% |

*Table 1. The packed kernel. Speed in GFLOP/s, median of three runs, with tile sizes in parentheses.
"Fastest tile" leaves out the unblocked case, and the gain compares the two. The peak is the
calculated one of [Study 4](machine-balance.md).*

[a] This speed is not stable. See [the section on the Jetson](#why-the-jetson-is-fast-without-blocking).

**One of the derived tiles is always within 2% of the fastest tile.** On the i7 it is the one for L2, and on the
other machines the one for the last cache: L3, or L2 on the Mac mini, which reports no L3. Picking the wrong cache
costs speed. At *n* = 2040 the L3 tile of the i7 loses 15%, and the L2 tiles of the other machines with an L3 lose 8% to
19%. The L1 tiles lose 7% to 63%.

**Which cache it is depends on how fast the cache is.** The kernel reads the copied tile of *B* again
for every few rows of *A*: 4 rows on the i7, 8 on the Ryzens and 6 on the Arm cores. That is *rows* / 4 operations per
byte. Times the bandwidth of the level that holds the copy, from [Study 4](machine-balance.md), it gives the speed that
level can sustain. Table 2 divides that by the calculated peak of the core.

| Machine | L2 | L3 | Main memory | Speed: L2 tile | L3 tile | No blocking |
|---|---|---|---|---|---|---|
| i7 | 2.7 | 1.2 | 0.6 | 99% | 85% | 36% |
| Ryzen 7 | 5.9 | 4.8 | 1.2 | 91% | 100% | 71% |
| Ryzen 9 | 5.9 | 4.8 | 1.2 | 92% | 99% | 70% |
| Jetson | 4.4 | 3.9 | 1.8 | 81% | 99% | 102% |
| VENTUNO Q | 4.4 | 3.5 | 2.0 | 88% | 100% | 85% |
| Mac mini | 3.1 | - | 2.1 | 99% | - | 99% |

*Table 2. Left: the speed each level can sustain for the copy, divided by the peak. Right: the measured speed at n = 2040
with the tile for that level, or without blocking for main memory, relative to the fastest tile.*

The largest cache with a ratio of 2.7 or more holds the best derived tile on every machine. The i7's L3 reaches only 1.2, which
is why its L2 tile wins. A ratio just above 1 is not enough, because the core also has to read *A* and *C*, and
loading and computing do not overlap perfectly. When two caches are both fast enough, the larger one wins, since larger tiles
read *A* and *C* less often.

The point where the speed falls supports this. On the i7, both Ryzens and the VENTUNO Q, it drops by 7 to 20 points at the first
tile whose copy alone exceeds that cache. The Jetson stays fast for one size more. The rule was found in these results and not
predicted, so it needs a test on other machines.

**How much blocking gains depends on main memory.** At *n* = 2040 it is 2.8 times on the i7, 1.4 times on the Ryzens
and 1.2 times on the VENTUNO Q. Their ratios for main memory are 0.6, 1.2 and 2.0. On the Mac mini, also at 2.1, all tiles from 144 up
are within 2% of each other, and so is no blocking. The Jetson's unblocked product is as fast as its best
tile at *n* = 2040. The next section explains why.

### Why the Jetson is fast without blocking

The copy of *B* takes 32 MiB at *n* = 2040, far more than the 2 MiB L3, and the kernel reads it again for every 6 rows
of *A*. Main memory answers a random read in about 300 ns. To find what hides that, [`jetson_prefetch.cpp`](https://github.com/stillwater-sc/ppe/blob/main/docs/studies/jetson_prefetch.cpp)
changes one thing at a time, on one Cortex-A78AE core, and reads the core's counters.

**The order of the reads decides, which points to the prefetcher.** The same arithmetic on the same copy, with only
the order of the reads changed:

| Copy | Order of the reads | GFLOP/s | Cycles stalled on memory, per step |
|---|---|---|---|
| 1 MiB | in order | 9.80 | 0.27 |
| 1 MiB | shuffled | 5.46 | 7.4 |
| 24 MiB | in order | 9.66 | 0.72 |
| 24 MiB | shuffled | 1.74 | 46.0 |

*Table 3. Medians of seven runs. A step is 72 operations. The reads are shuffled in groups of six cache lines, and a prefetcher cannot
predict where the next group begins.*

The prefetcher itself was neither switched off nor counted, so this is an inference from the
order of the reads.

In order, the bandwidth is enough: 10 GFLOP/s takes 6.7 GB/s, and one core reads 9.7 GB/s from main memory. So at this size the
copy needs no cache, and blocking has nothing to gain.

![Speed against the amount of data read in turn, for the matrix product and for plain reads](../img/studies/jetson-prefetch.svg)

*Figure 2. Jetson, one core. Medians, with the range of the runs.*

**The speed dips when the copy is between about 5 and 10 MiB.** It falls from 10.2 GFLOP/s at 2.5 MiB to 7.3 at 6 MiB, and recovers to 9.6 or more from
12 MiB on. What counts is the amount of data read in turn:

- **Less reuse can be faster.** One copy of 8 MiB gives 8.5 GFLOP/s, and two of them in turn 9.6.
- **The dip can be produced with small copies.** One of 2.5 MiB gives 10.2, and three in turn 8.2.
- **Whole products follow it.** Without blocking, *n* = 840 (5.4 MiB) gives 7.25 and *n* = 1440 (16 MiB) 10.1. This was predicted from
  a first version of the experiment before it was measured.

**The size of the memory pages does not explain it.** The dip appears with pages of 4 KiB and of 2 MiB:

| Copy | 4 KiB pages | 2 MiB pages |
|---|---|---|
| 2.5 MiB | 10.2 (10.2 to 10.3) | 10.2 (10.2 to 10.2) |
| 5 MiB | 7.80 (7.58 to 8.32) | 8.80 (8.72 to 9.01) |
| 6 MiB | 7.19 (6.72 to 8.43) | 7.24 (6.30 to 9.70) |
| 7 MiB | 8.15 (7.51 to 8.32) | 7.94 (7.45 to 9.71) |
| 24 MiB | 9.74 (9.68 to 9.75) | 9.70 (9.49 to 9.75) |

*Table 4. GFLOP/s, median and range of seven runs, each in newly mapped memory.*

Large pages helped at 5 MiB, also in two earlier runs of the experiment, but not reliably at 6 or 7 MiB. Inside the dip the speed changes from one mapping to the next, so the place of the data in memory seems to matter. The clock of the
memory does not explain the dip either: its median latency was 297 to 300 ns after the runs of every size. Nor does the bandwidth, which falls steadily and has no dip.

**The cause of the dip is not known.** It lies around 6 MiB, which is the L3 and the 4 MiB system cache of the Orin together. At the dip, the core writes
almost as much on its bus as it reads, although the product hardly writes: presumably lines that L3 passes on to the system
cache. With large copies these writes nearly stop. A mix of hits and misses may also disturb the prefetcher. The counters of the
core do not show the system cache, so neither was confirmed.

**The result for *n* = 1008 is not stable.** Its copy of 7.75 MiB lies in the dip. Nine unblocked products, each in newly mapped
memory, gave 8.0 to 9.9 GFLOP/s, and eight more sweeps with the study's program 8.1 to 9.8. The 7.92 in Table 1 is
the slow end, and so the gain of 1.28 is the largest to expect and not a typical one.

The GPU of the same board hides the latency in another way, with many threads. [Study 8](gpu-latency.md) measures it.

### The plain loop, and matrix sizes that are powers of two

| Machine | n = 1008 | n = 1024 | n = 2040 | n = 2048 |
|---|---|---|---|---|
| i7 | 21.1 (64), 16.6, 1.27x | 16.9 (128), 16.4, 1.03x | 18.3 (64), 8.20, 2.23x | 16.7 (232), 8.02, 2.08x |
| Ryzen 7 | 17.0 (208), 16.4, 1.04x | 16.4 (256), 17.7, 0.93x | 17.1 (208), 5.83, 2.92x | 15.0 (512), 6.33, 2.36x |
| Ryzen 9 | 18.9 (208), 17.9, 1.05x | 16.5 (256), 19.1, 0.87x | 19.3 (256), 6.16, 3.14x | 14.8 (208), 6.17, 2.40x |
| Jetson | 3.66 (64), 3.13, 1.17x | 2.62 (32), 3.11, 0.84x | 2.37 (512), 2.29, 1.03x | 2.28 (48), 2.28, 1.00x |
| VENTUNO Q | 6.11 (32), 5.11, 1.20x | 4.86 (64), 4.96, 0.98x | 5.63 (16), 4.26, 1.32x | 4.78 (32), 4.37, 1.09x |
| Mac mini | 17.3 (72), 14.5, 1.19x | 12.9 (832), 14.3, 0.90x | 14.9 (64), 13.9, 1.07x | 11.8 (512), 13.9, 0.85x |

*Table 5. The plain loop: the fastest tile with its size, the speed without blocking, and the gain. In
GFLOP/s, medians of three runs.*

**The best tile is smaller for the plain loop.** At *n* = 2040 it is the one for L2 or close to it on the Ryzens, and
64 or less on the i7, the VENTUNO Q and the Mac mini. This kernel moves far more data per operation, and needs it from a
faster cache. So the best tile is a property of the kernel and the cache together.

**Powers of two hide the gain.** At *n* = 1024, blocking seemed to cost speed on every machine but the i7.
At 1008, a matrix only 2% smaller, it gains 17% to 27% on the i7 and the Arm
machines. On the Ryzens it gains 4% to 5%, which is within the variation between their runs. With a power of two, elements of one column fall into few
places of a set-associative cache and push each other out. That fits these results, but it was not
confirmed with counters.

**A better kernel gains more than blocking.** On every machine the gain from the kernel exceeds the gain from blocking. The fastest packed product is 2.4 to 4.2 times as fast as the fastest plain
loop for the same matrices.

## Conclusions

1. **The hypothesis holds with an efficient kernel.** On every machine, one of the three derived tiles is within
   2% of the fastest tile.
2. **Cache sizes alone do not say which one.** With a packed kernel, take the largest cache that can deliver the copied tile about
   three times as fast as the core computes. That was L2 on the i7, and the last cache elsewhere. Bandwidths and
   the peak are both measured by this repository's tools. The plain loop needs a trial.
3. **Do not conclude anything about blocking from matrix sizes that are powers of two.** The earlier version of this
   study did, and found that blocking does not help on the Jetson and the Mac mini. That was wrong for
   *n* = 1008, where it gains 17% and 19%.
4. **Improve the kernel first.** Packing and registers gained more than blocking did on every machine.

## Limitations

- One thread and square tiles. Optimized libraries choose a different tile for each level, and
  copy *A* as well [2].
- The ratio of 2.7 to 3 comes from six machines, and no cache here lies between 1.3 and 2.7.
- L3 counts at its full size, which is right only while one core uses it.
- On the VENTUNO Q, tiles of 256, 288 and 512 varied by 11% to 26% between runs with the plain loop at *n* = 2040.
  Other results there varied by up to 10%. The plain loop's unblocked speed varied by 18% on the Ryzen 7 at
  *n* = 1008 and by 28% on the Ryzen 9 at *n* = 2040.
- Why the Jetson slows down with copies of 5 to 10 MiB is not known. The other machines were not tested for such a dip.
- Only these matrix sizes were measured, so where blocking begins to pay is not known.

## References

1. M. S. Lam, E. E. Rothberg and M. E. Wolf, "The cache performance and optimizations of
   blocked algorithms," *ASPLOS*, 1991, pp. 63-74.
2. K. Goto and R. van de Geijn, "Anatomy of high-performance matrix multiplication," *ACM
   Transactions on Mathematical Software* 34(3), article 12, 2008.
   [utexas.edu](https://www.cs.utexas.edu/~flame/pubs/GotoTOMS_final.pdf)

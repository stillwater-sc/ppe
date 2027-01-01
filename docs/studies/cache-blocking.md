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

The program multiplies two square matrices of 64-bit floating-point numbers with one thread,
using a plain blocked loop nest without packing. It tries the derived tiles, the powers of
two from 8 up, and one tile as large as the matrix, which means no blocking.

- Each tile size is timed five times after a warm-up run, and its median is used.
- Every result is compared with the unblocked product, so that a faulty tile size cannot
  win.
- Tiles whose speed lies within the noise of the best are treated as equally good. The
  noise is the largest spread of any tile in that run, and at least 2%.

Two matrix sizes were run. At *n* = 1024 the three matrices take 24 MiB, about the size of
the i7's L3. At *n* = 2048 they take 96 MiB, more than any cache here. On the VENTUNO Q a Cortex-A78C
core ran the program, and on the Mac mini a performance core, which reports no L3.

```bash
taskset -c 4 ./build-release/applications/app_blocking_study --size 2048
```

## Results

![Speed relative to unblocked against tile size, for n = 1024 and n = 2048](../img/studies/blocking.svg)

*Figure 1. Median speed of each tile size divided by the median speed without blocking (dashed
line), three runs each.*

| n | Machine | L1 tile | L2 tile | L3 tile | Fastest tile | No blocking | Gain |
|---|---|---|---|---|---|---|---|
| 1024 | i7 | 12.5 (40) | 16.3 (232) | - | 16.9 (128) | 16.4 | 1.03x |
| 1024 | Ryzen 7 | 8.31 (32) | 16.1 (208) | 15.6 (832) | 16.4 (256) | 17.7 | 0.93x |
| 1024 | Ryzen 9 | 8.56 (32) | 16.3 (208) | 16.2 (832) | 16.5 (256) | 19.1 | 0.87x |
| 1024 | Jetson | 2.57 (48) | 2.45 (104) | 2.30 (288) | 2.62 (32) | 3.11 | 0.84x |
| 1024 | VENTUNO Q | 4.76 (32) | 4.55 (104) | 3.02 (288) | 4.86 (64) | 4.96 | 0.98x |
| 1024 | Mac mini | 10.0 (72) | 12.9 (832) | - | 12.9 (832) | 14.4 | 0.90x |
| 2048 | i7 | 11.5 (40) | 16.7 (232) | 14.9 (1040) | 16.7 (232) | 8.02 | 2.08x |
| 2048 | Ryzen 7 | 8.25 (32) | 14.8 (208) | 12.1 (832) | 15.0 (512) | 6.33 | 2.36x |
| 2048 | Ryzen 9 | 8.67 (32) | 14.8 (208) | 9.05 (832) | 14.8 (208) | 6.17 | 2.40x |
| 2048 | Jetson | 2.28 (48) | 2.17 (104) | 2.07 (288) | 2.28 (48) | 2.28 | 1.00x |
| 2048 | VENTUNO Q | 4.78 (32) | 4.49 (104) | 2.53 (288) | 4.78 (32) | 4.37 | 1.09x |
| 2048 | Mac mini | 11.0 (72) | 11.2 (832) | - | 11.8 (512) | 13.9 | 0.85x |

*Table 1. Speed in GFLOP/s, median of three runs. Tile sizes are in
parentheses. "Fastest tile" leaves out the unblocked case, and the gain compares the two.*

**At *n* = 2048, blocking doubles the speed on the PCs.** The gain is 2.1 to 2.4 times. The tile
derived from L2 is the fastest on the i7 and the Ryzen 9. On the Ryzen 7 its range overlaps that
of the fastest. The best sizes form a plateau rather than a peak: on the i7, tiles from 128 to 256
are within 1% of each other.

**The L1 and L3 tiles are poor choices on the PCs.** The L1 tile loses 31% to 45% against the fastest.
The L3 tile loses 10% on the i7, 19% on the Ryzen 7 and 39% on the Ryzen 9.

**At *n* = 1024, blocking does not pay.** Without it, the Ryzens, the Jetson and the Mac mini are 8% to 19%
faster than with the best tile, and the VENTUNO Q 2%. On the i7 the ranges of the two overlap.

**On the three ARM machines, blocking gained little or nothing.** At *n* = 2048 the VENTUNO Q's L1 tile
is 9% faster than no blocking, and the Jetson's only equals it. On the Mac mini every tile is slower
than no blocking, at both sizes.

The program judges each run by itself. It called 16 of the 36 runs consistent with the hypothesis
and 19 not, and one i7 run unable to decide because of its noise. All three Jetson runs at
*n* = 2048 count as consistent, although blocking gained nothing there. The verdict asks only
whether a derived tile is among the best, not whether blocking helps.

## Conclusions

1. **The hypothesis holds for L2 on the three PCs with the larger matrices.** It fails for L1 and
   L3 there. On the VENTUNO Q it holds for L1 instead, and on the Mac mini for no cache. With the
   smaller matrices it fails on the Ryzens, the Jetson and the Mac mini. On the i7 that case
   is undecided, because the ranges of the L2 tile and the fastest tile overlap.
2. **A practical rule for this kernel on the PCs:** derive the tile from L2 for matrices
   several times larger than L3. At the 24 MiB measured here, do not block at all.
3. **The detected sizes give a good starting point, not a final answer.** Nothing in them predicted
   that the Jetson and the Mac mini would not gain.
4. **The kernel is far from the machine's limit.** Its best blocked speeds are 20% to 26% of the
   one-core peaks in [Study 4](machine-balance.md). Blocking is only the first of the
   optimizations a fast matrix multiplication needs.

## Limitations

- One thread, square tiles and no packing. Optimized libraries choose a different tile for
  each level, copy tiles into contiguous memory, and compute with a hand-tuned kernel [2].
- Matrix sizes that are powers of two can cause conflicts in set-associative caches. Other
  sizes were not tried.
- Why the unblocked loop wins at *n* = 1024, and on the Mac mini at both sizes, was not investigated. It reads memory in long
  sequential runs, which suits the prefetchers, but this was not isolated.
- The ranking can change with the compiler. An earlier build on the i7 put tile 32 among the best
  at *n* = 1024, and this one does not.
- Only two matrix sizes were measured, so where blocking begins to pay is not known.

## References

1. M. S. Lam, E. E. Rothberg and M. E. Wolf, "The cache performance and optimizations of
   blocked algorithms," *ASPLOS*, 1991, pp. 63-74.
2. K. Goto and R. van de Geijn, "Anatomy of high-performance matrix multiplication," *ACM
   Transactions on Mathematical Software* 34(3), article 12, 2008.
   [utexas.edu](https://www.cs.utexas.edu/~flame/pubs/GotoTOMS_final.pdf)

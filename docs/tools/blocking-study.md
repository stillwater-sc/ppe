# app_blocking_study: which tile size?

Times a blocked matrix multiply at a range of tile sizes, including those calculated from
this machine's caches, and says whether the calculated ones win.

## Why

Textbooks say to pick the largest tile that fits the cache. This program tests that on
the machine in front of you. It is the question the repository was started to answer.

## Provenance

- Part of the [initial scaffold](https://github.com/stillwater-sc/ppe/commit/378813e),
  2026-08-15, with fixed tile sizes. Since
  [`e63a717`](https://github.com/stillwater-sc/ppe/commit/e63a717) the sizes come from
  the detected caches.
- mtl5's `ppe/` study is the prior art. It walks through packing and register tiling
  step by step.
- The `packed` kernel is the matrix product of [`app_roofline --sweep`](roofline.md), added in January 2027.

## What it measures

A blocked multiply keeps three tiles of `b` x `b` doubles in use, which is `24 b^2` bytes.
Setting that equal to a cache of `S` bytes gives the largest tile that fits:

```
b = sqrt(S / 24)
```

The sweep includes that size for each cache, plus a series of others: powers of two from 8
up for the plain loop, and multiples of 24 for the packed kernel. Sizes larger
than `--size` are left out: with `--size 64`, no tile for L2 or L3 is tried. `verified`
means the result was checked for correctness.

## How to use it

```
$ taskset -c 4 app_blocking_study --kernel packed --size 2040
Detected hierarchy (sysfs):
  L1d  48 KiB     -> block   36  (3 tiles = 30.4 KiB)
  L2   1.25 MiB   -> block  228  (3 tiles = 1.19 MiB)
  L3   25 MiB     -> block 1044  (3 tiles = 24.9 MiB)  shared by 12 cores

block     3-tile WS fits        median s    GFLOP/s   spread  verified
24         13.5 KiB L1d         0.654657      25.94     1.2%       yes
36         30.4 KiB L1d         0.447832      37.91     1.4%       yes   <- L1d-sized
48           54 KiB L2          0.349645      48.56     0.3%       yes
72          122 KiB L2          0.285218      59.53     1.0%       yes
96          216 KiB L2          0.259327      65.47     0.2%       yes
144         486 KiB L2          0.243511      69.73     1.7%       yes
192         864 KiB L2          0.235527      72.09     1.5%       yes
228        1.19 MiB L2          0.235038      72.24     0.4%       yes   <- L2-sized
288         1.9 MiB L3          0.235169      72.20     0.1%       yes
384        3.38 MiB L3          0.245292      69.22     0.5%       yes
576        7.59 MiB L3          0.273337      62.12     4.0%       yes
768        13.5 MiB L3          0.277241      61.24     6.9%       yes
1044       24.9 MiB L3          0.283174      59.96     5.7%       yes   <- L3-sized
1152       30.4 MiB DRAM        0.289217      58.71     5.2%       yes
1536         54 MiB DRAM        0.420122      40.42     6.0%       yes
2040       95.3 MiB DRAM        0.705846      24.06     2.3%       yes

Noise floor: 6.9% (largest per-block spread in this sweep).
...
A cache-derived block is among the indistinguishable best, and the
band is narrow: consistent with the model.
```

**Reading it.** On this i7 the tile for L2, 228, is the fastest at 72 GFLOP/s. The tile for L3 loses 17%, and no
blocking (the last row) 67%. Which cache gives the best tile differs between machines, and
[the study](../studies/cache-blocking.md) explains why.

**Choose the matrix size with care.** Plain-loop results at powers of two, such as the default 1024, can hide what
blocking gains. Use a size such as 1008 or 2040.

Tiles within the noise floor of the best are reported as equal. When half or more of them
are, the program says the sweep did not separate them.

| Option | Use |
|---|---|
| `--size N` | Matrix dimension. The time grows with its cube |
| `--kernel loop` | The plain loop nest, as the compiler vectorizes it (default) |
| `--kernel packed` | Copies each tile of *B* and computes in registers, 2.4 to 4.2 times faster in the study. Rounds `N` down to a size it can use |
| `--trace PATH` | A timeline of the sweep |

## Limits

- **One thread and square tiles.** The packed kernel reaches 77% to 97% of the
  [roofline](roofline.md) peak. The plain loop is far below it, and its best tile differs.
  A tuned library also copies *A*, and uses a different tile for each cache.
- **Shared caches count at full size**, which is right only for one thread.

[Cache blocking of matrix multiplication](../studies/cache-blocking.md) is the study done with
this program, with results from six machines.

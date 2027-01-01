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
- mtl5's `ppe/` study is the prior art. It goes on to the packing and register tiling
  that this program leaves out.

## What it measures

A blocked multiply keeps three tiles of `b` x `b` doubles in use, which is `24 b^2` bytes.
Setting that equal to a cache of `S` bytes gives the largest tile that fits:

```
b = sqrt(S / 24)
```

The sweep includes that size for each cache, plus powers of two from 8 up. Sizes larger
than `--size` are left out: with `--size 64`, no tile for L2 or L3 is tried. `verified`
means the result was checked for correctness.

## How to use it

```
$ taskset -c 4 app_blocking_study --size 1024
Detected hierarchy (sysfs):
  L1d  32 KiB     -> block   32  (3 tiles = 24 KiB)
  L2   1 MiB      -> block  208  (3 tiles = 1.01e+03 KiB)
  L3   16 MiB     -> block  832  (3 tiles = 15.8 MiB)  shared by 8 cores

block     3-tile WS fits        median s    GFLOP/s   spread  verified
8           1.5 KiB L1d         1.127250       1.91     0.6%       yes
16            6 KiB L1d         0.474905       4.52     0.8%       yes
32           24 KiB L1d         0.274035       7.84     0.2%       yes   <- L1d-sized
64           96 KiB L2          0.195739      10.97     0.4%       yes
128         384 KiB L2          0.158305      13.57     0.5%       yes
208     1.01e+03 KiB L2          0.158673      13.53     2.5%       yes   <- L2-sized
256         1.5 MiB L3          0.156933      13.68     0.4%       yes
512           6 MiB L3          0.150073      14.31     3.4%       yes
832        15.8 MiB L3          0.148940      14.42     1.2%       yes   <- L3-sized
1024         24 MiB DRAM        0.129470      16.59     5.3%       yes

Noise floor: 5.3% (largest per-block spread in this sweep).
...
No cache-derived block reaches the top band.
```

**Reading it.** At this size the textbook rule fails: 1024, which is no blocking at all, is
fastest, although its 24 MiB do not fit the 16 MiB L3. The small tiles do worst: 8 reaches
only 1.91 GFLOP/s. This is one matrix size and a simple kernel, so try a larger `--size`
before concluding that blocking does not help.

Tiles within the noise floor of the best are reported as equal. When half or more of them
are, the program says the sweep did not separate them.

| Option | Use |
|---|---|
| `--size N` | Matrix dimension. The time grows with its cube |
| `--trace PATH` | A timeline of the sweep |

## Limits

- **A simple kernel**: one thread, square tiles, no packing. It is far below the
  [roofline](roofline.md) peak, and a tuned library's best tile can differ.
- **Shared caches count at full size**, which is right only for one thread.

[Cache blocking of matrix multiplication](../studies/cache-blocking.md) is the study done with
this program, with results from four machines.

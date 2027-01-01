# app_layer_bandwidth: one bandwidth figure per level

Prints read, write and copy bandwidth for L1, L2, L3, DRAM and storage, on one thread
and on many.

## Why

[`app_memory_hierarchy`](memory-hierarchy.md) draws the curve but never answers "so what
is the L2 bandwidth?". A model or a comparison between machines needs that number. This
tool places its data inside each detected cache, at half the cache's size, and measures
there.

## Provenance

- Requested in [#5](https://github.com/stillwater-sc/ppe/issues/5) and added on
  2026-08-15 ([`0bb3bc9`](https://github.com/stillwater-sc/ppe/commit/0bb3bc9)), once
  detection could supply real cache sizes.
- Bytes are counted the way John McCalpin's STREAM benchmark counts them: those the
  program asked to move.

## What it reports

| Column | Meaning |
|---|---|
| `set` | Working set: half the cache, or four times L3 (at least 64 MiB) for DRAM |
| `GB/s` | One thread |
| `B/cycle` | The same divided by the clock, to compare machines at different speeds |
| `spread` | How far the repeated samples were apart. Over 20% the row is marked `UNRESOLVED` |
| `aggregate` | All `--threads` together: what they moved in one window of 50 ms, divided by its length. A shared level's data is divided between them |

## How to use it

```
$ taskset -c 4 app_layer_bandwidth --threads 1 --storage-mib 64
machine ISA : x86-64 AVX-512 (512-bit vectors)
build ISA   : x86-64 AVX-512
clock       : 3.793 GHz (proc, a claim) -- bytes/cycle derived from it

layer  kernel        set       GB/s    B/cycle   spread    aggregate
L1d    read       16 KiB     273.06      72.00     5.1%       269.55
L1d    write      16 KiB     153.95      40.59     1.5%       153.70
L1d    copy       16 KiB     272.60      71.88     2.5%       249.54
L2     read      512 KiB     153.88      40.57     2.1%       153.28
L2     write     512 KiB     153.25      40.41     1.5%       152.10
...
DRAM   read       64 MiB      44.86      11.83    27.2%        43.13   UNRESOLVED
DRAM   write      64 MiB      33.38       8.80     3.3%        33.38
DRAM   copy       64 MiB      29.94       7.90     0.8%        33.11

store  read       64 MiB       1.76          -    12.7%            -   (O_DIRECT)
```

**Reading it.** One core reads L1 at 273 GB/s and DRAM at 45 GB/s. The DRAM read row is
marked `UNRESOLVED`: its samples were 27.2% apart, so run it again before using it.
With `--threads 1` the aggregate column is a second, separately timed run of the same
kernels, so ignore it here.

For the whole machine, give it one CPU per core and the same number of threads. CPUs 0
and 1 share a core on this machine; `lscpu -e` shows the pairs on yours:

```bash
taskset -c 0,2,4,6,8,10,12,14 app_layer_bandwidth --threads 8 --no-storage --csv layers.csv
```

With that many threads the L3 row has no aggregate on this machine, and the program says why:

```
No aggregate for L3: divided between 8 threads, each buffer is 1 MiB.
That is less than twice L2 (1 MiB), which would serve part or all of it.
Use --threads 4 or fewer to measure it.
```

| Option | Use |
|---|---|
| `--threads N` | Threads for the aggregate column (default: physical cores) |
| `--dram-mib N` | A different DRAM working set |
| `--no-storage` | Write no test file |
| `--storage-mib N` | Test file size (default 256). It goes in the temporary directory |
| `--csv PATH`, `--trace PATH` | Rows with provenance, or a timeline |

## Limits

- **The storage row writes `ppe_layer_bandwidth.bin`** in the temporary directory and
  deletes it afterwards. A file of that name already there is overwritten.
- **`B/cycle` uses the clock the system claims.** The Ryzen 7 above ran near 4.5 GHz while
  the claim was 3.793 GHz, so its true bytes per cycle are lower than shown.
- **The L1 copy row can beat the read row.** The C library's `memcpy` chooses its own
  instructions, and loads and stores can run side by side.
- **DRAM writes move about twice the bytes shown.** Each line is read before it is
  overwritten.
- **On AVX2 machines with FMA it prints a false warning** that the binary cannot reach the
  machine's L1 bandwidth. It compares the names "AVX2" and "AVX2+FMA" and finds them
  different. Ignore it if you built with the `release` preset.
- **Read results from before January 2027 are too low, and write results can be**
  ([#62](https://github.com/stillwater-sc/ppe/issues/62)). The read loop measured the core's
  additions and not the memory: L1 reads on this machine showed 106 GB/s. The write loop has no
  arithmetic, but left it to the compiler how much one instruction stores. L1 writes on the
  Jetson Orin Nano showed about 10.5 GB/s then, and 42.3 GB/s now.

[Bandwidth of each memory level](../studies/layer-bandwidth.md) is the study done with this
program. It has results from four machines and tests the read loop.

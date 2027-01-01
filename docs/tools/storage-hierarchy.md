# app_storage_hierarchy: what does the disk deliver?

Reads a test file at different block sizes and queue depths and prints bandwidth and
latency, bypassing the operating system's cache.

## Why

A drive's data sheet gives its best case: large blocks and deep queues. A program that
reads 4 KiB at a time sees something else. This shows the smallest block worth using, and
how many requests the drive can work on at once.

## Provenance

- [Phase 4](https://github.com/stillwater-sc/ppe/commit/66a6cb3), 2026-08-15. It applies the
  method of [`app_memory_hierarchy`](memory-hierarchy.md) one level further from the core.
- An early version read while its own test file was still being written out, and reported
  40 MB/s for a disk that `dd` read at 213. It now waits for the write to finish.
- On macOS, versions before January 2027 read their own test file from memory while reporting
  `cache bypassed`: 0.9 us for a random 4 KiB read on a Mac mini, against about 72 us from
  its SSD. The program now drops the cached pages first, and reports the bypass only if they
  are gone.
- [fio](https://github.com/axboe/fio) is the standard tool for detailed storage testing.
  This one gives a quick answer in the same form as the other levels.

## What it measures

| Part | Method |
|---|---|
| `seq GB/s` | Reads the file in order, one block at a time |
| `rand latency us` | One block at a random position, one at a time |
| Queue depth | 4 KiB random reads from 1, 2, 4 ... threads at once, each with its own file handle |

## How to use it

```
$ app_storage_hierarchy --dir ~/scratch --csv disk.csv
file    : .../ppe_storage_probe.bin (256 MiB)
io mode : O_DIRECT (cache bypassed)

block              seq GB/s  rand latency us
4 KiB                 0.045           145.86
16 KiB                0.155           175.20
64 KiB                0.390           243.65
256 KiB               0.909           336.70
1 MiB                 1.680           625.75
4 MiB                 2.157          1959.40

Queue depth at 4 KiB random reads:
depth        aggregate GB/s     vs depth 1
1                     0.024          1.00x
2                     0.050          2.06x
4                     0.100          4.10x
8                     0.196          8.08x
16                    0.339         13.97x
```

**Reading it.** This is an NVMe drive seen through WSL2's virtual disk, which adds to every
request. Reading in 4 KiB blocks gets 2% of the 4 MiB rate. Sixteen requests at once get
14 times the throughput of one, so the drive was not yet saturated.

**Check the `io mode` line first.** If the cache was not bypassed, the numbers describe
memory and not the disk, and the report says so.

| Option | Use |
|---|---|
| `--dir PATH` | **The disk to test.** The default is the temporary directory, which may be in memory |
| `--mib N` | Test file size (default 256) |
| `--queue N` | Deepest queue (default 16) |
| `--reads N` | Random reads per sample (default 512). Lower it for a hard disk |
| `--no-direct` | Measure the operating system's cache on purpose |
| `--keep` | Do not delete the test file |

## Limits

- **It writes `ppe_storage_probe.bin`** of `--mib` MiB in `--dir`, and deletes it at the end
  unless you pass `--keep`. **A file of that name already there is overwritten**, even with
  `--keep`, and deleted if the test file cannot be written. Use an empty directory.
- **Reads only.** Write performance is not measured.

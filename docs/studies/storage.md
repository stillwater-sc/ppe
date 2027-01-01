# Storage

**Program:** [`app_storage_hierarchy`](../tools/storage-hierarchy.md)

## Goal

Measure how block size and the number of simultaneous requests affect the speed of a storage
device.

Storage is the level below main memory. The same two questions apply to it as to a cache: how
much one access costs, and how much data to move at a time. The answer decides how a program
should load a data set that does not fit in memory, and whether reading with several requests
at once is worth the effort.

## Method

The program writes a 256 MiB file of random bytes, forces it out to the device, and then
reads it in three ways:

1. **Sequentially**, with blocks from 4 KiB to 4 MiB, for bandwidth.
2. **At random positions**, one request at a time, for latency.
3. **At random positions in 4 KiB blocks with several readers at once**, for the gain from
   queue depth.

All reads bypass the operating system's file cache (`O_DIRECT` on Linux, `NO_BUFFERING` on
Windows). Otherwise the program would measure main memory. The file is flushed before the
first read, because pending writes would compete with the reads.

```bash
./build-release/applications/app_storage_hierarchy --dir <directory on the device>
```

| Machine | Device | System |
|---|---|---|
| i7 | Seagate ST2000DX001, 2 TB, hard disk | Linux, on an LVM volume |
| Ryzen 7 | Kingston OM8PGP4, 1 TB, NVMe | Windows, native |
| Ryzen 9 | Crucial P3 Plus, 2 TB, NVMe | Windows, native |
| Jetson | Crucial P310, 1 TB, NVMe | Linux |

The Ryzen figures are medians of three native Windows runs from the same day, taken from
their system pages, which give no ranges. The other two
were measured for this report, three runs each.

## Results

![Sequential bandwidth against block size, and random-read bandwidth against queue depth, for four devices](../img/studies/storage.svg)

*Figure 1. Left: sequential reads by block size. Right: 4 KiB random reads by number of
requests in flight. Both vertical scales are logarithmic.*

| Machine | Sequential, 4 KiB | Sequential, 4 MiB | Random 4 KiB, latency | Random 4 KiB, 1 request | Random 4 KiB, 16 requests | Gain |
|---|---|---|---|---|---|---|
| i7 | 0.054 GB/s | 0.187 GB/s | 6.4 ms | 0.64 MB/s | 1.44 MB/s | 2.2x |
| Ryzen 7 | 0.150 GB/s | 3.14 GB/s | 81 us | 54 MB/s | 522 MB/s | 9.7x |
| Ryzen 9 | 0.124 GB/s | 3.28 GB/s | 84 us | 50 MB/s | 633 MB/s | 12.7x |
| Jetson | 0.137 GB/s | 2.23 GB/s | 64 us | 54 MB/s | 367 MB/s | 6.7x |

*Table 1. Median of three runs.*

**Block size.** Going from 4 KiB to 4 MiB blocks speeds up sequential reading 16 to 26 times on the
NVMe drives and 3.5 times on the hard disk. The hard disk reaches its full speed at 64 KiB. The
NVMe drives still gain at 4 MiB, the largest block tried.

**Latency.** A random 4 KiB read takes 64 to 84 us on the NVMe drives and 6.4 ms on the hard disk,
which is 77 to 100 times longer. On the hard disk, a random read of 64 KiB takes hardly longer
than one of 4 KiB: 6.6 ms. Almost all the time goes into reaching the data.

**Queue depth.** Sixteen requests at once raise the random-read bandwidth 7 to 13 times on the NVMe
drives, and 2.2 times on the hard disk. With 32 requests the Ryzen 9's drive still gains, from
633 to 999 MB/s.

## Conclusions

1. Read in blocks of at least 1 MiB from an NVMe drive and at least 64 KiB from a hard disk. Small
   blocks waste most of the device.
2. On NVMe, issue random reads in parallel. One request at a time uses about a seventh or less of
   what the drive can deliver.
3. On a hard disk, avoid random access instead. Parallel requests recover little: 16 at once
   reach 1.4 MB/s, under 1% of the sequential speed.

## Limitations

- Reads only. Write performance was not measured.
- A 256 MiB file covers a small part of a device. On a hard disk this keeps the head
  movements short, so random access over the whole disk would be slower.
- Different operating systems were used, so the table compares whole systems, not devices
  alone.

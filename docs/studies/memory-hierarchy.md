# The memory hierarchy

**Program:** [`app_memory_hierarchy`](../tools/memory-hierarchy.md)

## Goal

Measure how many levels of memory a core sees, how large each one is, and what one access
to it costs. Then compare the sizes with those the operating system claims.

An arithmetic instruction takes about a nanosecond or less, and an access to main memory
takes around a hundred times longer. Whether a program's data fits a given cache therefore
often matters more than how many operations it performs. Sizes alone are not enough for a
machine model, because they say neither how steep the steps between levels are nor whether
a level can be used to its full size.

## Method

**Latency** is measured with a pointer chase, as in lmbench [1]. A buffer is divided into
slots one cache line apart, and each slot holds the index of the next. Every load needs the
result of the one before, so only one access is in flight at a time. The order is one random
cycle through all slots, made with Sattolo's algorithm [2], so that the chase visits the
whole buffer and the prefetchers cannot follow it.

**Bandwidth** is measured with a sequential read that keeps four independent sums.

Both run on buffers from 4 KiB to 256 MiB, with two sizes per doubling. The program marks a
level boundary where latency rises more than 1.5 times from one size to the next, and calls
a claimed cache size consistent when it falls inside such a step.

```bash
taskset -c 4 ./build-release/applications/app_memory_hierarchy --max-mib 256 --no-threads
```

**Page size.** Random accesses to a large buffer also miss the TLB, the cache of address
translations. To separate that cost, the sweep was repeated on the two Ryzens with a
request for 2 MiB pages in place of 4 KiB ones:

```bash
GLIBC_TUNABLES=glibc.malloc.hugetlb=1 taskset -c 4 \
  ./build-release/applications/app_memory_hierarchy --max-mib 256 --no-threads
```

`/proc/<pid>/smaps_rollup` confirmed that large pages were in use. The Jetson's system
always uses them where it can.

## Results

![Latency against working set for eight cores, with plateaus for each cache level](../img/studies/latency.svg)

*Figure 1. Latency of one dependent load. Lines are medians of three runs, and bands show
the range.*

| Core | L1 (16 KiB) | L2 (128 KiB) | L3 (4 MiB) | Main memory (256 MiB) | Memory / L1 |
|---|---|---|---|---|---|
| i7, P-core | 1.01 | 3.01 | 13.1 | 89.0 | 88 |
| i7, E-core | 1.05 | 5.53 | 19.0 | 100 | 95 |
| Ryzen 7 | 1.00 | 2.98 | 10.8 | 117 | 117 |
| Ryzen 9 | 0.96 | 2.92 | 10.5 | 114 | 118 |
| Jetson | 2.98 | 8.88 | 13.2 (at 1 MiB) | 301 | 101 |
| VENTUNO Q, Cortex-A78C | 1.70 | 5.04 | 7.69 (at 1 MiB) | 170 | 100 |
| VENTUNO Q, Cortex-A55 | 1.56 | 3.24 (at 48 KiB) | 15.3 (at 256 KiB) | 258 | 165 |
| Mac mini, P-core | 1.14 | 5.43 (at 1 MiB) | - | 106 | 92 |
| Mac mini, E-core at 0.91 GHz | 4.39 | 16.6 (at 1 MiB) | - | 498 | 113 |

*Table 1. Latency in nanoseconds at working sets well inside each level, median of three
runs.*

### Claimed and measured sizes

| Core | L1 | L2 | L3 |
|---|---|---|---|
| i7, P-core | 48 KiB: 3/3 | 1.25 MiB: 3/3 | 25 MiB: 1/3 |
| i7, E-core | 32 KiB: 3/3 | 2 MiB: 2/3 | 25 MiB: 0/3 |
| Ryzen 7 | 32 KiB: 3/3 | 1 MiB: 0/3 | 16 MiB: 2/3 |
| Ryzen 9 | 32 KiB: 3/3 | 1 MiB: 0/3 | 16 MiB: 2/3 |
| Jetson | 64 KiB: 3/3 | 256 KiB: 0/3 | 2 MiB: 1/3 |
| VENTUNO Q, Cortex-A78C | 32 KiB: 3/3\* | 256 KiB: 0/3 | 2 MiB: 3/3\* |
| VENTUNO Q, Cortex-A55 | 32 KiB: 3/3\* | 64 KiB: 3/3 | 512 KiB: 3/3 |
| Mac mini, P-core | 128 KiB: 3/3 | 16 MiB: 3/3 | - |
| Mac mini, E-core | 64 KiB: 3/3 | 4 MiB: 1/3 | - |

*Table 2. Runs, out of three, in which a latency step brackets the claimed size. An asterisk marks
sizes that were themselves chosen with the help of a latency measurement, so the agreement is no
independent check.*

**L1** shows up as a sharp step on every core, exactly at the claimed size.

**L2** is different. Latency rises gradually, and starts well before the cache is full. On the
Ryzens it is flat to 256 KiB and more than doubles by 1 MiB, the claimed size, so that no step
stands out there. The i7's performance core does show a step at the claimed size, but its latency
has already gone from 3.0 to 5.5 ns at 1 MiB. On the VENTUNO Q's Cortex-A78C the 256 KiB L2 leaves
no step because there is little to step to: its L3 takes only about 1.5 times as long. The Mac
mini's 16 MiB L2 is flat to 4 MiB, and at 12 MiB an access already costs almost twice as much.

**L3** cannot be used to its full size by a random access pattern on the PCs. On the Ryzens the latency
starts to climb at 12 MiB, and at the claimed 16 MiB it is already about three times the L3
plateau. The i7 behaves the same way: at 24 MiB, just below the claimed 25 MiB, an access costs
about three times as much as at 4 MiB. The VENTUNO Q differs: the Cortex-A78C's latency stays level
up to 2 MiB and only then climbs.

**Beyond the Mac mini's L2** the latency climbs over several sizes, from 16 ns at 16 MiB to 98 ns at
48 MiB. That could be a further cache that macOS does not report, or the cost of address
translation. This sweep cannot tell them apart.

### Effect of the page size

![Latency on the Ryzen 9 with 4 KiB and 2 MiB pages; the large-page curve is lower from 12 MiB on](../img/studies/latency-page-size.svg)

*Figure 2. Ryzen 9, the same sweep with small and large pages.*

| Working set | 4 KiB pages | 2 MiB pages requested |
|---|---|---|
| 8 MiB | 11.0 [10.9-11.9] | 10.7 [10.7-10.7] |
| 12 MiB | 16.4 [14.8-34.3] | 10.9 [10.9-11.0] |
| 16 MiB | 31.1 [28.1-54.5] | 19.5 [18.2-21.9] |
| 64 MiB | 92.8 [88.0-94.2] | 84.9 [84.7-85.8] |
| 256 MiB | 114 [112-115] | 103 [103-105] |

*Table 3. Ryzen 9 latency in nanoseconds: median and range of three runs.*

With large pages the Ryzen 9 stays on the L3 plateau at 12 MiB, where small pages already
cost 16.4 ns. That size matches the reach of Zen 4's second-level TLB: 3,072 entries [3] of
4 KiB cover 12 MiB. In main memory, large pages save about 10% on both Ryzens.

On the Ryzen 7 the picture near the L3 limit is less clear. Its runs with large pages varied
widely between 6 and 16 MiB.

## Conclusions

1. The claimed L1 sizes are right, and the claimed L2 and L3 sizes are upper limits. Plan
   for a working set clearly below them: on the Ryzens, about 256 KiB for constant L2
   latency and 8 MiB for L3, and on the Mac mini about 4 MiB for L2.
2. A random access to main memory costs about 90 to 120 times as much as one to L1 on every
   core measured except the Cortex-A55, where it costs 165 times as much.
3. Efficiency cores are not uniformly slower. On the i7 and the VENTUNO Q their L1 latency is
   within 10% of the faster core's. The i7's L2 takes almost twice as long on them, and the
   VENTUNO Q's L3 twice as long.
4. On the Ryzen 9, part of the apparent early end of L3 is the cost of small pages, most likely
   TLB misses, and not capacity. Large pages remove it at 12 MiB and reduce it at 16 MiB. They
   are worth trying for any program with random accesses over more than 12 MiB.

## Limitations

- **The gradual L2 rise is not explained.** The large-page experiment does not settle it,
  since a buffer smaller than 2 MiB may not have received large pages.
- **Large pages change more than the TLB reach.** They also change which physical addresses a
  buffer gets, and so which cache sets it competes for. Hardware counters for TLB misses would
  separate the two, and were not read.
- The Mac mini's pages are 16 KiB, and those of the other machines 4 KiB unless a program gets
  large ones. Its translation costs therefore start at larger buffers.
- In the first of the Mac mini's three runs, the sizes up to 1.5 MiB took up to four times as long as
  in the other two. macOS chooses the core and its clock, so such runs cannot be ruled out. The
  medians are not affected.
- Sizes are resolved only to the sweep's two points per doubling.
- The bandwidth loop in this program is scalar, and the processor's load rate limits it
  inside the caches. [Study 3](layer-bandwidth.md) measures cache bandwidth properly.
- The slot spacing must equal the cache line. On the i7, assuming 32 bytes for its 64-byte
  lines lowered the latency at 8 MiB by 13% in an earlier test, because every second load
  then hit a line that had just been fetched.

## References

1. L. McVoy and C. Staelin, "lmbench: Portable tools for performance analysis," *USENIX
   Annual Technical Conference*, 1996.
   [usenix.org](https://www.usenix.org/conference/usenix-1996-annual-technical-conference/lmbench-portable-tools-performance-analysis)
2. S. Sattolo, "An algorithm to generate a random cyclic permutation," *Information
   Processing Letters*, 1986.
3. Chips and Cheese, "AMD's Zen 4, Part 2: Memory Subsystem and Conclusion," 2022.
   [chipsandcheese.com](https://chipsandcheese.com/p/amds-zen-4-part-2-memory-subsystem-and-conclusion)

# Bandwidth of each memory level

**Programs:** [`app_layer_bandwidth`](../tools/layer-bandwidth.md) and
[`read_chains.cpp`](https://github.com/stillwater-sc/ppe/blob/main/docs/studies/read_chains.cpp)

## Goal

Measure how many bytes per second each level of the memory hierarchy delivers, first to one
core and then to all cores together.

Latency limits programs that follow pointers. Most numerical programs read long runs of
data instead, and bandwidth limits those. The figure for all cores together decides whether
adding threads helps: caches private to a core add up, and a shared memory does not.

## Method

For each detected level the program places a buffer of half that level's capacity, so that
it fits with room to spare. The main-memory buffer is four times the L3, and at least
64 MiB. Three loops run over it: **read** sums the elements, **write** stores a constant,
and **copy** moves one buffer to another.

- With one thread, each timed sample repeats the loop until it has moved 256 MiB, and each row is
  the median of nine samples. One pass over an L1-sized buffer takes less than a microsecond, too short to time.
- Write and copy count the bytes the program moved, as STREAM does [1]. The hardware may
  move more: a cache that fetches a line before writing to it reads what the program only
  writes.
- With several threads, each has its own buffer and counts what it moves, in steps of about 1 MiB.
  The result is the total after one window of 50 ms that all threads share. Each program run takes
  one such window per row.
- The program marks a row as unresolved when its samples spread by more than 20%.

**The loops must not be the limit.** A processor can start several additions per cycle, but each
sum has to wait for its previous addition to finish. With too few independent sums, the loop
measures the adder and not the cache. The program therefore keeps twelve sums, each a full vector
register, and writes with full vector registers too. A second program, `read_chains`, reads the
same buffer sizes with 1, 2, 4, 8 and 12 vector sums to test whether twelve are enough.

**Sharing a cache between threads needs care.** Divided among too many threads, the buffers for L3
become so small that each fits in its core's own L2. In trials on the three PCs, L3 bandwidth
leveled off when each buffer was at least twice the L2, and began to fall when the buffers together
took more than about half of the L3. The program leaves the row out unless both conditions hold.
The L3 was therefore measured with the most threads that fit: five on the i7, four on the Ryzens
and two on the Jetson and on each cluster of the VENTUNO Q. The Mac mini reports no L3.

```bash
taskset -c 4 ./build-release/applications/app_layer_bandwidth --threads 1 --no-storage
taskset -c 0,2,4,6,8,10,12,14 \
  ./build-release/applications/app_layer_bandwidth --threads 8 --no-storage
taskset -c 0,2,4,6,8 ./build-release/applications/app_layer_bandwidth --threads 5 --no-storage
g++ -O3 -march=native -std=c++20 -o read_chains docs/studies/read_chains.cpp
taskset -c 4 ./read_chains 24 640 12800 102400
```

The second command uses one thread per core: the eight performance cores on the i7. The
Jetson ran six threads on its six cores. The VENTUNO Q ran four on each of its clusters and eight on
both, and the Mac mini ran four and eight. `app_layer_bandwidth` ran on January 1, 2027, with the
loops from [#62](https://github.com/stillwater-sc/ppe/issues/62), and `read_chains` the day before.

## Results

![Read bandwidth of one core for L1, L2, L3 and main memory on eight cores](../img/studies/layer-bandwidth.svg)

*Figure 1. Read bandwidth of one core. Bars are medians of three runs, and the thin lines show the
range.*

| Core | Vector | L1 | L2 | L3 | Main memory |
|---|---|---|---|---|---|
| i7, P-core | 32 bytes | 313\* [233-313] | 204 [190-210] | 95.1 [95.1-97.6] | 33.4 [33.0-33.7] |
| i7, E-core | 32 bytes | 117\* [117-117] | 91.9 [91.8-91.9] | 43.1 [42.3-43.3] | 19.4 [19.4-19.4] |
| Ryzen 7 | 64 bytes | 271 [269-271] | 154 [153-154] | 129 [129-130] | 43.1\* [43.0-43.2] |
| Ryzen 9 | 64 bytes | 287 [286-290] | 160 [134-162] | 136 [135-137] | 38.9\* [38.5-39.3] |
| Jetson | 16 bytes | 41.9 [41.8-41.9] | 28.0 [28.0-28.0] | 18.8 [18.7-18.8] | 9.11 [9.11-9.12] |
| VENTUNO Q, Cortex-A78C | 16 bytes | 73.6 [73.4-73.6] | 48.5 [44.8-48.7] | 29.2 [29.1-29.2] | 21.5 [21.1-21.7] |
| VENTUNO Q, Cortex-A55 | 16 bytes | 9.89 [9.89-9.89] | 9.87 [9.87-9.88] | 7.38 [7.38-7.39] | 5.01 [4.99-5.06] |
| Mac mini, P-core | 16 bytes | 158\* [65.6-158] | 92.5 [92.0-92.8] | - | 67.1 [67.0-67.1] |
| Mac mini, E-core at 0.91 GHz | 16 bytes | 24.7\* [24.7-27.9] | 13.9\* [13.9-14.0] | - | 13.9 [13.8-13.9] |

*Table 1. Read bandwidth of one core in GB/s: median and range of three runs. An asterisk marks
rows that the program called unresolved in at least one run. For the Ryzens it was every run.*

Read bandwidth falls at nearly every level. From L1 to main memory it drops by a factor of 9 on the
i7's performance core, 6 to 7 on its efficiency core and the Ryzens, and 5 on the Jetson. The drop is
smaller on the VENTUNO Q, 3.4 and 2.0 for its two kinds of core, and on the Mac mini, 2.4. The Mac
mini's performance core reads main memory faster than any other core here, at 67 GB/s.

### Effect of the read loop

![L1 read bandwidth against the number of independent vector sums; it levels off after four sums on most cores, and later on the Mac mini](../img/studies/read-chains.svg)

*Figure 2. The same L1 buffer read with different numbers of independent sums.*

| Core | 1 sum | 2 | 4 | 8 | 12 |
|---|---|---|---|---|---|
| i7, P-core | 78.2 | 155 | 303 | 306 | 313 |
| i7, E-core | 39.9 | 78.4 | 116 | 121 | 116 |
| Ryzen 7 | 103 | 206 | 288 | 287 | 286 |
| Ryzen 9 | 110 | 219 | 305 | 304 | 307 |
| Jetson | 10.7 | 21.5 | 41.1 | 42.9 | 42.8 |
| VENTUNO Q, Cortex-A78C | 18.8 | 37.5 | 69.0 | 75.0 | 75.0 |
| VENTUNO Q, Cortex-A55 | 5.12 | 7.68 | 9.44 | 9.82 | 9.96 |
| Mac mini, P-core | 18.7 | 37.3 | 74.2 | 143 | 158 |
| Mac mini, E-core at 0.91 GHz | 4.85 | 9.70 | 19.2 | 25.7 | 26.6 |

*Table 2. L1 read bandwidth in GB/s by number of vector sums, from `read_chains`. Medians of three
runs.*

Up to two sums, the speed doubles with the number of sums on every core but the Cortex-A55: the
adder is the limit. From four sums on most cores have little more to gain, so the figure describes
the core's path to L1. The Mac mini's performance core needs more: its speed doubles up to four
sums, nearly doubles again at eight, and still gains 10% at twelve. With twelve sums, Table 1 is
within 8% of Table 2 on every core.

### Writing and copying

| Core | Loop | L1 | L2 | L3 | Main memory |
|---|---|---|---|---|---|
| i7, P-core | write | 319 | 80.1 | 49.2 | 18.8 |
| i7, P-core | copy | 426\* | 97.5 | 50.8\* | 26.3 |
| i7, E-core | write | 89.7\* | 34.2 | 26.7 | 14.1 |
| i7, E-core | copy | 150 | 56.3 | 26.7 | 21.6 |
| Ryzen 7 | write | 155 | 153 | 129 | 33.3 |
| Ryzen 7 | copy | 275 | 135 | 80.5\* | 33.7 |
| Ryzen 9 | write | 163 | 157 | 136 | 32.7 |
| Ryzen 9 | copy | 293 | 137 | 70.7 | 31.6 |
| Jetson | write | 42.3 | 42.4 | 24.5 | 19.4 |
| Jetson | copy | 41.5 | 32.9 | 21.9 | 13.2 |
| VENTUNO Q, Cortex-A78C | write | 74.4 | 73.4 | 42.4 | 34.4 |
| VENTUNO Q, Cortex-A78C | copy | 132 | 71.9 | 36.9 | 26.0 |
| VENTUNO Q, Cortex-A55 | write | 25.8 | 26.0 | 26.0 | 23.7 |
| VENTUNO Q, Cortex-A55 | copy | 17.5 | 17.4 | 15.1 | 7.74 |
| Mac mini, P-core | write | 112 | 69.3 | - | 40.1 |
| Mac mini, P-core | copy | 208 | 136 | - | 85.8 |
| Mac mini, E-core at 0.91 GHz | write | 14.6\* | 13.4\* | - | 12.2 |
| Mac mini, E-core at 0.91 GHz | copy | 28.9 | 22.8\* | - | 22.8 |

*Table 3. Write and copy bandwidth of one core in GB/s. Medians of three runs. An asterisk marks
rows that the program called unresolved in at least one run.*

The i7 writes to L1 as fast as it reads, and loses three quarters of that at L2. The Ryzens write
at a little over half their L1 read speed, but keep it through L2 and most of it through L3.

The Arm Cortex cores, in the Jetson and the VENTUNO Q, write to main memory faster than they read it:
2.1 times on the Jetson, 1.6 times on the Cortex-A78C and 4.7 times on the Cortex-A55. On the other
machines one core reads main memory faster than it writes.

### All cores together

| Machine | Loop | L1 | L2 | L3 | Main memory |
|---|---|---|---|---|---|
| i7, 8 cores | read | 2210, 7.1x | 1530, 7.5x | 411, 4.3x of 5 | 81.4, 2.4x |
| i7, 8 cores | write | 2370, 7.4x | 604, 7.5x | 240, 4.9x of 5 | 49.4, 2.6x |
| Ryzen 7, 8 cores | read | 1840, 6.8x | 1030, 6.7x | 500, 3.9x of 4 | 52.7, 1.2x |
| Ryzen 7, 8 cores | write | 997, 6.4x | 981, 6.4x | 499, 3.9x of 4 | 25.2, 0.8x |
| Ryzen 9, 8 cores | read | 1920, 6.7x | 973, 6.1x | 516, 3.8x of 4 | 55.3, 1.4x |
| Ryzen 9, 8 cores | write | 1110, 6.8x | 974, 6.2x | 467, 3.4x of 4 | 26.4, 0.8x |
| Jetson, 6 cores | read | 247, 5.9x | 164, 5.9x | 34.0, 1.8x of 2 | 28.4, 3.1x |
| Jetson, 6 cores | write | 251, 5.9x | 250, 5.9x | 52.7, 2.1x of 2 | 38.5, 2.0x |
| VENTUNO Q, 4 Cortex-A78C | read | 267, 3.6x | 136, 2.8x | 48.3, 1.7x of 2 | 26.2, 1.2x |
| VENTUNO Q, 4 Cortex-A78C | write | 207, 2.8x | 206, 2.8x | 84.1, 2.0x of 2 | 36.7, 1.1x |
| VENTUNO Q, 4 Cortex-A55 | read | 29.3, 3.0x | 29.2, 3.0x | 13.0, 1.8x of 2 | 5.78, 1.2x |
| VENTUNO Q, 4 Cortex-A55 | write | 88.5, 3.4x | 66.3, 2.5x | 37.3, 1.4x of 2 | 22.5, 0.9x |
| VENTUNO Q, all 8 cores | read | - | - | - | 30.3, 1.4x |
| VENTUNO Q, all 8 cores | write | - | - | - | 35.5, 1.0x |
| Mac mini, 4 P-cores | read | 546, 3.5x | 312, 3.4x | - | 66.5, 1.0x |
| Mac mini, 4 P-cores | write | 408, 3.6x | 234, 3.4x | - | 41.3, 1.0x |
| Mac mini, all 8 cores | read | - | - | - | 66.1, 1.0x |
| Mac mini, all 8 cores | write | - | - | - | 41.0, 1.0x |

*Table 4. Bandwidth in GB/s with one thread per core, and the gain over one core. L3 was measured
with fewer threads, as "of 5" shows. For all eight cores of the VENTUNO Q and the Mac mini only main
memory is given, compared with one of the faster cores, since their caches differ. Medians of three runs; the ranges are in the data file.*

The private caches add up, as expected. So does the L3, up to the number of threads that could be
tested. Main memory does not.

Two channels of DDR5-5600 can carry 89.6 GB/s. The i7 reads at 91% of that, the Ryzen 7 at 59%
and the Ryzen 9 at 62%. The Mac mini's memory is specified at 100 GB/s, and one core
reaches 67% of that. On both Ryzens, eight cores write to main memory more slowly than one
does, in every run.

## Conclusions

1. **Main memory is the level to avoid,** most of all on the PCs and the Jetson. There one core reads
   L3 two to three times as fast as main memory, and L1 five to nine times as fast. On the VENTUNO Q
   and the Mac mini, L1 is two to four times as fast.
2. **On four of the six machines, more cores add little memory bandwidth.** On the Ryzens, eight read
   1.2 to 1.4 times as fast as one, and write at 0.8 times its speed. On the VENTUNO Q eight read 1.4
   times as fast and write no faster. On the Mac mini one core already gets all there is. The i7 gains
   about 2.5 times for both, and the Jetson two to three times.
3. **The caches do scale.** Work that fits in L1 or L2 gains nearly the full number of cores on the
   PCs, the Jetson and the Mac mini, and about three times with four cores on the VENTUNO Q,
   which is the reason for blocking it ([Study 5](cache-blocking.md)).
4. **A bandwidth figure describes the loop as well as the memory.** The same L1 gave 78 or 313
   GB/s on the i7, depending on the number of sums.

## Limitations

- **The Ryzens ran under WSL2,** where two virtual processors can share one physical core. That may
  be why their caches gain 6.1 to 6.8 times with eight threads and not 8.
- **Memory needs time to reach full speed on the Ryzens.** In a separate test their first 8 ms or so
  of reading ran at about 31 GB/s before rising to 40 or more. Some samples of the one-core memory
  reads fall in that period, so the program calls them unresolved.
- **The VENTUNO Q's Cortex-A78C cores are not equal.** Two run at 2.35 GHz, and the one-core figures are
  from one of them. Another measured 2.10 GHz. This explains part of the gain below 4.
- **Twelve sums may not be enough for the Mac mini's performance core,** since it still gained from eight
  to twelve. Its L1 may be faster than shown.
- **The Mac mini's threads were not pinned,** so which cores the four threads used is macOS's choice.
- **L3 was not tested with all cores,** for the reason given under Method.
- The copy loop may be replaced by the C library's `memcpy`, which picks its instructions
  at run time. Copy can therefore exceed what the read and write loops reach.
- Why the Ryzens write to main memory more slowly with eight cores than with one is not known.

## References

1. J. D. McCalpin, "Memory bandwidth and machine balance in current high performance
   computers," *IEEE TCCA Newsletter*, December 1995.
   [virginia.edu](https://www.cs.virginia.edu/~mccalpin/papers/balance/index.html)

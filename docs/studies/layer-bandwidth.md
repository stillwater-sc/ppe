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
and two on the Jetson.

```bash
taskset -c 4 ./build-release/applications/app_layer_bandwidth --threads 1 --no-storage
taskset -c 0,2,4,6,8,10,12,14 \
  ./build-release/applications/app_layer_bandwidth --threads 8 --no-storage
taskset -c 0,2,4,6,8 ./build-release/applications/app_layer_bandwidth --threads 5 --no-storage
g++ -O3 -march=native -std=c++20 -o read_chains docs/studies/read_chains.cpp
taskset -c 4 ./read_chains 24 640 12800 102400
```

The second command uses one thread per core: the eight performance cores on the i7. The
Jetson ran six threads on its six cores. `app_layer_bandwidth` ran on January 1, 2027, with the
loops from [#62](https://github.com/stillwater-sc/ppe/issues/62), and `read_chains` the day before.

## Results

![Read bandwidth of one core for L1, L2, L3 and main memory on five cores](../img/studies/layer-bandwidth.svg)

*Figure 1. Read bandwidth of one core. Bars are medians of three runs, and the thin lines show the
range.*

| Core | Vector | L1 | L2 | L3 | Main memory |
|---|---|---|---|---|---|
| i7, P-core | 32 bytes | 313\* [233-313] | 204 [190-210] | 95.1 [95.1-97.6] | 33.4 [33.0-33.7] |
| i7, E-core | 32 bytes | 117\* [117-117] | 91.9 [91.8-91.9] | 43.1 [42.3-43.3] | 19.4 [19.4-19.4] |
| Ryzen 7 | 64 bytes | 271 [269-271] | 154 [153-154] | 129 [129-130] | 43.1\* [43.0-43.2] |
| Ryzen 9 | 64 bytes | 287 [286-290] | 160 [134-162] | 136 [135-137] | 38.9\* [38.5-39.3] |
| Jetson | 16 bytes | 41.9 [41.8-41.9] | 28.0 [28.0-28.0] | 18.8 [18.7-18.8] | 9.11 [9.11-9.12] |

*Table 1. Read bandwidth of one core in GB/s: median and range of three runs. An asterisk marks
rows that the program called unresolved in at least one run. For the Ryzens it was every run.*

Read bandwidth falls at every level. From L1 to main memory it drops by a factor of 9 on the i7's
performance core, 6 to 7 on its efficiency core and the Ryzens, and 5 on the Jetson.

### Effect of the read loop

![L1 read bandwidth against the number of independent vector sums; it rises up to four sums and then levels off](../img/studies/read-chains.svg)

*Figure 2. The same L1 buffer read with different numbers of independent sums.*

| Core | 1 sum | 2 | 4 | 8 | 12 |
|---|---|---|---|---|---|
| i7, P-core | 78.2 | 155 | 303 | 306 | 313 |
| i7, E-core | 39.9 | 78.4 | 116 | 121 | 116 |
| Ryzen 7 | 103 | 206 | 288 | 287 | 286 |
| Ryzen 9 | 110 | 219 | 305 | 304 | 307 |
| Jetson | 10.7 | 21.5 | 41.1 | 42.9 | 42.8 |

*Table 2. L1 read bandwidth in GB/s by number of vector sums, from `read_chains`. Medians of three
runs.*

Up to two sums, the speed doubles with the number of sums: the adder is the limit. From four
sums on there is little more to gain, so the figure describes the core's path to L1. With twelve
sums, Table 1 is within 8% of Table 2 on every core.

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

*Table 3. Write and copy bandwidth of one core in GB/s. Medians of three runs. An asterisk marks
rows that the program called unresolved in at least one run.*

The i7 writes to L1 as fast as it reads, and loses three quarters of that at L2. The Ryzens write
at a little over half their L1 read speed, but keep it through L2 and most of it through L3.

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

*Table 4. Bandwidth in GB/s with one thread per core, and the gain over one core. L3 was measured
with fewer threads, as "of 5" shows. Medians of three runs; the ranges are in the data file.*

The private caches add up, as expected. So does the L3, up to the number of threads that could be
tested. Main memory does not.

Two channels of DDR5-5600 can carry 89.6 GB/s. The i7 reads at 91% of that, the Ryzen 7 at 59%
and the Ryzen 9 at 62%. On both Ryzens, eight cores write to main memory more slowly than one
does, in every run.

## Conclusions

1. **Main memory is the level to avoid.** One core reads L3 two to three times as fast as main
   memory, and L1 five to nine times as fast.
2. **On the Ryzens, more cores add little memory bandwidth.** Eight read 1.2 to 1.4 times as fast as
   one, and write at 0.8 times its speed. The i7 gains about 2.5 times for both, and the Jetson two to
   three times.
3. **The caches do scale.** Work that fits in L1 or L2 gains nearly the full number of cores,
   which is the reason for blocking it ([Study 5](cache-blocking.md)).
4. **A bandwidth figure describes the loop as well as the memory.** The same L1 gave 78 or 313
   GB/s on the i7, depending on the number of sums.

## Limitations

- **The Ryzens ran under WSL2,** where two virtual processors can share one physical core. That may
  be why their caches gain 6.1 to 6.8 times with eight threads and not 8.
- **Memory needs time to reach full speed on the Ryzens.** In a separate test their first 8 ms or so
  of reading ran at about 31 GB/s before rising to 40 or more. Some samples of the one-core memory
  reads fall in that period, so the program calls them unresolved.
- **L3 was not tested with all cores,** for the reason given under Method.
- The copy loop may be replaced by the C library's `memcpy`, which picks its instructions
  at run time. Copy can therefore exceed what the read and write loops reach.
- Why the Ryzens write to main memory more slowly with eight cores than with one is not known.

## References

1. J. D. McCalpin, "Memory bandwidth and machine balance in current high performance
   computers," *IEEE TCCA Newsletter*, December 1995.
   [virginia.edu](https://www.cs.virginia.edu/~mccalpin/papers/balance/index.html)

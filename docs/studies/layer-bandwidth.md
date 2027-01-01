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

- Each timed sample repeats the loop until it has moved 256 MiB, and each row is the median of
  nine samples. One pass over an L1-sized buffer takes less than a microsecond, too short to time.
- Write and copy count the bytes the program moved, as STREAM does [1]. The hardware may
  move more: a cache that fetches a line before writing to it reads what the program only
  writes.
- With several threads, each has its own buffer and runs for at least 50 ms. The result is the sum
  of their rates, each taken from a common start and while all the others run.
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
| i7, P-core | 32 bytes | 313 [277-313] | 210 [176-210] | 95.2 [93.3-97.0] | 33.4 [32.3-33.9] |
| i7, E-core | 32 bytes | 117 [117-117] | 91.9 [91.8-92.0] | 43.3 [43.1-43.4] | 19.4 [19.3-19.4] |
| Ryzen 7 | 64 bytes | 271 [266-272] | 151 [146-154] | 130 [129-130] | 39.0\* [38.1-39.8] |
| Ryzen 9 | 64 bytes | 284 [280-286] | 161 [160-164] | 136 [132-137] | 40.1\* [38.6-41.0] |
| Jetson | 16 bytes | 41.9 [41.9-41.9] | 28.0 [26.5-28.0] | 18.7 [18.5-19.8] | 9.14 [9.12-9.14] |

*Table 1. Read bandwidth of one core in GB/s: median and range of three runs. An asterisk marks
rows that the program called unresolved in every run.*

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
| i7, P-core | write | 318 | 80.3 | 49.0 | 18.7 |
| i7, P-core | copy | 422 | 95.7 | 50.6 | 26.3 |
| i7, E-core | write | 87.7\* | 34.1 | 26.8 | 14.1 |
| i7, E-core | copy | 151 | 54.8 | 26.7 | 21.6 |
| Ryzen 7 | write | 154 | 153 | 129\* | 31.5 |
| Ryzen 7 | copy | 280 | 130 | 68.3 | 31.5 |
| Ryzen 9 | write | 163 | 157 | 134 | 33.0 |
| Ryzen 9 | copy | 294 | 137 | 70.7 | 31.0 |
| Jetson | write | 42.4 | 42.5 | 24.5 | 19.4 |
| Jetson | copy | 41.4 | 33.2 | 20.0 | 13.2 |

*Table 3. Write and copy bandwidth of one core in GB/s. Medians of three runs. An asterisk marks
rows that the program called unresolved in at least one run.*

The i7 writes to L1 as fast as it reads, and loses three quarters of that at L2. The Ryzens write
at a little over half their L1 read speed, but keep it through L2 and most of it through L3.

### All cores together

| Machine | Loop | L1 | L2 | L3 | Main memory |
|---|---|---|---|---|---|
| i7, 8 cores | read | 2400, 7.7x | 1530, 7.3x | 427, 4.5x of 5 | 82.2, 2.5x |
| i7, 8 cores | write | 2400, 7.5x | 603, 7.5x | 241, 4.9x of 5 | 49.6, 2.6x |
| Ryzen 7, 8 cores | read | 1730, 6.4x | 941, 6.2x | 510, 3.9x of 4 | 56.6, 1.5x |
| Ryzen 7, 8 cores | write | 1060, 6.9x | 976, 6.4x | 504, 3.9x of 4 | 25.5, 0.8x |
| Ryzen 9, 8 cores | read | 1940, 6.8x | 1040, 6.5x | 412, 3.0x of 4 | 59.1, 1.5x |
| Ryzen 9, 8 cores | write | 1120, 6.8x | 1000, 6.4x | 485, 3.6x of 4 | 26.7, 0.8x |
| Jetson, 6 cores | read | 251, 6.0x | 166, 5.9x | 33.5, 1.8x of 2 | 28.6, 3.1x |
| Jetson, 6 cores | write | 254, 6.0x | 254, 6.0x | 50.7, 2.1x of 2 | 38.7, 2.0x |

*Table 4. Bandwidth in GB/s with one thread per core, and the gain over one core. L3 was measured
with fewer threads, as "of 5" shows. Medians of three runs; the ranges are in the data file.*

The private caches add up, as expected. So does the L3, up to the number of threads that could be
tested. Main memory does not.

Two channels of DDR5-5600 can carry 89.6 GB/s. The i7 reads at 92% of that, the Ryzen 7 at 63%
and the Ryzen 9 at 66%. On both Ryzens, eight cores write to main memory more slowly than one
does, in every run.

## Conclusions

1. **Main memory is the level to avoid.** One core reads L3 two to three times as fast as main
   memory, and L1 five to nine times as fast.
2. **On the Ryzens, more cores add little memory bandwidth.** Eight read 1.5 times as fast as one,
   and write at 0.8 times its speed. The i7 gains about 2.5 times for both, and the Jetson two to
   three times.
3. **The caches do scale.** Work that fits in L1 or L2 gains nearly the full number of cores,
   which is the reason for blocking it ([Study 5](cache-blocking.md)).
4. **A bandwidth figure describes the loop as well as the memory.** The same L1 gave 78 or 313
   GB/s on the i7, depending on the number of sums.

## Limitations

- **The Ryzens ran under WSL2,** where two virtual processors can share one physical core. That may
  be why their caches gain 6.2 to 6.9 times with eight threads and not 8.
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

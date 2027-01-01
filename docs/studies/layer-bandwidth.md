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

- Each timed sample repeats the loop until it has moved 64 MiB. One pass over an L1-sized
  buffer takes less than a microsecond, too short to time.
- Write and copy count the bytes the program moved, as STREAM does [1]. The hardware may
  move more: a cache that fetches a line before writing to it reads what the program only
  writes.
- With several threads, each has its own buffer. In a shared level the buffer is divided
  among them. One clock runs from the common start until the last thread ends.
- The program marks a row as unresolved when its samples spread by more than 20%.

**The read loop needs care.** A processor can start several additions per cycle, but each sum has
to wait for its previous addition to finish. With too few independent sums, the loop measures the
adder and not the cache. The read loop of `app_layer_bandwidth` keeps eight sums, which the
compiler may pack into one or two vector registers, or not pack at all. One-core reads were
therefore measured with a second program, `read_chains`, which uses explicit vectors and 1, 2, 4,
8 or 12 independent vector sums. Its buffers have the same sizes as those of
`app_layer_bandwidth`, and start on a cache line.

```bash
g++ -O3 -march=native -std=c++20 -o read_chains docs/studies/read_chains.cpp
taskset -c 4 ./read_chains 24 640 12800 102400
taskset -c 4 ./build-release/applications/app_layer_bandwidth --threads 1 --no-storage
taskset -c 0,2,4,6,8,10,12,14 \
  ./build-release/applications/app_layer_bandwidth --threads 8 --no-storage
```

The last command uses one thread per core: the eight performance cores on the i7. The
Jetson ran six threads on its six cores.

## Results

![Read bandwidth of one core for L1, L2, L3 and main memory on five cores](../img/studies/layer-bandwidth.svg)

*Figure 1. Read bandwidth of one core with eight vector sums. Bars are medians of three runs, and
the thin lines show the range.*

| Core | Vector | L1 | L2 | L3 | Main memory |
|---|---|---|---|---|---|
| i7, P-core | 32 bytes | 306 [300-313] | 200 [192-200] | 87.2 [87.0-87.3] | 31.2 [31.0-31.6] |
| i7, E-core | 32 bytes | 121 [121-121] | 99.0 [98.6-99.1] | 42.5 [42.0-42.9] | 19.7 [19.7-19.8] |
| Ryzen 7 | 64 bytes | 287 [278-290] | 155 [155-155] | 130 [113-131] | 43.1 [43.0-43.6] |
| Ryzen 9 | 64 bytes | 304 [297-306] | 163 [148-164] | 137 [137-137] | 44.3 [44.0-45.2] |
| Jetson | 16 bytes | 42.9 [42.9-42.9] | 28.0 [28.0-28.0] | 19.9 [18.7-19.9] | 9.22 [9.19-9.23] |

*Table 1. Read bandwidth of one core in GB/s with eight vector sums: median and range of three
runs.*

Read bandwidth falls at every level. From L1 to main memory it drops by a factor of 6 to 7 on
the Ryzens and the i7's efficiency core, 10 on the i7's performance core, and 5 on the Jetson.

### Effect of the read loop

![L1 read bandwidth against the number of independent vector sums; it rises up to four sums and then levels off](../img/studies/read-chains.svg)

*Figure 2. The same L1 buffer read with different numbers of independent sums.*

| Core | 1 sum | 2 | 4 | 8 | 12 | Loop of `app_layer_bandwidth` |
|---|---|---|---|---|---|---|
| i7, P-core | 78.2 | 155 | 303 | 306 | 313 | 79.1 |
| i7, E-core | 39.9 | 78.4 | 116 | 121 | 116 | 58.4 |
| Ryzen 7 | 103 | 206 | 288 | 287 | 286 | 116 |
| Ryzen 9 | 110 | 219 | 305 | 304 | 307 | 120 |
| Jetson | 10.7 | 21.5 | 41.1 | 42.9 | 42.8 | 38.3 |

*Table 2. L1 read bandwidth in GB/s by number of vector sums, and the figure that
`app_layer_bandwidth` reports for the same buffer. Medians of three runs.*

Up to two sums, the speed doubles with the number of sums: the adder is the limit. From four
sums on there is little more to gain, so the figure describes the core's path to L1.

`app_layer_bandwidth` reports 26% to 48% of that on the PCs. On the i7 the cause is visible in
the machine code: GCC 15.2 compiled its one-thread read loop to scalar additions, two 8-byte
loads per cycle. On the Jetson, whose vectors are only 16 bytes wide, eight sums fill four
registers and the loop comes within 11% of the best.

### Writing and copying

| Core | Loop | L1 | L2 | L3 | Main memory |
|---|---|---|---|---|---|
| i7, P-core | write | 132 | 72.2\* | 56.8\* | 17.2 |
| i7, P-core | copy | 344 | 83.9 | 49.5 | 26.4 |
| i7, E-core | write | 51.6 | 53.7 | 34.3 | 7.09 |
| i7, E-core | copy | 152 | 55.5 | 26.7 | 21.4 |
| Ryzen 7 | write | 79.4 | 73.7\* | 63.7 | 19.3 |
| Ryzen 7 | copy | 287 | 135 | 63.8 | 29.8 |
| Ryzen 9 | write | 81.1 | 63.0\* | 46.4 | 10.1 |
| Ryzen 9 | copy | 288 | 134 | 70.7 | 32.1 |
| Jetson | write | 10.7 | 10.4 | 10.6 | 8.04 |
| Jetson | copy | 42.4 | 33.0 | 20.9 | 13.2 |

*Table 3. Write and copy bandwidth of one core in GB/s, from `app_layer_bandwidth`. Medians of
three runs. An asterisk marks rows that the program called unresolved in at least one run.*

The two Ryzens differ by almost a factor of two in writing to main memory with one core: 19.3
against 10.1 GB/s, in every run.

### All cores together

| Machine | Threads | Read | Read, gain over one core | Write | Write, gain over one core |
|---|---|---|---|---|---|
| i7 | 8 | 81.7 [79.0-83.0] | 2.6x | 49.5 [49.4-49.5] | 2.9x |
| Ryzen 7 | 8 | 56.7 [45.0-57.2] | 1.3x | 26.7 [26.6-27.7] | 1.4x |
| Ryzen 9 | 8 | 47.0 [45.2-50.7] | 1.1x | 27.1 [27.1-27.5] | 2.7x |
| Jetson | 6 | 21.4 [20.7-21.4] | 2.3x | 28.8 [28.7-28.8] | 3.6x |

*Table 4. Main-memory bandwidth in GB/s with one thread per core: median and range of three runs,
and the gain over one core. The one-core figures are those of Tables 1 and 3.*

Two channels of DDR5-5600 can carry 89.6 GB/s. The i7 reads at 91% of that, the Ryzen 7 at 63%
and the Ryzen 9 at 52%. The ranges of the two Ryzens overlap. With all cores writing, the
difference between them disappears.

## Conclusions

1. **Main memory is the level to avoid.** One core reads L3 two to three times as fast as main
   memory, and L1 five to ten times as fast.
2. **On the Ryzens, one core reads main memory almost as fast as eight.** All cores together gain
   only 1.1 to 1.3 times, so adding threads to a loop that reads main memory is not worth much
   there. The i7 gains 2.6 times.
3. **A bandwidth figure describes the loop as well as the memory.** The same L1 gave 78 or 313
   GB/s on the i7, depending on the number of sums. The read rows of `app_layer_bandwidth` for L1,
   L2 and L3 should not be used as cache bandwidths on x86 until its loop is changed.

## Limitations

- **No cache figures for all cores together.** Those of L1 and L2 vary too much between runs,
  because the timed window is short and includes starting and joining the threads. Those of L3 are
  not L3 figures on every machine: divided among the threads, each buffer is no larger than a
  core's private L2 on the Ryzens (1 MiB) and the Jetson (171 KiB).
- The write loop has not been checked the way the read loop was. On the Jetson it gives the same
  10.5 GB/s in every cache, which suggests that the loop is the limit there.
- The copy loop may be replaced by the C library's `memcpy`, which picks its instructions
  at run time. Copy can therefore exceed what the read loop reaches.
- The cause of the slow main-memory writes on the Ryzen 9 is unknown. The memory modules'
  specified speed is the same as in the Ryzen 7.

## References

1. J. D. McCalpin, "Memory bandwidth and machine balance in current high performance
   computers," *IEEE TCCA Newsletter*, December 1995.
   [virginia.edu](https://www.cs.virginia.edu/~mccalpin/papers/balance/index.html)

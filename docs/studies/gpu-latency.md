# Hiding memory latency on a GPU

**Program:** [`jetson_simt.cu`](https://github.com/stillwater-sc/ppe/blob/main/docs/studies/jetson_simt.cu)

## Goal

Find out what hides the latency of main memory on the GPU of the Jetson Orin Nano, and what that leaves for
blocking to do.

On one CPU core of the same board, a matrix product whose data come from main memory runs at full speed, as long
as it [reads them in order](cache-blocking.md#why-the-jetson-is-fast-without-blocking). With the reads shuffled it is 5.5
times slower. This study asks the same question about the GPU.

## Hypothesis

A GPU core (an SM) runs threads in groups of 32, called warps, and switches to another warp when one waits for memory. This
way of working is called SIMT, for single instruction, multiple threads. If it hides the latency,

1. the amount of data read grows with the number of warps, while each read takes as long as before, and
2. the order of the reads hardly matters.

## Method

The GPU has 8 SMs, each with room for 48 warps, and a 2 MiB L2 cache. The number of warps per SM is the variable. There are
three tests:

- **`stream`**: each warp reads 128 bytes at a time, one 32-bit number per thread, and does a number of FMAs on each. The pieces come in
  order or shuffled. Both orders are calculated by the same instructions, so only the addresses differ. A third version
  does the same arithmetic without reading.
- **`chase`**: each read gives the address of the next, at random in 64 MiB. This measures the time of one read.
- **`ramp`**: the heaviest stream runs on and on, after 1.5 s of rest.

Each case is the median of seven runs, taken in a new random order every round. The GPU's clock was 918 MHz in all
of them.

**The memory has to be brought up to speed first.** From rest, the GPU read 31 GB/s at first, then 66 to 73, and 93 after 0.1 to 0.8 s of
heavy use. The steps fit the clocks that the board's power modes name for its memory, 2133 and 3199 MHz. Reading the memory's clock
takes administrator rights, so this was not confirmed. The program therefore runs the heaviest stream
before every case until it reaches its highest speed, and once after it as a check.

```bash
nvcc -O3 -std=c++17 -o jetson_simt docs/studies/jetson_simt.cu
./jetson_simt > jetson-simt.csv
```

## Results

![Read speed against warps per SM, and speed relative to the same arithmetic without reads](../img/studies/jetson-simt.svg)

*Figure 1. Left: GB/s read from a 32 MiB buffer. Right: speed divided by that of the same arithmetic without reading. Medians of seven
runs. The ranges are smaller than the markers.*

| Warps per SM | In order | Shuffled | One random read, one per warp | One random read, one per thread |
|---|---|---|---|---|
| 1 | 1.33 GB/s | 1.26 GB/s | 699 ns | 848 ns |
| 4 | 5.38 GB/s | 5.06 GB/s | 694 ns | 1.12 us |
| 8 | 10.8 GB/s | 10.1 GB/s | 692 ns | 2.23 us |
| 32 | 43.0 GB/s | 39.4 GB/s | 694 ns | 8.89 us |
| 48 | 62.3 GB/s | 58.2 GB/s | 697 ns | 13.3 us |

*Table 1. In order and shuffled: a 32 MiB buffer, 3 FMAs per number, one read at a time per thread. The last two columns are from
`chase`, where the 32 threads of a warp follow one chain together or one each.*

**The threads hide the latency.** As long as a warp reads one place at a time, a read takes about 700 ns, however many
warps there are. With 48 times as many warps, the GPU reads 47 times as much.

**They do so until the memory is full.** When every thread reads a place of its own, 4 warps per SM already reach the most that the memory
takes, 0.92 billion such reads per second. More warps then only wait longer: 13 us for a read with 48.

**The order hardly matters.** Shuffling costs at most 9% in main memory, and there is no sign that reads in order are
prefetched. A single warp per SM, which has nothing to hide its waiting, is as slow in order as shuffled.

**Warps that read whole pieces need several at a time to fill the memory.** With four requested at once, the GPU reaches 92.7 GB/s, and
16 more warps than 32 add nothing. That is 91% of the 102 GB/s that the 3199 MHz would allow.

**Whether the arithmetic runs at full speed depends on how much there is per byte:**

| Operations per byte | 1 warp per SM | 48 warps per SM | Speed with 48 |
|---|---|---|---|
| 1.5 | 5% | 16% | 94 GFLOP/s |
| 1.5, four reads at a time | 12% | 22% | 139 GFLOP/s |
| 12 | 15% | 45% | 661 GFLOP/s |
| 48 | 38% | 77% | 1335 GFLOP/s |

*Table 2. Reads in order. The percentages compare with the same arithmetic without reading.*

## Conclusions

1. **The hypothesis holds on this GPU, up to the limit of its memory.** Many threads hide the latency, and neither caches nor the order of the reads are needed for it.
2. **What is left is bandwidth.** The GPU does up to 1742 GFLOP/s in 32-bit arithmetic and reads 93 GB/s, so a
   kernel needs about 19 operations per byte to keep it busy. The CPU core needs about 1.1 (its 10.6 GFLOP/s against 9.7 GB/s).
3. **So blocking should matter more on the GPU than on the CPU core**, to save bandwidth and not to hide latency. The matrix product of the
   blocking study does 1.5 operations per byte when its copy comes from main memory. That is enough for the CPU core and far too little
   for the GPU. This is a prediction: no matrix product was run on the GPU.
4. **Warm up the memory before measuring this board.** Short runs after a rest see two thirds of its speed or less.

## Limitations

- One GPU, 32-bit arithmetic, and reads only.
- When the data fit in L2 (1 MiB), shuffling costs 10% to 47%. Why was not investigated.
- Which part of the memory system limits random reads to 0.92 billion per second is not known.
- The desktop of the board ran on the same GPU, but was idle.

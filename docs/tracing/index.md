# Tracing

The fourth stage of the pipeline: **detect → model → measure → trace →
visualize.** Traces are the event stream that studies annotate themselves with
and that schedule and occupancy views are drawn from.

`include/ppe/trace.hpp` is a header-only span recorder. Any PPE executable can
emit a trace; `memory_hierarchy --trace PATH` is wired up today.

```bash
taskset -c 4 ./build-release/applications/app_memory_hierarchy \
    --max-mib 64 --threads 8 --trace sweep.json
```

The output is [Chrome Trace Event Format](https://docs.google.com/document/d/1CvAClvFfyA5R-PhYUmn5OOQtYMH4h6I0nSsKchNAySU),
which Perfetto UI, `chrome://tracing` and speedscope all read. PPE ships no
viewer because it does not need to: open `sweep.json` at
[ui.perfetto.dev](https://ui.perfetto.dev) and the sweep's spans appear on one
lane per thread.

## A tracer that perturbs what it measures is worse than none

The perturbation is invisible in the output, so four properties are structural
rather than nice-to-have. Each costs something.

**No allocation on the hot path.** Buffers are reserved when a thread first
records. An allocation inside a span puts the allocator inside the measurement,
and a page fault inside a microsecond-scale span dominates it entirely.

**No locks on the hot path.** Each thread owns its buffer. The registry mutex is
taken when a thread first registers and again at export, never per event. A
shared buffer would serialize exactly the threads whose concurrency is under
study — the same error as a serialized server in a connection sweep.

**No string copying.** Names are `const char*` with static storage. Copying per
event would allocate; interning would hash. The one way to misuse the API is
passing a pointer to a temporary, so it is spelled out: **names must outlive the
recorder.**

**Bounded, with drops counted and reported.** Capacity is fixed. When a buffer
fills, events are dropped, the drop is counted, and both the export and the
trace file itself say so. A trace with silent gaps produces a schedule animation
with invisible holes — a picture that lies, and the viewer cannot tell.

## Measured overhead

On an i7-12700K P-core, 2M spans, `-O2`:

| | ns per span |
|---|---|
| disabled | 0.2 |
| enabled | 32.3 |

The enabled cost is dominated by two `steady_clock` reads, which is the floor
for any wall-clock span. **Spans should wrap work measured in microseconds, not
nanoseconds**: a span around a 100 ns operation is measuring the tracer.

The disabled figure is the more interesting one. An earlier version read the
clock unconditionally, on the reasoning that a branch was no cheaper than a
timestamp and identical code shapes were worth something. Measured, that cost
**29.6 ns per span with tracing off** — so merely instrumenting a function
perturbed it by ~30 ns whether or not anyone was tracing, which is most of the
way to the overhead the design exists to avoid. Latching the enabled flag at
construction took it to 0.2 ns, which is the compiler deleting the span
entirely.

These numbers live in documentation rather than in a test because they are
properties of the runner; asserting them on shared CI hardware would be a flake
generator. `tests/trace.cpp` asserts the bookkeeping instead — retention, drop
accounting, per-thread lanes, nesting, and that the drop count reaches the file —
which has right answers everywhere.

## Provenance travels inside the trace

The `otherData` block carries commit, dirty flag, compiler, build ISA, device
and timestamp. A trace that cannot be attributed to a build and a machine is a
picture, not evidence — the same rule the result CSVs follow.

## A bug worth recording

The per-thread buffer lookup was first keyed on the recorder's `this` pointer. A
recorder is often a local, and a second one constructed after the first is
destroyed routinely lands on the same address — so the cache matched the dead
recorder and returned a pointer into its freed buffer. A use-after-free, which
presented as the new recorder silently recording nothing, since events landed in
memory nobody read.

`tests/trace.cpp` constructs several recorders in sequence and caught it on the
first run. The fix keys the cache on a never-reused instance id.

## Sampling profiler

**To record and view a profile, see [Profiling with speedscope](../tools/profiling.md).**
This section explains how the sampler works and where it can mislead.

`include/ppe/probe/sampler.hpp`. The counter backend answers *how many cycles*;
this answers *where they went*. `perf_event` delivers a sample every N cycles
carrying the instruction pointer and the call stack that led to it.

Spans answer questions about code someone suspected; sampling answers questions
about code nobody thought to mark, and sees leaf functions, library calls and the
compiler's own choices.

```
$ app_memory_hierarchy --min-kib 8 --max-mib 4 --no-threads --profile
Profile: 203 samples, 98% symbolized
   self   total  site
  96.6%   97.0%  ppe::probe::chase_latency_ns(unsigned long, unsigned long, unsigned long)
   2.0%    2.0%  /usr/lib/x86_64-linux-gnu/libc.so.6+0x198713
   0.5%  100.0%  main
   0.5%    0.5%  ppe::probe::detail::build_cycle(unsigned long, unsigned long)

Call stacks, most sampled first:
  96.6%
         _start
           __libc_start_main
             /usr/lib/x86_64-linux-gnu/libc.so.6+0x2a600
               main
                 ppe::probe::chase_latency_ns(unsigned long, unsigned long, unsigned long)
```

**Self** is the share of samples taken while a function was running. **Total** is
the share with it anywhere on the stack. A leaf that several callers share can take
nearly all the self time, and only the stacks say which caller it was working for.

`--profile-folded PATH` writes the stacks as `outer;inner;leaf count` lines, which
[speedscope](https://www.speedscope.app) and `flamegraph.pl` read directly.

### Where a stack can stop short

The kernel follows frame pointers, and optimized builds leave them out. A profiled
target therefore calls `ppe_enable_call_stacks(target)` in CMake, which keeps them
and turns off tail calls. `app_memory_hierarchy` does. DWARF unwinding would need
no flags, but it copies kilobytes of stack per sample and needs an unwinder.

**GCC on x86 gives a leaf function no frame even with those flags**
([GCC bug 97902](https://gcc.gnu.org/bugzilla/show_bug.cgi?id=97902)), so the walk
skips the leaf's direct caller: the one frame a shared leaf is profiled to find.
The sampler recovers it from the top of the stack, and accepts the address only if
the instruction before it calls the function that was running. Clang, and GCC on
AArch64, keep the frame.

The report says how many samples have a stack that never reaches `main()`. Four
things it cannot flag:

- **Library code without frame pointers loses callers.** A sample in libm's `sqrt`
  shows the function above the one that called it. If the library uses the frame
  pointer's register for something else, the stack can end there.
- **An inlined function has no frame.** Its time belongs to the function it was
  inlined into.
- **Kernel frames are absent.** Time in the kernel is not sampled at all.
- **GCC merges functions whose code is identical**, and the samples carry one of
  the two names.

### Four more ways it goes wrong

**The ring buffer wraps.** Records straddle the end; reading the buffer as a
flat array yields a record whose second half is the buffer's start — a plausible
instruction pointer from nowhere. Every read is masked and reassembled.

**Lost records are silent.** When the buffer fills the kernel drops samples and
reports the count in `PERF_RECORD_LOST`. A profile ignoring those has invisible
holes weighted toward whatever was hottest — the region being read. That record is
written only once a later sample fits, so a buffer that fills and stays full
reports nothing. Linux 6.0 and later keep an exact count, which is used; on older
kernels a full buffer is reported as an unknown loss. Samples with stacks fill the
buffer much faster than addresses did, so `memory_hierarchy` empties it after every
working set.

**dladdr is not symbolization.** It resolves only *dynamic* symbols. The first
version symbolized **0%** of a normal executable and fell back to merging
addresses by 4 KiB page — which put two functions with a deliberate 4:1 work
ratio into a single entry and hid the ratio entirely. Coarse attribution is not
degraded symbolization; it is a different and wrong answer. Symbols now come from
the module's ELF `.symtab`, with the load bias derived from the `PT_LOAD` segment
rather than assumed.

**The event is bound to a PMU; the thread is not.** On a hybrid part an unpinned
thread can migrate to a core the other PMU owns, where sampling *stops*. Measured:
runs that migrated collected ~30 samples against ~670 pinned, and the shortfall
fell entirely on the colder function, which vanished. The profile looked thin
rather than broken. `collect()` now detects the crossing and says so.

### It is checked against a known answer

`tests/sampler.cpp` runs two functions with a 4:1 work ratio and asserts the
profile recovers it — a far stronger check than "samples were collected", and the
check the first version would have failed.

For stacks it runs two callers of one shared leaf, again 4:1, and asserts that the
profile tells the callers apart. A flat profile cannot pass that.

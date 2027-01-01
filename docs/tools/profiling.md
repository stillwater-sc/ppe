# Profiling with speedscope

`app_memory_hierarchy --profile` shows which functions the time went to and who called
them. `--profile-folded` saves the same samples to a file that
[speedscope](https://www.speedscope.app) draws as a flame graph.

**[Open an example in speedscope](https://www.speedscope.app/#profileURL=https%3A%2F%2Fstillwater-sc.github.io%2Fppe%2Fimg%2Ftools%2Fsweep.folded&title=app_memory_hierarchy%20on%20a%20Ryzen%207%208845HS&view=left-heavy)**,
recorded from the run on this page.

## Why

A timer tells you how long something took. A trace tells you about the parts somebody
thought to mark. A sampling profiler needs no marks: it interrupts the program at
regular intervals and notes which function was running. That finds costs nobody
suspected, including inside libraries.

The call stack matters as much as the function. When several callers share one hot
function, a plain list names the function and hides which caller was responsible.

## Provenance

- The sampler was written here
  ([`8aca472`](https://github.com/stillwater-sc/ppe/commit/8aca472), 2026-08-15), on
  Linux's `perf_event` interface. It is a header, `include/ppe/probe/sampler.hpp`, so a
  program can profile a chosen region of itself without the `perf` tool.
- Call stacks and `--profile-folded` were added on 2026-12-31
  ([#8](https://github.com/stillwater-sc/ppe/issues/8)).
- The file uses the folded-stack format of Brendan Gregg's
  [FlameGraph](https://github.com/brendangregg/FlameGraph).
  [speedscope](https://github.com/jlfwong/speedscope) is Jamie Wong's open source
  viewer. Neither is part of this repository.

## Record a profile

You need Linux with `kernel.perf_event_paranoid` at 2 or lower:

```bash
cat /proc/sys/kernel/perf_event_paranoid        # 2 or lower is enough
sudo sysctl kernel.perf_event_paranoid=2        # if it is higher; lasts until reboot
```

Then:

```
$ taskset -c 4 app_memory_hierarchy --max-mib 64 --no-threads --profile-folded sweep.folded
...
Profile: 9086 samples, 99% symbolized
   self   total  site
  97.0%   97.0%  double ppe::time_median<ppe::probe::chase_latency_ns(...)::{lambda()#1}>(...)
   0.9%   99.8%  main
   0.7%    0.7%  [unknown]+0x0
   0.5%   98.0%  ppe::probe::chase_latency_ns(unsigned long, unsigned long, unsigned long)
   0.5%    0.5%  ppe::probe::detail::build_cycle(unsigned long, unsigned long)
...
  15 samples have a stack that stops before main(), so callers are
  missing from it.
  Kernel time is not sampled.
wrote sweep.folded
```

`--profile` alone prints the report and writes no file. (The long function name is
shortened here.)

- **self** is the share of samples taken while that function itself was running.
- **total** is the share with it anywhere on the stack, so it includes what it called.

`time_median` has 97.0% self time, but it is only the shared timing loop. The line for
`chase_latency_ns` explains it: 0.5% self and 98.0% total. The run spends its time in
the latency measurement. The bandwidth measurement is inlined into `main`, whose self
time is 0.9%.

## Open it in speedscope

1. Go to [speedscope.app](https://www.speedscope.app).
2. Drag `sweep.folded` onto the page. The file is read in your browser and is
   [not uploaded](https://github.com/jlfwong/speedscope#usage).
3. Choose a view at the top left, or press its number:

| Key | View | Use it for |
|---|---|---|
| `2` | Left Heavy | The flame graph, heaviest stack on the left. Start here |
| `3` | Sandwich | A table with self and total time. Pick a function to see its callers and callees |
| `1` | Time Order | Not useful here: a folded file does not record when samples were taken |

A wide box is a function that was on the stack for a large share of the samples. Width
is not time order. Boxes stack from caller to callee.

To try it without building anything, [download this run's file](../img/tools/sweep.folded).
To work without the website, `npm install -g speedscope` and run `speedscope sweep.folded`.

### Or make an SVG

```bash
flamegraph.pl --countname samples sweep.folded > sweep.svg
```

![Flame graph of the run: nearly the full width is main, chase_latency_ns and its timing loop](../img/tools/flamegraph.svg)

## The file format

One line per distinct stack: outermost function first, separated by semicolons, then
the number of samples.

```
_start;__libc_start_main;.../libc.so.6+0x2a1c9;main;ppe::probe::chase_latency_ns(...);double ppe::time_median<...>(...) 8809
_start;__libc_start_main;.../libc.so.6+0x2a1c9;main 84
```

Plain text means `grep` works on it, and two runs can be compared with FlameGraph's
`difffolded.pl`.

## Profile, trace or schedule?

| Question | Option | Open with |
|---|---|---|
| Which code used the time? | `--profile-folded` | speedscope, `flamegraph.pl` |
| What ran when, on which thread? | `--trace` | Perfetto, speedscope |
| How much time did traced threads spend inside marked spans? | `--schedule` | Any browser |

In a schedule, work outside a span looks the same as idle time.

## Profile your own code

Only `app_memory_hierarchy` has these options today. Any program built here can use the
header. In its CMake file, keep the information that call stacks need:

```cmake
ppe_enable_call_stacks(my_target)
```

Then, around the work:

```cpp
#include <ppe/probe/sampler.hpp>
#include <cstdio>
#include <fstream>

ppe::probe::sampler prof(2000);          // samples per second
if (prof.ok()) prof.start();
for (int i = 0; i < pieces; ++i) {
    do_the_work(i);
    prof.drain();                        // empty the buffer before it fills
}
if (prof.ok()) {
    prof.stop();
    const ppe::probe::profile_result p = prof.collect();
    if (p.samples_lost > 0 || p.loss_unknown) {
        std::fprintf(stderr, "warning: the profile is incomplete\n");
    }
    if (p.migrated_across_pmus) {        // the thread changed core type
        std::fprintf(stderr, "warning: %s\n", p.migration_note.c_str());
    }
    std::ofstream("my.folded") << ppe::probe::folded_stacks(p);
}
```

The folded file records neither lost samples nor a move to another kind of core, so check
for both as above.

## Limits

- **Linux only.** Elsewhere, and where permission is missing, `--profile` says it is
  unavailable and the sweep still runs. `--profile-folded` stops with an error, because
  a file was asked for.
- **One thread.** Only the thread that creates the `sampler` object is recorded, whichever
  thread calls `start()`. Create it on the thread you want to profile.
- **Pin the process on a hybrid processor.** Sampling stops if the thread moves to the
  other kind of core. The report says when that happened.
- **Some callers can be missing**, mostly around library code. The report counts the
  stacks that never reach `main()`. [Tracing](../tracing/index.md) explains the causes.

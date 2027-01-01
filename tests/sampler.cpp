// test_sampler -- assertions about the sampling profiler.
//
// A profiler is checkable in a way most measurements are not: give it a workload
// with a KNOWN ratio and see whether it recovers it. This runs two functions
// with a deliberate 4:1 work ratio and asserts the profile reflects that -- which
// is a far stronger check than "samples were collected", and it is the check the
// first version of this code would have failed.
//
// That version symbolized 0% (dladdr sees only dynamic symbols) and merged
// unresolved addresses by 4 KiB page, so both functions landed in one entry and
// the ratio was invisible. It looked like a working profiler with one hot spot.

#include <ppe/cli.hpp>
#include <ppe/detect/affinity.hpp>
#include <ppe/probe/sampler.hpp>

#include <cmath>
#include <cstdio>
#include <string>

#if defined(__linux__)
#  include <dlfcn.h>
#  include <sched.h>
#endif

// noinline is spelled differently by MSVC. C++ has no portable attribute for it
// -- [[gnu::noinline]] is as compiler-specific as the underscore form -- so the
// spelling is selected here rather than assumed.
#if defined(_MSC_VER)
#  define PPE_TEST_NOINLINE __declspec(noinline)
#else
#  define PPE_TEST_NOINLINE __attribute__((noinline))
#endif

#if defined(__linux__) && defined(__x86_64__)
// A function that calls itself from one place. Never run: the test needs its
// address and the return address of that call.
extern "C" {
__attribute__((visibility("hidden"))) extern const char ppe_test_recursive[];
__attribute__((visibility("hidden"))) extern const char ppe_test_recursive_ret[];
}
__asm__(R"(
    .pushsection .text
    .globl ppe_test_recursive
    .hidden ppe_test_recursive
    .type ppe_test_recursive, @function
ppe_test_recursive:
    push %rbp
    mov %rsp, %rbp
    call ppe_test_recursive
    .globl ppe_test_recursive_ret
    .hidden ppe_test_recursive_ret
ppe_test_recursive_ret:
    pop %rbp
    ret
    .size ppe_test_recursive, . - ppe_test_recursive
    .popsection
)");
#endif

namespace {

int failures = 0;

void expect_true(const char* what, bool ok) {
    if (!ok) ++failures;
    std::printf("  %-54s %s\n", what, ok ? "ok" : "FAIL");
}

// noinline so they remain distinct symbols; the ratio is the assertion.
PPE_TEST_NOINLINE double busy_hot(double x, int n) {
    double s = 0;
    for (int i = 0; i < n * 4; ++i) s += std::sqrt(x + i);
    return s;
}

PPE_TEST_NOINLINE double busy_cold(double x, int n) {
    double s = 0;
    for (int i = 0; i < n; ++i) s += std::sqrt(x + i);
    return s;
}

// Two callers of one shared leaf, 4:1. A flat profile shows only the leaf, and so
// does a frame-pointer walk of GCC's x86 code, which gives the leaf no frame. Its
// arithmetic differs from busy_cold's on purpose: GCC folds functions with
// identical code into one, and the samples then carry the other one's name. It
// calls nothing: libm has no frame pointers, so a sample inside sqrt() would lose
// its direct caller, which is this function.
PPE_TEST_NOINLINE double shared_leaf(double x, int n) {
    double s = 0;
    for (int i = 0; i < n; ++i) s += x / (x + i);
    return s;
}
PPE_TEST_NOINLINE double calls_often(double x, int n) { return shared_leaf(x, n * 4) + 1.0; }
PPE_TEST_NOINLINE double calls_rarely(double x, int n) { return shared_leaf(x, n) + 2.0; }

// Counted once per stack, however often it appears on it.
PPE_TEST_NOINLINE double recurses(double x, int n, int depth) {
    return depth == 0 ? shared_leaf(x, n) : recurses(x, n, depth - 1) + 1.0;
}

const ppe::probe::profile_site* site_for(const ppe::probe::profile_result& p,
                                         const char* needle) {
    for (const auto& site : p.sites) {
        if (site.symbol.find(needle) != std::string::npos) return &site;
    }
    return nullptr;
}

std::uint64_t total_for(const ppe::probe::profile_result& p, const char* needle) {
    const ppe::probe::profile_site* s = site_for(p, needle);
    return s != nullptr ? s->total : 0;
}

/// Parsing and formatting, which need no counters and so run everywhere.
void check_formats() {
    std::printf("Stack parsing and export:\n");
    const auto marker = static_cast<std::uint64_t>(-512);  // PERF_CONTEXT_USER
    const std::vector<std::uint64_t> want{0x99, 0x20, 0x30};
    expect_true("markers are dropped and the precise ip is the leaf",
                ppe::probe::detail::stack_from_chain(0x99, {marker, 0x10, 0x20, 0x30}) ==
                    want);
    expect_true("an empty chain still has its leaf",
                ppe::probe::detail::stack_from_chain(0x99, {}).size() == 1);

    // endbr64; push %rbp; mov %rsp,%rbp; nop
    const unsigned char framed[] = {0xF3, 0x0F, 0x1E, 0xFA, 0x55, 0x48, 0x89, 0xE5, 0x90};
    const unsigned char leaf[] = {0x90, 0x90, 0x90, 0x90, 0x90};
    using ppe::probe::detail::own_return_slot;
    expect_true("before the push, the return address is on top",
                own_return_slot(framed, sizeof(framed), 4) == 0);
    expect_true("after the push it is one below",
                own_return_slot(framed, sizeof(framed), 5) == 1);
    expect_true("with a frame there is nothing to recover",
                own_return_slot(framed, sizeof(framed), 8) == -1);
    // mov $0xe58948,%eax; ret -- the frame setup's bytes, as an operand
    const unsigned char operand[] = {0xB8, 0x48, 0x89, 0xE5, 0x00, 0xC3};
    expect_true("an operand that looks like a frame setup is not one",
                own_return_slot(operand, sizeof(operand), 5) == 0);
    expect_true("a function without a frame has it on top throughout",
                own_return_slot(leaf, sizeof(leaf), 5) == 0);

#if defined(__linux__) && defined(__x86_64__)
    const auto fn = reinterpret_cast<std::uint64_t>(ppe_test_recursive);
    const auto ret = reinterpret_cast<std::uint64_t>(ppe_test_recursive_ret);
    ppe::probe::detail::resolver names;
    names.refresh_maps();
    const std::uint64_t top[2] = {ret, 0};
    expect_true("a skipped caller is recovered at function entry",
                names.missing_caller({fn, 0x1234}, top, 2) == ret);
    expect_true("also when recursion repeats its return address",
                names.missing_caller({fn, ret, ret}, top, 2) == ret);
    expect_true("nothing is added once the frame is set up",
                names.missing_caller({fn + 4, ret, ret}, top, 2) == 0);
    const std::uint64_t other[2] = {ret + 1, ret};
    expect_true("an address that does not follow a call to it is refused",
                names.missing_caller({fn, 0x1234}, other, 2) == 0);
#endif

#if defined(__linux__)
    // The vDSO has no file to read symbols from, so its names come from dladdr.
    if (void* vdso = ::dlopen("linux-vdso.so.1", RTLD_LAZY | RTLD_NOLOAD); vdso != nullptr) {
        void* f = ::dlsym(vdso, "__vdso_clock_gettime");
        if (f == nullptr) f = ::dlsym(vdso, "__kernel_clock_gettime");  // AArch64
        const auto start = reinterpret_cast<std::uint64_t>(f);
        ppe::probe::detail::resolver from_dladdr;
        from_dladdr.refresh_maps();
        if (f != nullptr) {
            expect_true("a function named by dladdr keeps its start",
                        from_dladdr.function_start(start + 4) == start);
        }
        ::dlclose(vdso);
    }
#endif

    ppe::probe::profile_result p;
    p.stacks = {{{"main", "a;b", "leaf"}, 7}, {{"main"}, 1}};
    expect_true("folded output is one 'a;b;c count' line per stack",
                ppe::probe::folded_stacks(p) == "main;a:b;leaf 7\nmain 1\n");
}

#if defined(__linux__)
void check_stacks() {
    std::printf("\nCall stacks:\n");
    ppe::probe::sampler s(4000);
    s.start();
    volatile double acc = 0;
    for (int r = 0; r < 20; ++r) {
        // A new argument each time. These functions have no side effects, and the
        // compiler computes a repeated call once.
        acc += calls_often(1.0 + r, 1000000);
        acc += calls_rarely(1.0 + r, 1000000);
        acc += recurses(1.0 + r, 1000000, 5);
        s.drain();
    }
    s.stop();
    (void)acc;
    const ppe::probe::profile_result p = s.collect();

    const double n = static_cast<double>(p.samples_collected);
    const auto often = static_cast<double>(total_for(p, "calls_often"));
    const auto rarely = static_cast<double>(total_for(p, "calls_rarely"));
    // Summed: GCC makes one named clone of the leaf per caller.
    std::uint64_t leaf = 0;
    for (const auto& site : p.sites) {
        if (site.symbol.find("shared_leaf") != std::string::npos) leaf += site.samples;
    }
    std::printf("  samples=%.0f calls_often=%.0f calls_rarely=%.0f to main=%llu\n", n, often,
                rarely, static_cast<unsigned long long>(p.samples_reaching_main));
    expect_true("nearly all self time is in the shared leaf",
                static_cast<double>(leaf) > 0.9 * n);
    expect_true("its two callers are told apart, 4:1 (2.5 to 6)",
                rarely > 0 && often / rarely > 2.5 && often / rarely < 6.0);
    const ppe::probe::profile_site* caller = site_for(p, "calls_often");
    expect_true("a caller has total time and almost no self time",
                caller != nullptr && caller->samples * 10 < caller->total);
    bool within = true;
    for (const auto& site : p.sites) {
        std::uint64_t on_stack = 0;
        for (const auto& st : p.stacks) {
            for (const std::string& f : st.frames) {
                if (f == site.name()) {
                    on_stack += st.samples;
                    break;
                }
            }
        }
        within = within && site.total == on_stack;
    }
    expect_true("a recursive function counts once per stack",
                within && total_for(p, "recurses") > 0);
    expect_true("nearly every stack reaches main()",
                static_cast<double>(p.samples_reaching_main) > 0.9 * n);
    expect_true("the profiler's own work is not in the profile",
                // Not zero: the pause is a call inside drain(), so a sample can
                // land just before or after it.
                static_cast<double>(total_for(p, "drain")) < 0.02 * n);
    expect_true("no stack here is cut for depth", p.samples_at_depth_limit == 0);
    std::uint64_t in_stacks = 0;
    for (const auto& st : p.stacks) in_stacks += st.samples;
    expect_true("the stacks add up to the samples", in_stacks == p.samples_collected);
    expect_true("collect() starts over", s.collect().samples_collected == 0);

    s.start();
    for (int r = 0; r < 20; ++r) acc += recurses(3.0 + r, 1000000, 200);
    s.stop();
    const ppe::probe::profile_result deep = s.collect();
    expect_true("a stack deeper than the limit is counted as cut",
                deep.samples_collected > 10 &&
                    deep.samples_at_depth_limit * 10 > deep.samples_collected * 9 &&
                    deep.samples_reaching_main * 10 < deep.samples_collected);

    // Called through a pointer, the caller cannot be verified. It may be missing,
    // but nobody else may be named in its place.
    double (*volatile by_pointer)(double, int) = calls_often;
    double (*volatile leaf_pointer)(double, int) = shared_leaf;
    s.start();
    for (int r = 0; r < 20; ++r) {
        acc += by_pointer(2.0 + r, 1000);
        acc += leaf_pointer(2.0 + r, 4000000);
    }
    s.stop();
    const ppe::probe::profile_result q = s.collect();
    expect_true("a call through a pointer is not given another caller",
                q.samples_collected > 50 &&
                    total_for(q, "calls_") * 10 < q.samples_collected);

    // A one-page buffer holds a few dozen stacks and is never drained here, so it
    // fills and stays full. The kernel writes no record of that loss.
    ppe::probe::sampler tiny(4000, 1);
    tiny.start();
    for (int r = 0; r < 20; ++r) acc += calls_often(1.0 + r, 1000000);
    tiny.stop();
    tiny.start();  // a restart keeps what is pending, and so must keep its losses
    tiny.stop();
    const ppe::probe::profile_result full = tiny.collect();
    std::printf("  one-page buffer: kept=%llu lost=%llu unknown=%d\n",
                static_cast<unsigned long long>(full.samples_collected),
                static_cast<unsigned long long>(full.samples_lost), full.loss_unknown);
    expect_true("a buffer that filled up is reported",
                full.samples_lost > 0 || full.loss_unknown);
}
#endif

std::uint64_t samples_for(const ppe::probe::profile_result& p, const char* needle) {
    std::uint64_t n = 0;
    for (const auto& site : p.sites) {
        if (site.symbol.find(needle) != std::string::npos) n += site.samples;
    }
    return n;
}

}  // namespace

int main(int argc, char** argv) {
    if (ppe::wants_help(argc, argv)) {
        std::printf("test_sampler -- verify the sampling profiler recovers a known ratio\n");
        return 0;
    }

    check_formats();
    std::printf("\n");

    // PIN FIRST. A perf event is bound to the PMU of the CPU it was opened on,
    // and an unpinned thread on a hybrid part can migrate to a core the other
    // PMU owns, where sampling silently stops. Unpinned, this test collected
    // ~670 samples most runs and ~30 on the rest, with the colder function
    // vanishing entirely -- a profile that looked thin rather than broken.
#if defined(__linux__)
    const int cpu = ::sched_getcpu();
    if (cpu >= 0) ppe::pin_current_thread(cpu);
#endif

    ppe::probe::sampler s(4000);
    if (!s.ok()) {
        std::printf("sampler unavailable: %s\n", s.note().c_str());
        std::printf("\nContract when unavailable:\n");
        expect_true("an unavailable sampler states why", !s.note().empty());
        const ppe::probe::profile_result p = s.collect();
        expect_true("collect() on an unavailable sampler is not ok", !p.ok);
        expect_true("and reports no samples", p.samples_collected == 0);
        std::printf("\n%s\n", failures == 0 ? "PASS" : "FAILED");
        return failures == 0 ? 0 : 1;
    }

    s.start();
    volatile double acc = 0;
    for (int r = 0; r < 20; ++r) {
        // A new argument each time, as in check_stacks(). With the same one, Clang 21
        // calls each function once, and the profile is too short to hold the ratio.
        acc += busy_hot(1.0 + r, 1000000);
        acc += busy_cold(1.0 + r, 1000000);
    }
    s.stop();
    (void)acc;

    const ppe::probe::profile_result p = s.collect();
    std::printf("samples=%llu lost=%llu symbolized=%.0f%%\n",
                static_cast<unsigned long long>(p.samples_collected),
                static_cast<unsigned long long>(p.samples_lost),
                p.symbolized_fraction * 100.0);

    std::printf("\nContract:\n");
    expect_true("collection succeeded", p.ok);
    // Pinned above, so this must not trigger; if it does, the profile below is
    // truncated and its ratios mean nothing.
    expect_true("the thread did not cross core types while sampling",
                !p.migrated_across_pmus);
    expect_true("samples were collected", p.samples_collected > 100);

    // A profile that resolved nothing is indistinguishable from one with no hot
    // spots, so the fraction is asserted rather than merely reported.
    expect_true("most samples resolved to a symbol name",
                p.symbolized_fraction > 0.5);

    const std::uint64_t hot = samples_for(p, "busy_hot");
    const std::uint64_t cold = samples_for(p, "busy_cold");
    std::printf("  busy_hot=%llu busy_cold=%llu\n",
                static_cast<unsigned long long>(hot),
                static_cast<unsigned long long>(cold));

    expect_true("both functions appear separately", hot > 0 && cold > 0);
    if (cold > 0) {
        const double ratio = static_cast<double>(hot) / static_cast<double>(cold);
        // The work ratio is 4:1. A generous band, because this is a sampled
        // statistic on a shared machine -- but narrow enough to fail if the two
        // functions were merged (ratio would be 0 or undefined) or misattributed.
        expect_true("the 4:1 work ratio is recovered (2.5 to 6)",
                    ratio > 2.5 && ratio < 6.0);
    }

#if defined(__linux__)
    check_stacks();
#endif

    // Lost samples are not a failure, but they must be visible: a profile with
    // invisible holes is weighted toward whatever was hottest.
    if (p.samples_lost > 0) {
        std::printf("  note: %llu samples lost (buffer pressure)\n",
                    static_cast<unsigned long long>(p.samples_lost));
    }

    std::printf("\n%s\n", failures == 0 ? "PASS" : "FAILED");
    return failures == 0 ? 0 : 1;
}

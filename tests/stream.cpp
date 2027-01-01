// test_stream -- the bandwidth kernels touch every element, and the sharing rule
// keeps an all-core row off the level below it.
//
// No bandwidth is asserted: that is a property of the runner. What has a right
// answer is the sum, the stored value, the number of independent sums, and the
// buffer sizes for stated caches.

#include <ppe/cli.hpp>
#include <ppe/probe/stream.hpp>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <mutex>

namespace {

int failures = 0;

void expect_true(const char* what, bool ok) {
    if (!ok) ++failures;
    std::printf("  %-64s %s\n", what, ok ? "ok" : "FAIL");
}

constexpr std::size_t KiB = 1024, MiB = 1024 * KiB;

}  // namespace

int main(int argc, char** argv) {
    if (ppe::wants_help(argc, argv)) {
        std::printf("test_stream -- verify the bandwidth kernels and the sharing rule\n");
        return 0;
    }
    using namespace ppe::probe;

    std::printf("Kernels (%zu doubles per vector):\n", simd::lanes);
#if defined(__AVX512F__)
    expect_true("vectors have the width of the build: 64 bytes", sizeof(simd::vec) == 64);
#elif defined(__AVX__)
    expect_true("vectors have the width of the build: 32 bytes", sizeof(simd::vec) == 32);
#elif defined(__SSE2__) || defined(_M_X64) || defined(__aarch64__) || defined(_M_ARM64)
    expect_true("vectors have the width of the build: 16 bytes", sizeof(simd::vec) == 16);
#endif

    // Small integers, so every sum is exact whatever the order of the adds.
    bool sums = true, writes = true, bounds = true;
    for (std::size_t n = 0; n <= 3 * stream_step + 1; ++n) {
        stream_buffer a(n + 1);
        double want = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            a[i] = static_cast<double>(i + 1);
            want += a[i];
        }
        a[n] = -1000.0;  // just past the end: must be neither read nor written
        sums = sums && stream_read(a.data(), n, 1) == want &&
               stream_read(a.data(), n, 3) == 3.0 * want;
        stream_write(a.data(), n, 5);
        for (std::size_t i = 0; i < n; ++i) writes = writes && a[i] == 5.0;
        bounds = bounds && a[n] == -1000.0;
    }
    expect_true("read returns the exact sum for every length and pass count", sums);
    expect_true("write leaves the last pass in every element", writes);
    expect_true("neither goes past the end", bounds);

    bool aligned = true;
    for (std::size_t n = 1; n < 200; n += 7) {
        const stream_buffer a(n);
        aligned = aligned && reinterpret_cast<std::uintptr_t>(a.data()) % 64 == 0;
    }
    expect_true("buffers start on a cache line", aligned);

    std::printf("\nOne window for all threads:\n");
    {
        // The threads take turns, so they never overlap. Adding up their own
        // rates would report more than was moved.
        std::mutex turn;
        std::atomic<std::size_t> done{0};
        const auto piece = [&](unsigned) -> std::size_t {
            const std::lock_guard<std::mutex> hold(turn);
            done += 1000;
            return 1000;
        };
        const window_result w = run_window(3, 0.02, piece);
        // Zero is possible: on a busy machine no thread may run during the window.
        expect_true("never more than was moved, also without overlap",
                    w.bytes >= 0.0 && w.bytes <= static_cast<double>(done.load()));
        bool counted = w.bytes > 0.0;
        for (int i = 0; i < 100 && !counted; ++i) {
            counted = run_window(3, 0.02, piece).bytes > 0.0;
        }
        expect_true("work done in a window is counted", counted);
        expect_true("the window is at least as long as asked", w.seconds >= 0.02);
        expect_true("the rate is bytes over that window",
                    w.gbs() == w.bytes / w.seconds / 1e9);
    }

    std::printf("\nSharing a level between threads:\n");
    const level_share ryzen8 = share_level(16 * MiB, 1 * MiB, 8);
    expect_true("Ryzen L3, 8 threads: 1 MiB each fits in L2, so no row",
                ryzen8.bytes_per_thread == 1 * MiB && !ryzen8.measures_level);
    expect_true("  and at most 4 threads would measure it", ryzen8.max_threads == 4);
    expect_true("Ryzen L3, 4 threads: 2 MiB each measures L3",
                share_level(16 * MiB, 1 * MiB, 4).measures_level);
    expect_true("Ryzen L3, 5 threads: no row",
                !share_level(16 * MiB, 1 * MiB, 5).measures_level);
    expect_true("Jetson L3, 6 threads: no row",
                !share_level(2 * MiB, 256 * KiB, 6).measures_level);
    expect_true("i7 L3, 8 threads: 1.56 MiB is too close to the 1.25 MiB L2",
                !share_level(25 * MiB, 1280 * KiB, 8).measures_level);
    expect_true("i7 E-core L2, 4 threads: 256 KiB each is well past L1",
                share_level(2 * MiB, 32 * KiB, 4).measures_level);
    expect_true("one thread gets half the level",
                share_level(16 * MiB, 1 * MiB, 1).bytes_per_thread == 8 * MiB);
    const level_share none = share_level(1 * MiB, 1 * MiB, 1);
    expect_true("a level no larger than the one below: no thread count measures it",
                !none.measures_level && none.max_threads == 0);
    expect_true("lower level not detected: nothing to compare, so the row stays",
                share_level(16 * MiB, 0, 8).measures_level);

    std::printf("\n%s\n", failures == 0 ? "PASS" : "FAIL");
    return failures == 0 ? 0 : 1;
}

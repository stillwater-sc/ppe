// stream.hpp -- read and write kernels that measure the memory, not the core,
// and the rule for sharing a cache level between threads.
//
// WHY THE VECTORS ARE EXPLICIT. Every add to a sum waits for the add before it,
// so a loop with too few independent sums runs at the speed of the adder. The
// first kernel in applications/layer_bandwidth kept eight sums of one double
// and left the vector width to the compiler. Eight doubles are ONE AVX-512
// register, and GCC 15.2 did not vectorize the loop at all on an AVX2 machine.
// It reported 79 GB/s for an L1 that delivers 306 (#62). Stores had the same
// dependence on the compiler: half speed on a Cortex-A78AE.
//
// Here twelve VECTORS are written out with intrinsics. On Intel, AMD and Arm
// cores read bandwidth stops rising at four to eight, but an Apple M2 reads L1
// at 143 GB/s with eight and 158 with twelve. Twelve is also what fits, with
// room for a load, in the 16 vector registers of AVX2.
//
// The width is the one this translation unit was compiled for. A portable build
// issues 16-byte loads on any machine, which build_isa() records.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <new>
#include <thread>
#include <vector>

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#  include <immintrin.h>
#elif defined(__aarch64__) || defined(_M_ARM64)
#  include <arm_neon.h>
#endif

#if defined(_MSC_VER) && !defined(__clang__)
#  define PPE_NOINLINE __declspec(noinline)
#else
#  define PPE_NOINLINE __attribute__((noinline))
#endif

namespace ppe::probe {

namespace simd {

#if defined(__AVX512F__)
using vec = __m512d;
inline vec  set1(double x) { return _mm512_set1_pd(x); }
inline vec  load(const double* p) { return _mm512_loadu_pd(p); }
inline void store(double* p, vec v) { _mm512_storeu_pd(p, v); }
inline vec  add(vec a, vec b) { return _mm512_add_pd(a, b); }
#elif defined(__AVX__)
using vec = __m256d;
inline vec  set1(double x) { return _mm256_set1_pd(x); }
inline vec  load(const double* p) { return _mm256_loadu_pd(p); }
inline void store(double* p, vec v) { _mm256_storeu_pd(p, v); }
inline vec  add(vec a, vec b) { return _mm256_add_pd(a, b); }
#elif defined(__SSE2__) || defined(_M_X64)
using vec = __m128d;
inline vec  set1(double x) { return _mm_set1_pd(x); }
inline vec  load(const double* p) { return _mm_loadu_pd(p); }
inline void store(double* p, vec v) { _mm_storeu_pd(p, v); }
inline vec  add(vec a, vec b) { return _mm_add_pd(a, b); }
#elif defined(__aarch64__) || defined(_M_ARM64)
using vec = float64x2_t;
inline vec  set1(double x) { return vdupq_n_f64(x); }
inline vec  load(const double* p) { return vld1q_f64(p); }
inline void store(double* p, vec v) { vst1q_f64(p, v); }
inline vec  add(vec a, vec b) { return vaddq_f64(a, b); }
#else
using vec = double;
inline vec  set1(double x) { return x; }
inline vec  load(const double* p) { return *p; }
inline void store(double* p, vec v) { *p = v; }
inline vec  add(vec a, vec b) { return a + b; }
#endif

/// Doubles per vector.
inline constexpr std::size_t lanes = sizeof(vec) / sizeof(double);

}  // namespace simd

/// Doubles moved per iteration of the kernels below: twelve vectors.
inline constexpr std::size_t stream_step = 12 * simd::lanes;

/// Makes the compiler assume that the memory at `p` was read and changed, so no
/// pass over the buffer can be dropped or merged with the next one.
inline void touch_memory(const void* p) {
#if defined(__GNUC__) || defined(__clang__)
    __asm__ volatile("" : : "r"(p) : "memory");
#else
    static_cast<void>(p);
    std::atomic_signal_fence(std::memory_order_seq_cst);
#endif
}

/// Sum of a[0..n), added up over `passes` passes.
PPE_NOINLINE inline double stream_read(const double* a, std::size_t n,
                                       std::size_t passes) {
    using namespace simd;
    vec s0 = set1(0.0), s1 = s0, s2 = s0, s3 = s0, s4 = s0, s5 = s0;
    vec s6 = s0, s7 = s0, s8 = s0, s9 = s0, s10 = s0, s11 = s0;
    double tail = 0.0;
    const std::size_t end = n - n % stream_step;
    for (std::size_t p = 0; p < passes; ++p) {
        for (std::size_t i = 0; i < end; i += stream_step) {
            s0 = add(s0, load(a + i));
            s1 = add(s1, load(a + i + lanes));
            s2 = add(s2, load(a + i + 2 * lanes));
            s3 = add(s3, load(a + i + 3 * lanes));
            s4 = add(s4, load(a + i + 4 * lanes));
            s5 = add(s5, load(a + i + 5 * lanes));
            s6 = add(s6, load(a + i + 6 * lanes));
            s7 = add(s7, load(a + i + 7 * lanes));
            s8 = add(s8, load(a + i + 8 * lanes));
            s9 = add(s9, load(a + i + 9 * lanes));
            s10 = add(s10, load(a + i + 10 * lanes));
            s11 = add(s11, load(a + i + 11 * lanes));
        }
        for (std::size_t i = end; i < n; ++i) tail += a[i];
        touch_memory(a);
    }
    double out[lanes];
    store(out, add(add(add(add(s0, s1), add(s2, s3)), add(add(s4, s5), add(s6, s7))),
                   add(add(s8, s9), add(s10, s11))));
    for (const double x : out) tail += x;
    return tail;
}

/// Stores the pass number, 1 to `passes`, in every element of a[0..n).
PPE_NOINLINE inline void stream_write(double* a, std::size_t n, std::size_t passes) {
    using namespace simd;
    const std::size_t end = n - n % stream_step;
    for (std::size_t p = 1; p <= passes; ++p) {
        const double x = static_cast<double>(p);
        const vec v = set1(x);
        for (std::size_t i = 0; i < end; i += stream_step) {
            store(a + i, v);
            store(a + i + lanes, v);
            store(a + i + 2 * lanes, v);
            store(a + i + 3 * lanes, v);
            store(a + i + 4 * lanes, v);
            store(a + i + 5 * lanes, v);
            store(a + i + 6 * lanes, v);
            store(a + i + 7 * lanes, v);
            store(a + i + 8 * lanes, v);
            store(a + i + 9 * lanes, v);
            store(a + i + 10 * lanes, v);
            store(a + i + 11 * lanes, v);
        }
        for (std::size_t i = end; i < n; ++i) a[i] = x;
        touch_memory(a);
    }
}

/// Allocates on a cache line. std::vector guarantees 16 bytes, and a 64-byte
/// load that starts there crosses a line every time.
template <typename T>
struct line_allocator {
    using value_type = T;
    static constexpr std::align_val_t alignment{64};

    line_allocator() = default;
    template <typename U>
    line_allocator(const line_allocator<U>&) noexcept {}

    T* allocate(std::size_t n) {
        return static_cast<T*>(::operator new(n * sizeof(T), alignment));
    }
    void deallocate(T* p, std::size_t) noexcept { ::operator delete(p, alignment); }

    friend bool operator==(const line_allocator&, const line_allocator&) { return true; }
};

using stream_buffer = std::vector<double, line_allocator<double>>;

/// What `threads` threads moved together during one window.
struct window_result {
    double bytes = 0.0;
    double seconds = 0.0;
    double gbs() const { return seconds > 0.0 ? bytes / seconds / 1e9 : 0.0; }
};

/// Runs `piece(t)` over and over on each thread t and counts the bytes it
/// returns, from a common start until at least `seconds` have passed.
///
/// One window for all threads, and only finished pieces count, so the result
/// cannot exceed what was moved, however the threads were scheduled. Adding up
/// per-thread rates can: two threads that run one after the other would count
/// the same machine twice. Dividing by the time of the last thread errs the
/// other way, and lets one slow thread speak for all. Under WSL2, where two
/// virtual CPUs can share a core, that turned eight cores into 4.0 (#62).
///
/// A piece must be short against the window: an unfinished one is not counted.
/// The first piece of each thread runs before the window, to fill its caches.
template <typename Piece>
window_result run_window(unsigned threads, double seconds, Piece&& piece) {
    struct alignas(128) counter {  // its own cache line, 128 bytes on Apple silicon
        std::atomic<std::size_t> bytes{0};
    };
    std::vector<counter> moved(threads);
    std::atomic<unsigned> ready{0};
    std::atomic<bool> go{false}, stop{false};
    std::vector<std::thread> pool;
    pool.reserve(threads);
    const auto work = [&](unsigned t) {
        piece(t);
        ready.fetch_add(1);
        while (!go.load(std::memory_order_acquire)) std::this_thread::yield();
        std::size_t total = 0;
        while (!stop.load(std::memory_order_relaxed)) {
            total += piece(t);
            moved[t].bytes.store(total, std::memory_order_relaxed);
        }
    };
    try {
        for (unsigned t = 0; t < threads; ++t) pool.emplace_back(work, t);
    } catch (...) {
        // No more threads to be had. Those already started must end first:
        // destroying a running std::thread ends the program.
        stop.store(true);
        go.store(true, std::memory_order_release);
        for (std::thread& th : pool) th.join();
        throw;
    }
    while (ready.load() < threads) std::this_thread::yield();

    window_result r;
    const auto start = std::chrono::steady_clock::now();
    go.store(true, std::memory_order_release);
    std::this_thread::sleep_for(std::chrono::duration<double>(seconds));
    // Counters first, then the clock: a delay in between lowers the result.
    for (const counter& c : moved) {
        r.bytes += static_cast<double>(c.bytes.load(std::memory_order_relaxed));
    }
    r.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    stop.store(true);
    for (std::thread& th : pool) th.join();
    return r;
}

/// How a shared cache level is divided between threads.
struct level_share {
    std::size_t bytes_per_thread = 0;  ///< half the level, divided by the threads
    bool        measures_level = false;  ///< false: the buffers fit in the level below
    unsigned    max_threads = 0;       ///< most threads that still measure the level
};

/// Two conditions, both measured on an i7-12700K and on Ryzen 7 and 9 (#62).
///
/// Each buffer must be at least TWICE the level below. At one and a half times,
/// that level still serves part of the accesses: 7% too fast on the i7.
///
/// All buffers together may use HALF the level. Four i7 cores hold their speed
/// up to half of the 25 MiB L3 and have lost 15% at two thirds.
inline level_share share_level(std::size_t capacity, std::size_t capacity_below,
                               unsigned threads) {
    level_share s;
    const std::size_t half = capacity / 2;
    s.bytes_per_thread = half / std::max(1u, threads) / 64 * 64;  // whole lines
    if (capacity_below == 0) {  // unknown: nothing to compare with
        s.measures_level = true;
        s.max_threads = threads;
        return s;
    }
    s.max_threads = static_cast<unsigned>(half / (2 * capacity_below));
    s.measures_level = s.bytes_per_thread >= 2 * capacity_below;
    return s;
}

}  // namespace ppe::probe

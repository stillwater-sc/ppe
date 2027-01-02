// Why is a matrix product without blocking fast on the Jetson Orin Nano?
//
// The packed product reads its copy of B from main memory again for every 6 rows of A.
// This program changes one thing at a time and watches the speed and the core's counters:
//
//   order     the same arithmetic on the same copy, with the reads in order or shuffled.
//             Shuffled reads cannot be prefetched.
//   size      the size of the copy, at one depth.
//   reuse     several copies read in turn: the block stays the same, and less of it is
//             still in a cache when it is read again.
//   unblocked whole products without blocking, each in newly mapped memory.
//   read      plain reads in order, without the product.
//
// After each run of the first three it times 1500 dependent random reads in 64 MiB. A memory
// clock that had dropped during the run would show there.
//
// Linux on AArch64 only. From the top of the repository:
//   g++ -std=c++20 -O3 -march=native -Iinclude -o jetson_prefetch docs/studies/jetson_prefetch.cpp
//   taskset -c 2 ./jetson_prefetch > jetson-prefetch.csv

#include <ppe/probe/operators.hpp>

#include <arm_neon.h>
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numeric>
#include <random>
#include <string>
#include <vector>

namespace {

using clock_type = std::chrono::steady_clock;

double since(clock_type::time_point t) {
    return std::chrono::duration<double>(clock_type::now() - t).count();
}

/// Newly mapped memory, every page touched.
class region {
public:
    region(std::size_t n, bool huge) : bytes_((n * sizeof(double) + unit - 1) / unit * unit + unit) {
        raw_ = mmap(nullptr, bytes_, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (raw_ == MAP_FAILED) {
            std::perror("mmap");
            std::exit(1);
        }
        madvise(raw_, bytes_, huge ? MADV_HUGEPAGE : MADV_NOHUGEPAGE);
        const auto at = (reinterpret_cast<std::uintptr_t>(raw_) + unit - 1) / unit * unit;
        data_ = reinterpret_cast<double*>(at);
        std::memset(raw_, 0, bytes_);
    }
    ~region() { munmap(raw_, bytes_); }
    region(const region&) = delete;
    region& operator=(const region&) = delete;
    double* data() { return data_; }

private:
    static constexpr std::size_t unit = std::size_t{2} << 20;
    std::size_t bytes_;
    void* raw_ = nullptr;
    double* data_ = nullptr;
};

/// Counters of this thread in user space. All zero if the system does not allow them.
class counters {
public:
    // cycles, L2 refills, L3 refills, cycles stalled on memory, bus reads, bus writes
    static constexpr std::array<std::uint64_t, 6> events{0x11, 0x17, 0x2A, 0x4005, 0x60, 0x61};
    counters() {
        for (const auto e : events) {
            perf_event_attr a{};
            a.size = sizeof a;
            a.type = PERF_TYPE_RAW;
            a.config = e;
            a.exclude_kernel = 1;
            a.exclude_hv = 1;
            a.disabled = fd_.empty();
            const int lead = fd_.empty() ? -1 : fd_[0];
            const int f = static_cast<int>(syscall(SYS_perf_event_open, &a, 0, -1, lead, 0));
            if (f < 0) {
                std::perror("perf_event_open");
                for (const int g : fd_) close(g);
                fd_.clear();
                return;
            }
            fd_.push_back(f);
        }
    }
    ~counters() {
        for (const int f : fd_) close(f);
    }
    counters(const counters&) = delete;
    counters& operator=(const counters&) = delete;
    void start() {
        if (fd_.empty()) return;
        ioctl(fd_[0], PERF_EVENT_IOC_RESET, PERF_IOC_FLAG_GROUP);
        ioctl(fd_[0], PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP);
    }
    std::array<double, 6> stop() {
        std::array<double, 6> v{};
        if (fd_.empty()) return v;
        ioctl(fd_[0], PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP);
        for (std::size_t i = 0; i < v.size(); ++i) {
            std::uint64_t x = 0;
            if (read(fd_[i], &x, sizeof x) == sizeof x) v[i] = static_cast<double>(x);
        }
        return v;
    }

private:
    std::vector<int> fd_;
};

/// Dependent random reads, one per cache line.
class chase {
public:
    chase() : mem_(lines * 8, true) {
        std::vector<std::uint32_t> p(lines);
        std::iota(p.begin(), p.end(), 0U);
        std::shuffle(p.begin(), p.end(), std::mt19937(3));
        auto* m = reinterpret_cast<std::uint64_t*>(mem_.data());
        for (std::size_t i = 0; i < lines; ++i) {
            m[std::size_t{p[i]} * 8] = std::uint64_t{p[(i + 1) % lines]} * 8;
        }
    }
    double ns(int hops) {
        const auto* m = reinterpret_cast<const std::uint64_t*>(mem_.data());
        const auto t = clock_type::now();
        for (int i = 0; i < hops; ++i) at_ = m[at_];
        asm volatile("" : : "r"(at_));
        return since(t) * 1e9 / hops;
    }

private:
    static constexpr std::size_t lines = std::size_t{1} << 20;
    region mem_;
    std::uint64_t at_ = 0;
};

constexpr std::size_t rows = 6, cols = 6, group = 8;

/// detail::gemm_tile with the steps taken in groups of 8, in the order of `order`.
__attribute__((noinline)) void tile_in_order(const std::vector<std::uint32_t>& order, const double* A,
                                             std::size_t lda, const double* B, double* C,
                                             std::size_t ldc) {
    float64x2_t c[rows][3];
#pragma GCC unroll 6
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t v = 0; v < 3; ++v) c[r][v] = vld1q_f64(C + r * ldc + 2 * v);
    }
    for (const std::uint32_t g : order) {
        for (std::size_t k = g * group; k < g * group + group; k += 2) {
            const double* b = B + k * cols;
            const float64x2_t x0 = vld1q_f64(b), y0 = vld1q_f64(b + 2), z0 = vld1q_f64(b + 4);
            const float64x2_t x1 = vld1q_f64(b + 6), y1 = vld1q_f64(b + 8), z1 = vld1q_f64(b + 10);
#pragma GCC unroll 6
            for (std::size_t r = 0; r < rows; ++r) {
                const float64x2_t a = vld1q_f64(A + r * lda + k);
                c[r][0] = vfmaq_laneq_f64(vfmaq_laneq_f64(c[r][0], x0, a, 0), x1, a, 1);
                c[r][1] = vfmaq_laneq_f64(vfmaq_laneq_f64(c[r][1], y0, a, 0), y1, a, 1);
                c[r][2] = vfmaq_laneq_f64(vfmaq_laneq_f64(c[r][2], z0, a, 0), z1, a, 1);
            }
        }
    }
#pragma GCC unroll 6
    for (std::size_t r = 0; r < rows; ++r) {
        for (std::size_t v = 0; v < 3; ++v) vst1q_f64(C + r * ldc + 2 * v, c[r][v]);
    }
}

enum class kernel { product, in_order, shuffled };

struct job {
    const char* test;
    kernel k;
    std::size_t depth;
    double mib;           // size of one copy
    std::size_t copies;
};

struct sample {
    double speed = 0, ns = 0;
    std::array<double, 6> count{};   // per step of a 6 x 6 tile
};

constexpr std::size_t lda = 2040;

std::size_t width_of(const job& j) {
    return std::max<std::size_t>(
        static_cast<std::size_t>(j.mib * 131072.0 / static_cast<double>(j.depth) / cols + 0.5) * cols, cols);
}

/// One block of the product, its copy read once for every 6 rows of A.
sample run(const job& j, chase& probe) {
    const std::size_t w = width_of(j), size = j.depth * w;
    // About 2.6e9 operations, and as many different rows of A and C as at n = 2040.
    const std::size_t passes =
        std::max(static_cast<std::size_t>(2.6e9 / 12.0 / static_cast<double>(size)), 2 * j.copies);
    const std::size_t span = std::min<std::size_t>(passes, lda / rows);
    region A(span * rows * lda, false), C(span * rows * w, false), B(size * j.copies, false);
    for (std::size_t i = 0; i < span * rows * lda; ++i) A.data()[i] = static_cast<double>(i % 7);
    for (std::size_t i = 0; i < size * j.copies; ++i) B.data()[i] = static_cast<double>(i % 5);
    std::vector<std::uint32_t> order(j.depth / group);
    std::iota(order.begin(), order.end(), 0U);
    if (j.k == kernel::shuffled) std::shuffle(order.begin(), order.end(), std::mt19937(7));

    const auto work = [&](std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            const double* a = A.data() + (i % span) * rows * lda;
            const double* b = B.data() + (i % j.copies) * size;
            double* c = C.data() + (i % span) * rows * w;
            for (std::size_t q = 0; q < w; q += cols) {
                if (j.k == kernel::product) {
                    ppe::probe::detail::gemm_tile(j.depth, a, lda, b + q * j.depth, c + q, w,
                                                  std::make_index_sequence<rows>{});
                } else {
                    tile_in_order(order, a, lda, b + q * j.depth, c + q, w);
                }
            }
        }
    };
    work(std::max(passes / 4, j.copies));
    counters pmu;
    const auto t = clock_type::now();
    pmu.start();
    work(passes);
    const auto count = pmu.stop();
    const double s = since(t);
    sample r;
    r.ns = probe.ns(1500);
    const double steps = static_cast<double>(passes) * static_cast<double>(size) / cols;
    r.speed = steps * 2 * rows * cols / s / 1e9;
    for (std::size_t i = 0; i < count.size(); ++i) r.count[i] = count[i] / steps;
    return r;
}

sample unblocked(std::size_t n) {
    region A(n * n, false), B(n * n, false), C(n * n, false), pack(n * n, false);
    for (std::size_t i = 0; i < n * n; ++i) {
        A.data()[i] = static_cast<double>(i % 7);
        B.data()[i] = static_cast<double>(i % 5);
    }
    std::vector<std::pair<double, std::array<double, 6>>> v;
    for (int i = 0; i < 4; ++i) {
        std::memset(C.data(), 0, n * n * sizeof(double));
        counters pmu;
        const auto t = clock_type::now();
        pmu.start();
        ppe::probe::op_gemm(n, n, A.data(), B.data(), C.data(), pack.data());
        const auto count = pmu.stop();
        const double s = since(t);
        if (i > 0) v.emplace_back(s, count);
    }
    std::sort(v.begin(), v.end());
    const double d = static_cast<double>(n), steps = d * d * d / 36;
    sample r;
    r.speed = 2 * d * d * d / v[1].first / 1e9;
    for (std::size_t i = 0; i < 6; ++i) r.count[i] = v[1].second[i] / steps;
    return r;
}

/// GB/s, and the counters per cache line.
sample plain_read(double mib) {
    const std::size_t lines = static_cast<std::size_t>(mib * 16384);
    const std::size_t passes = std::max<std::size_t>(2, static_cast<std::size_t>(600 / mib));
    region m(lines * 8, false);
    const auto work = [&](std::size_t n) {
        for (std::size_t p = 0; p < n; ++p) {
            for (std::size_t i = 0; i < lines * 8; i += 8) {
                const float64x2_t a = vld1q_f64(m.data() + i), b = vld1q_f64(m.data() + i + 2);
                const float64x2_t c = vld1q_f64(m.data() + i + 4), d = vld1q_f64(m.data() + i + 6);
                asm volatile("" : : "w"(a), "w"(b), "w"(c), "w"(d));
            }
        }
    };
    work(1);
    counters pmu;
    const auto t = clock_type::now();
    pmu.start();
    work(passes);
    const auto count = pmu.stop();
    const double s = since(t), total = static_cast<double>(lines * passes);
    sample r;
    r.speed = total * 64 / s / 1e9;
    for (std::size_t i = 0; i < 6; ++i) r.count[i] = count[i] / total;
    return r;
}

void print(const char* test, const char* order, std::size_t depth, double mib, std::size_t copies,
           const char* unit, std::vector<sample> v) {
    const auto median = [&](auto get) {
        std::vector<double> x;
        for (const auto& s : v) x.push_back(get(s));
        std::sort(x.begin(), x.end());
        return x[x.size() / 2];
    };
    std::sort(v.begin(), v.end(), [](const sample& a, const sample& b) { return a.speed < b.speed; });
    std::printf("%s,%s,%zu,%.2f,%zu,%s,%.2f,%.2f,%.2f,%zu,%.0f", test, order, depth, mib, copies, unit,
                median([](const sample& s) { return s.speed; }), v.front().speed, v.back().speed,
                v.size(), median([](const sample& s) { return s.ns; }));
    for (std::size_t i = 0; i < 6; ++i) {
        std::printf(",%.3f", median([i](const sample& s) { return s.count[i]; }));
    }
    std::puts("");
    std::fflush(stdout);
}

}  // namespace

int main(int argc, char** argv) {
    const std::string only = argc > 1 ? argv[1] : "";
    if (only == "-h" || only == "--help") {
        std::puts("Usage: jetson_prefetch [order|size|reuse|unblocked|read]\n"
                  "Runs all five tests, or one, and prints CSV. Pin it to one core with taskset.");
        return 0;
    }
    const auto want = [&](const char* t) { return only.empty() || only == t; };
    std::puts("test,order,depth,mib,copies,unit,median,min,max,runs,latency_ns,cycles,l2_refill,"
              "l3_refill,stall_mem,bus_read,bus_write");

    std::vector<job> jobs;
    if (want("order")) {
        for (const double m : {1.0, 24.0}) {
            jobs.push_back({"order", kernel::in_order, 2040, m, 1});
            jobs.push_back({"order", kernel::shuffled, 2040, m, 1});
        }
    }
    if (want("size")) {
        for (const double m : {1.0, 1.5, 2.5, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 10.0, 12.0, 16.0, 24.0, 32.0}) {
            jobs.push_back({"size", kernel::product, 1152, m, 1});
        }
    }
    if (want("reuse")) {
        for (const auto& [m, n] : {std::pair<double, std::size_t>{8, 2}, {8, 3}, {2.5, 2}, {2.5, 3}, {2.5, 4}, {2.5, 8}}) {
            jobs.push_back({"reuse", kernel::product, 1152, m, n});
        }
    }
    if (!jobs.empty()) {
        // Every round maps new memory and takes the jobs in a new random order, so that
        // neither the placement in memory nor a drift over time favours one of them.
        chase probe;
        std::mt19937 rng(5);
        std::vector<std::vector<sample>> results(jobs.size());
        std::vector<std::size_t> turn(jobs.size());
        std::iota(turn.begin(), turn.end(), std::size_t{0});
        for (int round = 0; round < 7; ++round) {
            std::shuffle(turn.begin(), turn.end(), rng);
            for (const std::size_t i : turn) results[i].push_back(run(jobs[i], probe));
        }
        for (std::size_t i = 0; i < jobs.size(); ++i) {
            const job& j = jobs[i];
            print(j.test, j.k == kernel::shuffled ? "shuffled" : "sequential", j.depth, j.mib, j.copies,
                  "GFLOP/s", results[i]);
        }
    }
    if (want("unblocked")) {
        for (const std::size_t n : {504, 600, 720, 840, 888, 1008, 1200, 1440, 2040, 2046}) {
            std::vector<sample> v;
            for (int i = 0; i < (n > 1500 ? 3 : 9); ++i) v.push_back(unblocked(n));
            const double d = static_cast<double>(n);
            print("unblocked", "sequential", n, d * d / 131072, 1, "GFLOP/s", v);
        }
    }
    if (want("read")) {
        for (const double m : {1.0, 2.5, 4.0, 5.0, 6.0, 8.0, 12.0, 16.0, 24.0, 32.0}) {
            std::vector<sample> v;
            for (int i = 0; i < 5; ++i) v.push_back(plain_read(m));
            print("read", "sequential", 0, m, 1, "GB/s", v);
        }
    }
    return 0;
}

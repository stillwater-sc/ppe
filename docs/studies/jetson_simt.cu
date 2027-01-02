// Does running many threads hide the memory latency on the GPU of the Jetson Orin Nano?
//
// A GPU core (SM) switches to another group of 32 threads (a warp) when one waits for memory.
// The variable here is the number of warps per SM: a single one cannot hide a wait.
//
//   stream  each warp reads pieces of 128 bytes, a float per thread, and does `fma` FMAs on
//           each. The pieces come in order or shuffled. The same instructions calculate both
//           orders, so only the addresses differ. `batch` pieces are requested before the first
//           is used. The order `none` does the same FMAs without reading.
//   chase   dependent random reads, a chain per warp or per thread.
//
//   ramp    the speed of the heaviest stream while it runs on and on, from an idle start.
//
// The memory speeds up only after some tenths of a second of heavy use. So that stream runs
// before every case until its speed is the highest, and once after it as a check: a case after
// which the memory had slowed down is measured again. Every round takes the cases in a new
// random order.
//
// From the top of the repository, on the Jetson:
//   nvcc -O3 -std=c++17 -arch=sm_87 -o jetson_simt docs/studies/jetson_simt.cu
//   ./jetson_simt > jetson-simt.csv

#include <cuda_runtime.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <numeric>
#include <random>
#include <string>
#include <thread>
#include <vector>

#define CHECK(call)                                                                       \
    do {                                                                                  \
        const cudaError_t error = (call);                                                 \
        if (error != cudaSuccess) {                                                       \
            std::fprintf(stderr, "line %d: %s\n", __LINE__, cudaGetErrorString(error));   \
            std::exit(1);                                                                 \
        }                                                                                 \
    } while (0)

constexpr uint32_t lanes = 32;   // threads in a warp, and floats in a piece of 128 bytes

/// A one-to-one map of [0, 2^bits) that looks random.
__host__ __device__ inline uint32_t shuffle_index(uint32_t x, uint32_t bits) {
    const uint32_t mask = (1u << bits) - 1, half = bits / 2;
    x = (x * 0x9E3779B1u) & mask;
    x ^= x >> half;
    x = (x * 0x85EBCA6Bu) & mask;
    return x ^ (x >> half);
}

enum order { sequential, shuffled, none };

/// `take` is all ones for the shuffled order and zero for the sequential one. It selects with
/// bit operations: with a condition, the compiler leaves the shuffling out of the sequential loop.
template <int FMA, int BATCH, bool READ>
__global__ void stream(const float* data, uint32_t bits, uint32_t pieces, uint32_t take, float* out) {
    const uint32_t per_block = blockDim.x / lanes, warps = gridDim.x * per_block;
    const uint32_t warp = blockIdx.x * per_block + threadIdx.x / lanes, lane = threadIdx.x % lanes;
    const uint32_t mask = (1u << bits) - 1;
    float sum = 0;
    for (uint32_t i = warp; i < pieces; i += warps * BATCH) {
        float v[BATCH];
        for (int q = 0; q < BATCH; ++q) {
            const uint32_t a = (i + q * warps) & mask, b = shuffle_index(a, bits);
            const uint32_t piece = a ^ ((a ^ b) & take);
            v[q] = READ ? data[(size_t)piece * lanes + lane] : (float)(lane + (piece & 1));
        }
        for (int q = 0; q < BATCH; ++q) {
            for (int k = 0; k < FMA; ++k) sum = fmaf(sum, 0.5f, v[q]);
        }
    }
    out[blockIdx.x * blockDim.x + threadIdx.x] = sum;
}

__global__ void chase(const uint32_t* next, uint32_t lines, uint32_t hops, bool per_warp, uint32_t* out) {
    if (per_warp && threadIdx.x % lanes != 0) return;
    const uint32_t id = blockIdx.x * blockDim.x + threadIdx.x;
    uint32_t at = (uint32_t)((id * 2654435761ull) % lines) * lanes;
    for (uint32_t i = 0; i < hops; ++i) at = next[at];
    out[id] = at;
}

struct shape {
    int grid, block;
};
/// `warps` on each of `sms` SMs. A block holds 32 warps at most, and an SM 48.
shape shape_of(int warps, int sms) {
    const int blocks = warps > 32 ? 2 : 1;
    return {sms * blocks, warps / blocks * (int)lanes};
}

/// Milliseconds on the GPU.
double timed(const std::function<void()>& run) {
    static cudaEvent_t from = nullptr, to = nullptr;
    if (from == nullptr) {
        CHECK(cudaEventCreate(&from));
        CHECK(cudaEventCreate(&to));
    }
    CHECK(cudaEventRecord(from));
    run();
    CHECK(cudaGetLastError());
    CHECK(cudaEventRecord(to));
    CHECK(cudaEventSynchronize(to));
    float ms = 0;
    CHECK(cudaEventElapsedTime(&ms, from, to));
    return ms;
}

/// Reads the GPU's clock every 5 ms. Empty if the system does not show it.
class clock_watch {
public:
    clock_watch() : thread_([this] {
        while (!stop_) {
            std::ifstream f("/sys/class/devfreq/17000000.gpu/cur_freq");
            double hz = 0;
            if (f >> hz) mhz_.push_back(hz / 1e6);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
    }) {}
    std::vector<double> stop() {
        stop_ = true;
        thread_.join();
        return mhz_;
    }

private:
    std::atomic<bool> stop_{false};
    std::vector<double> mhz_;
    std::thread thread_;
};

struct test {
    std::string name;            // the first columns of the CSV
    double work;                 // of one run: GB, or 1e9 reads
    double flops;                // 1e9 operations of one run
    double hops;                 // dependent reads of one chain
    std::function<void()> run;
    std::vector<double> ms, mhz;
};

int main(int argc, char** argv) {
    if (argc > 1) {
        const bool help = std::strcmp(argv[1], "-h") == 0 || std::strcmp(argv[1], "--help") == 0;
        std::fprintf(help ? stdout : stderr, "Usage: jetson_simt\nMeasures for one to two minutes and prints CSV.\n");
        return help ? 0 : 2;
    }
    int devices = 0;
    const cudaError_t found = cudaGetDeviceCount(&devices);
    if (found == cudaErrorNoDevice || found == cudaErrorInsufficientDriver || (found == cudaSuccess && devices == 0)) {
        std::fprintf(stderr, "No CUDA device: %s. Nothing measured.\n", cudaGetErrorString(found));
        return 0;
    }
    CHECK(found);
    cudaDeviceProp gpu;
    CHECK(cudaGetDeviceProperties(&gpu, 0));
    const int sms = gpu.multiProcessorCount;
    std::fprintf(stderr, "%s: %d SMs of %d threads, L2 %d KiB, clock limit %.0f MHz\n", gpu.name, sms,
                 gpu.maxThreadsPerMultiProcessor, gpu.l2CacheSize / 1024, gpu.clockRate / 1e3);

    const size_t bytes = size_t{64} << 20;
    float *data, *out;
    CHECK(cudaMalloc(&data, bytes));
    CHECK(cudaMalloc(&out, (size_t)sms * 2048 * sizeof(float)));
    std::vector<float> host(bytes / sizeof(float));
    for (size_t i = 0; i < host.size(); ++i) host[i] = (float)(i % 5);
    CHECK(cudaMemcpy(data, host.data(), bytes, cudaMemcpyHostToDevice));

    std::vector<test> tests;
    const auto add_stream = [&](auto fma, auto batch, int mib, int warps) {
        constexpr int F = decltype(fma)::value, B = decltype(batch)::value;
        uint32_t bits = 13;   // 1 MiB in pieces of 128 bytes
        while ((1 << (bits - 13)) < mib) ++bits;
        const shape s = shape_of(warps, sms);
        // A whole number of rounds of all warps, so that the work is exactly what is counted.
        const uint32_t round = sms * warps * B;
        const uint32_t pieces = (uint32_t)(std::min(3.0e6, 1.2e5 * warps) * (F > 90 ? 0.5 : 1)) / round * round;
        const char* names[] = {"sequential", "shuffled", "none"};
        for (const order how : {sequential, shuffled, none}) {
            char name[96];
            std::snprintf(name, sizeof name, "stream,%s,%d,%d,%d,%d", names[how], F, B, mib, warps);
            tests.push_back({name, how == none ? 0 : pieces * 128.0 / 1e9, pieces * 2.0 * lanes * F / 1e9, 0,
                             [=] {
                                 if (how == none) {
                                     stream<F, B, false><<<s.grid, s.block>>>(data, bits, pieces, 0, out);
                                 } else {
                                     stream<F, B, true><<<s.grid, s.block>>>(data, bits, pieces,
                                                                            how == shuffled ? ~0u : 0u, out);
                                 }
                             }, {}, {}});
        }
    };
    using std::integral_constant;
    for (const int w : {1, 2, 4, 8, 16, 32, 48}) {
        add_stream(integral_constant<int, 3>{}, integral_constant<int, 1>{}, 32, w);
        add_stream(integral_constant<int, 3>{}, integral_constant<int, 4>{}, 32, w);
        add_stream(integral_constant<int, 24>{}, integral_constant<int, 1>{}, 32, w);
        add_stream(integral_constant<int, 96>{}, integral_constant<int, 1>{}, 32, w);
        add_stream(integral_constant<int, 3>{}, integral_constant<int, 1>{}, 1, w);
    }

    // The chains: one line of 128 bytes per element, in one random cycle.
    const uint32_t lines = bytes / 128;
    std::vector<uint32_t> turn(lines), next((size_t)lines * lanes);
    std::iota(turn.begin(), turn.end(), 0u);
    std::shuffle(turn.begin(), turn.end(), std::mt19937(3));
    for (uint32_t i = 0; i < lines; ++i) next[(size_t)turn[i] * lanes] = turn[(i + 1) % lines] * lanes;
    uint32_t* chain;
    CHECK(cudaMalloc(&chain, bytes));
    CHECK(cudaMemcpy(chain, next.data(), bytes, cudaMemcpyHostToDevice));
    for (const int w : {1, 2, 4, 8, 16, 32, 48}) {
        for (const bool per_warp : {true, false}) {
            const shape s = shape_of(w, sms);
            const uint32_t hops = per_warp ? 20000 : w < 8 ? 10000 : 3000;
            const double chains = (double)s.grid * s.block / (per_warp ? lanes : 1);
            char name[96];
            std::snprintf(name, sizeof name, "chase,%s,,,64,%d", per_warp ? "per_warp" : "per_thread", w);
            tests.push_back({name, chains * hops / 1e9, 0, (double)hops,
                             [=] { chase<<<s.grid, s.block>>>(chain, lines, hops, per_warp, (uint32_t*)out); }, {}, {}});
        }
    }

    const auto heavy = std::find_if(tests.begin(), tests.end(),
                                    [](const test& t) { return t.name == "stream,sequential,3,4,32,48"; });
    const auto heavy_speed = [&] { return heavy->work / timed(heavy->run) * 1e3; };
    const auto now_ms = [] {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };

    std::map<int, std::vector<double>> ramp;
    for (int round = 0; round < 5; ++round) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        const double start = now_ms();
        for (const int at : {20, 50, 100, 200, 400, 800, 1600}) {
            double speed = 0;
            do speed = heavy_speed();
            while (now_ms() - start < at);
            ramp[at].push_back(speed);
        }
    }
    double highest = 0;
    for (const double v : ramp[1600]) highest = std::max(highest, v);
    const auto at_speed = [&] {
        const double start = now_ms();
        while (heavy_speed() < 0.95 * highest) {
            if (now_ms() - start > 5000) {
                std::fputs("the memory does not reach its highest speed again\n", stderr);
                std::exit(1);
            }
        }
    };

    std::mt19937 rng(5);
    std::vector<size_t> plan(tests.size());
    std::iota(plan.begin(), plan.end(), size_t{0});
    int repeated = 0;
    for (int round = 0; round < 7; ++round) {
        std::shuffle(plan.begin(), plan.end(), rng);
        for (const size_t i : plan) {
            for (bool kept = false; !kept;) {
                at_speed();
                clock_watch watch;
                const double ms = timed(tests[i].run);
                const std::vector<double> mhz = watch.stop();
                kept = heavy_speed() >= 0.95 * highest;
                if (!kept && ++repeated > 500) {
                    std::fputs("the memory does not keep its highest speed\n", stderr);
                    return 1;
                }
                if (kept) {
                    tests[i].ms.push_back(ms);
                    tests[i].mhz.insert(tests[i].mhz.end(), mhz.begin(), mhz.end());
                }
            }
        }
    }
    std::fprintf(stderr, "%d measurements repeated\n", repeated);

    // GB/s for a stream, and 1e9 reads per second for a chase
    std::puts("test,order,fma,batch,mib,warps_per_sm,rate,rate_min,rate_max,gflop_s,ns_per_read,runs,mhz_min,mhz_max,at_ms");
    for (auto& [at, v] : ramp) {
        std::sort(v.begin(), v.end());
        std::printf("ramp,sequential,3,4,32,48,%.4g,%.4g,%.4g,,,%zu,,,%d\n", v[v.size() / 2], v.front(), v.back(),
                    v.size(), at);
    }
    for (test& t : tests) {
        std::sort(t.ms.begin(), t.ms.end());
        std::sort(t.mhz.begin(), t.mhz.end());
        const double mid = t.ms[t.ms.size() / 2];
        const auto field = [](bool have, double x) {
            char text[32];
            std::snprintf(text, sizeof text, "%.4g", x);
            return have ? std::string(text) : std::string();
        };
        const bool reads = t.work > 0, clocked = !t.mhz.empty();
        std::printf("%s,%s,%s,%s,%s,%s,%zu,%s,%s,\n", t.name.c_str(), field(reads, t.work / mid * 1e3).c_str(),
                    field(reads, t.work / t.ms.back() * 1e3).c_str(), field(reads, t.work / t.ms.front() * 1e3).c_str(),
                    field(t.flops > 0, t.flops / mid * 1e3).c_str(), field(t.hops > 0, mid * 1e6 / t.hops).c_str(),
                    t.ms.size(), field(clocked, clocked ? t.mhz.front() : 0).c_str(),
                    field(clocked, clocked ? t.mhz.back() : 0).c_str());
    }
    return 0;
}

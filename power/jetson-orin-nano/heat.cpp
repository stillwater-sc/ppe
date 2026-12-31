// heat: power virus for the NVIDIA Jetson Orin Nano (Tegra234): 6x Cortex-A78AE
// (cpu0-3 and cpu4-5, two frequency policies) and the integrated Ampere GPU.
//
// Loads, each with its own throughput counter:
//   CPU fma     NEON FP32 FMA with L1 operands, 2 per cycle         (TFLOP/s)
//   CPU stream  NEON streaming copy between two DRAM buffers         (GB/s, read + write)
//   GPU fma     CUDA kernel, 8 FP32 FMA chains per thread            (TFLOP/s)
//   GPU gemm    cuBLAS FP16 matrix multiply, on the tensor cores     (TFLOP/s)
//   GPU copy    CUDA kernel copying between two DRAM buffers         (GB/s, read + write)
//
// Every second it prints temperatures, clocks, the fan, the power of each rail
// and each load's throughput, and optionally writes them to --csv. At the end
// it prints (and writes to --report) a Markdown summary. It stops at
// --limit-c, after --seconds, or on Ctrl-C.
#include <arm_neon.h>
#include <cublas_v2.h>
#include <cuda_fp16.h>
#include <cuda_runtime.h>
#include <linux/perf_event.h>
#include <pthread.h>
#include <sched.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using ull = unsigned long long;
using steady = std::chrono::steady_clock;
static std::atomic<bool> stop{false};
static std::atomic<int> gpu_ready{0};

struct alignas(64) Counter { std::atomic<ull> v{0}; std::atomic<int> cycles_fd{-1}; };

// One load: what it is called, its unit, and one counter per thread it runs.
struct Load {
    std::string key, engine, what, unit;
    double scale;                       // counts per reported unit
    std::vector<Counter> count;
    Load(std::string k, std::string e, std::string w, std::string u, double s, std::size_t threads)
        : key(std::move(k)), engine(std::move(e)), what(std::move(w)), unit(std::move(u)), scale(s), count(threads) {}
    // Cycles its threads have run, or 0 if any of them is not counted.
    ull cycles() const { ull s = 0; for (auto& c : count) { ull v; int fd = c.cycles_fd; if (fd < 0 || read(fd, &v, sizeof v) != sizeof v) return 0; s += v; } return s; }
    ull total() const { ull s = 0; for (auto& c : count) s += c.v.load(std::memory_order_relaxed); return s; }
};

static void pin(int cpu) {
    cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpu, &s);
    if (pthread_setaffinity_np(pthread_self(), sizeof s, &s)) { std::fprintf(stderr, "cannot pin to cpu%d\n", cpu); std::exit(1); }
}

// Count this thread's user-mode cycles. A pinned thread that never sleeps runs
// all the time, so cycles per second is the core's effective clock. It shows
// hardware throttling, which cpufreq does not report.
static int open_cycles() {
    perf_event_attr a{}; a.size = sizeof a; a.type = PERF_TYPE_HARDWARE; a.config = PERF_COUNT_HW_CPU_CYCLES;
    a.exclude_kernel = 1; a.exclude_hv = 1;
    a.pinned = 1;                                      // never time-shared with other events: a full count or none
    return int(syscall(SYS_perf_event_open, &a, 0, -1, -1, 0));
}

// --- CPU: FMA with L1 operands -----------------------------------------------
// 32 FMAs and 32 loads per step, which the A78AE runs at its peak of 2 FMAs
// per cycle. In assembly because GCC 11 spills the accumulators to the stack
// inside the loop when it is written with intrinsics, which costs 24%.
// v0-15 += p * 0.5, then += q * -0.5 with q equal to p: each accumulator comes
// back to where it started, so no overflow or denormals however long it runs.
static void cpu_fma(int cpu, Counter& count) {
    pin(cpu);
    count.cycles_fd = open_cycles();
    alignas(64) float buf[128];                        // 512 bytes, stays in L1
    for (int i = 0; i < 128; ++i) buf[i] = 0.5f + (i % 64) * 1e-3f;
    constexpr long steps = 65536;
    constexpr ull flops_per_pass = steps * 32ull * 4 * 2;
    while (!stop.load(std::memory_order_relaxed)) {
        long n = steps;
        asm volatile(
            "fmov v30.4s, #0.5; fmov v31.4s, #-0.5;"
            "movi v0.4s, #0; movi v1.4s, #0; movi v2.4s, #0; movi v3.4s, #0;"
            "movi v4.4s, #0; movi v5.4s, #0; movi v6.4s, #0; movi v7.4s, #0;"
            "movi v8.4s, #0; movi v9.4s, #0; movi v10.4s, #0; movi v11.4s, #0;"
            "movi v12.4s, #0; movi v13.4s, #0; movi v14.4s, #0; movi v15.4s, #0;"
            "1:"
            "ldp q16, q17, [%[p], #0]; ldp q18, q19, [%[p], #32]; ldp q20, q21, [%[p], #64]; ldp q22, q23, [%[p], #96];"
            "fmla v0.4s, v16.4s, v30.4s; fmla v1.4s, v17.4s, v30.4s; fmla v2.4s, v18.4s, v30.4s; fmla v3.4s, v19.4s, v30.4s;"
            "fmla v4.4s, v20.4s, v30.4s; fmla v5.4s, v21.4s, v30.4s; fmla v6.4s, v22.4s, v30.4s; fmla v7.4s, v23.4s, v30.4s;"
            "ldp q16, q17, [%[p], #128]; ldp q18, q19, [%[p], #160]; ldp q20, q21, [%[p], #192]; ldp q22, q23, [%[p], #224];"
            "fmla v8.4s, v16.4s, v30.4s; fmla v9.4s, v17.4s, v30.4s; fmla v10.4s, v18.4s, v30.4s; fmla v11.4s, v19.4s, v30.4s;"
            "fmla v12.4s, v20.4s, v30.4s; fmla v13.4s, v21.4s, v30.4s; fmla v14.4s, v22.4s, v30.4s; fmla v15.4s, v23.4s, v30.4s;"
            "ldp q16, q17, [%[p], #256]; ldp q18, q19, [%[p], #288]; ldp q20, q21, [%[p], #320]; ldp q22, q23, [%[p], #352];"
            "fmla v0.4s, v16.4s, v31.4s; fmla v1.4s, v17.4s, v31.4s; fmla v2.4s, v18.4s, v31.4s; fmla v3.4s, v19.4s, v31.4s;"
            "fmla v4.4s, v20.4s, v31.4s; fmla v5.4s, v21.4s, v31.4s; fmla v6.4s, v22.4s, v31.4s; fmla v7.4s, v23.4s, v31.4s;"
            "ldp q16, q17, [%[p], #384]; ldp q18, q19, [%[p], #416]; ldp q20, q21, [%[p], #448]; ldp q22, q23, [%[p], #480];"
            "fmla v8.4s, v16.4s, v31.4s; fmla v9.4s, v17.4s, v31.4s; fmla v10.4s, v18.4s, v31.4s; fmla v11.4s, v19.4s, v31.4s;"
            "fmla v12.4s, v20.4s, v31.4s; fmla v13.4s, v21.4s, v31.4s; fmla v14.4s, v22.4s, v31.4s; fmla v15.4s, v23.4s, v31.4s;"
            "subs %[n], %[n], #1; b.ne 1b"
            : [n] "+r"(n) : [p] "r"(buf)
            : "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9",
              "v10", "v11", "v12", "v13", "v14", "v15", "v16", "v17", "v18", "v19",
              "v20", "v21", "v22", "v23", "v30", "v31", "cc", "memory");
        count.v.fetch_add(flops_per_pass, std::memory_order_relaxed);
    }
}

// --- CPU: DRAM streaming copy ------------------------------------------------
static void cpu_stream(int cpu, std::size_t bytes, Counter& count) {
    pin(cpu);
    count.cycles_fd = open_cycles();
    const std::size_t n = bytes / sizeof(float);
    std::unique_ptr<float[]> src(new float[n]), dst(new float[n]);
    for (std::size_t i = 0; i < n; ++i) { src[i] = float(i & 1023); dst[i] = 0; }
    constexpr std::size_t chunk = (1u << 20) / sizeof(float);   // 1 MiB per count
    std::size_t off = 0;
    while (!stop.load(std::memory_order_relaxed)) {
        const float* s = src.get() + off; float* d = dst.get() + off;
        for (std::size_t i = 0; i < chunk; i += 16) {
            float32x4_t v0 = vld1q_f32(s + i), v1 = vld1q_f32(s + i + 4);
            float32x4_t v2 = vld1q_f32(s + i + 8), v3 = vld1q_f32(s + i + 12);
            vst1q_f32(d + i, v0); vst1q_f32(d + i + 4, v1);
            vst1q_f32(d + i + 8, v2); vst1q_f32(d + i + 12, v3);
        }
        asm volatile("" : : "r"(d) : "memory");        // the stores are observable
        count.v.fetch_add(2 * chunk * sizeof(float), std::memory_order_relaxed);
        off += chunk; if (off + chunk > n) off = 0;
    }
}

// --- GPU ---------------------------------------------------------------------
#define CU(x) do { cudaError_t r_ = (x); if (r_ != cudaSuccess) { std::fprintf(stderr, "%s: %s\n", #x, cudaGetErrorString(r_)); std::_Exit(1); } } while (0)
#define CB(x) do { cublasStatus_t r_ = (x); if (r_ != CUBLAS_STATUS_SUCCESS) { std::fprintf(stderr, "%s: %s\n", #x, cublasGetStatusString(r_)); std::_Exit(1); } } while (0)

// The two CUDA kernels (kernels.cu): each call enqueues one launch on st.
void launch_fma(float* out, int threads, int iters, cudaStream_t st);        // 32 FP32 FMAs per thread and iteration
void launch_copy(void* dst, const void* src, std::size_t bytes, cudaStream_t st);

// Keep the GPU fed: three batches in flight, each about 30 ms of work, and
// count a batch only once it has completed. launch() enqueues one unit.
template <class F>
static void pump(cudaStream_t st, F launch, ull per_unit, Counter& count) {
    int reps = 1;
    launch(); CU(cudaStreamSynchronize(st));                       // warm up
    for (;;) {
        auto t0 = steady::now();
        for (int i = 0; i < reps; ++i) launch();
        CU(cudaStreamSynchronize(st));
        double ms = std::chrono::duration<double, std::milli>(steady::now() - t0).count();
        if (ms > 15 || reps >= 4096) { reps = std::max(1, int(reps * 30 / ms)); break; }
        reps *= 2;
    }
    constexpr int depth = 3;
    cudaEvent_t ev[depth]; bool pending[depth] = {};
    for (auto& e : ev) CU(cudaEventCreateWithFlags(&e, cudaEventBlockingSync | cudaEventDisableTiming));
    ++gpu_ready;
    for (int k = 0; !stop.load(std::memory_order_relaxed); k = (k + 1) % depth) {
        if (pending[k]) { CU(cudaEventSynchronize(ev[k])); count.v.fetch_add(per_unit * reps, std::memory_order_relaxed); }
        for (int i = 0; i < reps; ++i) launch();
        CU(cudaEventRecord(ev[k], st)); pending[k] = true;
    }
    CU(cudaStreamSynchronize(st));
}

static void gpu_fma(Counter& count) {
    cudaStream_t st; CU(cudaStreamCreate(&st));
    constexpr int threads = 256 * 512, iters = 4096;
    float* out; CU(cudaMalloc(&out, sizeof(float) * threads));
    pump(st, [&] { launch_fma(out, threads, iters, st); CU(cudaGetLastError()); },
         ull(threads) * iters * 32 * 2, count);
}

static void gpu_gemm(int n, Counter& count) {
    cudaStream_t st; CU(cudaStreamCreate(&st));
    cublasHandle_t h; CB(cublasCreate(&h)); CB(cublasSetStream(h, st));
    const std::size_t nn = std::size_t(n) * n;
    std::vector<__half> host(nn);
    __half *A, *B, *C; for (auto p : {&A, &B, &C}) CU(cudaMalloc(p, nn * sizeof(__half)));
    // N(0, 1/n) entries keep the product near 1/sqrt(n), well inside FP16.
    std::mt19937 rng(2); std::normal_distribution<float> dist(0.f, 1.f / std::sqrt(float(n)));
    for (auto p : {A, B}) { for (auto& x : host) x = __float2half(dist(rng)); CU(cudaMemcpy(p, host.data(), nn * sizeof(__half), cudaMemcpyHostToDevice)); }
    const __half one = __float2half(1.f), zero = __float2half(0.f);
    pump(st, [&] { CB(cublasHgemm(h, CUBLAS_OP_N, CUBLAS_OP_N, n, n, n, &one, A, n, B, n, &zero, C, n)); },
         2ull * n * n * n, count);
    CU(cudaMemcpy(host.data(), C, nn * sizeof(__half), cudaMemcpyDeviceToHost));
    double ss = 0; for (auto& x : host) { double v = __half2float(x); ss += v * v; }
    std::printf("gemm check: output rms x sqrt(n) = %.3f (expect 1)\n", std::sqrt(ss / nn * n));
}

static void gpu_copy(std::size_t bytes, Counter& count) {
    cudaStream_t st; CU(cudaStreamCreate(&st));
    void *src, *dst; CU(cudaMalloc(&src, bytes)); CU(cudaMalloc(&dst, bytes)); CU(cudaMemset(src, 0x3c, bytes));
    pump(st, [&] { launch_copy(dst, src, bytes, st); CU(cudaGetLastError()); }, 2ull * bytes, count);
}

// --- Monitor -----------------------------------------------------------------
static long read_long(const std::string& p) { std::ifstream f(p); long v; return (f >> v) ? v : -1; }
static std::string read_word(const fs::path& p) { std::ifstream f(p); std::string s; f >> s; return s; }
static std::string hwmon(const char* name) {
    for (auto& e : fs::directory_iterator("/sys/class/hwmon")) if (read_word(e.path() / "name") == name) return e.path().string();
    return "";
}
static std::string power_mode() {
    std::string s; char b[256];
    if (std::FILE* p = popen("nvpmodel -q 2>/dev/null", "r")) {
        while (std::fgets(b, sizeof b, p)) if (const char* m = std::strstr(b, "Power Mode: ")) { s = m + 12; s.erase(s.find_last_not_of("\r\n ") + 1); }
        pclose(p);
    }
    return s.empty() ? "unknown" : s;
}
static bool parse_cpus(const char* s, std::vector<int>& v) {      // "0-3", "2" or "none"
    v.clear(); if (!std::strcmp(s, "none")) return true;
    int lo, hi, used = 0;
    if (std::sscanf(s, "%d-%d%n", &lo, &hi, &used) != 2) { if (std::sscanf(s, "%d%n", &lo, &used) != 1) return false; hi = lo; }
    if (s[used] || lo < 0 || hi < lo || hi > 5) return false;
    for (int c = lo; c <= hi; ++c) v.push_back(c);
    return true;
}
struct Stat { double sum = 0, best = 0; std::vector<double> all;
    void add(double v) { sum += v; best = std::max(best, v); all.push_back(v); }
    double mean() const { return all.empty() ? 0 : sum / all.size(); }
    double last(std::size_t w) const { std::size_t n = all.size(), k = std::min(n, w); double s = 0; for (std::size_t i = n - k; i < n; ++i) s += all[i]; return k ? s / k : 0; }
};

int main(int argc, char** argv) {
    int seconds = 600, gemm_n = 2048; double limit_c = 95; std::size_t mem_mib = 256;
    std::vector<int> fma_cpus{0, 1, 2, 3}, mem_cpus{4, 5};
    std::string gpu = "gemm", csv_path, report_path;
    auto usage = [&](int rc) {
        std::fprintf(rc ? stderr : stdout,
            "usage: %s [--seconds N] [--limit-c T] [--fma-cpus 0-3|none] [--mem-cpus 4-5|none]\n"
            "          [--mem-mib M] [--gpu none|LOAD[,LOAD...]] [--gemm-n N] [--csv FILE] [--report FILE]\n"
            "LOAD is fma, gemm or copy\n", argv[0]);
        return rc;
    };
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--help") return usage(0);
        if (i + 1 >= argc) return usage(2);
        const char* v = argv[++i];
        if (a == "--seconds") seconds = std::atoi(v);
        else if (a == "--limit-c") limit_c = std::atof(v);
        else if (a == "--fma-cpus") { if (!parse_cpus(v, fma_cpus)) return usage(2); }
        else if (a == "--mem-cpus") { if (!parse_cpus(v, mem_cpus)) return usage(2); }
        else if (a == "--mem-mib") mem_mib = std::strtoul(v, nullptr, 10);
        else if (a == "--gpu") gpu = v;
        else if (a == "--gemm-n") gemm_n = std::atoi(v);
        else if (a == "--csv") csv_path = v;
        else if (a == "--report") report_path = v;
        else return usage(2);
    }
    if (seconds < 1 || !std::isfinite(limit_c) || limit_c <= 0 || mem_mib < 1 || mem_mib > 1024 || gemm_n < 64 || gemm_n > 8192) return usage(2);
    for (int c : fma_cpus) if (std::count(mem_cpus.begin(), mem_cpus.end(), c)) { std::fprintf(stderr, "cpu%d is in both CPU loads\n", c); return 2; }
    bool g_fma = false, g_gemm = false, g_copy = false;
    if (gpu != "none") { std::stringstream ss(gpu); for (std::string t; std::getline(ss, t, ',');) {
        if (t == "fma") g_fma = true; else if (t == "gemm") g_gemm = true; else if (t == "copy") g_copy = true; else return usage(2); } }

    // Sensors. Refuse to run without a temperature to stop on.
    struct Zone { std::string type, path; };
    std::vector<Zone> zones; std::string fan_state; std::vector<std::string> cool;
    for (auto& e : fs::directory_iterator("/sys/class/thermal")) {
        std::string f = e.path().filename().string(), ty = read_word(e.path() / "type");
        if (f.rfind("thermal_zone", 0) == 0) { std::string p = (e.path() / "temp").string(); if (read_long(p) > 0) zones.push_back({ty, p}); }   // the cv zones cannot be read
        else if (ty == "pwm-fan") fan_state = (e.path() / "cur_state").string();
        else if (ty.rfind("cpufreq-", 0) == 0 || ty.rfind("devfreq-", 0) == 0) cool.push_back((e.path() / "cur_state").string());
    }
    if (zones.empty()) { std::fprintf(stderr, "no readable thermal zone: refusing to run\n"); return 1; }
    // Read every zone. Returns why to stop, or "" to go on: the limit is
    // reached, or a zone that could be read no longer can (three tries).
    std::string reason = "duration"; bool failed = false;
    std::vector<double> temp(zones.size()); double peak_c = 0; std::string peak_zone;   // the peak covers GPU start-up too
    auto check_temps = [&]() -> std::string {
        for (std::size_t i = 0; i < zones.size(); ++i) {
            long t = read_long(zones[i].path);
            for (int k = 0; k < 2 && t <= 0; ++k) { std::this_thread::sleep_for(std::chrono::milliseconds(10)); t = read_long(zones[i].path); }
            if (t <= 0) { failed = true; return "unreadable sensor: " + zones[i].type; }
            temp[i] = t / 1000.0;
            if (temp[i] > peak_c) { peak_c = temp[i]; peak_zone = zones[i].type; }
        }
        for (std::size_t i = 0; i < zones.size(); ++i) if (temp[i] >= limit_c) return "limit: " + zones[i].type;
        return "";
    };
    if (auto why = check_temps(); !why.empty()) { std::fprintf(stderr, "not starting, %s\n", why.c_str()); return 1; }
    const double start_c = *std::max_element(temp.begin(), temp.end());
    const std::string ina = hwmon("ina3221"), tach = hwmon("pwm_tach"), oc = hwmon("soctherm_oc");
    // Over-current events: 1 under-voltage, 2 average and 3 instantaneous VDD_IN power.
    auto oc_event = [&](int i) { return oc.empty() ? 0L : std::max(0L, read_long(oc + "/oc" + std::to_string(i + 1) + "_event_cnt")); };
    const std::string cf = "/sys/devices/system/cpu/cpufreq/policy", gf = "/sys/class/devfreq/17000000.gpu/";
    const std::string clk_path[3] = {cf + "0/scaling_cur_freq", cf + "4/scaling_cur_freq", gf + "cur_freq"};
    const std::string cap_path[3] = {cf + "0/scaling_max_freq", cf + "4/scaling_max_freq", gf + "max_freq"};
    const long clk_div[3] = {1000, 1000, 1000000}; const char* clk_name[3] = {"cpu0-3", "cpu4-5", "GPU"};
    long cap[3]; for (int i = 0; i < 3; ++i) cap[i] = read_long(cap_path[i]) / clk_div[i];
    const std::string mode = power_mode();

    std::signal(SIGINT, [](int) { stop = true; });
    std::signal(SIGTERM, [](int) { stop = true; });

    std::vector<std::unique_ptr<Load>> loads; std::vector<std::thread> th;
    auto add = [&](const char* k, std::string e, const char* w, const char* u, double s, std::size_t n) -> Load& {
        loads.push_back(std::make_unique<Load>(k, std::move(e), w, u, s, n)); return *loads.back(); };
    auto cores = [](const std::vector<int>& c) { return std::to_string(c.size()) + " x Cortex-A78AE (cpu" + std::to_string(c.front()) + (c.size() > 1 ? "-" + std::to_string(c.back()) : "") + ")"; };
    int ngpu = g_fma + g_gemm + g_copy;
    // GPU first: allocation and calibration, before the CPU cores are busy.
    if (ngpu) {
        CU(cudaSetDeviceFlags(cudaDeviceScheduleBlockingSync));    // waiting must not take CPU time from the CPU loads
        cudaDeviceProp p; CU(cudaGetDeviceProperties(&p, 0)); std::printf("GPU: %s, %d SMs\n", p.name, p.multiProcessorCount);
    }
    if (g_fma)  { auto& l = add("gpu_fma_tflops", "GPU", "CUDA FP32 FMA", "TFLOP/s", 1e12, 1); th.emplace_back([&l] { gpu_fma(l.count[0]); }); }
    if (g_gemm) { auto& l = add("gpu_gemm_tflops", "GPU tensor cores", "cuBLAS FP16 gemm", "TFLOP/s", 1e12, 1); th.emplace_back([&l, gemm_n] { gpu_gemm(gemm_n, l.count[0]); }); }
    if (g_copy) { auto& l = add("gpu_copy_gbs", "GPU", "DRAM copy", "GB/s", 1e9, 1); th.emplace_back([&l, mem_mib] { gpu_copy(mem_mib << 20, l.count[0]); }); }
    while (gpu_ready < ngpu && !stop) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (auto why = check_temps(); !why.empty()) { reason = why; stop = true; }
    }
    if (!fma_cpus.empty()) { auto& l = add("cpu_fma_tflops", cores(fma_cpus), "NEON FP32 FMA", "TFLOP/s", 1e12, fma_cpus.size());
        for (std::size_t i = 0; i < fma_cpus.size() && !stop; ++i) th.emplace_back([&l, i, c = fma_cpus[i]] { cpu_fma(c, l.count[i]); }); }
    if (!mem_cpus.empty()) { auto& l = add("cpu_stream_gbs", cores(mem_cpus), "DRAM streaming copy", "GB/s", 1e9, mem_cpus.size());
        for (std::size_t i = 0; i < mem_cpus.size() && !stop; ++i) th.emplace_back([&l, i, c = mem_cpus[i], mem_mib] { cpu_stream(c, mem_mib << 20, l.count[i]); }); }

    std::printf("heat: power mode %s, clock caps %ld/%ld/%ld MHz (cpu0-3, cpu4-5, GPU); %d s, stop at %.0f C\n", mode.c_str(), cap[0], cap[1], cap[2], seconds, limit_c);
    std::printf("%5s %5s %5s %5s  %5s %5s %4s %5s %2s  %6s %6s %6s %3s %3s ", "t[s]", "cpu C", "gpu C", "soc C", "cpu0", "cpu4", "gpu", "fan", "st", "IN W", "CGC W", "SOC W", "oc", "thr");
    for (auto& l : loads) std::printf(" %15s", l->key.c_str());
    std::printf("\n");
    std::FILE* csv = nullptr;
    if (!csv_path.empty()) {
        if (!(csv = std::fopen(csv_path.c_str(), "w"))) { std::perror(csv_path.c_str()); stop = true; for (auto& t : th) t.join(); return 1; }
        std::fprintf(csv, "t_s,cpu_c,gpu_c,soc_max_c,tj_c,cpu0_mhz,cpu4_mhz,gpu_mhz,fan_rpm,fan_state,vdd_in_w,vdd_in_peak_w,vdd_cpu_gpu_cv_w,vdd_soc_w,oc1_undervoltage,oc2_average,oc3_instantaneous,cooling_active");
        for (auto& l : loads) std::fprintf(csv, ",%s", l->key.c_str());
        for (auto& l : loads) if (l->key.rfind("cpu_", 0) == 0) std::fprintf(csv, ",%s_eff_mhz", l->key.substr(0, l->key.rfind('_')).c_str());
        std::fprintf(csv, "\n");
    }

    std::vector<Stat> rate(loads.size()), eff(loads.size()); std::vector<ull> prev_cyc; for (auto& l : loads) prev_cyc.push_back(l->cycles());
    std::vector<ull> prev; for (auto& l : loads) prev.push_back(l->total());
    Stat rail[3]; double peak_in = 0; std::size_t n = 0;
    long below[3] = {}, cooled = 0; long oc0[3], oce[3] = {}; for (int i = 0; i < 3; ++i) oc0[i] = oc_event(i);
    auto t0 = steady::now(), tp = t0;
    for (int s = 1; !stop; ++s) {
        // Power is sampled five times a second, everything else once.
        double w[3] = {}, in_peak = 0; int nw[3] = {};   // 0 W in the CSV means not measured
        for (int q = 1; q <= 5 && !stop; ++q) {
            std::this_thread::sleep_until(t0 + std::chrono::seconds(s - 1) + std::chrono::milliseconds(200 * q));
            if (ina.empty()) continue;
            for (int r = 0; r < 3; ++r) { std::string i = std::to_string(r + 1);
                long mv = read_long(ina + "/in" + i + "_input"), ma = read_long(ina + "/curr" + i + "_input");
                if (mv < 0 || ma < 0) continue;
                double x = mv * 1e-3 * ma * 1e-3;
                w[r] += x; ++nw[r]; if (r == 0) in_peak = std::max(in_peak, x); }
        }
        if (stop) break;
        auto tn = steady::now(); double dt = std::chrono::duration<double>(tn - tp).count(); tp = tn;
        std::vector<double> x(loads.size()), e(loads.size());
        for (std::size_t i = 0; i < loads.size(); ++i) { ull c = loads[i]->total(); x[i] = (c - prev[i]) / dt / loads[i]->scale; prev[i] = c; rate[i].add(x[i]);
            ull y = loads[i]->cycles(); if (y > prev_cyc[i] && prev_cyc[i]) { e[i] = (y - prev_cyc[i]) / dt / 1e6 / loads[i]->count.size(); eff[i].add(e[i]); }   // else 0: not measured
            prev_cyc[i] = y; }
        for (int r = 0; r < 3; ++r) if (nw[r]) { w[r] /= nw[r]; rail[r].add(w[r]); }
        peak_in = std::max(peak_in, in_peak);
        double cpu = 0, gpuc = 0, soc = 0, tj = 0;
        const std::string why = check_temps();
        for (std::size_t i = 0; i < zones.size(); ++i) { const Zone& z = zones[i]; double c = temp[i];
            if (z.type == "cpu-thermal") cpu = c; else if (z.type == "gpu-thermal") gpuc = c; else if (z.type == "tj-thermal") tj = c;
            else if (z.type.rfind("soc", 0) == 0) soc = std::max(soc, c); }
        long clk[3]; for (int i = 0; i < 3; ++i) { clk[i] = read_long(clk_path[i]) / clk_div[i]; if (clk[i] < cap[i] * 0.98) ++below[i]; }
        long rpm = tach.empty() ? -1 : read_long(tach + "/rpm"), fst = fan_state.empty() ? -1 : read_long(fan_state);
        for (int i = 0; i < 3; ++i) oce[i] = oc_event(i) - oc0[i];
        bool thr = false; for (auto& c : cool) thr |= read_long(c) > 0; cooled += thr;
        std::printf("%5d %5.1f %5.1f %5.1f  %5ld %5ld %4ld %5ld %2ld  %6.2f %6.2f %6.2f %3ld %3d ", s, cpu, gpuc, soc, clk[0], clk[1], clk[2], rpm, fst, w[0], w[1], w[2], oce[0] + oce[1] + oce[2], int(thr));
        for (double v : x) std::printf(" %15.3f", v);
        std::printf("\n"); std::fflush(stdout);
        if (csv) {
            std::fprintf(csv, "%d,%.1f,%.1f,%.1f,%.1f,%ld,%ld,%ld,%ld,%ld,%.3f,%.3f,%.3f,%.3f,%ld,%ld,%ld,%d", s, cpu, gpuc, soc, tj, clk[0], clk[1], clk[2], rpm, fst, w[0], in_peak, w[1], w[2], oce[0], oce[1], oce[2], int(thr));
            for (double v : x) std::fprintf(csv, ",%.4f", v);
            for (std::size_t i = 0; i < loads.size(); ++i) if (loads[i]->key.rfind("cpu_", 0) == 0) std::fprintf(csv, ",%.0f", e[i]);
            std::fprintf(csv, "\n"); std::fflush(csv);
        }
        ++n;
        if (csv && std::ferror(csv)) { std::fprintf(stderr, "cannot write %s\n", csv_path.c_str()); reason = "CSV write error"; failed = true; stop = true; }
        if (!why.empty()) { reason = why; stop = true; }
        else if (s >= seconds) stop = true;
    }
    if (reason == "duration" && n < std::size_t(seconds)) reason = "interrupted";   // a signal, at any point of a pass
    for (auto& t : th) t.join();
    if (csv && std::fclose(csv) != 0) { std::perror(csv_path.c_str()); failed = true; }

    std::ostringstream r; char line[320];
    auto row = [&](const std::string& a, const std::string& b, const char* u, const Stat& st, double best) {
        std::snprintf(line, sizeof line, "| %s | %s | %s | %.3f | %.3f | %.3f |\n", a.c_str(), b.c_str(), u, st.mean(), st.last(60), best); r << line; };
    r << "| Engine | Load | Unit | Mean | Sustained (last 60 s) | Best second |\n|---|---|---|---:|---:|---:|\n";
    for (std::size_t i = 0; i < loads.size(); ++i) row(loads[i]->engine, loads[i]->what, loads[i]->unit.c_str(), rate[i], rate[i].best);
    if (!ina.empty()) { const char* names[3] = {"VDD_IN (module)", "VDD_CPU_GPU_CV", "VDD_SOC"};
        for (int i = 0; i < 3; ++i) row(names[i], "power", "W", rail[i], rail[i].best); }
    std::snprintf(line, sizeof line, "\n%zu s, stopped by %s; power mode %s; start %.1f C, peak %.1f C (%s); peak VDD_IN sample %.2f W\n",
                  n, reason.c_str(), mode.c_str(), start_c, peak_c, peak_zone.c_str(), peak_in); r << line;
    r << "Seconds the reported clock was below 98% of the cap:";
    for (int i = 0; i < 3; ++i) r << (i ? ", " : " ") << clk_name[i] << " " << below[i] << " (cap " << cap[i] << " MHz)";
    r << "; seconds with thermal cooling active: " << cooled << "\nOver-current events: " << oce[0] << " under-voltage, " << oce[1] << " average power, " << oce[2] << " instantaneous power\n";
    for (std::size_t i = 0; i < loads.size(); ++i) if (eff[i].best > 0) {
        std::snprintf(line, sizeof line, "Effective clock, %s: mean %.0f MHz, last 60 s %.0f MHz\n", loads[i]->engine.c_str(), eff[i].mean(), eff[i].last(60)); r << line; }
    std::printf("\n%s", r.str().c_str());
    if (!report_path.empty()) { std::ofstream o(report_path); o << r.str(); o.flush(); if (!o) { std::perror(report_path.c_str()); return 1; } }
    return failed ? 1 : 0;
}

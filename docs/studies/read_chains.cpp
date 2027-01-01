// Read bandwidth of one core against the number of independent vector sums.
//
// Companion to docs/studies/layer-bandwidth.md. Not part of the CMake build:
//   g++ -O3 -march=native -std=c++20 -o read_chains docs/studies/read_chains.cpp
//   taskset -c 4 ./read_chains 24 640 12800 102400      (buffer sizes in KiB)
//
// A sum kept in one register is a chain: each add waits for the one before. Too few chains
// and the loop measures the adder, not the memory. The vectors are explicit, so the result
// does not depend on whether the compiler vectorizes the loop.
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#if defined(__AVX512F__)
constexpr std::size_t W = 64;
#elif defined(__AVX__)
constexpr std::size_t W = 32;
#else
constexpr std::size_t W = 16;
#endif
typedef double V __attribute__((vector_size(W), may_alias));
constexpr std::size_t E = W / sizeof(double);
volatile double keep;

template <int K>
__attribute__((noinline)) double read_all(const double* a, std::size_t n, std::size_t passes) {
    V s0{}, s1{}, s2{}, s3{}, s4{}, s5{}, s6{}, s7{}, s8{}, s9{}, s10{}, s11{};
    for (std::size_t p = 0; p < passes; ++p) {
        const V* q = reinterpret_cast<const V*>(a);
        const V* const end = q + n / E / K * K;
        for (; q < end; q += K) {
            s0 += q[0];
            if constexpr (K > 1) s1 += q[1];
            if constexpr (K > 2) { s2 += q[2]; s3 += q[3]; }
            if constexpr (K > 4) { s4 += q[4]; s5 += q[5]; s6 += q[6]; s7 += q[7]; }
            if constexpr (K > 8) { s8 += q[8]; s9 += q[9]; s10 += q[10]; s11 += q[11]; }
        }
        asm volatile("" ::: "memory");   // the next pass has to load again
    }
    const V t = s0 + s1 + s2 + s3 + s4 + s5 + s6 + s7 + s8 + s9 + s10 + s11;
    double r = 0;
    for (std::size_t j = 0; j < E; ++j) r += t[j];
    return r;
}

// Median of nine samples. Each sample reads at least 256 MiB, or the buffer once.
template <int K>
void measure(const double* a, std::size_t n, const char* kib) {
    const std::size_t passes = std::max<std::size_t>(1, (std::size_t{256} << 20) / (n * 8));
    const double bytes = static_cast<double>(n / E / K * K * W) * static_cast<double>(passes);
    std::vector<double> v;
    keep = read_all<K>(a, n, 1);
    for (int r = 0; r < 9; ++r) {
        const auto t0 = std::chrono::steady_clock::now();
        keep = read_all<K>(a, n, passes);
        v.push_back(bytes / std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / 1e9);
    }
    std::sort(v.begin(), v.end());
    std::printf("%s,%zu,%d,%.2f\n", kib, W, K, v[4]);
}

int main(int argc, char** argv) {
    if (argc < 2 || !std::strcmp(argv[1], "--help") || !std::strcmp(argv[1], "-h")) {
        std::puts("usage: read_chains KIB...   prints CSV: buffer KiB, vector bytes, sums, GB/s");
        return 0;
    }
    std::puts("working_set_kib,vector_bytes,sums,gbs");
    for (int k = 1; k < argc; ++k) {
        const std::size_t n = std::strtoull(argv[k], nullptr, 10) * 1024 / sizeof(double);
        if (n < 64) continue;
        std::vector<double> buf(n + 8, 1.0);
        const double* p = buf.data();
        while (reinterpret_cast<std::uintptr_t>(p) % 64) ++p;
        measure<1>(p, n, argv[k]);
        measure<2>(p, n, argv[k]);
        measure<4>(p, n, argv[k]);
        measure<8>(p, n, argv[k]);
        measure<12>(p, n, argv[k]);
    }
}

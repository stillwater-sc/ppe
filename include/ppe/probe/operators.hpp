// operators.hpp -- operators that trace out a roofline, with exact counts.
//
// A roofline is a claim about code: at F operations per byte a core reaches
// min(peak, F x bandwidth). These kernels test the claim. Each comes with the
// number of operations it does and the number of bytes it moves, so a measured
// time gives one point.
//
// WHICH BYTES. The roofline divides by the traffic between the core and the level
// that holds the data. Here an element counts once each time a loop comes back to
// it after going through the rest of the data, and again when it is written.
// What a loop still has in registers or in a small L1 block is not counted twice.
// So a 5-point stencil moves 16 bytes per point, not 48. One thing is left out: a
// store to a line that is not in the cache reads the line first, so the hardware
// moves up to 8 bytes more per double written.
//
// Everything is double precision and runs on one thread. The vectors have the
// width of the BUILD, so a portable build stays below the machine's peak.
#pragma once

#include <ppe/probe/stream.hpp>

#include <cmath>
#include <cstddef>
#include <numbers>
#include <numeric>
#include <utility>
#include <vector>

namespace ppe::probe {

namespace simd {

/// Whether fmadd is one instruction that the compiler cannot take apart.
#if defined(__AVX512F__) || (defined(__AVX__) && defined(__FMA__)) || defined(__aarch64__) || \
    defined(_M_ARM64)
inline constexpr bool fused = true;
#else
inline constexpr bool fused = false;
#endif

/// a * b + c. Two operations, whether or not the build can fuse them.
#if defined(__AVX512F__)
inline vec fmadd(vec a, vec b, vec c) { return _mm512_fmadd_pd(a, b, c); }
#elif defined(__AVX__) && defined(__FMA__)
inline vec fmadd(vec a, vec b, vec c) { return _mm256_fmadd_pd(a, b, c); }
#elif defined(__AVX__)
inline vec fmadd(vec a, vec b, vec c) { return _mm256_add_pd(_mm256_mul_pd(a, b), c); }
#elif defined(__SSE2__) || defined(_M_X64)
inline vec fmadd(vec a, vec b, vec c) { return _mm_add_pd(_mm_mul_pd(a, b), c); }
#elif defined(__aarch64__) || defined(_M_ARM64)
inline vec fmadd(vec a, vec b, vec c) { return vfmaq_f64(c, a, b); }
#else
inline vec fmadd(vec a, vec b, vec c) { return a * b + c; }
#endif

inline double reduce(vec v) {
    double x[lanes];
    store(x, v);
    double s = 0.0;
    for (const double e : x) s += e;
    return s;
}

/// Vectors worked on side by side: as many as the registers hold next to the
/// operands. An FMA takes about 4 cycles, so a core that starts 4 per cycle needs 16.
#if defined(__AVX512F__) || defined(__aarch64__) || defined(_M_ARM64)
inline constexpr std::size_t chains = 24;
#else
inline constexpr std::size_t chains = 12;
#endif

}  // namespace simd

/// Operations and bytes of one call.
struct op_count {
    double flops = 0.0;
    double bytes = 0.0;
    double intensity() const { return bytes > 0.0 ? flops / bytes : 0.0; }
};

/// Doubles per iteration of the vector kernels below. Lengths must be a multiple.
inline constexpr std::size_t op_step = simd::chains * simd::lanes;

namespace detail {

/// Sum of v[First .. First + N), as a tree: a chain would take its full latency for
/// every vector.
template <std::size_t First, std::size_t N>
inline simd::vec tree_sum(const simd::vec* v) {
    if constexpr (N == 1) {
        return v[First];
    } else {
        return simd::add(tree_sum<First, N / 2>(v), tree_sum<First + N / 2, N - N / 2>(v));
    }
}

/// The step of the synthetic kernel adds 1/4 to x with a multiplication and an
/// addition, x + 1/2 * 1/2, with x as the sum: AArch64's FMA overwrites that
/// operand. With x as a factor each step needed a copy as well, and the kernel
/// stayed at a quarter of a Cortex-A78's peak. A build without FMA has to use x as a
/// factor, x * 1 + 1/4: the compiler would calculate 1/2 * 1/2 only once.
inline simd::vec fma_step(simd::vec x, simd::vec a, simd::vec b) {
    if constexpr (simd::fused) return simd::fmadd(a, b, x);
    else return simd::fmadd(x, a, b);
}

/// The constants a and b of fma_step, read in a way that hides them from the compiler.
inline double step_a() {
    static const volatile double a = simd::fused ? 0.5 : 1.0;
    return a;
}
inline double step_b() {
    static const volatile double b = simd::fused ? 0.5 : 0.25;
    return b;
}

template <std::size_t... J>
inline simd::vec fma_block(const double* p, std::size_t k, simd::vec a, simd::vec b,
                           std::index_sequence<J...>) {
    using namespace simd;
    vec v[] = {load(p + J * lanes)...};
    for (std::size_t r = 0; r < k; ++r) ((v[J] = fma_step(v[J], a, b)), ...);
    return tree_sum<0, sizeof...(J)>(v);
}

template <std::size_t... J>
inline void dot_block(const double* a, const double* b, simd::vec* s,
                      std::index_sequence<J...>) {
    using namespace simd;
    ((s[J] = fmadd(load(a + J * lanes), load(b + J * lanes), s[J])), ...);
}

template <std::size_t... J>
inline void axpy_block(double* y, const double* x, simd::vec alpha, std::index_sequence<J...>) {
    using namespace simd;
    (store(y + J * lanes, fmadd(alpha, load(x + J * lanes), load(y + J * lanes))), ...);
}

using block = std::make_index_sequence<simd::chains>;

}  // namespace detail

// ---------------------------------------------------------------------------
// The synthetic kernel: any intensity from 1/8 upwards
// ---------------------------------------------------------------------------

namespace detail {

/// A few operations per element: each vector gets its own sum, since adding up in a
/// tree would hold the loop back. Half as many vectors at a time leave room for them.
template <std::size_t... J>
inline double fma_few(const double* p, std::size_t n, std::size_t k, std::index_sequence<J...>) {
    using namespace simd;
    const vec a = set1(step_a()), b = set1(step_b());
    vec s[] = {set1(0.0 * static_cast<double>(J))...};
    for (std::size_t i = 0; i < n; i += sizeof...(J) * lanes) {
        vec v[] = {load(p + i + J * lanes)...};
        for (std::size_t r = 0; r < k; ++r) ((v[J] = fma_step(v[J], a, b)), ...);
        ((s[J] = add(s[J], v[J])), ...);
    }
    return (reduce(s[J]) + ...);
}

inline double fma_many(const double* p, std::size_t n, std::size_t k) {
    const simd::vec a = simd::set1(step_a()), b = simd::set1(step_b());
    simd::vec s = simd::set1(0.0);
    for (std::size_t i = 0; i < n; i += op_step) {
        s = simd::add(s, fma_block(p + i, k, a, b, block{}));
    }
    return simd::reduce(s);
}

}  // namespace detail

/// Reads each element, does k FMAs that each add 1/4 to it, and adds it all up.
/// k = 0 is a plain sum. An array of ones gives n * (1 + k / 4).
PPE_NOINLINE inline double op_fma(const double* a, std::size_t n, std::size_t k) {
    using few = std::make_index_sequence<simd::chains / 2>;
    // Constants, so that the compiler can unroll the short loops over k.
    switch (k) {
        case 0: return stream_read(a, n, 1);
        case 1: return detail::fma_few(a, n, 1, few{});
        case 2: return detail::fma_few(a, n, 2, few{});
        case 3: return detail::fma_few(a, n, 3, few{});
        case 4: return detail::fma_few(a, n, 4, few{});
        default: return detail::fma_many(a, n, k);
    }
}
inline op_count count_fma(std::size_t n, std::size_t k) {
    return {static_cast<double>(n) * static_cast<double>(2 * k + 1), 8.0 * static_cast<double>(n)};
}

// ---------------------------------------------------------------------------
// Vector and matrix-vector operators
// ---------------------------------------------------------------------------

PPE_NOINLINE inline double op_dot(const double* a, const double* b, std::size_t n) {
    simd::vec s[simd::chains];
    for (simd::vec& v : s) v = simd::set1(0.0);
    for (std::size_t i = 0; i < n; i += op_step) detail::dot_block(a + i, b + i, s, detail::block{});
    double sum = 0.0;
    for (const simd::vec& v : s) sum += simd::reduce(v);
    return sum;
}
inline op_count count_dot(std::size_t n) {
    return {2.0 * static_cast<double>(n), 16.0 * static_cast<double>(n)};
}

/// y += alpha * x
PPE_NOINLINE inline void op_axpy(double* y, const double* x, double alpha, std::size_t n) {
    const simd::vec va = simd::set1(alpha);
    for (std::size_t i = 0; i < n; i += op_step) detail::axpy_block(y + i, x + i, va, detail::block{});
}
inline op_count count_axpy(std::size_t n) {
    return {2.0 * static_cast<double>(n), 24.0 * static_cast<double>(n)};
}

/// Row length of the sweep's matrix, 4.5 KiB.
inline constexpr std::size_t gemv_cols = 576;
static_assert(gemv_cols % op_step == 0, "op_gemv would read past the end of a row");

/// y += A x, with A stored by rows. `cols` must be a multiple of op_step, and small
/// enough for x to stay in L1, so x is not counted.
PPE_NOINLINE inline void op_gemv(double* y, const double* A, const double* x, std::size_t rows,
                                 std::size_t cols) {
    for (std::size_t r = 0; r < rows; ++r) {
        simd::vec s[simd::chains];
        for (simd::vec& v : s) v = simd::set1(0.0);
        const double* a = A + r * cols;
        for (std::size_t i = 0; i < cols; i += op_step) {
            detail::dot_block(a + i, x + i, s, detail::block{});
        }
        for (std::size_t j = 1; j < simd::chains; ++j) s[0] = simd::add(s[0], s[j]);
        y[r] += simd::reduce(s[0]);
    }
}
inline op_count count_gemv(std::size_t rows, std::size_t cols) {
    const double r = static_cast<double>(rows);
    return {2.0 * r * static_cast<double>(cols), 8.0 * r * static_cast<double>(cols) + 16.0 * r};
}

// ---------------------------------------------------------------------------
// 5-point stencil
// ---------------------------------------------------------------------------

/// out = c0 * in + c1 * (the four neighbours), on the inner points of a grid. Three
/// rows must fit in L1. The inner width, cols - 2, must be a multiple of `lanes`.
PPE_NOINLINE inline void op_stencil(double* out, const double* in, std::size_t rows,
                                    std::size_t cols, double c0, double c1) {
    using namespace simd;
    const vec v0 = set1(c0), v1 = set1(c1);
    for (std::size_t r = 1; r + 1 < rows; ++r) {
        const double* p = in + r * cols;
        double* q = out + r * cols;
        for (std::size_t i = 1; i + 1 < cols; i += lanes) {
            const vec sum = add(add(load(p + i - 1), load(p + i + 1)),
                                add(load(p + i - cols), load(p + i + cols)));
            store(q + i, fmadd(v0, load(p + i), fmadd(v1, sum, set1(0.0))));
        }
    }
}
/// 3 additions and a multiplication for the neighbours, 2 operations for the centre.
/// The edges are read, all but the corners, and not written.
inline op_count count_stencil(std::size_t rows, std::size_t cols) {
    const double points = static_cast<double>(rows - 2) * static_cast<double>(cols - 2);
    const double read = static_cast<double>(rows) * static_cast<double>(cols) - 4.0;
    return {6.0 * points, 8.0 * read + 8.0 * points};
}

// ---------------------------------------------------------------------------
// FFT
// ---------------------------------------------------------------------------

/// Twiddle factors for op_fft: n - 1 complex numbers, pass after pass.
inline void fft_twiddles(std::size_t n, stream_buffer& re, stream_buffer& im) {
    re.clear();
    im.clear();
    for (std::size_t half = n / 2; half > 0; half /= 2) {
        for (std::size_t p = 0; p < half; ++p) {
            const double t = -std::numbers::pi * static_cast<double>(p) / static_cast<double>(half);
            re.push_back(std::cos(t));
            im.push_back(std::sin(t));
        }
    }
}

/// Radix-2 Stockham FFT of n points, n a power of two. Real and imaginary parts are
/// separate arrays. Each pass reads one pair of arrays and writes the other. Returns
/// true when the result is in (xr, xi), false when it is in (yr, yi).
PPE_NOINLINE inline bool op_fft(std::size_t n, double* xr, double* xi, double* yr, double* yi,
                                const double* wr, const double* wi) {
    using namespace simd;
    bool in_x = true;
    for (std::size_t half = n / 2, s = 1; half > 0; half /= 2, s *= 2) {
        for (std::size_t p = 0; p < half; ++p) {
            const double *ar = xr + s * p, *ai = xi + s * p;
            const double *br = ar + s * half, *bi = ai + s * half;
            double *cr = yr + 2 * s * p, *ci = yi + 2 * s * p;
            double *dr = cr + s, *di = ci + s;
            std::size_t q = 0;
            const vec vr = set1(wr[p]), vi = set1(wi[p]), ni = set1(-wi[p]);
            const vec minus = set1(-1.0), zero = set1(0.0);
            for (; q + lanes <= s; q += lanes) {
                const vec a0 = load(ar + q), a1 = load(ai + q), b0 = load(br + q), b1 = load(bi + q);
                store(cr + q, add(a0, b0));
                store(ci + q, add(a1, b1));
                const vec t0 = fmadd(b0, minus, a0), t1 = fmadd(b1, minus, a1);
                store(dr + q, fmadd(t0, vr, fmadd(t1, ni, zero)));
                store(di + q, fmadd(t0, vi, fmadd(t1, vr, zero)));
            }
            for (; q < s; ++q) {
                const double t0 = ar[q] - br[q], t1 = ai[q] - bi[q];
                cr[q] = ar[q] + br[q];
                ci[q] = ai[q] + bi[q];
                dr[q] = t0 * wr[p] - t1 * wi[p];
                di[q] = t0 * wi[p] + t1 * wr[p];
            }
        }
        wr += half;
        wi += half;
        std::swap(xr, yr);
        std::swap(xi, yi);
        in_x = !in_x;
    }
    return in_x;
}
/// 10 operations per butterfly, n/2 butterflies in each of log2 n passes. Each pass
/// reads and writes every point, and the passes read n - 1 twiddle factors in all.
inline op_count count_fft(std::size_t n) {
    double passes = 0.0;
    for (std::size_t m = n; m > 1; m /= 2) passes += 1.0;
    const double d = static_cast<double>(n);
    return {5.0 * d * passes, 32.0 * d * passes + 16.0 * (d - 1.0)};
}

// ---------------------------------------------------------------------------
// Blocked matrix product
// ---------------------------------------------------------------------------

/// The part of C computed at a time: gemm_rows x gemm_cols, all in registers.
#if defined(__aarch64__) || defined(_M_ARM64)
inline constexpr std::size_t gemm_rows = 6;   // 18 sums, 3 vectors of B, 6 of A: 27 of 32
#else
inline constexpr std::size_t gemm_rows = simd::chains / 3;
#endif
inline constexpr std::size_t gemm_cols = 3 * simd::lanes;
/// Block sizes of op_gemm are multiples of this: of both of the above, and even.
inline constexpr std::size_t gemm_unit = std::lcm(std::lcm(gemm_rows, gemm_cols), std::size_t{2});

namespace detail {

template <std::size_t... R>
inline void gemm_tile(std::size_t depth, const double* A, std::size_t lda, const double* B,
                      double* C, std::size_t ldc, std::index_sequence<R...>) {
    using namespace simd;
    vec c0[] = {load(C + R * ldc)...};
    vec c1[] = {load(C + R * ldc + lanes)...};
    vec c2[] = {load(C + R * ldc + 2 * lanes)...};
#if defined(__aarch64__) || defined(_M_ARM64)
    // Copying an element of A into a whole vector takes one of the units that do
    // FMAs, which cost a Cortex-A78 a quarter of its peak. So take two elements with a
    // plain load and let the FMA pick one. `depth` is even.
    for (std::size_t k = 0; k < depth; k += 2, B += 2 * gemm_cols) {
        const vec a[] = {load(A + R * lda + k)...};
        vec b0 = load(B), b1 = load(B + lanes), b2 = load(B + 2 * lanes);
        // Lambdas, because these intrinsics are macros in Clang.
        const auto even = [&](std::size_t r) {
            c0[r] = vfmaq_laneq_f64(c0[r], b0, a[r], 0);
            c1[r] = vfmaq_laneq_f64(c1[r], b1, a[r], 0);
            c2[r] = vfmaq_laneq_f64(c2[r], b2, a[r], 0);
        };
        const auto odd = [&](std::size_t r) {
            c0[r] = vfmaq_laneq_f64(c0[r], b0, a[r], 1);
            c1[r] = vfmaq_laneq_f64(c1[r], b1, a[r], 1);
            c2[r] = vfmaq_laneq_f64(c2[r], b2, a[r], 1);
        };
        (even(R), ...);
        b0 = load(B + gemm_cols);
        b1 = load(B + gemm_cols + lanes);
        b2 = load(B + gemm_cols + 2 * lanes);
        (odd(R), ...);
    }
#else
    for (std::size_t k = 0; k < depth; ++k, B += gemm_cols) {
        const vec b0 = load(B), b1 = load(B + lanes), b2 = load(B + 2 * lanes);
        const auto row = [&](std::size_t r) {
            const vec a = set1(A[r * lda + k]);
            c0[r] = fmadd(a, b0, c0[r]);
            c1[r] = fmadd(a, b1, c1[r]);
            c2[r] = fmadd(a, b2, c2[r]);
        };
        (row(R), ...);
    }
#endif
    ((store(C + R * ldc, c0[R]), store(C + R * ldc + lanes, c1[R]),
      store(C + R * ldc + 2 * lanes, c2[R])), ...);
}

}  // namespace detail

/// C += A B for n x n matrices stored by rows, with a b x b block of B copied and kept
/// in cache. n and b must be multiples of gemm_unit. The last blocks are smaller when n
/// is not a multiple of b. `pack` holds b * b doubles.
PPE_NOINLINE inline void op_gemm(std::size_t n, std::size_t b, const double* A, const double* B,
                                 double* C, double* pack) {
    for (std::size_t kk = 0; kk < n; kk += b) {
        const std::size_t depth = n - kk < b ? n - kk : b;
        for (std::size_t jj = 0; jj < n; jj += b) {
            const std::size_t width = n - jj < b ? n - jj : b;
            double* out = pack;
            for (std::size_t j = jj; j < jj + width; j += gemm_cols) {
                for (std::size_t k = kk; k < kk + depth; ++k) {
                    for (std::size_t c = 0; c < gemm_cols; ++c) *out++ = B[k * n + j + c];
                }
            }
            for (std::size_t i = 0; i < n; i += gemm_rows) {
                for (std::size_t j = 0; j < width; j += gemm_cols) {
                    detail::gemm_tile(depth, A + i * n + kk, n, pack + j * depth, C + i * n + jj + j, n,
                                      std::make_index_sequence<gemm_rows>{});
                }
            }
        }
    }
}
/// For each of the (n/b)^2 blocks of B: the block itself, n x b elements of A, and
/// n x b elements of C read and written. Each of the n / gemm_rows rows of tiles reads
/// the copy of the block again. Set `pack_far` when the copy does not fit in the caches
/// below the level that holds the data: then that level serves these reads too. With the
/// data in L1 the copy is in L1 as well, and is not counted again, like the stencil's rows.
inline op_count count_gemm(std::size_t n, std::size_t b, bool pack_far = false) {
    const double d = static_cast<double>(n), t = static_cast<double>(b), blocks = (d / t) * (d / t);
    const double again = pack_far ? d / static_cast<double>(gemm_rows) * 8.0 * t * t : 0.0;
    return {2.0 * d * d * d, blocks * (8.0 * t * t + 24.0 * d * t + again)};
}

}  // namespace ppe::probe

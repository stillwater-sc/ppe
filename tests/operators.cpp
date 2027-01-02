// test_operators -- the roofline operators compute the right answer, and their
// operation and byte counts are exact. Nothing is timed.

#include <ppe/cli.hpp>
#include <ppe/probe/operators.hpp>
#include <ppe/report/roofline_report.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <string>

namespace {

int failures = 0;

void expect_true(const char* what, bool ok) {
    if (!ok) ++failures;
    std::printf("  %-62s %s\n", what, ok ? "ok" : "FAIL");
}

bool near(double a, double b) { return std::fabs(a - b) < 1e-9 * (1.0 + std::fabs(b)); }

}  // namespace

int main(int argc, char** argv) {
    if (ppe::wants_help(argc, argv)) {
        std::printf("test_operators -- checks the roofline operators, their counts and the report\n\n"
                    "Usage: test_operators [--help]\n");
        return 0;
    }
    using namespace ppe::probe;
    const std::size_t n = 4 * op_step;

    std::printf("results:\n");
    stream_buffer a(n), b(n);
    bool fma = true;
    for (const std::size_t k : {0, 1, 2, 3, 4, 5, 8, 16}) {
        double want = 0.0;
        for (std::size_t i = 0; i < n; ++i) {
            double x = a[i] = static_cast<double>(i % 7);
            x += 0.25 * static_cast<double>(k);
            want += x;
        }
        fma = fma && near(op_fma(a.data(), n, k), want);
    }
    expect_true("fma: k steps on every element, for short and long chains", fma);

    double dot = 0.0;
    for (std::size_t i = 0; i < n; ++i) {
        b[i] = static_cast<double>(i % 5) - 1.0;
        dot += a[i] * b[i];
    }
    expect_true("dot", near(op_dot(a.data(), b.data(), n), dot));
    stream_buffer y = b;
    op_axpy(y.data(), a.data(), 3.0, n);
    bool ok = true;
    for (std::size_t i = 0; i < n; ++i) ok = ok && y[i] == b[i] + 3.0 * a[i];
    expect_true("axpy", ok);

    stream_buffer r(3, 1.0);
    stream_buffer A(3 * n);
    for (std::size_t i = 0; i < 3 * n; ++i) A[i] = static_cast<double>(i % 11);
    op_gemv(r.data(), A.data(), b.data(), 3, n);
    ok = true;
    for (std::size_t i = 0; i < 3; ++i) {
        double want = 1.0;
        for (std::size_t j = 0; j < n; ++j) want += A[i * n + j] * b[j];
        ok = ok && near(r[i], want);
    }
    expect_true("gemv", ok);

    const std::size_t rows = 6, cols = 2 * simd::lanes + 2;
    stream_buffer in(rows * cols), out(rows * cols, -7.0);
    for (std::size_t i = 0; i < in.size(); ++i) in[i] = static_cast<double>((i * i) % 13);
    op_stencil(out.data(), in.data(), rows, cols, 0.5, 0.25);
    ok = true;
    for (std::size_t i = 0; i < rows; ++i) {
        for (std::size_t j = 0; j < cols; ++j) {
            const std::size_t p = i * cols + j;
            const bool edge = i == 0 || j == 0 || i + 1 == rows || j + 1 == cols;
            const double want = edge ? -7.0
                                     : 0.5 * in[p] + 0.25 * (in[p - 1] + in[p + 1] + in[p - cols] +
                                                             in[p + cols]);
            ok = ok && near(out[p], want);
        }
    }
    expect_true("stencil: the inner points, and nothing else", ok);

    ok = true;
    for (const std::size_t m : {2, 8, 64, 128}) {
        stream_buffer xr(m), xi(m), yr(m), yi(m), wr, wi;
        for (std::size_t i = 0; i < m; ++i) {
            xr[i] = static_cast<double>((3 * i) % 7);
            xi[i] = static_cast<double>(i % 3);
        }
        const stream_buffer sr = xr, si = xi;
        fft_twiddles(m, wr, wi);
        ok = ok && wr.size() == m - 1;
        const bool in_x = op_fft(m, xr.data(), xi.data(), yr.data(), yi.data(), wr.data(), wi.data());
        const stream_buffer &fr = in_x ? xr : yr, &fi = in_x ? xi : yi;
        for (std::size_t k = 0; k < m; ++k) {
            double re = 0.0, im = 0.0;
            for (std::size_t i = 0; i < m; ++i) {
                const double t = -2.0 * std::numbers::pi * static_cast<double>(i * k % m) /
                                 static_cast<double>(m);
                re += sr[i] * std::cos(t) - si[i] * std::sin(t);
                im += sr[i] * std::sin(t) + si[i] * std::cos(t);
            }
            ok = ok && near(fr[k], re) && near(fi[k], im);
        }
    }
    expect_true("fft: the same as the definition", ok);

    const std::size_t g = 72;   // 48 does not divide it: the last blocks are smaller
    stream_buffer M(2 * g * g), pack(g * g);
    for (std::size_t i = 0; i < M.size(); ++i) M[i] = static_cast<double>((i * 7) % 10);
    ok = true;
    for (const std::size_t block : {24, 48, 72}) {
        stream_buffer C(g * g, 2.0);
        op_gemm(g, block, M.data(), M.data() + g * g, C.data(), pack.data());
        for (std::size_t i = 0; i < g; ++i) {
            for (std::size_t j = 0; j < g; ++j) {
                double want = 2.0;
                for (std::size_t k = 0; k < g; ++k) want += M[i * g + k] * M[g * g + k * g + j];
                ok = ok && near(C[i * g + j], want);
            }
        }
    }
    expect_true("gemm: the same product for every block size", ok);
    expect_true("the sweep's block sizes and row length fit every vector width",
                24 % gemm_rows == 0 && 24 % gemm_cols == 0 && gemv_cols % op_step == 0 &&
                    128 % simd::lanes == 0);

    std::printf("\ncounts:\n");
    const auto is = [](op_count c, double flops, double bytes) {
        return c.flops == flops && c.bytes == bytes;
    };
    expect_true("fma: 2k + 1 operations on 8 bytes", is(count_fma(100, 4), 900.0, 800.0));
    expect_true("sum: 1/8 per byte", count_fma(100, 0).intensity() == 0.125);
    expect_true("dot: 2 operations on 16 bytes", is(count_dot(100), 200.0, 1600.0));
    expect_true("axpy: 2 operations on 24 bytes", is(count_axpy(100), 200.0, 2400.0));
    expect_true("gemv: the matrix, and y read and written",
                is(count_gemv(10, 100), 2000.0, 8160.0));
    expect_true("stencil: 6 operations per inner point; the edges are read too",
                is(count_stencil(12, 22), 1200.0, 8.0 * 260 + 8.0 * 200));
    expect_true("fft: 5 n log2 n operations; 32 bytes a point and pass, and the twiddles",
                is(count_fft(8), 120.0, 32.0 * 8 * 3 + 16.0 * 7));
    expect_true("gemm: one block", is(count_gemm(48, 48), 2.0 * 48 * 48 * 48, 32.0 * 48 * 48));
    expect_true("gemm: a copy that is too large for the cache below is read once per row of tiles",
                is(count_gemm(96, 48, true), 2.0 * 96 * 96 * 96,
                   count_gemm(96, 48).bytes + 4.0 * (96.0 / gemm_rows) * 8.0 * 48 * 48));
    expect_true("gemm: a larger block moves fewer bytes",
                count_gemm(192, 96).bytes < count_gemm(192, 24).bytes &&
                    count_gemm(192, 96).flops == count_gemm(192, 24).flops);

    std::printf("\nreport:\n");
    ppe::report::roofline_data d;
    d.title = "a <test> core";
    d.peak_gflops = 64.0;
    d.levels = {{"L1", 256.0}, {"DRAM", 16.0}};
    d.points = {{"fma", 4, "L1", 1024, 1.125, 60.0, 59.0, 61.0},
                {"gemm", 96, "DRAM", 4096, 8.0, 50.0, 49.0, 51.0}};
    expect_true("csv: no clock or FMA rate that was not recorded",
                ppe::report::roofline_to_csv(d).find("clock") == std::string::npos &&
                    ppe::report::roofline_to_csv(d).find("fma_rate") == std::string::npos);
    d.clock_ghz = 4.0;
    d.clock_source = "claimed";
    d.fma_per_cycle = 2.0;
    d.fma_source = "measured";
    const std::string csv = ppe::report::roofline_to_csv(d);
    expect_true("csv: the clock and the FMA rate, with their source",
                csv.find("clock,claimed,,,,,4,,,GHz\n") != std::string::npos &&
                    csv.find("fma_rate,measured,,,,,2,,,1/cycle\n") != std::string::npos);
    expect_true("csv: ceilings and points",
                csv.find("peak,,,,,,64,,,GFLOP/s\n") != std::string::npos &&
                    csv.find("bandwidth,,,DRAM,,,16,,,GB/s\n") != std::string::npos &&
                    csv.find("point,gemm,96,DRAM,4096,8,50,49,51,GFLOP/s\n") != std::string::npos);
    const std::string svg = ppe::report::roofline_to_svg(d);
    expect_true("svg: complete, with the title escaped",
                svg.rfind("<svg", 0) == 0 && svg.find("</svg>") != std::string::npos &&
                    svg.find("a &lt;test&gt; core") != std::string::npos &&
                    svg.find("nan") == std::string::npos && svg.find("inf") == std::string::npos);
    // A core whose peak is at the bottom of the plot: the legend still fits.
    ppe::report::roofline_data low;
    low.peak_gflops = 64.0;
    low.levels = {{"L3 & DRAM", 64.0}};
    for (const char* op : {"fma", "sum", "dot", "axpy", "gemv", "stencil", "fft", "gemm"}) {
        ppe::report::roof_point p;
        p.op = op;
        p.level = "L3 & DRAM";
        p.intensity = 1.0;
        p.rate = 64.0;
        low.points.push_back(p);
    }
    const std::string fits = ppe::report::roofline_to_svg(low);
    expect_true("svg: the title of a point is escaped",
                fits.find("gemm, L3 &amp; DRAM:") != std::string::npos &&
                    fits.find("& ") == std::string::npos);
    double lowest = 0.0;
    for (std::size_t at = fits.find(" y=\""); at != std::string::npos; at = fits.find(" y=\"", at + 1)) {
        lowest = std::max(lowest, std::atof(fits.c_str() + at + 4));
    }
    expect_true("svg: the legend stays inside the image", lowest > 0.0 && lowest < 480.0);
    const std::string empty = ppe::report::roofline_to_svg({});
    expect_true("svg: no data is not a crash, and has no invalid number",
                empty.find("</svg>") != std::string::npos &&
                    empty.find("nan") == std::string::npos && empty.find("inf") == std::string::npos);

    std::printf("\n%s\n", failures == 0 ? "PASS" : "FAILED");
    return failures == 0 ? 0 : 1;
}

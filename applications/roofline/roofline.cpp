// roofline -- where compute peak meets measured bandwidth.
//
// The roofline model says an achievable rate is bounded by
//
//     min(compute_peak,  arithmetic_intensity * memory_bandwidth)
//
// and the interesting number is the RIDGE POINT -- the arithmetic intensity at
// which the two bounds cross. Below it a kernel is memory bound and adding FLOPs
// per byte helps; above it, it is compute bound and only more compute does.
//
// The two halves of this have very different provenance, and the report says so
// on every line:
//
//   compute peak   MODELLED. Detected vector width and FMA support, times the
//                  FMA units per core, times the clock. The last two are
//                  MEASURED with cycle counters where the system allows it.
//                  Otherwise the count is assumed to be 2 and the clock is the
//                  OS's claim. See ppe/probe/fma.hpp and ppe/detect/clock.hpp.
//   bandwidth      MEASURED, here, now, by the same vector loop that
//                  applications/layer_bandwidth uses, at a working set past the
//                  last-level cache.
//
// With --sweep it is tested: operators of increasing intensity run at a size for
// each memory level, and each gives one measured point.
//
// A ridge point built from a modelled numerator and a measured denominator is
// only as good as the model. --fma-units and --ghz replace its inputs where they
// could not be measured; the values used, and where they came from, are printed.

#include <ppe/cli.hpp>
#include <ppe/detect/clock.hpp>
#include <ppe/detect/cpu.hpp>
#include <ppe/detect/isa.hpp>
#include <ppe/harness.hpp>
#include <ppe/peak.hpp>
#include <ppe/probe/fma.hpp>
#include <ppe/probe/operators.hpp>
#include <ppe/probe/stream.hpp>
#include <ppe/platform.hpp>
#include <ppe/provenance.hpp>
#include <ppe/report/roofline_report.hpp>
#include <ppe/version.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

constexpr std::size_t kMiB = 1024u * 1024u;

template <typename T>
void keep(T value) {
    static volatile T sink;
    sink = value;
}

void print_help() {
    std::printf(
        "roofline -- modelled compute peak against measured bandwidth (PPE %s)\n"
        "\n"
        "Usage: roofline [options]\n"
        "\n"
        "Options:\n"
        "  -h, --help          show this help and exit\n"
        "      --fma-units N   FMA units per core (default: measured, or 2)\n"
        "      --ghz X         core clock (default: measured, or the OS's claim)\n"
        "      --mib N         working set for the bandwidth probe (default 128)\n"
        "      --sweep         also run operators of increasing arithmetic intensity,\n"
        "                      from a sum to a blocked matrix product, in each cache\n"
        "                      and in DRAM; takes about half a minute, and up\n"
        "                      to ten minutes on a small core\n"
        "      --csv FILE      write the sweep as CSV (implies --sweep)\n"
        "      --svg FILE      write the sweep as a graph (implies --sweep)\n"
        "      --json          emit the provenance record as JSON and exit\n"
        "\n"
        "The compute ceiling is a MODEL and the bandwidth is a MEASUREMENT. Pin\n"
        "the process before believing the bandwidth. The output says whether the\n"
        "clock and the FMA units were measured: if not, check them against the\n"
        "part before believing the ceiling.\n",
        ppe::version_string);
}

/// Streaming-read bandwidth at a working set past the last-level cache, with the
/// vector loop of applications/layer_bandwidth.
double measure_bandwidth_gbs(std::size_t bytes) {
    const std::size_t n = bytes / sizeof(double);
    if (n < 64) return 0.0;
    const ppe::probe::stream_buffer a(n, 1.0);
    double sink = 0.0;
    const double seconds =
        ppe::time_median([&] { sink += ppe::probe::stream_read(a.data(), n, 1); }, 5);
    keep(sink);
    return seconds > 0.0 ? static_cast<double>(bytes) / seconds / 1e9 : 0.0;
}

// ---------------------------------------------------------------------------
// The operator sweep
// ---------------------------------------------------------------------------

struct target {
    std::string name;
    std::size_t bytes;   ///< working set
    std::size_t below;   ///< size of the next smaller cache, 0 for the first level
};

/// Half of each cache, and a working set four times the last one for DRAM. Half a
/// cache has to be twice the level below, or that level serves part of it.
std::vector<target> sweep_targets(const ppe::device_attributes& cpu) {
    std::vector<target> out;
    std::size_t below = 0, last = 0;
    const std::pair<const char*, std::size_t> caches[] = {
        {"L1", cpu.l1d_bytes}, {"L2", cpu.l2_bytes}, {"L3", cpu.l3_bytes}};
    for (const auto& [name, bytes] : caches) {
        if (bytes == 0) continue;
        if (bytes / 2 >= 2 * below) out.push_back({name, bytes / 2, below});
        below = last = bytes;
    }
    out.push_back({"DRAM", std::max<std::size_t>(128 * kMiB, 4 * last), last});
    return out;
}

/// Runs every operator at one working set and appends the points.
void sweep_level(const target& t, std::size_t block_limit, ppe::report::roofline_data& d) {
    using namespace ppe::probe;
    double best_gbs = 0.0;

    // `f` is repeated until one sample takes 10 ms; the point is the median of seven.
    const auto run = [&](const char* op, std::size_t parameter, std::size_t bytes, op_count c,
                         auto&& f) {
        using clock = std::chrono::steady_clock;
        std::size_t calls = 1;
        const auto sample = [&] {
            const auto t0 = clock::now();
            for (std::size_t i = 0; i < calls; ++i) f();
            return std::chrono::duration<double>(clock::now() - t0).count();
        };
        sample();
        while (sample() < 0.01) calls *= 2;
        std::vector<double> s(7);
        for (double& x : s) x = sample() / static_cast<double>(calls);
        std::sort(s.begin(), s.end());
        ppe::report::roof_point p;
        p.op = op;
        p.parameter = parameter;
        p.level = t.name;
        p.working_set = bytes;
        p.intensity = c.intensity();
        p.rate = c.flops / s[3] / 1e9;
        p.lowest = c.flops / s[6] / 1e9;
        p.highest = c.flops / s[0] / 1e9;
        d.points.push_back(p);
        return c.bytes / s[3] / 1e9;
    };

    double sink = 0.0;
    {
        const std::size_t n = t.bytes / sizeof(double) / op_step * op_step;
        const std::size_t half = n / 2 / op_step * op_step;
        stream_buffer a(n, 1.0);
        double* x = a.data();
        // These three set the level's bandwidth. Reading is not always the fastest:
        // several streams can keep more of the memory busy than one.
        best_gbs = std::max(best_gbs, run("sum", 0, n * 8, count_fma(n, 0), [&] {
            sink += op_fma(x, n, 0);
            touch_memory(x);
        }));
        best_gbs = std::max(best_gbs, run("dot", 0, half * 16, count_dot(half), [&] {
            sink += op_dot(x, x + half, half);
            touch_memory(x);
        }));
        best_gbs = std::max(best_gbs, run("axpy", 0, half * 16, count_axpy(half), [&] {
            op_axpy(x, x + half, 1e-9, half);
        }));
        for (std::size_t i = 0; i < n; ++i) x[i] = 1.0;
        for (const std::size_t k : {1, 2, 4, 8, 16, 32, 64}) {
            run("fma", k, n * 8, count_fma(n, k), [&] {
                sink += op_fma(x, n, k);
                touch_memory(x);
            });
        }
        constexpr std::size_t cols = gemv_cols;
        const std::size_t rows = n / cols;
        stream_buffer v(cols, 1e-9), y(rows, 0.0);
        if (rows > 0) {
            run("gemv", 0, rows * cols * 8, count_gemv(rows, cols),
                [&] { op_gemv(y.data(), x, v.data(), rows, cols); });
            sink += y[0];
        }
        constexpr std::size_t width = 130;  // 128 inner points
        const std::size_t lines = half / width;
        if (lines > 2) {
            run("stencil", 0, lines * width * 16, count_stencil(lines, width),
                [&] { op_stencil(x, x + half, lines, width, 0.5, 0.125); });
        }
    }
    {
        std::size_t n = 2;
        while (2 * n * 48 <= t.bytes) n *= 2;   // four arrays and the twiddle factors
        // Zeros, because each call transforms the result of an earlier one, and that
        // grows: other values overflow after some hundred calls.
        stream_buffer x(4 * n, 0.0), wr, wi;
        fft_twiddles(n, wr, wi);
        run("fft", 0, n * 48, count_fft(n), [&] {
            op_fft(n, x.data(), x.data() + n, x.data() + 2 * n, x.data() + 3 * n, wr.data(),
                   wi.data());
            touch_memory(x.data());
        });
        sink += x[0];
    }
    for (const std::size_t b : {24, 48, 96, 192}) {
        const std::size_t side =
            static_cast<std::size_t>(std::sqrt(static_cast<double>(t.bytes) / 24.0)) / b * b;
        if (side == 0 || b * b * 8 > block_limit) continue;
        stream_buffer m(3 * side * side, 1e-9), pack(b * b);
        // In L1 (below = 0) nothing that a loop keeps there is counted again.
        const bool pack_far = t.below > 0 && b * b * 8 > t.below;
        run("gemm", b, side * side * 24, count_gemm(side, b, pack_far), [&] {
            op_gemm(side, b, m.data(), m.data() + side * side, m.data() + 2 * side * side,
                    pack.data());
        });
        sink += m.back();
    }
    keep(sink);
    d.levels.push_back({t.name, best_gbs});
}

int parse_int(int argc, char** argv, std::string_view flag, int fallback) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (flag == argv[i]) {
            const int v = std::atoi(argv[i + 1]);
            if (v > 0) return v;
        }
    }
    return fallback;
}

double parse_double(int argc, char** argv, std::string_view flag, double fallback) {
    for (int i = 1; i + 1 < argc; ++i) {
        if (flag == argv[i]) {
            const double v = std::atof(argv[i + 1]);
            if (v > 0.0) return v;
        }
    }
    return fallback;
}

struct type_row {
    const char* label;
    double peak_gops;
};

}  // namespace

int main(int argc, char** argv) {
    if (ppe::wants_help(argc, argv)) {
        print_help();
        return 0;
    }

    const ppe::provenance prov = ppe::collect_provenance();
    if (ppe::has_flag(argc, argv, "--json")) {
        std::fputs(ppe::to_json(prov).c_str(), stdout);
        return 0;
    }

    const ppe::isa_capabilities isa = ppe::detect_isa();
    // Measured when the kernel permits hardware counters, the OS claim
    // otherwise. The peak model multiplies by this number, so whether it was
    // counted or asserted changes what every GOP/s figure below means.
    const ppe::clock_reading clk = ppe::best_clock();

    // MEASURED where possible. This was the peak model's last assumed factor,
    // and it is wrong by 2x on an E-core: Golden Cove issues 2 FMAs/cycle,
    // Gracemont 1. An explicit --fma-units still wins, for reproducing a figure
    // from another machine.
    const ppe::probe::fma_measurement fma = ppe::probe::measure_fma_units_best();
    const int fma_override = parse_int(argc, argv, "--fma-units", 0);
    const unsigned fma_units =
        fma_override > 0 ? static_cast<unsigned>(fma_override)
                         : (fma.ok ? static_cast<unsigned>(fma.rounded) : 2u);
    const double ghz_override = parse_double(argc, argv, "--ghz", 0.0);
    const double ghz = ghz_override > 0.0 ? ghz_override : clk.ghz;
    const std::size_t bytes =
        static_cast<std::size_t>(parse_int(argc, argv, "--mib", 128)) * kMiB;

    std::fputs(ppe::to_text(prov).c_str(), stdout);

    // Both ISAs are reported. The machine's is the ceiling for the hardware;
    // the build's is the ceiling for THIS binary, and a kernel compiled for a
    // narrower baseline cannot reach the wider peak no matter what the silicon
    // offers.
    std::printf("machine ISA : %s (%u-bit vectors%s)\n", isa.name.c_str(),
                isa.vector_bits, isa.fma || isa.neon ? ", FMA" : ", no FMA");
    std::printf("build ISA   : %s\n", ppe::build_isa());
    if (ppe::build_below_peak(isa, ppe::build_isa_target())) {
        std::printf(
            "              ^ this binary uses narrower vectors or no FMA, and cannot\n"
            "                reach the machine ceiling below. Rebuild with the release preset\n"
            "                (PPE_NATIVE_ARCH=ON) to close the gap.\n");
    }

    if (ghz <= 0.0) {
        std::printf(
            "\nerror: no core clock available (%s) and no --ghz given.\n"
            "       Apple silicon exposes no core frequency through any public\n"
            "       interface; pass --ghz explicitly.\n",
            clk.source.empty() ? "no backend" : clk.source.c_str());
        return 2;
    }

    if (ghz_override > 0.0) {
        std::printf("clock       : %.3f GHz (given on the command line)\n", ghz);
    } else if (clk.measured) {
        std::printf("clock       : %.3f GHz (perf_event) -- MEASURED sustained clock\n",
                    ghz);
    } else {
        std::printf("clock       : %.3f GHz (%s) -- a CLAIM, not a sustained measurement\n",
                    ghz, clk.source.c_str());
        if (!clk.note.empty()) {
            std::printf("              %s\n", clk.note.c_str());
        }
    }
    if (fma_override > 0) {
        std::printf("fma units   : %u (given on the command line)\n\n", fma_units);
    } else if (fma.ok) {
        std::printf("fma units   : %u (MEASURED: %.3f FMA/cycle over %llu cycles)\n\n",
                    fma_units, fma.fmas_per_cycle,
                    static_cast<unsigned long long>(fma.cycles));
    } else {
        std::printf("fma units   : %u (assumed -- %s)\n\n", fma_units,
                    fma.note.c_str());
    }

    const char* fma_source = fma_override > 0 ? "given" : (fma.ok ? "measured" : "assumed");
    const char* ghz_source =
        ghz_override > 0.0 ? "given" : (clk.measured ? "measured" : "claimed");

    const ppe::peak_model model = ppe::make_peak_model(isa, fma_units, ghz);

    std::printf("Measuring streaming bandwidth at %zu MiB ...\n", bytes / kMiB);
    const double bw = measure_bandwidth_gbs(bytes);
    if (bw <= 0.0) {
        std::printf("error: bandwidth probe produced no result\n");
        return 1;
    }
    std::printf("bandwidth   : %.2f GB/s (MEASURED, single thread, unpinned unless"
                " you pinned it)\n\n", bw);

    const type_row rows[] = {
        {"fp64",  ppe::peak_gops<double>(model)},
        {"fp32",  ppe::peak_gops<float>(model)},
        {"int32", ppe::peak_gops<std::int32_t>(model)},
        {"int16", ppe::peak_gops<std::int16_t>(model)},
        {"int8",  ppe::peak_gops<std::int8_t>(model)},
        {"int64", ppe::peak_gops<std::int64_t>(model)},
    };

    std::printf("%-8s %14s %18s\n", "type", "peak GOP/s", "ridge (op/byte)");
    for (const type_row& r : rows) {
        std::printf("%-8s %14.1f %18.2f\n", r.label, r.peak_gops, r.peak_gops / bw);
    }

    std::printf("\n%s\n", ppe::describe(model).c_str());
    std::printf(
        "\nRidge point = modelled peak / measured bandwidth. A kernel below its\n"
        "type's ridge is memory bound: more FLOPs per byte moved will help it, and\n"
        "a faster core will not. Above it, the reverse.\n"
        "\nThe compute column is a MODEL: vector width x FMA units (%u, %s)\n"
        "x clock (%s). The bandwidth is measured. Treat a measured rate\n"
        "above 100%% of a modelled peak as evidence the model is wrong, not as a\n"
        "superhuman kernel.\n",
        fma_units, fma_source, ghz_source);

    const char* csv = ppe::flag_value(argc, argv, "--csv");
    const char* svg = ppe::flag_value(argc, argv, "--svg");
    if (!ppe::has_flag(argc, argv, "--sweep") && csv == nullptr && svg == nullptr) return 0;

    std::printf("\nOperator sweep, fp64, one thread\n");
    ppe::report::roofline_data data;
    data.title = prov.cpu.name;
    data.peak_gflops = ppe::peak_gops<double>(model);
    data.clock_ghz = ghz;
    data.clock_source = ghz_source;
    data.fma_per_cycle = fma_override <= 0 && fma.ok ? fma.fmas_per_cycle : fma_units;
    data.fma_source = fma_source;
    const std::size_t block_limit =
        std::max(prov.cpu.l2_bytes / 2, static_cast<std::size_t>(128 * 1024));
    for (const target& t : sweep_targets(prov.cpu)) sweep_level(t, block_limit, data);

    std::printf("\n%-6s %12s\n", "level", "best GB/s");
    for (const ppe::report::roof_level& l : data.levels) {
        std::printf("%-6s %12.1f\n", l.name.c_str(), l.bandwidth_gbs);
    }
    std::printf("\n%-6s %-8s %5s %12s %10s %10s %10s\n", "level", "operator", "k, b",
                "size KiB", "FLOP/byte", "GFLOP/s", "of bound");
    for (const ppe::report::roof_point& p : data.points) {
        double bound = data.peak_gflops;
        for (const ppe::report::roof_level& l : data.levels) {
            if (l.name == p.level) bound = std::min(bound, l.bandwidth_gbs * p.intensity);
        }
        std::printf("%-6s %-8s %5s %12zu %10.3f %10.2f %9.0f%%\n", p.level.c_str(), p.op.c_str(),
                    p.parameter > 0 ? std::to_string(p.parameter).c_str() : "",
                    p.working_set / 1024, p.intensity, p.rate, 100.0 * p.rate / bound);
    }
    const ppe::clock_reading after = ppe::best_clock();
    if (after.measured) std::printf("\nclock after the sweep: %.3f GHz\n", after.ghz);
    std::printf(
        "\nk is the FMAs per element, b the block size. The bound is the lower of the\n"
        "peak and bandwidth x intensity. Sums, dot products and AXPYs set the\n"
        "bandwidth, so one of them is at 100%% by definition. More than 100%% of the\n"
        "peak means that the core can do more than FMAs, or that its clock rose.\n");

    const auto write = [](const char* path, const std::string& text) {
        std::ofstream out(path);
        out << text;
        out.close();
        if (!out) std::fprintf(stderr, "error: cannot write %s\n", path);
        return !out.fail();
    };
    if (csv != nullptr && !write(csv, ppe::report::roofline_to_csv(data))) return 1;
    if (svg != nullptr && !write(svg, ppe::report::roofline_to_svg(data))) return 1;
    return 0;
}

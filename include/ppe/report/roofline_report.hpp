// roofline_report.hpp -- an operator sweep as CSV and as an SVG graph.
//
// The sweep itself is in applications/roofline. This part only formats it, so a
// test can check it with made-up points.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <utility>
#include <vector>

namespace ppe::report {

/// One operator at one size. Rates are GFLOP/s: the median, lowest and highest.
struct roof_point {
    std::string op;              ///< "fma", "dot", "gemm", ...
    std::size_t parameter = 0;   ///< FMAs per element, or the block size. 0 = none
    std::string level;           ///< the level that holds the working set
    std::size_t working_set = 0;
    double intensity = 0.0;      ///< FLOP per byte
    double rate = 0.0, lowest = 0.0, highest = 0.0;
};

/// The sloped line of one memory level.
struct roof_level {
    std::string name;
    double bandwidth_gbs = 0.0;
};

struct roofline_data {
    std::string title;
    double peak_gflops = 0.0;
    std::vector<roof_level> levels;   ///< nearest to the core first
    std::vector<roof_point> points;
    /// What the peak was calculated from, and where each factor came from:
    /// "measured", "given", "claimed" or "assumed". 0 = not recorded.
    double clock_ghz = 0.0, fma_per_cycle = 0.0;
    std::string clock_source, fma_source;
};

inline std::string roofline_to_csv(const roofline_data& d) {
    std::string s = "kind,op,parameter,level,working_set_bytes,flop_per_byte,median,min,max,unit\n";
    char buf[256];
    if (d.clock_ghz > 0.0) {
        std::snprintf(buf, sizeof(buf), "clock,%s,,,,,%.5g,,,GHz\n", d.clock_source.c_str(),
                      d.clock_ghz);
        s += buf;
    }
    if (d.fma_per_cycle > 0.0) {
        std::snprintf(buf, sizeof(buf), "fma_rate,%s,,,,,%.5g,,,1/cycle\n", d.fma_source.c_str(),
                      d.fma_per_cycle);
        s += buf;
    }
    std::snprintf(buf, sizeof(buf), "peak,,,,,,%.5g,,,GFLOP/s\n", d.peak_gflops);
    s += buf;
    for (const roof_level& l : d.levels) {
        std::snprintf(buf, sizeof(buf), "bandwidth,,,%s,,,%.5g,,,GB/s\n", l.name.c_str(),
                      l.bandwidth_gbs);
        s += buf;
    }
    for (const roof_point& p : d.points) {
        std::snprintf(buf, sizeof(buf), "point,%s,%zu,%s,%zu,%.5g,%.5g,%.5g,%.5g,GFLOP/s\n",
                      p.op.c_str(), p.parameter, p.level.c_str(), p.working_set, p.intensity,
                      p.rate, p.lowest, p.highest);
        s += buf;
    }
    return s;
}

/// A log-log graph: FLOP per byte across, GFLOP/s up. One shade per level, one
/// shape per operator. The synthetic kernel's points are joined.
inline std::string roofline_to_svg(const roofline_data& d) {
    const double left = 62, right = 700, top = 48, bottom = 430;
    double x_lo = 1.0 / 16.0, x_hi = 32.0, y_lo = d.peak_gflops, y_hi = d.peak_gflops;
    for (const roof_point& p : d.points) {
        if (p.rate <= 0.0 || p.intensity <= 0.0) continue;
        x_lo = std::min(x_lo, p.intensity);
        x_hi = std::max(x_hi, p.intensity);
        y_lo = y_lo > 0.0 ? std::min(y_lo, p.rate) : p.rate;
        y_hi = std::max(y_hi, p.rate);
    }
    if (y_lo <= 0.0) y_lo = y_hi = 1.0;
    const double x0 = std::floor(std::log2(x_lo)), x1 = std::ceil(std::log2(x_hi));
    const double y0 = std::floor(std::log2(y_lo)), y1 = std::floor(std::log2(y_hi)) + 1.0;
    const auto X = [&](double v) { return left + (std::log2(v) - x0) / (x1 - x0) * (right - left); };
    const auto Y = [&](double v) { return bottom - (std::log2(v) - y0) / (y1 - y0) * (bottom - top); };

    std::string s;
    char buf[512];
    const auto escape = [](const std::string& t) {
        std::string out;
        for (const char c : t) {
            if (c == '<') out += "&lt;";
            else if (c == '>') out += "&gt;";
            else if (c == '&') out += "&amp;";
            else out += c;
        }
        return out;
    };
    const auto text = [&](double x, double y, const char* anchor, const char* color,
                          const std::string& t) {
        std::snprintf(buf, sizeof(buf), "<text x=\"%.1f\" y=\"%.1f\" text-anchor=\"%s\" fill=\"%s\">",
                      x, y, anchor, color);
        s += buf;
        s += escape(t) + "</text>\n";
    };
    const auto segment = [&](double xa, double ya, double xb, double yb, const char* color,
                             double width) {
        std::snprintf(buf, sizeof(buf),
                      "<line x1=\"%.1f\" y1=\"%.1f\" x2=\"%.1f\" y2=\"%.1f\" stroke=\"%s\" "
                      "stroke-width=\"%.1f\"/>\n", xa, ya, xb, yb, color, width);
        s += buf;
    };
    const auto number = [](double v) {
        char b[32];
        if (v >= 1.0) std::snprintf(b, sizeof(b), "%g", v);
        else std::snprintf(b, sizeof(b), "1/%g", 1.0 / v);
        return std::string(b);
    };
    const char* ink = "#191919";
    const char* muted = "#666666";
    const char* shades[] = {"#0b3d78", "#257de0", "#6fb0f2", "#a9a9a9"};
    const auto shade = [&](std::size_t i) { return shades[std::min<std::size_t>(i, 3)]; };

    s += "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 860 480\" "
         "font-family=\"sans-serif\" font-size=\"12\">\n"
         "<rect width=\"860\" height=\"480\" fill=\"#ffffff\"/>\n";
    text(left, 24, "start", ink, d.title);
    for (double e = x0; e <= x1; e += 1.0) {
        const double x = X(std::exp2(e));
        segment(x, top, x, bottom, "#e7e7e7", 0.8);
        text(x, bottom + 17, "middle", muted, number(std::exp2(e)));
    }
    for (double e = y0; e <= y1; e += 1.0) {
        const double y = Y(std::exp2(e));
        segment(left, y, right, y, "#e7e7e7", 0.8);
        text(left - 7, y + 4, "end", muted, number(std::exp2(e)));
    }
    text((left + right) / 2, bottom + 38, "middle", muted, "FLOP per byte");
    text(left, top - 8, "start", muted, "GFLOP/s, fp64");

    // The ceilings, clipped to the plot.
    if (d.peak_gflops > 0.0) {
        segment(left, Y(d.peak_gflops), right, Y(d.peak_gflops), ink, 1.5);
        char label[64];
        std::snprintf(label, sizeof(label), "peak %.1f", d.peak_gflops);
        text(left + 6, Y(d.peak_gflops) - 5, "start", ink, label);
    }
    for (std::size_t i = 0; i < d.levels.size(); ++i) {
        const double b = d.levels[i].bandwidth_gbs;
        if (b <= 0.0 || d.peak_gflops <= 0.0) continue;
        const double from = std::max(std::exp2(x0), std::exp2(y0) / b);
        const double to = std::min(std::exp2(x1), d.peak_gflops / b);
        if (from < to) segment(X(from), Y(from * b), X(to), Y(to * b), shade(i), 1.5);
    }

    const char* shapes[] = {"fma", "sum", "dot", "axpy", "gemv", "stencil", "fft", "gemm"};
    const auto mark = [&](double x, double y, const std::string& op, const char* color,
                          const std::string& title) {
        std::string path;
        const auto poly = [&](std::initializer_list<std::pair<double, double>> pts) {
            path = "<polygon points=\"";
            for (const auto& [dx, dy] : pts) {
                std::snprintf(buf, sizeof(buf), "%.1f,%.1f ", x + dx, y + dy);
                path += buf;
            }
            path += "\"";
        };
        if (op == "sum") poly({{-4, -4}, {4, -4}, {4, 4}, {-4, 4}});
        else if (op == "dot") poly({{0, -6}, {5, 4}, {-5, 4}});
        else if (op == "axpy") poly({{0, 6}, {5, -4}, {-5, -4}});
        else if (op == "gemv") poly({{0, -6}, {5, 0}, {0, 6}, {-5, 0}});
        else if (op == "stencil") poly({{-2, -6}, {2, -6}, {2, -2}, {6, -2}, {6, 2}, {2, 2},
                                        {2, 6}, {-2, 6}, {-2, 2}, {-6, 2}, {-6, -2}, {-2, -2}});
        else if (op == "fft") poly({{-6, 0}, {4, -5}, {4, 5}});
        else {
            std::snprintf(buf, sizeof(buf), "<circle cx=\"%.1f\" cy=\"%.1f\" r=\"%s\"", x, y,
                          op == "gemm" ? "5.5" : "3");
            path = buf;
        }
        s += path + " fill=\"" + color + "\" stroke=\"#ffffff\" stroke-width=\"1\"><title>" + escape(title) +
             "</title>" + (path[1] == 'c' ? "</circle>\n" : "</polygon>\n");
    };
    for (std::size_t i = 0; i < d.levels.size(); ++i) {
        std::string line;
        for (const roof_point& p : d.points) {
            if (p.level != d.levels[i].name || p.op != "fma" || p.rate <= 0.0) continue;
            std::snprintf(buf, sizeof(buf), "%.1f,%.1f ", X(p.intensity), Y(p.rate));
            line += buf;
        }
        if (!line.empty()) {
            s += "<polyline fill=\"none\" stroke-dasharray=\"3 3\" stroke=\"" +
                 std::string(shade(i)) + "\" points=\"" + line + "\"/>\n";
        }
        for (const roof_point& p : d.points) {
            if (p.level != d.levels[i].name || p.rate <= 0.0) continue;
            char title[160];
            std::snprintf(title, sizeof(title), "%s%s%s, %s: %.3g FLOP/byte, %.3g GFLOP/s",
                          p.op.c_str(), p.parameter > 0 ? " " : "",
                          p.parameter > 0 ? std::to_string(p.parameter).c_str() : "",
                          p.level.c_str(), p.intensity, p.rate);
            mark(X(p.intensity), Y(p.rate), p.op, shade(i), title);
        }
    }

    double y = top + 12;
    for (std::size_t i = 0; i < d.levels.size(); ++i, y += 17) {
        segment(right + 8, y - 4, right + 24, y - 4, shade(i), 3);
        char label[64];
        std::snprintf(label, sizeof(label), "%s %.3g GB/s", d.levels[i].name.c_str(),
                      d.levels[i].bandwidth_gbs);
        text(right + 30, y, "start", ink, label);
    }
    y += 8;
    for (const char* op : shapes) {
        const bool used = std::any_of(d.points.begin(), d.points.end(),
                                      [op](const roof_point& p) { return p.op == op; });
        if (!used) continue;
        mark(right + 16, y - 4, op, muted, op);
        text(right + 30, y, "start", ink, op == std::string("fma") ? "fma, k per element" : op);
        y += 17;
    }
    s += "</svg>\n";
    return s;
}

}  // namespace ppe::report

// machine_profile.hpp -- the machine model as a file another program can read (#7).
//
// WHY A FILE. The first consumer is mtl5/ppe, a teaching progression that is
// standalone by design. A shared header would make it depend on this repository;
// a file does not, and it can be ignored. So the format is the interface: it
// carries a schema name and version, and a change that would mislead an old
// reader must raise the version.
//
// EVERY MEASURABLE FIGURE CARRIES ITS STATUS. A consumer multiplies the clock and
// the FMA unit count into every peak it prints, so it has to know whether each
// was "measured" with counters, "claimed" by the OS, or "not_detected". An
// unknown value is written as null and never as 0 or a default: a consumer that
// wants a default must choose it itself, and can then say so.
//
// ONE ENTRY PER KIND OF CORE. Clusters of the same shape are merged, with every
// CPU they cover listed, so a consumer can look up the CPU it is running on. The
// clock and ISA come from one CPU of the kind, and the entry names it. The FMA
// unit count is the best over a few of them, see measure_core().
#pragma once

#include <ppe/detect/affinity.hpp>
#include <ppe/detect/clock.hpp>
#include <ppe/detect/isa.hpp>
#include <ppe/detect/topology.hpp>
#include <ppe/peak.hpp>
#include <ppe/probe/fma.hpp>
#include <ppe/provenance.hpp>

#include <cstddef>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace ppe::report {

inline constexpr const char* kProfileSchema = "ppe.machine_profile";
inline constexpr int kProfileSchemaVersion = 1;

/// A figure and where it came from.
struct profiled_value {
    double value = 0.0;                    ///< meaningless when not detected
    std::string status = "not_detected";   ///< "measured", "claimed", "not_detected"
    std::string source;
    std::string note;                      ///< why it was not measured

    bool known() const { return status != "not_detected"; }
};

/// One kind of core.
struct core_profile {
    core_cluster shape;          ///< caches, role and capacity; the first cluster's
    std::vector<int> cpu_ids;    ///< every CPU of this kind
    unsigned clusters = 0;
    unsigned physical_cores = 0;       ///< over all clusters of this kind
    unsigned logical_processors = 0;

    int measured_on_cpu = -1;    ///< -1 when no CPU of this kind could be pinned
    profiled_value clock_ghz;
    profiled_value fma_units;
    isa_capabilities isa;
};

struct machine_profile {
    platform_topology topology;
    provenance origin;
    std::vector<core_profile> cores;
};

/// Merge clusters of the same shape into kinds of core, measuring nothing.
///
/// A cluster whose caches could not be read has no shape to compare: two such
/// clusters look the same whatever they are, so each stays on its own.
inline std::vector<core_profile> group_cores(const platform_topology& t) {
    std::vector<core_profile> out;
    for (const core_cluster& c : t.clusters) {
        core_profile* kind = nullptr;
        const bool has_shape = c.l1d_bytes != 0 || c.l2_bytes != 0;
        for (core_profile& k : out) {
            if (has_shape && k.shape.same_shape_as(c)) { kind = &k; break; }
        }
        if (kind == nullptr) {
            out.emplace_back();
            kind = &out.back();
            kind->shape = c;
        }
        kind->cpu_ids.insert(kind->cpu_ids.end(), c.cpu_ids.begin(), c.cpu_ids.end());
        ++kind->clusters;
        kind->physical_cores += c.physical_cores;
        kind->logical_processors += c.logical_processors;
    }
    return out;
}

namespace detail {

/// Fill in the figures of one kind of core. Runs on a thread of its own, since
/// it pins the thread it runs on.
inline void measure_core(core_profile& k, bool only_kind) {
    std::string why = "no cpu ids recorded for this kind of core";
    for (const int cpu : k.cpu_ids) {
        const pin_result pr = pin_current_thread(cpu);
        if (pr.ok) { k.measured_on_cpu = cpu; break; }
        why = pr.note;
    }
    // Unpinned on a machine with several kinds of core, a figure would describe
    // whichever kind the scheduler picked. With one kind there is no doubt.
    if (k.measured_on_cpu < 0 && !only_kind) {
        k.clock_ghz.note = k.fma_units.note =
            "could not run on this kind of core: " + why;
        return;
    }

    // After pinning: CPUID describes the core it runs on.
    k.isa = detect_isa();

    const clock_reading clk = best_clock();
    if (clk.ghz > 0.0) {
        k.clock_ghz.value = clk.ghz;
        k.clock_ghz.status = clk.measured ? "measured" : "claimed";
        k.clock_ghz.source = clk.source;
    }
    k.clock_ghz.note = clk.note;

    // An SMT sibling busy with FMAs takes half of the units for as long as it
    // runs. Two units then read as a clean 1.0 in every run, which nothing in the
    // number gives away. All cores of a kind have the same units, so measure on a
    // few and keep the largest count. Only a machine that is busy on all of them
    // can still mislead this.
    probe::fma_measurement fma = probe::measure_fma_units_best();
    const std::size_t step = k.cpu_ids.size() > 4 ? k.cpu_ids.size() / 4 : 1;
    for (std::size_t i = 0; k.measured_on_cpu >= 0 && i < k.cpu_ids.size(); i += step) {
        const int cpu = k.cpu_ids[i];
        if (cpu == k.measured_on_cpu || !pin_current_thread(cpu).ok) continue;
        const probe::fma_measurement m = probe::measure_fma_units_best();
        if (m.ok && (!fma.ok || m.rounded > fma.rounded)) fma = m;
    }
    if (fma.ok) {
        k.fma_units.value = fma.rounded;
        k.fma_units.status = "measured";
        k.fma_units.source = "perf_event";
    }
    k.fma_units.note = fma.note;
}

inline std::string json_number(double v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.6g", v);
    return buf;
}

/// 0 means "not detected" in the detection structs; in the file that is null.
inline std::string json_count(std::size_t v) {
    return v == 0 ? "null" : std::to_string(v);
}

inline std::string json_string(const std::string& s) {
    return "\"" + ppe::detail::json_escape(s) + "\"";
}

inline std::string json_value(const profiled_value& v) {
    return "{\"value\": " + (v.known() ? json_number(v.value) : std::string("null")) +
           ", \"status\": " + json_string(v.status) +
           ", \"source\": " + json_string(v.source) +
           ", \"note\": " + json_string(v.note) + "}";
}

}  // namespace detail

/// Detect and measure this machine. Takes about a quarter of a second per kind
/// of core.
inline machine_profile build_machine_profile() {
    machine_profile p;
    p.origin = collect_provenance();
    p.topology = detect_topology();
    p.cores = group_cores(p.topology);
    for (core_profile& k : p.cores) {
        std::thread([&] { detail::measure_core(k, p.cores.size() == 1); }).join();
    }
    return p;
}

inline std::string to_json(const machine_profile& p) {
    using detail::json_count;
    using detail::json_string;
    using detail::json_value;

    std::string j = "{\n";
    j += "  \"schema\": " + json_string(kProfileSchema) + ",\n";
    j += "  \"schema_version\": " + std::to_string(kProfileSchemaVersion) + ",\n";
    j += "  \"ppe_version\": " + json_string(p.origin.ppe_version) + ",\n";
    j += "  \"git_commit\": " + json_string(p.origin.git_commit) + ",\n";
    j += "  \"utc\": " + json_string(p.origin.utc_timestamp) + ",\n";
    j += "  \"name\": " + json_string(p.topology.name) + ",\n";
    j += "  \"vendor\": " + json_string(p.topology.vendor) + ",\n";
    j += "  \"cache_line_bytes\": " + json_count(p.topology.cache_line_bytes) + ",\n";
    j += "  \"l3_bytes\": " + json_count(p.topology.l3_bytes) + ",\n";
    j += "  \"l3_sharing_cores\": " + json_count(p.topology.l3_sharing_cores) + ",\n";
    j += "  \"cores\": [";
    for (std::size_t i = 0; i < p.cores.size(); ++i) {
        const core_profile& k = p.cores[i];
        // The model's own rule for whether one instruction does two operations,
        // so the file and the peak model cannot disagree about AArch64.
        const bool has_fma = make_peak_model(k.isa, 1, 0.0).has_fma;

        j += i == 0 ? "\n    {\n" : ",\n    {\n";
        j += "      \"role\": " + json_string(k.shape.role) + ",\n";
        j += "      \"cpu_ids\": [";
        for (std::size_t c = 0; c < k.cpu_ids.size(); ++c) {
            j += (c == 0 ? "" : ", ") + std::to_string(k.cpu_ids[c]);
        }
        j += "],\n";
        j += "      \"clusters\": " + std::to_string(k.clusters) + ",\n";
        j += "      \"physical_cores\": " + json_count(k.physical_cores) + ",\n";
        j += "      \"logical_processors\": " + json_count(k.logical_processors) + ",\n";
        j += "      \"measured_on_cpu\": " +
             (k.measured_on_cpu < 0 ? std::string("null")
                                    : std::to_string(k.measured_on_cpu)) + ",\n";
        j += "      \"clock_ghz\": " + json_value(k.clock_ghz) + ",\n";
        j += "      \"fma_units\": " + json_value(k.fma_units) + ",\n";
        j += "      \"isa\": {\"name\": " + json_string(k.isa.name) +
             ", \"vector_bits\": " + json_count(k.isa.vector_bits) +
             ", \"fma\": " +
             (k.isa.vector_bits == 0 ? "null" : has_fma ? "true" : "false") + "},\n";
        j += "      \"l1d_bytes\": " + json_count(k.shape.l1d_bytes) + ",\n";
        j += "      \"l1i_bytes\": " + json_count(k.shape.l1i_bytes) + ",\n";
        j += "      \"l2_bytes\": " + json_count(k.shape.l2_bytes) + ",\n";
        j += "      \"l1d_sharing_cores\": " + json_count(k.shape.l1d_sharing_cores) + ",\n";
        j += "      \"l2_sharing_cores\": " + json_count(k.shape.l2_sharing_cores) + "\n";
        j += "    }";
    }
    j += p.cores.empty() ? "]\n}\n" : "\n  ]\n}\n";
    return j;
}

}  // namespace ppe::report

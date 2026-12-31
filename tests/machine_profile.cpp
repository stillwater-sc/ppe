// test_machine_profile -- assertions about the exported machine profile (#7).
//
// The file is read by another repository, so what is checked is the file: it
// parses, it says which schema it is, and it never dresses up an unknown figure
// as a number. Those hold on any machine. The figures themselves are properties
// of the machine and are not asserted.

#include <ppe/cli.hpp>
#include <ppe/json.hpp>
#include <ppe/report/machine_profile.hpp>

#include <cstdio>
#include <sstream>
#include <string>

namespace {

int failures = 0;

void expect_true(const char* what, bool ok) {
    if (!ok) ++failures;
    std::printf("  %-62s %s\n", what, ok ? "ok" : "FAIL");
}

ppe::core_cluster cluster(int first_cpu, int cpus, std::size_t l2, std::size_t capacity,
                          const char* role) {
    ppe::core_cluster c;
    for (int i = 0; i < cpus; ++i) c.cpu_ids.push_back(first_cpu + i);
    c.physical_cores = 1;
    c.logical_processors = static_cast<unsigned>(cpus);
    c.l1d_bytes = 32768;
    c.l2_bytes = l2;
    c.capacity = capacity;
    c.role = role;
    return c;
}

/// Every figure is a number exactly when its status says it is known.
bool honest(const ppe::json::value& v) {
    const std::string s = v["status"].str();
    if (s == "not_detected") return v["value"].is_null() && !v["note"].str().empty();
    return (s == "measured" || s == "claimed") && v["value"].number() > 0.0 &&
           !v["source"].str().empty();
}

}  // namespace

int main(int argc, char** argv) {
    if (ppe::wants_help(argc, argv)) {
        std::printf("test_machine_profile -- verify the exported machine profile\n");
        return 0;
    }

    std::printf("FMA unit count from a ratio:\n");
    using ppe::probe::fma_units_from_ratio;
    expect_true("1.9997 is 2 units", fma_units_from_ratio(1.9997) == 2);
    expect_true("0.9998 is 1 unit", fma_units_from_ratio(0.9998) == 1);
    expect_true("3.98 is 4 units", fma_units_from_ratio(3.98) == 4);
    expect_true("1.36, a disturbed run, is refused", fma_units_from_ratio(1.36) == 0);
    expect_true("1.6 is refused rather than rounded up", fma_units_from_ratio(1.6) == 0);
    expect_true("0.3 is refused", fma_units_from_ratio(0.3) == 0);
    expect_true("0 is refused", fma_units_from_ratio(0.0) == 0);

    expect_true("a width without a probe is refused with a reason",
                !ppe::probe::measure_fma_units(1000, 1024).ok &&
                    !ppe::probe::measure_fma_units(1000, 1024).note.empty());

    std::printf("\nThe fallback clock is the asking core's:\n");
    {
        const std::string text =
            "processor\t: 0\ncpu MHz\t\t: 4900.000\n\n"
            "processor\t: 16\ncpu MHz\t\t: 3800.000\n\nprocessor\t: 17\n";
        const auto mhz = [&](int cpu) {
            std::istringstream in(text);
            return ppe::detect::cpuinfo_mhz(in, cpu);
        };
        expect_true("processor 0", mhz(0) == 4900.0);
        expect_true("processor 16 is not given processor 0's", mhz(16) == 3800.0);
        expect_true("a processor without one has none", mhz(17) == 0.0);
        expect_true("nor has one that is not listed", mhz(5) == 0.0);
    }

    std::printf("\nA hybrid machine, written by hand:\n");
    ppe::report::machine_profile m;
    m.topology.name = "Example \"quoted\" CPU";
    m.topology.clusters = {cluster(0, 2, 1u << 20, 45, "performance"),
                           cluster(2, 2, 1u << 20, 45, "performance"),
                           cluster(4, 4, 2u << 20, 27, "efficiency")};
    m.cores = ppe::report::group_cores(m.topology);
    expect_true("two kinds of core", m.cores.size() == 2);
    {
        ppe::platform_topology blind;
        blind.clusters = {cluster(0, 1, 0, 0, ""), cluster(1, 1, 0, 0, "")};
        for (ppe::core_cluster& c : blind.clusters) c.l1d_bytes = 0;
        expect_true("clusters with unreadable caches are not merged",
                    ppe::report::group_cores(blind).size() == 2);
    }
    if (m.cores.size() == 2) {
        m.cores[0].clock_ghz = {4.95, "measured", "perf_event", ""};
        m.cores[0].fma_units = {2, "measured", "perf_event", ""};
        m.cores[0].measured_on_cpu = 0;
        m.cores[0].isa.vector_bits = 256;
        m.cores[0].isa.fma = true;
        m.cores[1].fma_units.note = "counters denied";
        m.cores[1].clock_ghz.note = "counters denied";

        const auto r = ppe::json::parse(ppe::report::to_json(m));
        expect_true("the file parses", r.ok);
        expect_true("it names its schema",
                    r.root["schema"].str() == ppe::report::kProfileSchema);
        expect_true("and its version", r.root["schema_version"].number() == 1.0);
        expect_true("a quote in the name survives",
                    r.root["name"].str() == m.topology.name);
        expect_true("an undetected L3 is null, not 0", r.root["l3_bytes"].is_null());

        const auto& cores = r.root["cores"].items();
        expect_true("both kinds are written", cores.size() == 2);
        if (cores.size() == 2) {
            const auto& p = cores[0];
            const auto& e = cores[1];
            expect_true("clusters of one shape are merged with all their CPUs",
                        p["cpu_ids"].items().size() == 4 &&
                            p["clusters"].number() == 2.0);
            expect_true("the clock is written", p["clock_ghz"]["value"].number() == 4.95);
            expect_true("the unit count is written",
                        p["fma_units"]["value"].number() == 2.0);
            expect_true("vector width and FMA are written",
                        p["isa"]["vector_bits"].number() == 256.0 &&
                            p["isa"]["fma"].boolean());
            expect_true("unknown figures are null with a reason",
                        honest(e["clock_ghz"]) && honest(e["fma_units"]));
            expect_true("an unpinned kind names no CPU", e["measured_on_cpu"].is_null());
            expect_true("an undetected vector width is null",
                        e["isa"]["vector_bits"].is_null());
            expect_true("and then FMA is unknown, not false", e["isa"]["fma"].is_null());
        }

        m.cores[1].isa.neon = true;
        m.cores[1].isa.vector_bits = 128;
        const auto a = ppe::json::parse(ppe::report::to_json(m));
        const auto& arm = a.root["cores"].items();
        expect_true("AArch64 has FMA without an x86 flag",
                    arm.size() == 2 && arm[1]["isa"]["fma"].boolean());
    }

    std::printf("\nThis machine:\n");
    {
        const std::string text = ppe::report::to_json(ppe::report::build_machine_profile());
        std::fputs(text.c_str(), stdout);
        const auto r = ppe::json::parse(text);
        expect_true("the file parses", r.ok);
        bool ok = true;
        for (const auto& k : r.root["cores"].items()) {
            ok = ok && honest(k["clock_ghz"]) && honest(k["fma_units"]);
        }
        expect_true("every figure is known, or null with a reason", ok);
    }

    std::printf("\n%s\n", failures == 0 ? "PASS" : "FAILED");
    return failures == 0 ? 0 : 1;
}

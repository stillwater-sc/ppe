// test_topology -- which source ranks the cores, and the labels that follow (#49).
//
// The values are fixed tables, read from real machines where a comment says so.
// The choice must be right whatever machine runs this test.

#include <ppe/detect/topology.hpp>

#include <cstddef>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect_true(const char* what, bool ok) {
    if (!ok) ++failures;
    std::printf("  %-62s %s\n", what, ok ? "ok" : "FAIL");
}

using values = std::vector<std::size_t>;

/// The source chosen for these values, one per cluster. "" when there is none.
std::string chosen(const values& capacity, const values& cppc, const values& freq) {
    const std::vector<ppe::detect::capacity_source_values> s = {
        {"cpu_capacity", capacity, false}, {"acpi_cppc", cppc, false}, {"cpufreq", freq, true}};
    const int i = ppe::detect::choose_capacity_source(s);
    return i < 0 ? std::string() : s[static_cast<std::size_t>(i)].name;
}

ppe::platform_topology with_capacities(const values& v) {
    ppe::platform_topology t;
    for (const std::size_t x : v) {
        ppe::core_cluster c;
        c.capacity = x;
        t.clusters.push_back(c);
    }
    ppe::detect::assign_roles(t);
    return t;
}

}  // namespace

int main() {
    std::printf("choosing the source:\n");

    // i7-12700K, Linux 7.0: cpu0 and cpu4 are P-cores, cpu16 is an E-core.
    expect_true("a source that is equal everywhere does not hide CPPC",
                chosen({1024, 1024, 1024}, {45, 45, 27}, {4900000, 5000000, 3800000}) ==
                    "acpi_cppc");
    expect_true("the same CPU before the kernel provided cpu_capacity",
                chosen({0, 0, 0}, {45, 45, 27}, {4900000, 5000000, 3800000}) == "acpi_cppc");
    expect_true("cpu_capacity is used where it tells the clusters apart",
                chosen({1024, 446}, {0, 0}, {2400000, 1800000}) == "cpu_capacity");
    expect_true("identical cores with different clocks stay uniform",
                chosen({1024, 1024}, {45, 45}, {4900000, 5000000}) == "cpu_capacity");
    expect_true("a source with a missing value is skipped",
                chosen({1024, 0}, {45, 27}, {4900000, 3800000}) == "acpi_cppc");
    expect_true("the clock is used when there is nothing else",
                chosen({0, 0}, {0, 0}, {2400000, 1800000}) == "cpufreq");
    expect_true("no source at all", chosen({0, 0}, {0, 0}, {0, 0}).empty());
    expect_true("no clusters", chosen({}, {}, {}).empty());

    std::printf("\nlabels:\n");
    const ppe::platform_topology hybrid = with_capacities({45, 45, 27});
    expect_true("the higher value is performance",
                hybrid.clusters[0].role == "performance" &&
                    hybrid.clusters[1].role == "performance");
    expect_true("the lower value is efficiency", hybrid.clusters[2].role == "efficiency");
    const ppe::platform_topology same = with_capacities({1024, 1024});
    expect_true("a uniform machine gets no labels",
                same.clusters[0].role.empty() && same.clusters[1].role.empty());

    std::printf("\n%s\n", failures == 0 ? "PASS" : "FAILED");
    return failures == 0 ? 0 : 1;
}

// test_topology -- which source ranks the cores, and the labels that follow (#49);
// what counts as one physical core; and the table of cache sizes.
//
// The values are fixed tables, read from real machines where a comment says so.
// The choice must be right whatever machine runs this test.

#include <ppe/detect/topology.hpp>

#include <cstddef>
#include <cstdio>
#include <set>
#include <sstream>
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

    std::printf("\ncounting physical cores:\n");
    using ppe::detect::physical_core_key;
    // Qualcomm IQ-8275: three clusters in one package, each numbering its cores
    // from 0. As thread_siblings_list, physical_package_id, core_id.
    const char* const iq8[][3] = {{"0", "0", "0"}, {"1", "0", "1"}, {"2", "0", "0"},
                                  {"3", "0", "1"}, {"4", "0", "0"}, {"5", "0", "1"},
                                  {"6", "0", "2"}, {"7", "0", "3"}};
    std::set<std::string> cores;
    for (const auto& c : iq8) cores.insert(physical_core_key(c[0], c[1], c[2]));
    expect_true("cores of different clusters with the same core_id are 8", cores.size() == 8);
    // i7-12700K: CPUs 0 and 1 are one P-core, CPU 16 is an E-core.
    const std::set<std::string> smt = {physical_core_key("0-1", "0", "0"),
                                       physical_core_key("0-1", "0", "0"),
                                       physical_core_key("16", "0", "32")};
    expect_true("two hyperthreads are one core, and not an unknown one",
                smt.size() == 2 && smt.count("") == 0);
    expect_true("without a sibling list, package and core_id decide",
                physical_core_key("", "0", "3") != physical_core_key("", "1", "3") &&
                    physical_core_key("", "", "3") == physical_core_key("", "0", "3"));
    expect_true("no topology at all gives no core", physical_core_key("", "0", "").empty());

    std::printf("\naffinity masks as cpu lists:\n");
    using ppe::detect::cpu_list_from_mask;
    expect_true("two L3 caches of four CPUs each",
                cpu_list_from_mask(0x0f) == "0-3" && cpu_list_from_mask(0xf0) == "4-7");
    expect_true("gaps and single CPUs", cpu_list_from_mask(0x10d) == "0,2-3,8");
    expect_true("the last bit, all bits, and none",
                cpu_list_from_mask(1ull << 63) == "63" && cpu_list_from_mask(~0ull) == "0-63" &&
                    cpu_list_from_mask(0).empty());

    std::printf("\nnaming the processor:\n");
    const auto brand = [](const char* text) {
        std::istringstream in(text);
        return ppe::detect::cpuinfo_brand(in);
    };
    expect_true("x86 has a model name",
                brand("processor\t: 0\nmodel\t\t: 151\nmodel name\t: Some CPU\n") == "Some CPU");
    expect_true("an IQ-8275 is named after its cores, each once",
                brand("CPU implementer\t: 0x41\nCPU part\t: 0xd4b\n"
                      "CPU implementer\t: 0x41\nCPU part\t: 0xd4b\n"
                      "CPU implementer\t: 0x41\nCPU part\t: 0xd05\n") ==
                    "Arm Cortex-A78C + Cortex-A55");
    expect_true("a core whose name starts another's is still listed",
                brand("CPU implementer\t: 0x41\nCPU part\t: 0xd4b\n"
                      "CPU implementer\t: 0x41\nCPU part\t: 0xd41\n") ==
                    "Arm Cortex-A78C + Cortex-A78");
    expect_true("a generic kernel name gives way to the core (Jetson Orin)",
                brand("model name\t: ARMv8 Processor rev 1 (v8l)\nCPU implementer\t: 0x41\n"
                      "CPU part\t: 0xd42\n") == "Arm Cortex-A78AE");
    expect_true("another designer's part number is not looked up",
                brand("CPU implementer\t: 0x51\nCPU part\t: 0xd4b\n").empty());

    std::printf("\ncache sizes that the kernel leaves out:\n");
    using ppe::detect::soc_cache_bytes;
    expect_true("IQ-8275, Cortex-A78C: 256 KiB L2 and 2 MiB L3",
                soc_cache_bytes("qcom,qcs8300", 0xd4b, 2) == 256 * 1024 &&
                    soc_cache_bytes("qcom,qcs8300", 0xd4b, 3) == 2048 * 1024);
    expect_true("IQ-8275, Cortex-A55: 64 KiB L2 and 512 KiB L3",
                soc_cache_bytes("qcom,qcs8300", 0xd05, 2) == 64 * 1024 &&
                    soc_cache_bytes("qcom,qcs8300", 0xd05, 3) == 512 * 1024);
    expect_true("the same core in another chip stays unknown",
                soc_cache_bytes("nvidia,tegra234", 0xd4b, 2) == 0);
    expect_true("another core in the same chip stays unknown",
                soc_cache_bytes("qcom,qcs8300", 0xd42, 2) == 0);

    std::printf("\n%s\n", failures == 0 ? "PASS" : "FAILED");
    return failures == 0 ? 0 : 1;
}

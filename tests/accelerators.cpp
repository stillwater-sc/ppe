// test_accelerators -- the GPUs taken from a DXGI listing, and the empty report (#52).
//
// The listing below is what a Ryzen 7 8845HS with a Radeon 780M returned. Using it
// as data checks the selection on every platform, whatever GPU the runner has.

#include <ppe/detect/accelerator.hpp>
#include <ppe/report/topology_report.hpp>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect_true(const char* what, bool ok) {
    if (!ok) ++failures;
    std::printf("  %-62s %s\n", what, ok ? "ok" : "FAIL");
}

}  // namespace

int main() {
    using ppe::detect::dxgi_adapter;
    const std::uint64_t dedicated = 4199559168ull, shared = 14916204544ull;
    const std::vector<dxgi_adapter> ryzen = {
        {"AMD Radeon 780M Graphics", 0x1002, 0x1900, dedicated, shared, false},
        {"Microsoft Basic Render Driver", 0x1414, 0x8c, 0, shared, false},
        {"Microsoft Basic Render Driver", 0x1414, 0x8c, 0, shared, true},
    };

    std::printf("a DXGI listing:\n");
    const std::vector<ppe::accelerator> gpus = ppe::detect::gpus_from_dxgi_adapters(ryzen);
    expect_true("only the hardware adapter is kept", gpus.size() == 1);
    if (gpus.size() == 1) {
        const ppe::accelerator& g = gpus[0];
        expect_true("name, vendor and ids", g.name == "AMD Radeon 780M Graphics" &&
                                                g.vendor == "AMD" && g.pci_vendor == 0x1002 &&
                                                g.pci_device == 0x1900);
        expect_true("dedicated memory is the total", g.total_memory_bytes == dedicated);
        expect_true("dedicated and shared memory are separate",
                    g.memory.size() == 2 && g.memory[0].bytes == dedicated &&
                        g.memory[1].bytes == shared);
        expect_true("an unknown clock stays unknown", g.clock_mhz == 0.0 && g.compute.empty());
        const std::string text = ppe::report::accelerators_to_ascii(gpus);
        expect_true("the report shows it",
                    text.find("AMD Radeon 780M Graphics") != std::string::npos &&
                        text.find("dedicated") != std::string::npos);
        expect_true("large sizes are readable", text.find("13.89 GiB") != std::string::npos &&
                                                    text.find("e+") == std::string::npos);
    }
    expect_true("another vendor's software adapter is dropped",
                ppe::detect::gpus_from_dxgi_adapters({{"WARP", 0x1234, 1, 0, 0, true}}).empty());

    // Windows on ARM: a GPU without PCI ids. The vendor id is the one Qualcomm uses;
    // the rest is made up.
    const std::vector<ppe::accelerator> arm =
        ppe::detect::gpus_from_dxgi_adapters({{"Adreno", 0x4D4F4351, 0x36334630, 0, 1, false}});
    expect_true("an ACPI vendor id is named, and is not cut to a PCI id",
                arm.size() == 1 && arm[0].vendor == "Qualcomm" && arm[0].pci_vendor == 0 &&
                    arm[0].pci_device == 0);
    expect_true("an id that is neither is unknown",
                ppe::detect::dxgi_vendor_name(0x00010000u) == "unknown");

    std::printf("\nnothing detected:\n");
    const std::string none = ppe::report::accelerators_to_ascii({});
    expect_true("the report does not claim there is no GPU",
                none.find("no GPU") == std::string::npos &&
                    none.find("none detected") != std::string::npos);
    const std::string where = ppe::gpu_sources_searched();
    expect_true("it names where it looked, or says that it did not look",
                none.find(where.empty() ? "not implemented on this platform" : where) !=
                    std::string::npos);

    std::printf("\ndetected here:\n%s", ppe::report::accelerators_to_ascii(
                                            ppe::detect_accelerators()).c_str());
    std::printf("\n%s\n", failures == 0 ? "PASS" : "FAILED");
    return failures == 0 ? 0 : 1;
}

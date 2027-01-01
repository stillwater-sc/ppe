// test_accelerators -- the GPUs taken from a DXGI listing, the empty report (#52),
// the clocks of an NVIDIA GPU (#71), and a Qualcomm GPU and NPU (#73).
//
// The listing below is what a Ryzen 7 8845HS with a Radeon 780M returned. Using it
// as data checks the selection on every platform, whatever GPU the runner has.

#include <ppe/detect/accelerator.hpp>
#include <ppe/report/topology_report.hpp>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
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

    // What CUDA and devfreq returned on a Jetson Orin Nano in its 25 W mode.
    std::printf("\nNVIDIA clocks:\n");
    namespace fs = std::filesystem;
    const fs::path root = "test_accelerators_devfreq";
    fs::remove_all(root);
    const auto add = [&root](const char* name, const char* uevent, const char* max_freq) {
        fs::create_directories(root / name / "device");
        std::ofstream(root / name / "device" / "uevent") << uevent;
        std::ofstream(root / name / "max_freq") << max_freq;
    };
    expect_true("no devfreq: no limit", ppe::detect::tegra_gpu_limit_mhz(root.string()) == 0.0);
    add("15340000.vic", "DRIVER=tegra-vic\nOF_NAME=vic\n", "435200000\n");
    expect_true("another engine's limit is not the GPU's",
                ppe::detect::tegra_gpu_limit_mhz(root.string()) == 0.0);
    add("17000000.gpu", "DRIVER=gk20a\nOF_NAME=gpu\n", "918000000\n");
    const double limit = ppe::detect::tegra_gpu_limit_mhz(root.string());
    expect_true("the GPU's limit is found", limit == 918.0);
    fs::remove_all(root);

    const ppe::detect::cuda_clocks orin = {1020000.0, 918000.0, 128.0, true};
    ppe::accelerator jetson;
    const double jetson_bw = ppe::detect::apply_cuda_clocks(orin, limit, jetson);
    expect_true("an integrated GPU has the clock the system allows", jetson.clock_mhz == 918.0);
    expect_true("the note gives the chip's highest",
                jetson.note.find("1020 MHz") != std::string::npos);
    expect_true("its memory bandwidth is unknown", jetson_bw == 0.0);
    ppe::accelerator unlimited;
    ppe::detect::apply_cuda_clocks(orin, 0.0, unlimited);
    expect_true("without a limit it keeps CUDA's clock",
                unlimited.clock_mhz == 1020.0 && unlimited.note.empty());

    // A discrete GPU, with made-up round numbers: 10 GHz x 2 x 256 bits = 640 GB/s.
    ppe::accelerator discrete;
    const double discrete_bw =
        ppe::detect::apply_cuda_clocks({2000000.0, 10000000.0, 256.0, false}, 0.0, discrete);
    expect_true("a discrete GPU keeps its clock and bandwidth",
                discrete.clock_mhz == 2000.0 && discrete_bw > 639.9 && discrete_bw < 640.1);

    // What an Arduino VENTUNO Q (Qualcomm IQ-8275) returned.
    std::printf("\nQualcomm:\n");
    const fs::path soc = "test_accelerators_platform";
    fs::remove_all(soc);
    const auto device = [&soc](const char* name, const char* uevent) {
        fs::create_directories(soc / name);
        std::ofstream(soc / name / "uevent") << uevent;
        return soc / name;
    };
    expect_true("no platform devices: nothing",
                ppe::detect::qcom_platform_devices(soc.string()).empty());
    fs::path dir = device("3d00000.gpu",
                          "DRIVER=adreno\nOF_NAME=gpu\nOF_COMPATIBLE_0=qcom,adreno-623.0\n"
                          "OF_COMPATIBLE_1=qcom,adreno\nOF_COMPATIBLE_N=2\n");
    fs::create_directories(dir / "devfreq" / "3d00000.gpu");
    std::ofstream(dir / "devfreq" / "3d00000.gpu" / "max_freq") << "877000000\n";
    dir = device("26300000.remoteproc",
                 "OF_COMPATIBLE_0=qcom,qcs8300-cdsp-pas\nOF_COMPATIBLE_N=1\n");
    fs::create_directories(dir / "remoteproc" / "remoteproc2");
    std::ofstream(dir / "remoteproc" / "remoteproc2" / "state") << "running\n";
    device("3000000.remoteproc", "OF_COMPATIBLE_0=qcom,qcs8300-adsp-pas\nOF_COMPATIBLE_N=1\n");
    device("20c00000.remoteproc",
           "OF_COMPATIBLE_0=qcom,qcs8300-gpdsp-pas\nOF_COMPATIBLE_N=1\n");
    device("serial8250", "DRIVER=serial8250\n");

    const auto devices = ppe::detect::qcom_platform_devices(soc.string());
    expect_true("only Qualcomm's devices are kept", devices.size() == 4);
    std::vector<ppe::accelerator> found;
    int dsps = 0;
    for (const ppe::detect::platform_device& d : devices) {
        if (ppe::detect::is_adreno(d)) {
            found.push_back(ppe::detect::adreno_gpu(d, {0x6020300, 524288}));
            const ppe::accelerator bare = ppe::detect::adreno_gpu(d, {});
            expect_true("without the driver's answer it has a name and a clock",
                        bare.name == "Qualcomm Adreno 623" && bare.clock_mhz == 877.0 &&
                            bare.memory.empty() && bare.source == "devicetree");
            const ppe::accelerator memory_only = ppe::detect::adreno_gpu(d, {0, 524288});
            expect_true("with the memory but no chip id, the note does not deny the memory",
                        memory_only.source == "msm" && memory_only.memory.size() == 1 &&
                            memory_only.capability.empty() &&
                            memory_only.note.find("not read") == std::string::npos);
            const ppe::accelerator chip_only = ppe::detect::adreno_gpu(d, {0x6020300, 0});
            expect_true("with the chip id but no memory, it says so",
                        chip_only.source == "msm" && chip_only.memory.empty() &&
                            chip_only.note.find("on-chip memory not read") != std::string::npos);
        } else if (ppe::detect::compute_dsp_domain(d) >= 0) {
            ++dsps;
            expect_true("the compute DSP's domain and state",
                        ppe::detect::compute_dsp_domain(d) == 3 &&
                            ppe::detect::remoteproc_state(d) == "running");
        }
    }
    fs::remove_all(soc);
    expect_true("the audio and general-purpose DSPs are not NPUs", dsps == 1);
    expect_true("the GPU: name, chip, clock and on-chip memory",
                found.size() == 1 && found[0].name == "Qualcomm Adreno 623" &&
                    found[0].capability == "chip 6.2.3.0" && found[0].clock_mhz == 877.0 &&
                    found[0].memory.size() == 1 && found[0].memory[0].bytes == 524288);
    expect_true("a compatible name with a chip id gives no model",
                ppe::detect::adreno_gpu({{}, {"qcom,adreno-43050a01", "qcom,adreno"}}, {}).name ==
                    "Qualcomm Adreno");
    const auto npu = ppe::detect::hexagon_npu("running", {0x8d75, 4, 8388608, 1});
    expect_true("the NPU: version, vector units and memory",
                npu.size() == 1 && npu[0].kind == ppe::device_kind::npu &&
                    npu[0].capability == "Hexagon V75" && npu[0].compute.size() == 1 &&
                    npu[0].compute[0].count == 4 && npu[0].memory.size() == 1 &&
                    npu[0].memory[0].bytes == 8388608 && npu[0].clock_mhz == 0.0);
    expect_true("the report calls it an NPU",
                ppe::report::accelerators_to_ascii(npu).find("[NPU] Qualcomm Hexagon NPU") !=
                    std::string::npos);
    const auto unread = ppe::detect::hexagon_npu("offline", {});
    expect_true("one that is not running is listed without attributes",
                unread.size() == 1 && unread[0].compute.empty() && unread[0].memory.empty() &&
                    unread[0].note.find("offline") != std::string::npos);
    // It may be a V66, as on older chips, which is not an NPU.
    expect_true("and is not confirmed as an NPU, running or not",
                unread[0].name.find("not confirmed") != std::string::npos &&
                    unread[0].kind == ppe::device_kind::dsp &&
                    ppe::detect::hexagon_npu("running", {})[0].name == unread[0].name);
    const auto partial = ppe::detect::hexagon_npu("running", {0, 4, 8388608, 1});
    expect_true("attributes without a version keep their source",
                partial.size() == 1 && partial[0].source == "fastrpc" &&
                    partial[0].kind == ppe::device_kind::dsp &&
                    partial[0].compute.size() == 1 &&
                    partial[0].note.find("version could not be read") != std::string::npos &&
                    partial[0].name.find("not confirmed") != std::string::npos);
    expect_true("a compute DSP without a matrix unit is not an NPU",
                ppe::detect::hexagon_npu("running", {0xc766, 2, 0, 0}).empty());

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

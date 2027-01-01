// accelerator.hpp -- GPU and KPU attributes, in the same shape as the CPU's.
//
// This is what makes PPE a PLATFORM performance engineering repository rather
// than a CPU one. The framing is unchanged from docs/architecture: a device is a
// hierarchy of levels, each with capacity, and the interesting differences
// between a CPU, a GPU and a KPU are what sits at each level and how many
// engines share it.
//
// NO SDK AT BUILD TIME. PPE builds on four platforms with a compiler and CMake
// and nothing else, and that must not change to detect a GPU. So:
//
//   * PCI enumeration (Linux /sys/class/drm) identifies a GPU with no vendor
//     software at all -- the answer to "is there one, and whose". DXGI, which
//     is part of Windows, answers the same question there.
//   * The vendor runtime, if installed, is opened at RUN time with dlopen and
//     called through hand-declared prototypes. No headers, no link dependency,
//     and a machine without drivers reports "not detected" instead of failing
//     to build.
//
// A MISSING DEVICE IS A NORMAL OUTCOME. Most machines have no discrete GPU and
// almost none have a KPU. Detection reports what it found; absence is data, not
// an error.
//
// THE KPU IS NOT PROBED, IT IS CONFIGURED. A KPU is a domain-flow architecture
// that today exists as the kpu-sim simulator and as RTL, not as a device on a
// bus. Its attributes come from a kpu-sim system configuration
// (kpu-sim/configs/systems/*.json), which already describes exactly the
// hierarchy this repository models: memory banks with bandwidth and latency, L3
// tiles, L2 banks, scratchpads, and a systolic compute fabric. Reading that file
// is the data-level coupling docs/plans/first-application.md describes for
// mtl5 -- no shared library, no build dependency, just a format.
#pragma once

#include <ppe/json.hpp>
#include <ppe/platform.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <istream>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

// The vendor runtime is opened at run time, which needs the platform's dynamic
// loader header on EVERY platform that has a path below -- Windows included.
// Omitting the Windows branch here is what broke both Windows jobs; see
// tools/lint/platform_includes.py.
#if defined(__linux__) || defined(__APPLE__)
#  include <dlfcn.h>
#  include <fcntl.h>
#  include <sys/ioctl.h>
#  include <unistd.h>
#elif defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#  include <dxgi.h>
#endif

namespace ppe {

/// One level of an accelerator's memory hierarchy.
struct accel_memory_level {
    std::string name;            ///< "HBM", "L3 tile", "L2 bank", "scratchpad"
    std::size_t bytes = 0;       ///< total across instances
    unsigned    instances = 0;   ///< how many of them
    double      bandwidth_gbs = 0.0;   ///< 0 = unknown
    double      latency_ns = 0.0;      ///< 0 = unknown
};

/// A compute engine group: SMs on a GPU, systolic tiles on a KPU.
struct accel_compute {
    std::string kind;            ///< "SM", "CU", "systolic"
    unsigned    count = 0;
    unsigned    rows = 0;        ///< systolic geometry, 0 when not applicable
    unsigned    cols = 0;
    std::string datatype;        ///< the fabric's native type, when stated
};

struct accelerator {
    device_kind kind = device_kind::gpu;
    std::string vendor;
    std::string name;
    std::string source;          ///< "drm", "dxgi", "cuda", "msm", "fastrpc", ...

    /// PCI ids, when the device sits on a bus. 0 for a simulated KPU.
    std::uint16_t pci_vendor = 0;
    std::uint16_t pci_device = 0;

    std::vector<accel_compute> compute;
    std::vector<accel_memory_level> memory;

    std::size_t total_memory_bytes = 0;
    double      clock_mhz = 0.0;
    std::string capability;      ///< "sm_86", or a config's schema version

    /// Set when the device was identified but its attributes could not be read
    /// -- a GPU with no driver installed, for instance. The distinction between
    /// "no GPU" and "a GPU I cannot interrogate" matters to anyone deciding
    /// whether a number is missing or a machine is.
    std::string note;
};

namespace detect {

// ---------------------------------------------------------------------------
// PCI vendor identification, no driver required
// ---------------------------------------------------------------------------

inline const char* pci_vendor_name(std::uint16_t id) {
    switch (id) {
        case 0x10de: return "NVIDIA";
        case 0x1002: return "AMD";
        case 0x8086: return "Intel";
        case 0x13b5: return "ARM";
        case 0x5143: return "Qualcomm";
        case 0x1ed3: return "Stillwater";  // reserved for KPU hardware
        default: return "unknown";
    }
}

// ---------------------------------------------------------------------------
// AMD KFD topology parsing
// ---------------------------------------------------------------------------
// Deliberately OUTSIDE the platform guard below. Parsing key/value text has no
// platform dependency, and putting it behind #if __linux__ meant tests/kfd.cpp
// -- the only verification this code has, since no machine in this project runs
// an AMD GPU under native Linux -- compiled on Linux alone and broke both
// Windows and both macOS jobs. Portable logic belongs outside a platform guard;
// only the sysfs walk that reads these files is Linux-specific.

/// The fields of a KFD topology node this reader consumes.
struct kfd_node {
    unsigned long long simd_count = 0;
    unsigned long long simd_per_cu = 0;
    unsigned long long clk_khz = 0;        ///< max_engine_clk_fcompute
    unsigned long long lds_kb = 0;
    unsigned long long location_id = 0;
    unsigned long long wave_front_size = 0;
};

/// Parse a KFD node `properties` file: whitespace-separated key/value lines.
///
/// Split out from the sysfs walk so it can be tested without an AMD GPU. The
/// machine this is developed on has none and neither does any CI runner, so the
/// alternative was shipping a parser nobody had ever run -- see tests/kfd.cpp.
inline kfd_node parse_kfd_properties(std::istream& in) {
    kfd_node k;
    std::string key;
    unsigned long long value = 0;
    while (in >> key >> value) {
        if (key == "simd_count") k.simd_count = value;
        else if (key == "simd_per_cu") k.simd_per_cu = value;
        else if (key == "max_engine_clk_fcompute") k.clk_khz = value;
        else if (key == "lds_size_in_kb") k.lds_kb = value;
        else if (key == "location_id") k.location_id = value;
        else if (key == "wave_front_size") k.wave_front_size = value;
    }
    return k;
}

/// Fold a parsed KFD node into an accelerator record.
inline void apply_kfd_node(const kfd_node& k, accelerator& a) {
    accel_compute c;
    c.kind = "CU";
    // simd_count counts SIMDs, not compute units: a CU contains simd_per_cu of
    // them (2 on RDNA, 4 on GCN). Reporting simd_count as a CU count would
    // overstate the geometry by that factor.
    c.count = k.simd_per_cu > 0 ? static_cast<unsigned>(k.simd_count / k.simd_per_cu)
                                : static_cast<unsigned>(k.simd_count);
    a.compute.push_back(c);

    // max_engine_clk_fcompute is in kHz.
    if (k.clk_khz > 0) a.clock_mhz = static_cast<double>(k.clk_khz) / 1000.0;

    if (k.lds_kb > 0) {
        accel_memory_level lvl;
        lvl.name = "LDS/CU";
        lvl.bytes = static_cast<std::size_t>(k.lds_kb) * 1024u;
        lvl.instances = c.count;
        a.memory.push_back(std::move(lvl));
    }
    a.source = "kfd";
    a.note.clear();
    if (k.wave_front_size > 0) {
        a.capability = "wave" + std::to_string(k.wave_front_size);
    }
}

#if defined(__linux__)

inline std::string read_file_trimmed(const std::string& path) {
    std::ifstream in(path);
    std::string s;
    if (in) std::getline(in, s);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) {
        s.pop_back();
    }
    return s;
}

/// Which kernel driver is bound, e.g. "i915", "xe", "amdgpu", "nvidia".
///
/// The driver decides which sysfs attributes exist, so it is the key to reading
/// any of them -- and it is more reliable than the PCI id for that purpose,
/// since Intel's i915 and xe expose different trees for the same silicon.
inline std::string drm_driver(const std::string& device_dir) {
    char buf[512];
    const std::string link = device_dir + "driver";
    const ssize_t n = ::readlink(link.c_str(), buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    buf[n] = '\0';
    std::string s(buf);
    const std::size_t slash = s.find_last_of('/');
    return slash == std::string::npos ? s : s.substr(slash + 1);
}

/// PCI address of a DRM device, e.g. "0000:00:02.0".
inline std::string drm_pci_address(int card) {
    char buf[512];
    const std::string link = "/sys/class/drm/card" + std::to_string(card) + "/device";
    const ssize_t n = ::readlink(link.c_str(), buf, sizeof(buf) - 1);
    if (n <= 0) return {};
    buf[n] = '\0';
    std::string s(buf);
    const std::size_t slash = s.find_last_of('/');
    return slash == std::string::npos ? s : s.substr(slash + 1);
}

/// Intel attributes from the i915 / xe sysfs trees.
///
/// FREQUENCIES ONLY, and that is the honest limit: neither driver publishes the
/// execution-unit count, which is the number an occupancy or roofline model
/// actually wants. Getting it needs Level Zero (a runtime dependency) or a PCI
/// id table (a database that is wrong for every part released after it was
/// written). Reporting the clocks and saying what is missing beats inventing an
/// EU count from a lookup table.
///
/// i915 puts them at the card root; xe moved them under device/tile0/gt0/freq0.
/// Both are tried, because the same silicon reports through either depending on
/// which driver the kernel bound.
inline void fill_intel_gpu(int card, const std::string& device_dir, accelerator& a) {
    const std::string root = "/sys/class/drm/card" + std::to_string(card) + "/";
    struct { const char* path; const char* label; } candidates[] = {
        {"gt_RP0_freq_mhz", "max"},      // i915: RP0 is the hardware maximum
        {"gt_max_freq_mhz", "max"},
        {"device/tile0/gt0/freq0/rp0_freq", "max"},  // xe
        {"gt_RPn_freq_mhz", "min"},
        {"gt_min_freq_mhz", "min"},
        {"device/tile0/gt0/freq0/rpn_freq", "min"},
    };
    double max_mhz = 0.0, min_mhz = 0.0;
    for (const auto& c : candidates) {
        const std::string v = read_file_trimmed(root + c.path);
        if (v.empty()) continue;
        const double mhz = std::strtod(v.c_str(), nullptr);
        if (mhz <= 0.0) continue;
        if (std::string(c.label) == "max" && max_mhz == 0.0) max_mhz = mhz;
        if (std::string(c.label) == "min" && min_mhz == 0.0) min_mhz = mhz;
    }
    if (max_mhz > 0.0) {
        a.clock_mhz = max_mhz;
        a.source = drm_driver(device_dir);
        char note[256];
        std::snprintf(note, sizeof(note),
                      "GT clock %.0f-%.0f MHz; execution-unit count is not published "
                      "by this driver (needs Level Zero)",
                      min_mhz, max_mhz);
        a.note = note;
    }
}

/// AMD attributes from amdgpu sysfs and, when present, the KFD topology.
///
/// The KFD tree is the rich source -- it publishes compute-unit geometry and the
/// engine clock in a stable key/value format -- but it only exists when the
/// amdkfd driver is loaded, which a display-only or virtualized AMD GPU will not
/// have. amdgpu sysfs alone still gives VRAM size and its vendor.
inline void fill_amd_gpu(int card, const std::string& device_dir, accelerator& a,
                         const std::string& kfd_root =
                             "/sys/class/kfd/kfd/topology/nodes/") {
    const std::string vram = read_file_trimmed(device_dir + "mem_info_vram_total");
    if (!vram.empty()) {
        a.total_memory_bytes = std::strtoull(vram.c_str(), nullptr, 10);
        accel_memory_level lvl;
        lvl.name = read_file_trimmed(device_dir + "mem_info_vram_vendor");
        if (lvl.name.empty()) lvl.name = "VRAM";
        lvl.bytes = a.total_memory_bytes;
        lvl.instances = 1;
        a.memory.push_back(std::move(lvl));
    }

    // Match this card to a KFD node by location_id, which encodes the PCI
    // bus/device/function. Matching by enumeration order would attach the wrong
    // node on a machine with more than one AMD GPU -- exactly the machine where
    // it matters.
    const std::string addr = drm_pci_address(card);
    unsigned want_loc = 0;
    if (addr.size() >= 12) {
        const unsigned bus = static_cast<unsigned>(std::strtoul(addr.substr(5, 2).c_str(), nullptr, 16));
        const unsigned dev = static_cast<unsigned>(std::strtoul(addr.substr(8, 2).c_str(), nullptr, 16));
        const unsigned fn = static_cast<unsigned>(std::strtoul(addr.substr(11, 1).c_str(), nullptr, 16));
        want_loc = (bus << 8) | (dev << 3) | fn;
    }

    for (int node = 0; node < 64; ++node) {
        const std::string props =
            kfd_root + std::to_string(node) + "/properties";
        std::ifstream in(props);
        if (!in) continue;

        const kfd_node k = parse_kfd_properties(in);
        // simd_count is 0 on the CPU node the KFD topology also publishes.
        if (k.simd_count == 0) continue;
        if (want_loc != 0 && k.location_id != want_loc) continue;

        apply_kfd_node(k, a);
        break;
    }
    if (a.source != "kfd" && a.note.empty()) {
        a.note = "amdgpu sysfs only; load amdkfd for compute-unit geometry";
    }
}

/// Enumerate GPUs via the DRM subsystem.
///
/// This is the floor: it works on a machine with no vendor runtime, no CUDA, no
/// ROCm, and answers "is there a GPU and whose is it" from PCI ids alone.
inline std::vector<accelerator> gpus_from_drm() {
    std::vector<accelerator> out;
    for (int card = 0; card < 16; ++card) {
        const std::string base =
            "/sys/class/drm/card" + std::to_string(card) + "/device/";
        const std::string vendor_s = read_file_trimmed(base + "vendor");
        if (vendor_s.empty()) continue;

        accelerator a;
        a.kind = device_kind::gpu;
        a.source = "drm";
        a.pci_vendor = static_cast<std::uint16_t>(std::strtoul(vendor_s.c_str(), nullptr, 0));
        a.pci_device = static_cast<std::uint16_t>(
            std::strtoul(read_file_trimmed(base + "device").c_str(), nullptr, 0));
        a.vendor = pci_vendor_name(a.pci_vendor);

        char buf[64];
        std::snprintf(buf, sizeof(buf), "%s GPU [%04x:%04x]", a.vendor.c_str(),
                      a.pci_vendor, a.pci_device);
        a.name = buf;

        a.note = "identified from PCI ids; install the vendor runtime for attributes";

        // Vendor-specific sysfs, which needs no runtime at all. What each
        // vendor publishes differs enough that a common path would report the
        // intersection, which is almost nothing.
        if (a.pci_vendor == 0x8086) {
            fill_intel_gpu(card, base, a);
        } else if (a.pci_vendor == 0x1002) {
            fill_amd_gpu(card, base, a);
        } else {
            const std::string vram = read_file_trimmed(base + "mem_info_vram_total");
            if (!vram.empty()) {
                a.total_memory_bytes = std::strtoull(vram.c_str(), nullptr, 10);
            }
        }
        out.push_back(std::move(a));
    }
    return out;
}

#endif  // __linux__

// ---------------------------------------------------------------------------
// Qualcomm, whose GPU and NPU are platform devices and not on a PCI bus
// ---------------------------------------------------------------------------
// Linux describes both in the device tree. What the drivers add is read at run
// time. The interpretation sits outside the platform guard, so it is tested with
// recorded values on every platform (tests/accelerators.cpp).

/// A platform device and the device-tree names it goes by, most specific first.
struct platform_device {
    std::filesystem::path path;
    std::vector<std::string> compatible;
};

/// Every platform device with a Qualcomm name.
inline std::vector<platform_device> qcom_platform_devices(
    const std::string& root = "/sys/bus/platform/devices") {
    std::vector<platform_device> out;
    std::error_code ec;
    std::filesystem::directory_iterator it(root, ec);
    for (; !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        platform_device d;
        d.path = it->path();
        std::ifstream uevent(d.path / "uevent");
        for (std::string line; std::getline(uevent, line);) {
            // OF_COMPATIBLE_0=qcom,adreno-623.0 ... but also OF_COMPATIBLE_N=2
            if (line.rfind("OF_COMPATIBLE_", 0) != 0) continue;
            const std::string name = line.substr(line.find('=') + 1);
            if (name.rfind("qcom,", 0) == 0) d.compatible.push_back(name);
        }
        if (!d.compatible.empty()) out.push_back(std::move(d));
    }
    return out;
}

/// What the msm driver says about an Adreno. 0 = not read.
struct adreno_params {
    std::uint64_t chip_id = 0;
    std::uint64_t gmem_bytes = 0;   ///< on-chip memory the GPU renders tiles in
};

inline bool is_adreno(const platform_device& d) {
    for (const std::string& c : d.compatible) {
        if (c == "qcom,adreno") return true;
    }
    return false;
}

inline accelerator adreno_gpu(const platform_device& d, const adreno_params& p) {
    accelerator a;
    a.kind = device_kind::gpu;
    a.vendor = "Qualcomm";
    a.source = p.chip_id != 0 || p.gmem_bytes > 0 ? "msm" : "devicetree";
    a.name = "Qualcomm Adreno";

    // "qcom,adreno-623.0" holds the model. Newer parts have a chip id there instead,
    // "qcom,adreno-43050a01", which does not give the model.
    const std::string prefix = "qcom,adreno-";
    for (const std::string& c : d.compatible) {
        const std::size_t dot = c.find('.');
        if (c.rfind(prefix, 0) == 0 && dot != std::string::npos) {
            a.name += " " + c.substr(prefix.size(), dot - prefix.size());
            break;
        }
    }
    if (p.chip_id != 0) {
        char buf[48];
        std::snprintf(buf, sizeof(buf), "chip %u.%u.%u.%u",
                      static_cast<unsigned>((p.chip_id >> 24) & 0xFF),
                      static_cast<unsigned>((p.chip_id >> 16) & 0xFF),
                      static_cast<unsigned>((p.chip_id >> 8) & 0xFF),
                      static_cast<unsigned>(p.chip_id & 0xFF));
        a.capability = buf;
    }

    std::error_code ec;
    std::filesystem::directory_iterator it(d.path / "devfreq", ec);
    for (; !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::ifstream max_freq(it->path() / "max_freq");
        double hz = 0.0;
        if (max_freq >> hz && hz > 0.0) a.clock_mhz = hz / 1e6;
    }
    if (p.gmem_bytes > 0) {
        accel_memory_level m;
        m.name = "GMEM";
        m.bytes = static_cast<std::size_t>(p.gmem_bytes);
        m.instances = 1;
        a.memory.push_back(std::move(m));
    }
    a.note = p.gmem_bytes > 0
                 ? "the driver does not publish the shader-core count"
                 : "on-chip memory not read: needs the msm driver, access to "
                   "/dev/dri/renderD* and a single GPU";
    return a;
}

/// What Qualcomm's FastRPC library says about a DSP. 0 = not read.
struct hexagon_caps {
    std::uint32_t arch = 0;          ///< the version is in the low byte: 0x75 is V75
    std::uint32_t hvx_128b = 0;      ///< vector units of 128 bytes
    std::uint32_t vtcm_page = 0;     ///< bytes of tightly coupled memory per block
    std::uint32_t vtcm_count = 0;
};

/// The FastRPC domain of a compute DSP, or -1 for any other device.
///
/// Qualcomm's NPU is the compute DSP, "cdsp". The audio, sensor and general-purpose
/// DSPs are Hexagon processors too, and are not NPUs.
inline int compute_dsp_domain(const platform_device& d) {
    for (const std::string& c : d.compatible) {
        if (c.find("-cdsp1-") != std::string::npos) return 4;
        if (c.find("-cdsp-") != std::string::npos || c.find("-cdsp0-") != std::string::npos) {
            return 3;
        }
    }
    return -1;
}

/// "running", "offline", ... or empty when Linux does not manage the processor.
inline std::string remoteproc_state(const platform_device& d) {
    std::error_code ec;
    std::filesystem::directory_iterator it(d.path / "remoteproc", ec);
    for (; !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::ifstream in(it->path() / "state");
        std::string state;
        if (in >> state) return state;
    }
    return {};
}

/// The NPU, or nothing when the compute DSP is one without a matrix unit. Those came
/// with Hexagon V68, so an older one is a vector DSP. When the version could not be
/// read the device is listed as a DSP, and its name says that it may be an NPU.
inline std::vector<accelerator> hexagon_npu(const std::string& state, const hexagon_caps& c) {
    const unsigned version = c.arch & 0xFFu;
    if (version != 0 && version < 0x68) return {};

    accelerator a;
    a.kind = version != 0 ? device_kind::npu : device_kind::dsp;
    a.vendor = "Qualcomm";
    a.name = version != 0 ? "Qualcomm Hexagon NPU"
                          : "Qualcomm Hexagon compute DSP (not confirmed as an NPU)";
    if (version != 0) {
        char buf[24];
        std::snprintf(buf, sizeof(buf), "Hexagon V%x", version);
        a.capability = buf;
    }
    if (c.hvx_128b > 0) {
        accel_compute v;
        v.kind = "HVX units, 1024-bit";
        v.count = c.hvx_128b;
        a.compute.push_back(std::move(v));
    }
    const std::uint64_t vtcm = static_cast<std::uint64_t>(c.vtcm_page) * c.vtcm_count;
    if (vtcm > 0) {
        accel_memory_level m;
        m.name = "VTCM";
        m.bytes = static_cast<std::size_t>(vtcm);
        m.instances = 1;
        a.memory.push_back(std::move(m));
    }
    const bool answered = version != 0 || !a.compute.empty() || !a.memory.empty();
    a.source = answered ? "fastrpc" : "devicetree";
    if (version != 0) {
        a.note = "the clock and the size of the matrix unit are not published";
    } else if (answered) {
        a.note = "the version could not be read; an NPU is V68 or newer";
    } else if (!state.empty() && state != "running") {
        a.note = "the processor is " + state + ", so its attributes could not be read";
    } else {
        a.note = "attributes not read: needs Qualcomm's FastRPC library and access to "
                 "/dev/fastrpc-cdsp";
    }
    return {a};
}

#if defined(__linux__)

/// Ask the msm driver, through the first render node that belongs to it.
inline adreno_params read_adreno_params() {
    // From the kernel's drm.h and msm_drm.h, declared here so that no kernel or
    // libdrm headers are needed. Both are part of Linux's stable interface.
    struct drm_version {
        int major, minor, patch;
        std::size_t name_len;
        char* name;
        std::size_t date_len;
        char* date;
        std::size_t desc_len;
        char* desc;
    };
    struct msm_param {
        std::uint32_t pipe, param;
        std::uint64_t value;
        std::uint32_t len, pad;
    };
    adreno_params out;
    for (int node = 128; node < 144; ++node) {
        const int fd = ::open(("/dev/dri/renderD" + std::to_string(node)).c_str(),
                              O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        // The number of a driver's own request means something else to another
        // driver, so the driver's name is checked first.
        char name[16] = {};
        drm_version v{};
        v.name = name;
        v.name_len = sizeof(name) - 1;
        const bool msm = ::ioctl(fd, _IOWR('d', 0x00, drm_version), &v) == 0 &&
                         std::string(name) == "msm";
        const auto get = [fd](std::uint32_t param) -> std::uint64_t {
            msm_param q{};
            q.pipe = 0x10;  // MSM_PIPE_3D0
            q.param = param;
            return ::ioctl(fd, _IOWR('d', 0x40, msm_param), &q) == 0 ? q.value : 0;
        };
        if (msm) {
            out.gmem_bytes = get(0x02);
            out.chip_id = get(0x03);
        }
        ::close(fd);
        if (msm) break;
    }
    return out;
}

/// Ask Qualcomm's FastRPC library, opened at run time as the CUDA driver is.
inline hexagon_caps read_hexagon_caps(int domain) {
    hexagon_caps out;
    void* lib = ::dlopen("libcdsprpc.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (lib == nullptr) lib = ::dlopen("libcdsprpc.so", RTLD_LAZY | RTLD_LOCAL);
    if (lib == nullptr) return out;
    // The library is never closed: it may have started threads.
    using control_t = int (*)(std::uint32_t, void*, std::uint32_t);
    auto control = reinterpret_cast<control_t>(::dlsym(lib, "remote_handle_control"));
    if (control == nullptr) return out;

    // struct remote_dsp_capability and enum remote_dsp_attributes of remote.h.
    const auto get = [&](std::uint32_t attribute) -> std::uint32_t {
        struct { std::uint32_t domain, attribute, value; } q = {
            static_cast<std::uint32_t>(domain), attribute, 0};
        constexpr std::uint32_t kGetDspInfo = 2;  // DSPRPC_GET_DSP_INFO
        return control(kGetDspInfo, &q, sizeof(q)) == 0 ? q.value : 0;
    };
    out.hvx_128b = get(3);
    out.vtcm_page = get(4);
    out.vtcm_count = get(5);
    out.arch = get(6);
    return out;
}

inline std::vector<accelerator> accelerators_from_qcom() {
    std::vector<accelerator> out;
    const std::vector<platform_device> devices = qcom_platform_devices();
    // A render node does not say which GPU it drives: on an IQ-8275 its device link
    // leads to the display controller. So with two GPUs the driver is not asked.
    const auto gpus = std::count_if(devices.begin(), devices.end(), is_adreno);
    for (const platform_device& d : devices) {
        if (is_adreno(d)) {
            out.push_back(adreno_gpu(d, gpus == 1 ? read_adreno_params() : adreno_params{}));
        } else if (const int domain = compute_dsp_domain(d); domain >= 0) {
            const std::string state = remoteproc_state(d);
            const hexagon_caps caps =
                state.empty() || state == "running" ? read_hexagon_caps(domain) : hexagon_caps{};
            for (accelerator& a : hexagon_npu(state, caps)) out.push_back(std::move(a));
        }
    }
    return out;
}

#endif  // __linux__

// ---------------------------------------------------------------------------
// Windows, through DXGI
// ---------------------------------------------------------------------------
// The selection is portable and sits outside the platform guard, as the KFD
// parser does, so it is tested on every platform (tests/accelerators.cpp).

/// The fields of a DXGI_ADAPTER_DESC1 this reader consumes.
struct dxgi_adapter {
    std::string name;
    std::uint32_t vendor = 0;            ///< PCI id, or an ACPI id above 0xFFFF
    std::uint32_t device = 0;
    std::uint64_t dedicated_bytes = 0;   ///< reserved for the GPU
    std::uint64_t shared_bytes = 0;      ///< system memory it may use at most
    bool software = false;               ///< DXGI_ADAPTER_FLAG_SOFTWARE
};

/// Vendor of a DXGI adapter. A GPU that is not on a PCI bus has an ACPI id: four
/// characters, first one lowest, so Qualcomm's "QCOM" is 0x4D4F4351.
inline std::string dxgi_vendor_name(std::uint32_t id) {
    if (id <= 0xFFFFu) return pci_vendor_name(static_cast<std::uint16_t>(id));
    std::string s;
    for (int shift = 0; shift < 32; shift += 8) {
        const char c = static_cast<char>((id >> shift) & 0xFFu);
        if (c < ' ' || c > '~') return "unknown";
        s += c;
    }
    return s == "QCOM" ? "Qualcomm" : s;
}

/// The hardware among the adapters Windows lists.
///
/// Windows always lists the Microsoft Basic Render Driver, which runs on the CPU.
/// The software flag alone does not identify it: two Ryzen machines listed it
/// twice, once WITHOUT the flag. So its PCI ids are checked too.
inline std::vector<accelerator> gpus_from_dxgi_adapters(
    const std::vector<dxgi_adapter>& adapters) {
    std::vector<accelerator> out;
    for (const dxgi_adapter& d : adapters) {
        if (d.software || (d.vendor == 0x1414 && d.device == 0x8c)) continue;

        accelerator a;
        a.kind = device_kind::gpu;
        a.source = "dxgi";
        a.name = d.name;
        a.vendor = dxgi_vendor_name(d.vendor);
        if (d.vendor <= 0xFFFFu && d.device <= 0xFFFFu) {
            a.pci_vendor = static_cast<std::uint16_t>(d.vendor);
            a.pci_device = static_cast<std::uint16_t>(d.device);
        }
        a.total_memory_bytes = static_cast<std::size_t>(d.dedicated_bytes);
        if (d.dedicated_bytes > 0) {
            accel_memory_level m;
            m.name = "dedicated";
            m.bytes = static_cast<std::size_t>(d.dedicated_bytes);
            m.instances = 1;
            a.memory.push_back(std::move(m));
        }
        if (d.shared_bytes > 0) {
            accel_memory_level m;
            m.name = "shared, max";
            m.bytes = static_cast<std::size_t>(d.shared_bytes);
            m.instances = 1;
            a.memory.push_back(std::move(m));
        }
        a.note = "DXGI does not publish the clock or the compute-unit count";
        out.push_back(std::move(a));
    }
    return out;
}

#if defined(_WIN32)

/// Every adapter DXGI lists, software ones included. Empty when DXGI is missing.
inline std::vector<dxgi_adapter> read_dxgi_adapters() {
    std::vector<dxgi_adapter> out;
    HMODULE lib = ::LoadLibraryExA("dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (lib == nullptr) return out;

    using create_t = HRESULT(WINAPI*)(REFIID, void**);
    auto create = reinterpret_cast<create_t>(
        reinterpret_cast<void*>(::GetProcAddress(lib, "CreateDXGIFactory1")));
    IDXGIFactory1* factory = nullptr;
    if (create != nullptr &&
        SUCCEEDED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) {
        IDXGIAdapter1* adapter = nullptr;
        for (UINT i = 0; SUCCEEDED(factory->EnumAdapters1(i, &adapter)); ++i) {
            DXGI_ADAPTER_DESC1 d{};
            if (SUCCEEDED(adapter->GetDesc1(&d))) {
                dxgi_adapter a;
                char name[4 * 128] = {};  // Description holds 128 UTF-16 units
                ::WideCharToMultiByte(CP_UTF8, 0, d.Description, -1, name,
                                      static_cast<int>(sizeof(name)) - 1, nullptr, nullptr);
                a.name = name;
                a.vendor = d.VendorId;
                a.device = d.DeviceId;
                a.dedicated_bytes = d.DedicatedVideoMemory;
                a.shared_bytes = d.SharedSystemMemory;
                a.software = (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
                out.push_back(std::move(a));
            }
            adapter->Release();
        }
        factory->Release();
    }
    ::FreeLibrary(lib);
    return out;
}

#endif  // _WIN32

// ---------------------------------------------------------------------------
// NVIDIA, through the CUDA driver API loaded at runtime
// ---------------------------------------------------------------------------
// What the driver's clocks mean is decided outside the platform guard, so it is
// tested with recorded values on every platform (tests/accelerators.cpp).

/// The CUDA attributes that describe clocks and the memory bus. 0 = not reported.
struct cuda_clocks {
    double clock_khz = 0.0;
    double mem_clock_khz = 0.0;
    double bus_bits = 0.0;
    bool   integrated = false;   ///< the GPU is part of an SoC, such as a Jetson's
};

/// The highest clock the system allows a Jetson's GPU, in MHz. 0 = not found.
///
/// The power mode sets it, and CUDA does not know it. "gk20a" is the name of
/// NVIDIA's driver for the GPU in its SoCs, whatever the GPU's generation.
inline double tegra_gpu_limit_mhz(const std::string& root = "/sys/class/devfreq") {
    std::error_code ec;
    std::filesystem::directory_iterator it(root, ec);
    for (; !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::ifstream uevent(it->path() / "device" / "uevent");
        bool gpu = false;
        for (std::string line; !gpu && std::getline(uevent, line);) gpu = line == "DRIVER=gk20a";
        if (!gpu) continue;
        std::ifstream max_freq(it->path() / "max_freq");
        double hz = 0.0;
        if (max_freq >> hz && hz > 0.0) return hz / 1e6;
    }
    return 0.0;
}

/// Set the clock, and return the peak memory bandwidth in GB/s, 0 = unknown.
///
/// An integrated GPU's two CUDA clocks mislead. CLOCK_RATE is the chip's highest,
/// which the power mode may not allow. MEMORY_CLOCK_RATE is not the memory's: a
/// Jetson Orin Nano in its 25 W mode gives 918 MHz, the GPU's own limit. The
/// 29.4 GB/s calculated from it is less than the CPU alone writes (#71).
inline double apply_cuda_clocks(const cuda_clocks& c, double limit_mhz, accelerator& a) {
    a.clock_mhz = c.clock_khz / 1000.0;
    if (!c.integrated) {
        // The theoretical figure the hardware is specified at, not a measurement:
        // the same distinction the CPU peak model draws. The factor 2 is for DDR.
        if (c.mem_clock_khz <= 0.0 || c.bus_bits <= 0.0) return 0.0;
        return c.mem_clock_khz * 1e3 * 2.0 * c.bus_bits / 8.0 / 1e9;
    }
    if (limit_mhz > 0.0 && (a.clock_mhz <= 0.0 || limit_mhz < a.clock_mhz)) {
        if (a.clock_mhz > 0.0) {
            char note[96];
            std::snprintf(note, sizeof(note),
                          "the system limits the clock; the chip's highest is %.0f MHz",
                          a.clock_mhz);
            a.note = note;
        }
        a.clock_mhz = limit_mhz;
    }
    return 0.0;
}

#if defined(__linux__) || defined(_WIN32)

/// CUdevice_attribute values used below. Taken from the CUDA driver API's
/// documented enum, declared here rather than included so that no CUDA SDK is
/// needed to build. These values are ABI-stable across CUDA versions.
enum : int {
    kCuAttrMaxSharedPerBlock = 8,
    kCuAttrWarpSize = 10,
    kCuAttrClockRate = 13,          // kHz
    kCuAttrMultiprocessorCount = 16,
    kCuAttrIntegrated = 18,
    kCuAttrMemoryClockRate = 36,    // kHz
    kCuAttrGlobalMemoryBusWidth = 37,
    kCuAttrL2CacheSize = 38,
    kCuAttrComputeCapabilityMajor = 75,
    kCuAttrComputeCapabilityMinor = 76,
};

inline std::vector<accelerator> gpus_from_cuda() {
    std::vector<accelerator> out;

#if defined(__linux__)
    void* lib = ::dlopen("libcuda.so.1", RTLD_LAZY | RTLD_LOCAL);
    if (lib == nullptr) lib = ::dlopen("libcuda.so", RTLD_LAZY | RTLD_LOCAL);
    if (lib == nullptr) return out;
    auto sym = [lib](const char* n) { return ::dlsym(lib, n); };
    auto close = [lib] { ::dlclose(lib); };
#else
    HMODULE lib = ::LoadLibraryA("nvcuda.dll");
    if (lib == nullptr) return out;
    auto sym = [lib](const char* n) -> void* {
        return reinterpret_cast<void*>(::GetProcAddress(lib, n));
    };
    auto close = [lib] { ::FreeLibrary(lib); };
#endif

    using cuInit_t = int (*)(unsigned);
    using cuDeviceGetCount_t = int (*)(int*);
    using cuDeviceGet_t = int (*)(int*, int);
    using cuDeviceGetName_t = int (*)(char*, int, int);
    using cuDeviceGetAttribute_t = int (*)(int*, int, int);
    using cuDeviceTotalMem_t = int (*)(std::size_t*, int);

    auto cu_init = reinterpret_cast<cuInit_t>(sym("cuInit"));
    auto cu_count = reinterpret_cast<cuDeviceGetCount_t>(sym("cuDeviceGetCount"));
    auto cu_get = reinterpret_cast<cuDeviceGet_t>(sym("cuDeviceGet"));
    auto cu_name = reinterpret_cast<cuDeviceGetName_t>(sym("cuDeviceGetName"));
    auto cu_attr = reinterpret_cast<cuDeviceGetAttribute_t>(sym("cuDeviceGetAttribute"));
    // The _v2 suffix is the current ABI for this call; the unsuffixed symbol is
    // the pre-CUDA-3.2 32-bit version and would truncate memory sizes.
    auto cu_mem = reinterpret_cast<cuDeviceTotalMem_t>(sym("cuDeviceTotalMem_v2"));

    if (cu_init == nullptr || cu_count == nullptr || cu_get == nullptr ||
        cu_name == nullptr || cu_attr == nullptr) {
        close();
        return out;
    }
    // A driver present but no device, or a driver too old, both land here.
    if (cu_init(0) != 0) { close(); return out; }

    int n = 0;
    if (cu_count(&n) != 0 || n <= 0) { close(); return out; }

    for (int i = 0; i < n; ++i) {
        int dev = 0;
        if (cu_get(&dev, i) != 0) continue;

        accelerator a;
        a.kind = device_kind::gpu;
        a.vendor = "NVIDIA";
        a.source = "cuda";
        a.pci_vendor = 0x10de;

        char namebuf[256] = {};
        if (cu_name(namebuf, sizeof(namebuf) - 1, dev) == 0) a.name = namebuf;
        if (a.name.empty()) a.name = "NVIDIA GPU";

        auto attr = [&](int which) {
            int v = 0;
            return cu_attr(&v, which, dev) == 0 ? v : 0;
        };

        accel_compute c;
        c.kind = "SM";
        c.count = static_cast<unsigned>(attr(kCuAttrMultiprocessorCount));
        a.compute.push_back(c);

        cuda_clocks clocks;
        clocks.clock_khz = attr(kCuAttrClockRate);
        clocks.mem_clock_khz = attr(kCuAttrMemoryClockRate);
        clocks.bus_bits = attr(kCuAttrGlobalMemoryBusWidth);
        clocks.integrated = attr(kCuAttrIntegrated) != 0;
        const double peak_bw = apply_cuda_clocks(
            clocks, clocks.integrated ? tegra_gpu_limit_mhz() : 0.0, a);

        const int major = attr(kCuAttrComputeCapabilityMajor);
        const int minor = attr(kCuAttrComputeCapabilityMinor);
        if (major > 0) a.capability = "sm_" + std::to_string(major) + std::to_string(minor);

        if (cu_mem != nullptr) {
            std::size_t bytes = 0;
            if (cu_mem(&bytes, dev) == 0) a.total_memory_bytes = bytes;
        }

        accel_memory_level dram;
        dram.name = "device memory";
        dram.bytes = a.total_memory_bytes;
        dram.instances = 1;
        dram.bandwidth_gbs = peak_bw;
        a.memory.push_back(dram);

        if (const int l2 = attr(kCuAttrL2CacheSize); l2 > 0) {
            accel_memory_level lvl;
            lvl.name = "L2";
            lvl.bytes = static_cast<std::size_t>(l2);
            lvl.instances = 1;
            a.memory.push_back(lvl);
        }
        if (const int smem = attr(kCuAttrMaxSharedPerBlock); smem > 0) {
            accel_memory_level lvl;
            lvl.name = "shared/block";
            lvl.bytes = static_cast<std::size_t>(smem);
            lvl.instances = c.count;
            a.memory.push_back(lvl);
        }
        out.push_back(std::move(a));
    }

    close();
    return out;
}

#else  // no CUDA path on this platform

inline std::vector<accelerator> gpus_from_cuda() { return {}; }

#endif

// ---------------------------------------------------------------------------
// KPU, from a kpu-sim system configuration
// ---------------------------------------------------------------------------

/// Sum an array of {capacity_kb|capacity_mb} entries into a level.
inline accel_memory_level level_from_array(const json::value& arr, const char* name,
                                           const char* kb_key, const char* mb_key) {
    accel_memory_level lvl;
    lvl.name = name;
    for (const json::value& e : arr.items()) {
        ++lvl.instances;
        if (kb_key != nullptr && !e[kb_key].is_null()) {
            lvl.bytes += e[kb_key].size_bytes_from_kb();
        } else if (mb_key != nullptr && !e[mb_key].is_null()) {
            lvl.bytes += e[mb_key].size_bytes_from_mb();
        }
        // Bandwidth and latency, where the config states them, are per instance
        // and identical across instances in every shipped config; taking the
        // first is right until one of them is heterogeneous, at which point this
        // needs per-instance records rather than a sum.
        if (lvl.bandwidth_gbs == 0.0) lvl.bandwidth_gbs = e["bandwidth_gbps"].number();
        if (lvl.latency_ns == 0.0) lvl.latency_ns = e["latency_ns"].number();
    }
    return lvl;
}

/// Parse a kpu-sim system configuration into accelerators.
///
/// Reads the shape kpu-sim documents in configs/schema.md: accelerators[] with
/// kpu_config.memory.{banks,l3_tiles,l2_banks,scratchpads} and
/// compute_fabric.tiles[]. Unknown fields are ignored, so a newer config does
/// not break an older reader.
inline std::vector<accelerator> kpus_from_config(const std::string& path,
                                                 std::string* error = nullptr) {
    std::vector<accelerator> out;

    std::ifstream in(path);
    if (!in) {
        if (error != nullptr) *error = "cannot open " + path;
        return out;
    }
    std::ostringstream ss;
    ss << in.rdbuf();

    const json::parse_result pr = json::parse(ss.str());
    if (!pr.ok) {
        if (error != nullptr) {
            *error = path + ": " + pr.error + " at byte " + std::to_string(pr.offset);
        }
        return out;
    }

    const std::string system_name = pr.root["system"]["name"].str("KPU system");

    for (const json::value& acc : pr.root["accelerators"].items()) {
        if (acc["type"].str() != "KPU") continue;

        accelerator a;
        a.kind = device_kind::kpu;
        a.vendor = "Stillwater";
        a.source = "kpu-config";
        a.name = system_name + " / " + acc["id"].str("kpu");
        a.note = acc["description"].str();

        const json::value& mem = acc["kpu_config"]["memory"];
        if (!mem["banks"].is_null()) {
            accel_memory_level banks =
                level_from_array(mem["banks"], "memory bank", nullptr, "capacity_mb");
            banks.name = mem["type"].str("memory") + " bank";
            a.total_memory_bytes = banks.bytes;
            a.memory.push_back(std::move(banks));
        }
        if (!mem["l3_tiles"].is_null()) {
            a.memory.push_back(
                level_from_array(mem["l3_tiles"], "L3 tile", "capacity_kb", nullptr));
        }
        if (!mem["l2_banks"].is_null()) {
            a.memory.push_back(
                level_from_array(mem["l2_banks"], "L2 bank", "capacity_kb", nullptr));
        }
        if (!mem["scratchpads"].is_null()) {
            a.memory.push_back(
                level_from_array(mem["scratchpads"], "scratchpad", "capacity_kb", nullptr));
        }

        for (const json::value& tile : acc["kpu_config"]["compute_fabric"]["tiles"].items()) {
            accel_compute c;
            c.kind = tile["type"].str("tile");
            c.count = 1;
            c.rows = static_cast<unsigned>(tile["systolic_rows"].number());
            c.cols = static_cast<unsigned>(tile["systolic_cols"].number());
            c.datatype = tile["datatype"].str();

            // Collapse identical tiles: a fabric of sixteen 16x16 systolic tiles
            // should read as that, not as sixteen entries.
            bool merged = false;
            for (accel_compute& e : a.compute) {
                if (e.kind == c.kind && e.rows == c.rows && e.cols == c.cols &&
                    e.datatype == c.datatype) {
                    ++e.count;
                    merged = true;
                    break;
                }
            }
            if (!merged) a.compute.push_back(std::move(c));
        }
        out.push_back(std::move(a));
    }

    if (out.empty() && error != nullptr) {
        *error = path + ": parsed, but it declares no KPU accelerator";
    }
    return out;
}

}  // namespace detect

/// Where detect_accelerators() looks for GPUs here. An empty result means "not
/// found in these places", so a report has to name them.
inline const char* gpu_sources_searched() {
#if defined(__linux__)
    return "DRM (/sys/class/drm), the CUDA driver and the device tree (Qualcomm)";
#elif defined(_WIN32)
    return "DXGI and the CUDA driver";
#else
    return "";
#endif
}

/// The same for NPUs.
inline const char* npu_sources_searched() {
#if defined(__linux__)
    return "the device tree (Qualcomm only)";
#else
    return "";
#endif
}

/// Detect every accelerator this machine exposes.
///
/// `kpu_config` is a path to a kpu-sim system configuration; empty means no KPU
/// is described, which is the normal case. PPE_KPU_CONFIG is honoured so a
/// machine with a standing simulator configuration does not need the flag.
inline std::vector<accelerator> detect_accelerators(const std::string& kpu_config = {}) {
    std::vector<accelerator> out;

    // The vendor runtime first: when both find the same device, the runtime's
    // record is the informative one and the PCI entry would be a duplicate.
    std::vector<accelerator> cuda = detect::gpus_from_cuda();
    const bool have_nvidia_runtime = !cuda.empty();
    for (accelerator& a : cuda) out.push_back(std::move(a));

#if defined(__linux__)
    for (accelerator& a : detect::gpus_from_drm()) {
        if (have_nvidia_runtime && a.pci_vendor == 0x10de) continue;
        out.push_back(std::move(a));
    }
    for (accelerator& a : detect::accelerators_from_qcom()) out.push_back(std::move(a));
#elif defined(_WIN32)
    for (accelerator& a : detect::gpus_from_dxgi_adapters(detect::read_dxgi_adapters())) {
        if (have_nvidia_runtime && a.pci_vendor == 0x10de) continue;
        out.push_back(std::move(a));
    }
#else
    (void)have_nvidia_runtime;
#endif

    std::string path = kpu_config;
    if (path.empty()) {
        if (const char* env = std::getenv("PPE_KPU_CONFIG"); env != nullptr) path = env;
    }
    if (!path.empty()) {
        std::string err;
        for (accelerator& a : detect::kpus_from_config(path, &err)) {
            out.push_back(std::move(a));
        }
        if (!err.empty()) {
            accelerator a;
            a.kind = device_kind::kpu;
            a.source = "kpu-config";
            a.name = "KPU (configuration unreadable)";
            a.note = err;
            out.push_back(std::move(a));
        }
    }
    return out;
}

}  // namespace ppe

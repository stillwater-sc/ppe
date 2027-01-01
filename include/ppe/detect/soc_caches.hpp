// soc_caches.hpp -- cache sizes of chips whose firmware does not state them.
//
// On Arm, Linux learns cache sizes from the device tree or from ACPI. Some
// device trees name every cache and who shares it, and leave the size out. sysfs
// then has the levels without a `size` file, and there is nothing else to ask:
// the size registers cannot be read from user space, and Arm sells each core
// with a choice of sizes, so the core type does not imply them either.
//
// This table is the last resort for chips that are in use here. It is consulted
// only for a size that sysfs leaves out, and a result that used it says so
// (device_attributes::source is "sysfs+table"). A chip that is not listed stays
// at "not detected".
//
// An entry needs a published size, or a measured one that says so.
#pragma once

#include <cstddef>
#include <string>

namespace ppe::detect {

/// Cache size for a core of Arm part number `part` (MIDR bits 15:4) in a machine
/// whose device tree lists `soc` as compatible. 0 = not in the table.
inline std::size_t soc_cache_bytes(const std::string& soc, unsigned part, int level) {
    constexpr std::size_t KiB = 1024;
    constexpr unsigned cortex_a78c = 0xd4b, cortex_a55 = 0xd05;

    // Qualcomm QCS8275 / IQ-8275 (Arduino VENTUNO Q, Qualcomm's IQ-8275 EVK).
    // L2 and L3: https://docs.qualcomm.com/doc/80-73475-1/topic/device-description.html
    // (December 2026). Its "1 MB per cluster for Prime and Gold" is 2 MiB here:
    // the kernel has all four A78C share one L3, and a latency sweep on one of
    // them stays level up to 2 MiB. L1 is not published. Measured: on both kinds
    // of core the latency rises between 32 and 40 KiB.
    if (soc == "qcom,qcs8300" || soc == "qcom,qcs8275") {
        if (part == cortex_a78c) {
            if (level == 1) return 32 * KiB;
            if (level == 2) return 256 * KiB;
            if (level == 3) return 2048 * KiB;
        }
        if (part == cortex_a55) {
            if (level == 1) return 32 * KiB;
            if (level == 2) return 64 * KiB;
            if (level == 3) return 512 * KiB;
        }
    }
    return 0;
}

}  // namespace ppe::detect

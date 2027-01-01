// test_isa -- when a binary is called too narrow for the machine (#60).
//
// Fixed tables, plus one check that the compiler's macros were read correctly.

#include <ppe/detect/isa.hpp>
#include <ppe/platform.hpp>

#include <cstdio>
#include <string>

namespace {

int failures = 0;

void expect_true(const char* what, bool ok) {
    if (!ok) ++failures;
    std::printf("  %-62s %s\n", what, ok ? "ok" : "FAIL");
}

ppe::isa_capabilities machine(unsigned bits, bool fma) {
    ppe::isa_capabilities c;
    c.vector_bits = bits;
    c.fma = fma;
    return c;
}

}  // namespace

int main() {
    using ppe::build_below_peak;
    using ppe::build_vectors_narrower;
    const ppe::build_target sse2{128, false}, avx2{256, false}, avx2_fma{256, true},
        avx512{512, true}, neon{128, true}, unknown{};

    std::printf("the binary against the machine:\n");
    const ppe::isa_capabilities alder_lake = machine(256, true);
    expect_true("AVX2+FMA binary on AVX2+FMA: no warning",
                !build_vectors_narrower(alder_lake, avx2_fma) &&
                    !build_below_peak(alder_lake, avx2_fma));
    expect_true("baseline binary on AVX2+FMA: narrower",
                build_vectors_narrower(alder_lake, sse2) && build_below_peak(alder_lake, sse2));
    expect_true("AVX2 binary without FMA: full loads, not full arithmetic",
                !build_vectors_narrower(alder_lake, avx2) && build_below_peak(alder_lake, avx2));
    expect_true("AVX2 binary on AVX-512: narrower",
                build_vectors_narrower(machine(512, true), avx2_fma));
    expect_true("AVX-512 binary on AVX-512: no warning",
                !build_below_peak(machine(512, true), avx512));
    ppe::isa_capabilities sve = machine(128, false);
    sve.neon = sve.sve = true;
    sve.name = "AArch64 NEON+SVE";
    expect_true("NEON binary where SVE exists but its width is unknown: no warning",
                !build_below_peak(sve, neon));
    expect_true("nothing known about the build: no claim",
                !build_vectors_narrower(alder_lake, unknown) &&
                    !build_below_peak(alder_lake, unknown));
    expect_true("nothing detected about the machine: no claim",
                !build_below_peak(machine(0, false), sse2));

    std::printf("\nthis binary:\n");
    const ppe::build_target b = ppe::build_isa_target();
    std::printf("  %s: %u-bit vectors, %s\n", ppe::build_isa(), b.vector_bits,
                b.fma ? "FMA" : "no FMA");
    const std::string name = ppe::build_isa();
    expect_true("the width agrees with build_isa()",
                (name == "x86-64 AVX-512" && b.vector_bits == 512) ||
                    ((name == "x86-64 AVX2" || name == "x86-64 AVX") && b.vector_bits == 256) ||
                    ((name == "x86-64 SSE2" || name.rfind("AArch64", 0) == 0) &&
                     b.vector_bits == 128) ||
                    (name == "unknown" && b.vector_bits == 0));

    std::printf("\n%s\n", failures == 0 ? "PASS" : "FAILED");
    return failures == 0 ? 0 : 1;
}

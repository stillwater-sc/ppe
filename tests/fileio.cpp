// fileio.cpp -- a file opened with the cache bypassed is not read from memory.
//
// On macOS, F_NOCACHE alone left the pages of a file that had just been written in
// memory, and app_storage_hierarchy reported memory speed as the SSD's. The test asks the
// system which pages are in memory, and times nothing.
#include <ppe/cli.hpp>
#include <ppe/detect/fileio.hpp>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>
#include <vector>

namespace {

int failures = 0;

void expect_true(const char* what, bool ok) {
    std::printf("  %-62s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) ++failures;
}

}  // namespace

int main(int argc, char** argv) {
    if (ppe::wants_help(argc, argv)) {
        std::printf("usage: %s\n\nChecks reads that bypass the system's file cache.\n", argv[0]);
        return 0;
    }
    constexpr std::size_t kBytes = 8u << 20;
    constexpr std::size_t kBlock = 1u << 16;
    std::vector<char> data(kBytes);
    for (std::size_t i = 0; i < kBytes; ++i) data[i] = static_cast<char>((i * 31 + i / 4096) & 0xff);

    std::error_code ec;
    // A directory of its own, so that runs from two build directories do not share a file.
    std::random_device seed;
    std::filesystem::path dir;
    bool created = false;
    for (int i = 0; i < 16 && !created; ++i) {
        dir = std::filesystem::temp_directory_path(ec) / ("ppe_test_fileio_" + std::to_string(seed()));
        created = std::filesystem::create_directory(dir, ec);
    }
    expect_true("create a directory for the test", created);
    if (!created) return 1;
    const std::filesystem::path path = dir / "probe.bin";
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(data.data(), static_cast<std::streamsize>(kBytes));
        expect_true("write the test file", static_cast<bool>(out));
    }
    expect_true("write it out to the device", ppe::sync_file(path.string()));

    ppe::file_handle f = ppe::open_for_read(path.string(), true);
    expect_true("open it", f.valid());
    std::printf("  mode: %s%s%s\n", f.mode.c_str(), f.note.empty() ? "" : ", ", f.note.c_str());
    expect_true("either the cache is bypassed or a note says why not",
                f.direct_io == f.note.empty());
    const double cached = ppe::cached_share(f, false);
#if defined(__APPLE__)
    expect_true("the system says how much of the file is in memory", cached >= 0.0);
#endif
    if (cached >= 0.0) {
        std::printf("  share of the file in memory: %.3f\n", cached);
        expect_true("the system dropped the file from memory", cached <= 0.01);
        expect_true("and the cache is reported as bypassed", f.direct_io);
    }

    void* buf = ppe::aligned_alloc_bytes(kBlock);
    bool same = buf != nullptr;
    for (std::size_t off = 0; same && off < kBytes; off += kBlock) {
        same = ppe::read_at(f, buf, kBlock, off) == static_cast<std::ptrdiff_t>(kBlock) &&
               std::memcmp(buf, data.data() + off, kBlock) == 0;
    }
    expect_true("the contents are intact", same);
    if (buf != nullptr) ppe::aligned_free_bytes(buf);
    ppe::close_file(f);
    std::filesystem::remove(path, ec);
    std::filesystem::remove(dir, ec);

    std::printf(failures == 0 ? "\nPASS\n" : "\n%d FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}

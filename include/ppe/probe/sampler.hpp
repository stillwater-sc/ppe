// sampler.hpp -- a sampling profiler built on perf_event.
//
// The counter backend answers "how many cycles"; this answers "where did they
// go". perf_event delivers a sample every N cycles containing the instruction
// pointer and the call stack that led to it.
//
// WHY STACKS. A flat profile names the hot function and not who called it. A leaf
// that every probe shares (time_median) takes 97% of the samples, and the caller,
// which is what a reader wants, is invisible. So a site has SELF samples (it was
// running) and TOTAL samples (it was anywhere on the stack).
//
// WHY SAMPLING RATHER THAN INSTRUMENTATION. ppe/trace.hpp already records spans
// a programmer chose to mark, at ~32 ns each. That answers questions about code
// someone suspected. Sampling answers questions about code nobody thought to
// mark, at a cost set by the sample rate rather than by how much was
// instrumented -- and it sees the leaf functions, the library calls, and the
// compiler's own choices, which no amount of hand-placed spans will.
//
// FOUR THINGS THIS GETS WRONG IF DONE CARELESSLY:
//
//   THE RING BUFFER WRAPS. The kernel writes records into a circular buffer and
//   a record can straddle the end. Reading it as a flat array yields a record
//   whose second half is the buffer's beginning -- a plausible instruction
//   pointer from nowhere. Every read here is masked and reassembled.
//
//   LOST RECORDS ARE SILENT. When the buffer fills, the kernel drops samples
//   and reports the count in a PERF_RECORD_LOST record. A profile that ignores
//   those is a profile with invisible holes weighted toward whatever was
//   hottest -- exactly the region a reader is looking at. And that record is
//   written only when a LATER sample fits, so a buffer that fills and stays full
//   reports nothing. The event's own lost count is read where the kernel has it
//   (6.0 and later); elsewhere a full buffer is reported as such. Call drain()
//   between pieces of work to keep it from filling.
//
//   A STACK CAN STOP SHORT AND LOOK COMPLETE. The kernel follows frame pointers,
//   which optimized builds leave out, and it sees user frames only. Build the
//   profiled target with ppe_enable_call_stacks() (cmake/compiler_helpers.cmake).
//   GCC on x86 still gives a leaf function no frame (GCC bug 97902), which hides
//   its direct caller: the one frame a shared leaf is profiled to find. That
//   caller is recovered from the top of the stack, see missing_caller(). Library
//   code built without frame pointers can still hide its own.
//   The result counts the stacks that reach main(), so a cut one is visible.
//
//   ATTRIBUTION IS NOT SYMBOLIZATION. An address means nothing without the
//   module it came from, and a module plus offset is not a function name.
//   dladdr resolves only DYNAMIC symbols, so the first version of this
//   symbolized 0% of a normal executable's samples and merged them all into one
//   4 KiB page -- two functions with a deliberate 4:1 work ratio appeared as a
//   single line. Symbols now come from the module's ELF .symtab
//   (ppe/probe/elf_symbols.hpp), with dladdr as a fallback and module+offset
//   below that. The report states what fraction it actually named.
//
// Sampling needs the same perf_event permissions as counting; see
// ppe/probe/counters.hpp for the paranoid levels.
#pragma once

#include <ppe/probe/counters.hpp>
#include <ppe/probe/elf_symbols.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <vector>

#if defined(__linux__)
#  include <cxxabi.h>
#  include <dlfcn.h>
#  include <fcntl.h>
#  include <sys/mman.h>
#  include <unistd.h>
#endif

namespace ppe::probe {

/// One resolved sample location. Sites are told apart by name, as in the folded
/// format, so two functions with the same full name (each in its own file's
/// anonymous namespace, say) share one.
struct profile_site {
    std::string symbol;      ///< demangled function name, or "" when unresolved
    std::string module;      ///< the mapped file the address fell in
    std::uint64_t offset = 0;  ///< offset within that module
    std::uint64_t samples = 0;  ///< self: samples taken while it was running
    std::uint64_t total = 0;    ///< samples with it anywhere on the stack

    /// The symbol, or module+0xoffset when there is none.
    std::string name() const {
        if (!symbol.empty()) return symbol;
        char hex[32];
        std::snprintf(hex, sizeof(hex), "+0x%llx",
                      static_cast<unsigned long long>(offset));
        return (module.empty() ? std::string("[unknown]") : module) + hex;
    }
};

/// One distinct call stack.
struct profile_stack {
    std::vector<std::string> frames;  ///< outermost caller first, leaf last
    std::uint64_t samples = 0;
};

struct profile_result {
    bool ok = false;
    std::string note;

    std::uint64_t samples_collected = 0;
    std::uint64_t samples_lost = 0;      ///< dropped by the kernel, buffer full
    std::uint64_t records_seen = 0;

    /// The buffer was found full on a kernel that cannot say how many samples
    /// that cost. samples_lost is then a lower bound.
    bool loss_unknown = false;

    /// Samples whose stack reaches main(). The rest stop short, so their callers
    /// are missing -- or were taken on a thread main() did not call into.
    std::uint64_t samples_reaching_main = 0;
    /// Samples whose stack is as deep as the kernel records, so probably cut.
    std::uint64_t samples_at_depth_limit = 0;

    /// True when the thread crossed core types while sampling. The event stays
    /// bound to the PMU it was opened on, so sampling STOPS on the other kind --
    /// silently, with no lost-record to show for it. Measured on a hybrid part:
    /// runs that migrated collected ~30 samples where pinned runs collected
    /// ~670, and the shortfall landed entirely on the colder function, which
    /// simply vanished from the profile.
    bool migrated_across_pmus = false;
    std::string migration_note;

    /// Sites ordered by self samples, then total. Includes callers that were
    /// never running themselves (samples == 0).
    std::vector<profile_site> sites;

    /// Distinct stacks, most sampled first.
    std::vector<profile_stack> stacks;

    /// Fraction of samples that resolved to a symbol NAME rather than only a
    /// module and offset. Reported because a profile that resolved nothing looks
    /// identical to one with no hot spots.
    double symbolized_fraction = 0.0;
};

/// The stacks as "outer;inner;leaf count" lines, which speedscope and
/// flamegraph.pl both read.
inline std::string folded_stacks(const profile_result& p) {
    std::string out;
    for (const profile_stack& s : p.stacks) {
        for (std::size_t i = 0; i < s.frames.size(); ++i) {
            if (i > 0) out += ';';
            for (const char ch : s.frames[i]) {
                // Both are syntax in this format.
                out += ch == ';' ? ':' : (ch == '\n' ? ' ' : ch);
            }
        }
        out += ' ' + std::to_string(s.samples) + '\n';
    }
    return out;
}

namespace detail {

inline std::string demangled(const std::string& name) {
#if defined(__linux__)
    int status = 0;
    char* d = abi::__cxa_demangle(name.c_str(), nullptr, nullptr, &status);
    std::string out = (status == 0 && d != nullptr) ? std::string(d) : name;
    std::free(d);
    return out;
#else
    return name;
#endif
}

/// Turn one PERF_SAMPLE_CALLCHAIN payload into a stack, leaf first.
///
/// The chain holds context markers (values in the top 4095, "user frames follow")
/// between the addresses. Its first address is the leaf again, and `ip` replaces
/// it: that one is corrected for skid where the hardware can.
inline std::vector<std::uint64_t> stack_from_chain(std::uint64_t ip,
                                                   const std::vector<std::uint64_t>& chain) {
    constexpr std::uint64_t first_marker = static_cast<std::uint64_t>(-4095);
    std::vector<std::uint64_t> out{ip};
    bool leaf = true;
    for (const std::uint64_t a : chain) {
        if (a >= first_marker) continue;
        if (leaf) {
            leaf = false;
            continue;
        }
        if (a != 0) out.push_back(a);
    }
    return out;
}

/// Which word from the top of the stack holds the return address of an x86-64
/// function that has not set up its frame yet, or never does: 0 or 1. -1 when it
/// has one, because the frame-pointer walk is then right.
///
/// `code` is the function from its first byte and `at` the offset reached.
inline int own_return_slot(const unsigned char* code, std::size_t size, std::size_t at) {
    constexpr unsigned char endbr64[4] = {0xF3, 0x0F, 0x1E, 0xFA};
    const std::size_t first =
        size >= 4 && std::memcmp(code, endbr64, sizeof(endbr64)) == 0 ? 4 : 0;
    // The move counts only after a push, so that its bytes inside some other
    // instruction's operand do not pass for a frame. This is not a decoder: a
    // false match costs one caller and never invents one.
    bool pushed = false;
    for (std::size_t i = first; i + 3 <= size && i + 3 <= at; ++i) {
        pushed = pushed || code[i] == 0x55;  // push %rbp
        const bool frame_set = pushed && code[i] == 0x48 &&  // mov %rsp,%rbp, both encodings
                               ((code[i + 1] == 0x89 && code[i + 2] == 0xE5) ||
                                (code[i + 1] == 0x8B && code[i + 2] == 0xEC));
        if (frame_set) return -1;
    }
    const bool only_pushed = first < size && code[first] == 0x55 && at == first + 1;
    return only_pushed ? 1 : 0;
}

/// One line of /proc/self/maps: an address range and the file behind it.
struct mapping {
    std::uint64_t begin = 0;
    std::uint64_t end = 0;
    std::uint64_t file_offset = 0;
    std::string path;
    std::string file_id;  ///< device and inode: a rebuilt library keeps its path

    bool operator==(const mapping&) const = default;
};

inline std::vector<mapping> read_self_maps() {
    std::vector<mapping> out;
#if defined(__linux__)
    std::ifstream in("/proc/self/maps");
    std::string line;
    while (std::getline(in, line)) {
        // "7f0a1c000000-7f0a1c021000 r-xp 00001000 08:02 1234 /usr/lib/libc.so.6"
        mapping m;
        char perms[8] = {};
        char device[24] = {};
        char inode[24] = {};
        char path[1024] = {};
        const int n = std::sscanf(line.c_str(),
                                  "%lx-%lx %7s %lx %23s %23s %1023[^\n]",
                                  &m.begin, &m.end, perms, &m.file_offset, device, inode,
                                  path);
        if (n < 4) continue;
        // Executable mappings only: a sample's instruction pointer cannot be in
        // a data mapping, and including them would let an address match the
        // wrong region.
        if (std::strchr(perms, 'x') == nullptr) continue;
        m.file_id = std::string(device) + ' ' + inode;
        m.path = path;
        // Trim the leading spaces sscanf leaves before the path.
        const std::size_t first = m.path.find_first_not_of(' ');
        m.path = (first == std::string::npos) ? std::string{} : m.path.substr(first);
        out.push_back(std::move(m));
    }
#endif
    return out;
}

inline const mapping* find_mapping(const std::vector<mapping>& maps, std::uint64_t ip) {
    for (const mapping& m : maps) {
        if (ip >= m.begin && ip < m.end) return &m;
    }
    return nullptr;
}

}  // namespace detail

/// Samples the instruction pointer and call stack of the calling thread.
class sampler {
public:
    /// `frequency_hz` samples per second. The kernel adjusts the cycle period to
    /// hit it, so the rate holds across frequency changes.
    ///
    /// `buffer_bytes`, a power of two, is the most to ask for. A sample with its
    /// stack is 100-200 bytes, so 2 MiB holds several seconds at 2 kHz.
    explicit sampler(unsigned frequency_hz = 1000, std::size_t buffer_bytes = 2u << 20) {
        data_size_ = buffer_bytes;
        open_sampler(frequency_hz);
    }
    ~sampler() { close_sampler(); }

    sampler(const sampler&) = delete;
    sampler& operator=(const sampler&) = delete;

    bool ok() const { return fd_ >= 0; }
    const std::string& note() const { return note_; }

    void start() {
#if defined(__linux__)
        if (fd_ < 0) return;
        start_cpu_ = ::sched_getcpu();
        ::ioctl(fd_, PERF_EVENT_IOC_RESET, 0);
        running_ = true;
        ::ioctl(fd_, PERF_EVENT_IOC_ENABLE, 0);
#endif
    }

    void stop() {
        running_ = false;
#if defined(__linux__)
        if (fd_ >= 0) ::ioctl(fd_, PERF_EVENT_IOC_DISABLE, 0);
#endif
    }

    /// Move what the kernel has recorded so far out of the buffer, to make room.
    /// Call it between pieces of a long run, outside anything that is timed.
    void drain() {
#if defined(__linux__)
        if (fd_ < 0 || ring_ == nullptr) return;
        // Paused, or the profile would include the draining itself.
        if (running_) ::ioctl(fd_, PERF_EVENT_IOC_DISABLE, 0);
        drain_ring();
        if (running_) ::ioctl(fd_, PERF_EVENT_IOC_ENABLE, 0);
#endif
    }

    /// Drain the buffer and resolve everything sampled since the last collect().
    profile_result collect() {
        profile_result r;
#if !defined(__linux__)
        r.note = note_.empty() ? "sampling needs perf_event, which is Linux-only"
                               : note_;
        return r;
#else
        if (fd_ < 0 || ring_ == nullptr) {
            r.note = note_;
            return r;
        }

        drain_ring();
        r = pending_;
        const std::map<std::vector<std::uint64_t>, std::uint64_t> stacks =
            std::move(raw_stacks_);
        pending_ = profile_result{};
        raw_stacks_.clear();

        // Without it, what the buffer's own records said stands.
        if (std::uint64_t lost = 0; read_lost_count(lost)) {
            r.samples_lost = lost - lost_base_;
            lost_base_ = lost;
            r.loss_unknown = false;
        }

        resolve(stacks, r);

        // A profile that silently stopped collecting is worse than no profile:
        // the samples it did get are real, so it looks like a thin but valid
        // answer rather than a truncated one.
        const int end_cpu = ::sched_getcpu();
        if (start_cpu_ >= 0 && end_cpu >= 0 && start_cpu_ != end_cpu) {
            std::string a, b;
            const int dom_a = cycle_counter::hybrid_pmu_type(start_cpu_, a);
            const int dom_b = cycle_counter::hybrid_pmu_type(end_cpu, b);
            if (dom_a != dom_b) {
                r.migrated_across_pmus = true;
                r.migration_note =
                    "the thread moved from cpu " + std::to_string(start_cpu_) + " (" + a +
                    ") to cpu " + std::to_string(end_cpu) + " (" + b +
                    ") while sampling; the event stays bound to the PMU it was opened "
                    "on, so sampling stopped and this profile is truncated -- pin with "
                    "taskset";
            }
        }

        r.ok = true;
        return r;
#endif
    }

private:
    int fd_ = -1;
    void* ring_ = nullptr;
    std::size_t page_size_ = 4096;
    std::size_t data_size_ = 0;
    int start_cpu_ = -1;
    bool running_ = false;
    std::string note_;
    bool counts_lost_ = false;       ///< the kernel reports the event's lost samples
    std::uint64_t lost_base_ = 0;
    std::size_t max_depth_ = 0;      ///< most frames the kernel records per sample
    profile_result pending_;         ///< counts drained and not yet collected
    std::map<std::vector<std::uint64_t>, std::uint64_t> raw_stacks_;  ///< leaf first

#if defined(__linux__)
    /// Names addresses, reading each module's symbol table once: parsing an ELF
    /// per sample would dominate the collection this is meant to report on.
    class resolver {
    public:
        resolver() = default;
        resolver(const resolver&) = delete;
        resolver& operator=(const resolver&) = delete;
        ~resolver() {
            if (memory_ >= 0) ::close(memory_);
        }

        /// Call before each batch of addresses. Libraries come and go, and an
        /// address can then belong to another one.
        void refresh_maps() {
            std::vector<detail::mapping> now = detail::read_self_maps();
            if (now == maps_) return;
            maps_ = std::move(now);
            tables_.clear();
            sites_.clear();
            starts_.clear();
            slots_.clear();
            targets_.clear();
        }

        /// The return address the frame-pointer walk skipped, or 0.
        ///
        /// Until a function has pushed its frame, and always in a GCC leaf, the
        /// walk starts at the CALLER's frame and yields the caller's caller. The
        /// missing address is in the one stack slot own_return_slot() names. It is
        /// accepted only when the instruction before it is a direct call to the
        /// start of the function being sampled. Calls through a pointer or into
        /// another library cannot be checked this way and are left alone.
        std::uint64_t missing_caller(const std::vector<std::uint64_t>& stack,
                                     const std::uint64_t* words, std::size_t count) {
            const std::uint64_t ip = stack[0];
            const std::uint64_t start = function_start(ip);
            if (start == 0) return 0;
            auto it = slots_.find(ip);
            if (it == slots_.end()) {
                unsigned char code[64];
                const std::size_t n = read_code(start, code, sizeof(code));
                it = slots_.emplace(ip, n == 0 ? -1
                                               : detail::own_return_slot(
                                                     code, n, static_cast<std::size_t>(
                                                                  ip - start))).first;
            }
            if (it->second < 0 || static_cast<std::size_t>(it->second) >= count) return 0;
            const std::uint64_t ret = words[it->second];
            if (stack.size() > 1 && stack[1] == ret) return 0;  // not skipped
            return call_target(ret) == start ? ret : 0;
        }

        const profile_site& at(std::uint64_t ip) {
            const auto known = sites_.find(ip);
            if (known != sites_.end()) return known->second;

            profile_site s;
            if (const detail::mapping* m = detail::find_mapping(maps_, ip); m != nullptr) {
                s.module = m->path;
                s.offset = ip - m->begin + m->file_offset;
                if (!m->path.empty() && m->path[0] == '/') {
                    auto it = tables_.find(m->path);
                    if (it == tables_.end()) {
                        it = tables_.emplace(m->path,
                                             detail::read_elf_symbols(m->path)).first;
                    }
                    if (it->second.ok) {
                        const std::uint64_t vaddr =
                            it->second.to_file_vaddr(ip, m->begin, m->file_offset);
                        if (const elf_symbol* sym = it->second.find(vaddr);
                            sym != nullptr) {
                            s.symbol = sym->name;
                            starts_[ip] = ip - (vaddr - sym->value);
                        }
                    }
                }
            }
            // dladdr as a fallback: it sees dynamic symbols the ELF read may
            // have missed for a module whose file is no longer on disk.
            if (s.symbol.empty()) {
                Dl_info info;
                if (::dladdr(reinterpret_cast<void*>(ip), &info) != 0 &&
                    info.dli_sname != nullptr) {
                    s.symbol = info.dli_sname;
                }
            }
            s.symbol = detail::demangled(s.symbol);
            return sites_.emplace(ip, std::move(s)).first->second;
        }

    private:
        std::uint64_t function_start(std::uint64_t ip) {
            at(ip);
            const auto it = starts_.find(ip);
            return it != starts_.end() ? it->second : 0;
        }

        /// Copy code, returning how many bytes could be read. Through the kernel
        /// and not a pointer: another thread may unload the library meanwhile, and
        /// that must be a short read rather than a crash.
        std::size_t read_code(std::uint64_t address, void* out, std::size_t bytes) {
            if (memory_ < 0) memory_ = ::open("/proc/self/mem", O_RDONLY | O_CLOEXEC);
            if (memory_ < 0) return 0;
            const ssize_t n = ::pread(memory_, out, bytes, static_cast<off_t>(address));
            return n > 0 ? static_cast<std::size_t>(n) : 0;
        }

        /// Where the 5-byte direct call that ends at `ret` goes, or 0.
        std::uint64_t call_target(std::uint64_t ret) {
            const auto known = targets_.find(ret);
            if (known != targets_.end()) return known->second;
            const detail::mapping* m = detail::find_mapping(maps_, ret);
            if (m == nullptr || ret - m->begin < 5) return 0;
            unsigned char code[5];
            std::uint64_t target = 0;
            if (read_code(ret - 5, code, sizeof(code)) == sizeof(code) && code[0] == 0xE8) {
                std::int32_t distance = 0;
                std::memcpy(&distance, code + 1, sizeof(distance));
                target = ret + static_cast<std::uint64_t>(
                                   static_cast<std::int64_t>(distance));
            }
            targets_.emplace(ret, target);
            return target;
        }

        int memory_ = -1;
        std::vector<detail::mapping> maps_;
        std::map<std::string, elf_symbol_table> tables_;
        std::map<std::uint64_t, profile_site> sites_;
        std::map<std::uint64_t, std::uint64_t> starts_;   ///< ip -> its function
        std::map<std::uint64_t, int> slots_;              ///< ip -> own_return_slot()
        std::map<std::uint64_t, std::uint64_t> targets_;  ///< return address -> callee
    };

    resolver names_;

    static constexpr unsigned kMaxStack = 64;
#if defined(__x86_64__)
    static constexpr std::size_t kStackWords = 2;  ///< copied from the stack's top
#else
    static constexpr std::size_t kStackWords = 0;
#endif
    /// Header, ip, frame count, the frames with up to two context markers, and the
    /// stack words between their two sizes.
    static constexpr std::size_t kMaxRecordBytes =
        8 + 8 + 8 + 8 * (kMaxStack + 2) + 8 * (kStackWords + 2);
    /// PERF_FORMAT_LOST, Linux 6.0. Spelled out for older headers.
    static constexpr std::uint64_t kFormatLost = 1u << 4;

    static unsigned system_max_depth() {
        std::ifstream in("/proc/sys/kernel/perf_event_max_stack");
        unsigned n = 0;
        return in >> n && n > 0 ? n : 127;  // 127 is the kernel's default
    }

    /// The event's lost samples since it was opened. False when it cannot say.
    bool read_lost_count(std::uint64_t& lost) const {
        std::uint64_t v[2] = {0, 0};  // value, lost
        if (!counts_lost_ || ::read(fd_, v, sizeof(v)) != sizeof(v)) return false;
        lost = v[1];
        return true;
    }

    void drain_ring() {
        auto* meta = static_cast<perf_event_mmap_page*>(ring_);
        const std::uint64_t head = __atomic_load_n(&meta->data_head, __ATOMIC_ACQUIRE);
        std::uint64_t tail = meta->data_tail;
        auto* data = static_cast<unsigned char*>(ring_) + page_size_;

        // No room for another record: samples may have been dropped since, and
        // nothing in the buffer says so.
        if (data_size_ - (head - tail) < kMaxRecordBytes) pending_.loss_unknown = true;

        names_.refresh_maps();
        std::vector<std::uint64_t> chain;
        while (tail < head) {
            // A record may straddle the end of the circular buffer, so the
            // header is copied out before it is trusted.
            perf_event_header hdr;
            copy_from_ring(data, data_size_, tail, &hdr, sizeof(hdr));
            if (hdr.size < sizeof(hdr) || hdr.size > head - tail) {  // corrupt: stop
                tail = head;
                break;
            }

            ++pending_.records_seen;
            const std::uint64_t body = tail + sizeof(hdr);
            const std::size_t body_bytes = hdr.size - sizeof(hdr);
            if (hdr.type == PERF_RECORD_SAMPLE && body_bytes >= 16) {
                // u64 ip, u64 nr, u64 ips[nr]
                std::uint64_t fixed[2] = {0, 0};
                copy_from_ring(data, data_size_, body, fixed, sizeof(fixed));
                const std::uint64_t room = (body_bytes - sizeof(fixed)) / 8;
                chain.assign(static_cast<std::size_t>(std::min(fixed[1], room)), 0);
                if (!chain.empty()) {
                    copy_from_ring(data, data_size_, body + sizeof(fixed), chain.data(),
                                   chain.size() * 8);
                }
                std::vector<std::uint64_t> stack =
                    detail::stack_from_chain(fixed[0], chain);
                const std::size_t frames = stack.size();
                if constexpr (kStackWords > 0) {
                    // After the frames: u64 size, char data[size], u64 used
                    const std::uint64_t at = sizeof(fixed) + chain.size() * 8;
                    std::uint64_t words[2 + kStackWords] = {};
                    if (body_bytes >= at + sizeof(words)) {
                        copy_from_ring(data, data_size_, body + at, words, sizeof(words));
                        // Fewer bytes are used than reserved when the kernel could
                        // not copy them all. The rest is not stack.
                        if (words[0] == kStackWords * 8) {
                            const std::size_t used = static_cast<std::size_t>(
                                std::min<std::uint64_t>(words[1 + kStackWords] / 8,
                                                        kStackWords));
                            const std::uint64_t caller =
                                names_.missing_caller(stack, words + 1, used);
                            if (caller != 0) stack.insert(stack.begin() + 1, caller);
                        }
                    }
                }
                // `frames` is from before a recovered caller was added.
                if (frames >= max_depth_) ++pending_.samples_at_depth_limit;
                ++raw_stacks_[stack];
                ++pending_.samples_collected;
            } else if (hdr.type == PERF_RECORD_LOST && body_bytes >= 16) {
                // struct: u64 id, u64 lost
                std::uint64_t lost[2] = {0, 0};
                copy_from_ring(data, data_size_, body, lost, sizeof(lost));
                pending_.samples_lost += lost[1];
            }
            tail += hdr.size;
        }

        // Publishing the tail is what frees the space; without it the buffer
        // fills and every later sample is lost.
        __atomic_store_n(&meta->data_tail, tail, __ATOMIC_RELEASE);
    }

    /// Copy `bytes` from the circular buffer starting at `offset`, wrapping.
    static void copy_from_ring(const unsigned char* data, std::size_t size,
                               std::uint64_t offset, void* out, std::size_t bytes) {
        auto* dst = static_cast<unsigned char*>(out);
        for (std::size_t i = 0; i < bytes; ++i) {
            dst[i] = data[(offset + i) % size];
        }
    }

    void open_sampler(unsigned frequency_hz) {
        const counter_support sup = counters_available();
        if (!sup.available) {
            note_ = "sampling needs the same permissions as counting: " + sup.note;
            return;
        }

        const int cpu = ::sched_getcpu();
        std::string pmu;
        const int hybrid = cpu >= 0 ? cycle_counter::hybrid_pmu_type(cpu, pmu) : -1;

        perf_event_attr attr;
        std::memset(&attr, 0, sizeof(attr));
        attr.type = PERF_TYPE_HARDWARE;
        attr.size = sizeof(attr);
        attr.config = PERF_COUNT_HW_CPU_CYCLES;
        if (hybrid >= 0) attr.config |= static_cast<std::uint64_t>(hybrid) << 32;

        // freq=1 asks the kernel to adjust the period to hit sample_freq, so the
        // rate survives frequency scaling -- a fixed period would sample more
        // often when the core clocks up.
        attr.sample_freq = frequency_hz;
        attr.freq = 1;
        attr.sample_type = PERF_SAMPLE_IP | PERF_SAMPLE_CALLCHAIN;
        attr.exclude_callchain_kernel = 1;
        if (kStackWords > 0) {
            attr.sample_type |= PERF_SAMPLE_STACK_USER;
            attr.sample_stack_user = kStackWords * 8;
        }
        attr.disabled = 1;
        attr.exclude_kernel = 1;
        attr.exclude_hv = 1;
        // Without this the samples are attributed to whatever the thread was
        // doing when the counter overflowed rather than to the instruction that
        // caused it; precise_ip asks for the PEBS-corrected address where the
        // hardware supports it, and degrades to 0 where it does not.
        //
        // Three requests are optional, and a machine that refuses one can still
        // sample: precise_ip (not on every part or in every VM), the lost count
        // (Linux 6.0), and a depth above the perf_event_max_stack setting, where
        // 0 means "use the setting".
        for (const unsigned precise : {2u, 0u}) {
            for (const std::uint64_t format : {kFormatLost, std::uint64_t{0}}) {
                for (const unsigned depth : {kMaxStack, 0u}) {
                    if (fd_ >= 0) break;
                    attr.precise_ip = precise;
                    attr.read_format = format;
                    attr.sample_max_stack = static_cast<std::uint16_t>(depth);
                    fd_ = static_cast<int>(
                        ::syscall(__NR_perf_event_open, &attr, 0, -1, -1, 0));
                    counts_lost_ = fd_ >= 0 && format != 0;
                    max_depth_ = depth != 0 ? depth : system_max_depth();
                }
            }
        }
        if (fd_ < 0) {
            note_ = std::string("perf_event_open for sampling failed: ") +
                    std::strerror(errno);
            return;
        }

        page_size_ = static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
        // One metadata page plus a power-of-two data area, as the interface
        // requires. How much an unprivileged user may lock is a system setting,
        // so ask for less until it is granted.
        ring_ = MAP_FAILED;
        for (data_size_ = std::max(data_size_, page_size_);
             data_size_ >= page_size_; data_size_ /= 2) {
            ring_ = ::mmap(nullptr, page_size_ + data_size_, PROT_READ | PROT_WRITE,
                           MAP_SHARED, fd_, 0);
            if (ring_ != MAP_FAILED) break;
        }
        if (ring_ == MAP_FAILED) {
            ring_ = nullptr;
            note_ = std::string("mmap of the sample ring buffer failed: ") +
                    std::strerror(errno);
            ::close(fd_);
            fd_ = -1;
        }
    }

    void close_sampler() {
        if (ring_ != nullptr) ::munmap(ring_, page_size_ + data_size_);
        ring_ = nullptr;
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
    }

    /// Turn raw stacks into named sites and stacks, hottest first.
    void resolve(const std::map<std::vector<std::uint64_t>, std::uint64_t>& raw,
                        profile_result& r) {
        // Merged by name. WITHOUT a symbol the name is the exact address rather
        // than its page: page granularity merged two distinct functions into one
        // line and hid the ratio between them.
        std::map<std::string, profile_site> sites;
        std::map<std::vector<std::string>, std::uint64_t> stacks;
        std::uint64_t symbolized = 0;

        for (const auto& [ips, n] : raw) {
            std::vector<std::string> frames;
            std::set<std::string> counted;  // a recursive function counts once
            bool reaches_main = false;
            for (std::size_t i = 0; i < ips.size(); ++i) {
                // Every frame but the leaf is a RETURN address, one past the
                // call. When the call is a function's last instruction, that is
                // already the next function.
                const profile_site& found = names_.at(i == 0 ? ips[i] : ips[i] - 1);
                const std::string name = found.name();
                profile_site& site = sites.emplace(name, found).first->second;
                if (i == 0) {
                    site.samples += n;
                    if (!found.symbol.empty()) symbolized += n;
                }
                if (counted.insert(name).second) site.total += n;
                reaches_main = reaches_main || found.symbol == "main";
                frames.push_back(name);
            }
            std::reverse(frames.begin(), frames.end());
            stacks[frames] += n;
            if (reaches_main) r.samples_reaching_main += n;
        }

        for (auto& [name, site] : sites) r.sites.push_back(std::move(site));
        std::stable_sort(r.sites.begin(), r.sites.end(),
                         [](const profile_site& a, const profile_site& b) {
                             return a.samples != b.samples ? a.samples > b.samples
                                                           : a.total > b.total;
                         });
        for (const auto& [frames, n] : stacks) r.stacks.push_back({frames, n});
        std::stable_sort(r.stacks.begin(), r.stacks.end(),
                         [](const profile_stack& a, const profile_stack& b) {
                             return a.samples > b.samples;
                         });
        r.symbolized_fraction =
            r.samples_collected > 0
                ? static_cast<double>(symbolized) / static_cast<double>(r.samples_collected)
                : 0.0;
    }
#else
    void open_sampler(unsigned) {
        note_ = "sampling needs perf_event, which is Linux-only";
    }
    void close_sampler() {}
#endif
};

}  // namespace ppe::probe

// topology.hpp -- the machine as a structure, not a single set of numbers (#6).
//
// WHY THIS EXISTS. ppe::device_attributes holds ONE l1d_bytes, ONE l2_bytes.
// detect/cpu.hpp keeps, per level, the entry with the smallest per-core budget
// across the CPUs the process may run on -- the right call for a model that must
// not overflow whichever core the work lands on, and precisely wrong for
// describing a machine. On an i7-12700K that reports 32 KiB L1d and 2 MiB L2
// (the E-cluster) unpinned, and 48 KiB / 1.25 MiB pinned to a P-core. Both are
// correct. Neither is the machine.
//
// A CLUSTER IS THE SET OF CORES SHARING ONE L2 INSTANCE. That definition is what
// separates the cases worth seeing:
//
//   Alder Lake      8 P-clusters of 1 core (private 1.25 MiB L2), plus
//                   1 E-cluster of 4 cores sharing 2 MiB, all under one L3
//   Jetson Orin Nano  two clusters, one of 4 cores and one of 2
//   Apple silicon   P and E clusters, 128-byte lines, no L3
//
// Grouping by core TYPE alone would merge a 4+2 machine into one group of six
// and lose exactly the organisation this is for. Grouping by L2 instance keeps
// them apart, and identical clusters are collapsed at render time with a
// multiplier rather than in the data.
//
// AFFINITY. Unlike detect_cpu(), this describes the WHOLE MACHINE rather than
// the cores this process may run on. A topology report that changed under
// taskset would be describing the scheduler's permissions, not the hardware.
#pragma once

#include <ppe/detect/cpu.hpp>
#include <ppe/platform.hpp>

#include <algorithm>
#include <cstddef>
#include <set>
#include <string>
#include <utility>
#include <vector>

// <set> and <utility> are needed by the Linux AND Windows backends, so they are
// unconditional. They were once inside the __linux__ branch, which built fine on
// the machine this was written on and broke both Windows jobs: a
// platform-conditional include has to cover every platform that uses the symbol,
// and "it compiles here" does not check that.
#if defined(__linux__)
#  include <fstream>
#elif defined(__APPLE__)
#  include <sys/sysctl.h>
#elif defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace ppe {

/// Cores sharing one L2 instance.
struct core_cluster {
    std::vector<int> cpu_ids;            ///< logical processor ids
    unsigned    physical_cores = 0;      ///< SMT siblings collapsed
    unsigned    logical_processors = 0;
    int         package = 0;

    std::size_t l1d_bytes = 0;
    std::size_t l1i_bytes = 0;
    std::size_t l2_bytes = 0;
    std::size_t l1d_sharing_cores = 0;
    std::size_t l2_sharing_cores = 0;

    /// From platform_topology::capacity_source, so the unit depends on it. 0 = unknown.
    /// Higher is faster; it is what separates big from LITTLE.
    std::size_t capacity = 0;

    /// "performance" / "efficiency" / "" when the machine is homogeneous.
    std::string role;

    /// True when this cluster's shape matches another's -- used to collapse
    /// eight identical P-core clusters into one rendered line.
    bool same_shape_as(const core_cluster& o) const {
        return physical_cores == o.physical_cores &&
               logical_processors == o.logical_processors &&
               l1d_bytes == o.l1d_bytes && l1i_bytes == o.l1i_bytes &&
               l2_bytes == o.l2_bytes && l2_sharing_cores == o.l2_sharing_cores &&
               capacity == o.capacity && package == o.package;
    }
};

/// One L3 instance. A machine can have several, of different sizes.
struct l3_cache {
    std::size_t bytes = 0;
    std::size_t sharing_cores = 0;
    std::string cpus;  ///< logical processors under it, as "0-3". "" = unknown
};

struct platform_topology {
    std::string name;        ///< CPU brand
    std::string vendor;
    std::string source;      ///< "sysfs", "sysfs+table", "sysctl", "win32", or ""

    unsigned packages = 0;
    unsigned numa_domains = 0;
    unsigned physical_cores = 0;
    unsigned logical_processors = 0;

    std::size_t l3_bytes = 0;          ///< the first L3; see l3_caches for the rest
    std::size_t l3_sharing_cores = 0;
    std::vector<l3_cache> l3_caches;   ///< empty when no L3 was detected
    std::size_t cache_line_bytes = 0;

    /// Where cluster `capacity` came from, since the role labels are only as
    /// trustworthy as it is. "cpu_capacity", "acpi_cppc", "cpufreq",
    /// "perflevel", "efficiency_class", or "" when nothing was found.
    std::string capacity_source;

    std::vector<core_cluster> clusters;

    bool heterogeneous() const {
        for (std::size_t i = 1; i < clusters.size(); ++i) {
            if (clusters[i].capacity != clusters[0].capacity ||
                clusters[i].l2_bytes != clusters[0].l2_bytes ||
                clusters[i].l1d_bytes != clusters[0].l1d_bytes) {
                return true;
            }
        }
        return false;
    }
};

namespace detect {

/// Assign "performance" / "efficiency" roles once every cluster is known.
///
/// Only when the machine is actually heterogeneous: labelling every cluster of
/// a uniform part "performance" would imply a distinction that does not exist.
inline void assign_roles(platform_topology& t) {
    if (t.clusters.size() < 2) return;

    std::size_t hi = 0, lo = static_cast<std::size_t>(-1);
    for (const core_cluster& c : t.clusters) {
        if (c.capacity == 0) return;  // no capacity data: do not guess
        hi = std::max(hi, c.capacity);
        lo = std::min(lo, c.capacity);
    }
    if (hi == lo) return;  // homogeneous

    for (core_cluster& c : t.clusters) {
        c.role = (c.capacity == hi) ? "performance"
                                    : (c.capacity == lo ? "efficiency" : "mid");
    }
}

/// One source of capability values, with one value per cluster. 0 = unreadable.
struct capacity_source_values {
    std::string name;
    std::vector<std::size_t> values;
    /// Identical cores can have different values here, so a difference is not
    /// evidence of a second kind of core. Used only when nothing else is complete.
    bool last_resort = false;
};

/// Choose ONE source for the whole machine; returns its index, or -1 for none.
///
/// The first source whose values differ between clusters wins. Taking the first
/// that merely EXISTS lost the labels of an i7-12700K when its kernel began to
/// provide cpu_capacity on x86: the file reads 1024 on every core, while CPPC
/// reads 45 on a P-core and 27 on an E-core (#49). When no source tells the
/// clusters apart, the first complete one is used and the machine is uniform.
///
/// A source with a missing value is skipped. Filling the gap from another source
/// would compare numbers in different units.
///
/// The maximum clock is a last resort: two P-cores of that same CPU read 4.9 and
/// 5.0 GHz, and would be labelled as different kinds of core.
inline int choose_capacity_source(const std::vector<capacity_source_values>& sources) {
    int uniform = -1, last = -1;
    for (std::size_t i = 0; i < sources.size(); ++i) {
        const std::vector<std::size_t>& v = sources[i].values;
        if (v.empty() || std::find(v.begin(), v.end(), std::size_t{0}) != v.end()) continue;
        if (sources[i].last_resort) {
            if (last < 0) last = static_cast<int>(i);
            continue;
        }
        if (std::any_of(v.begin(), v.end(), [&](std::size_t x) { return x != v[0]; })) {
            return static_cast<int>(i);
        }
        if (uniform < 0) uniform = static_cast<int>(i);
    }
    return uniform >= 0 ? uniform : last;
}

/// The set bits of an affinity mask as a cpu list, in the form Linux uses: "0-3,8".
inline std::string cpu_list_from_mask(unsigned long long mask) {
    std::string s;
    for (int first = 0; first < 64; ++first) {
        if (((mask >> first) & 1u) == 0) continue;
        int last = first;
        while (last < 63 && ((mask >> (last + 1)) & 1u) != 0) ++last;
        if (!s.empty()) s += ",";
        s += std::to_string(first);
        if (last > first) s += "-" + std::to_string(last);
        first = last;
    }
    return s;
}

#if defined(__linux__)

/// Every source that may rank a CPU's capability, best first. 0 = not available.
///
///   cpu_capacity   the scheduler's own ranking, canonical on ARM
///   acpi_cppc      nominal_perf, which ranks the cores of hybrid x86 parts
///   cpufreq        the maximum clock, see choose_capacity_source()
inline std::vector<std::size_t> read_capacity_sources(int cpu) {
    const std::string base = "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/";
    return {parse_size(read_sysfs(base + "cpu_capacity")),
            parse_size(read_sysfs(base + "acpi_cppc/nominal_perf")),
            parse_size(read_sysfs(base + "cpufreq/cpuinfo_max_freq"))};
}

/// Every online CPU, from sysfs -- NOT the affinity mask.
inline std::vector<int> all_cpus() {
    std::vector<int> out;
    for (int i = 0; i < 4096; ++i) {
        const std::string path =
            "/sys/devices/system/cpu/cpu" + std::to_string(i) + "/topology/core_id";
        std::ifstream probe(path);
        if (!probe) continue;
        out.push_back(i);
    }
    return out;
}

struct cpu_caches {
    std::size_t l1d = 0, l1i = 0, l2 = 0, l3 = 0;
    std::size_t l1d_share = 0, l2_share = 0, l3_share = 0;
    std::string l2_shared_list;  ///< identity of this CPU's L2 instance
    std::string l3_shared_list;  ///< and of its L3 instance
    std::size_t line = 0;
    bool from_table = false;     ///< a size came from soc_caches.hpp
};

inline cpu_caches read_cpu_caches(int cpu) {
    cpu_caches c;
    const std::string base =
        "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/cache/index";
    for (int i = 0; i < 10; ++i) {
        const std::string dir = base + std::to_string(i);
        const std::string lvl = read_sysfs(dir + "/level");
        if (lvl.empty()) break;
        const std::string type = read_sysfs(dir + "/type");
        std::size_t size = parse_size(read_sysfs(dir + "/size"));
        const std::string shared = read_sysfs(dir + "/shared_cpu_list");
        const std::size_t sharers = distinct_cores(parse_cpu_list(shared));
        const int level = std::atoi(lvl.c_str());
        // The table has no instruction caches: their size is left unknown.
        if (size == 0 && type != "Instruction") {
            size = cache_size_from_table(cpu, level);
            if (size != 0) c.from_table = true;
        }
        if (c.line == 0) {
            c.line = parse_size(read_sysfs(dir + "/coherency_line_size"));
        }
        if (level == 1 && type == "Data") { c.l1d = size; c.l1d_share = sharers; }
        else if (level == 1 && type == "Instruction") { c.l1i = size; }
        else if (level == 2 && type != "Instruction") {
            c.l2 = size;
            c.l2_share = sharers;
            c.l2_shared_list = shared;
        } else if (level == 3 && type != "Instruction") {
            c.l3 = size;
            c.l3_share = sharers;
            c.l3_shared_list = shared;
        }
    }
    return c;
}

inline platform_topology topology_sysfs() {
    platform_topology t;
    t.source = "sysfs";
    t.name = brand_proc_cpuinfo();

    const std::vector<int> cpus = all_cpus();
    t.logical_processors = static_cast<unsigned>(cpus.size());

    std::set<int> packages;
    // Cluster identity is the L2 instance's shared_cpu_list. CPUs whose L2 is
    // private each get their own cluster, which is correct: a P-core with a
    // private L2 IS a cluster of one.
    std::vector<std::string> keys;
    std::vector<core_cluster> clusters;
    std::vector<capacity_source_values> sources = {
        {"cpu_capacity", {}, false}, {"acpi_cppc", {}, false}, {"cpufreq", {}, true}};

    for (const int cpu : cpus) {
        const cpu_caches cc = read_cpu_caches(cpu);
        if (cc.from_table) t.source = "sysfs+table";
        const std::string topo =
            "/sys/devices/system/cpu/cpu" + std::to_string(cpu) + "/topology/";
        const std::string pkg_s = read_sysfs(topo + "physical_package_id");
        const int pkg = pkg_s.empty() ? 0 : std::atoi(pkg_s.c_str());
        packages.insert(pkg);

        // Fall back to the cpu id when L2 has no shared list, so each such CPU
        // still forms its own cluster rather than all of them collapsing into
        // one anonymous group.
        const std::string key = cc.l2_shared_list.empty()
                                    ? ("cpu" + std::to_string(cpu))
                                    : cc.l2_shared_list;

        std::size_t idx = keys.size();
        for (std::size_t i = 0; i < keys.size(); ++i) {
            if (keys[i] == key) { idx = i; break; }
        }
        if (idx == keys.size()) {
            keys.push_back(key);
            core_cluster nc;
            nc.package = pkg;
            nc.l1d_bytes = cc.l1d;
            nc.l1i_bytes = cc.l1i;
            nc.l2_bytes = cc.l2;
            nc.l1d_sharing_cores = cc.l1d_share;
            nc.l2_sharing_cores = cc.l2_share;
            const std::vector<std::size_t> values = read_capacity_sources(cpu);
            for (std::size_t i = 0; i < sources.size(); ++i) {
                sources[i].values.push_back(values[i]);
            }
            clusters.push_back(nc);
        }
        clusters[idx].cpu_ids.push_back(cpu);

        if (t.cache_line_bytes == 0 && cc.line != 0) t.cache_line_bytes = cc.line;
        if (cc.l3 != 0 &&
            std::none_of(t.l3_caches.begin(), t.l3_caches.end(),
                         [&](const l3_cache& x) { return x.cpus == cc.l3_shared_list; })) {
            t.l3_caches.push_back({cc.l3, cc.l3_share, cc.l3_shared_list});
        }
    }

    if (const int chosen = choose_capacity_source(sources); chosen >= 0) {
        const capacity_source_values& s = sources[static_cast<std::size_t>(chosen)];
        t.capacity_source = s.name;
        for (std::size_t i = 0; i < clusters.size(); ++i) clusters[i].capacity = s.values[i];
    }

    for (core_cluster& c : clusters) {
        c.logical_processors = static_cast<unsigned>(c.cpu_ids.size());
        c.physical_cores = static_cast<unsigned>(distinct_cores(c.cpu_ids));
        t.physical_cores += c.physical_cores;
    }

    if (t.cache_line_bytes == 0) t.cache_line_bytes = cache_line_from_cpu();
    if (!t.l3_caches.empty()) {
        t.l3_bytes = t.l3_caches[0].bytes;
        t.l3_sharing_cores = t.l3_caches[0].sharing_cores;
    }

    t.clusters = std::move(clusters);
    t.packages = static_cast<unsigned>(packages.size());

    unsigned nodes = 0;
    for (int n = 0; n < 256; ++n) {
        std::ifstream probe("/sys/devices/system/node/node" + std::to_string(n) +
                            "/cpulist");
        if (probe) ++nodes;
    }
    t.numa_domains = nodes;
    return t;
}

#endif  // __linux__

#if defined(__APPLE__)

/// macOS exposes performance LEVELS rather than clusters: hw.nperflevels, with
/// hw.perflevelN.* describing each. A perflevel is the closest thing available
/// to a cluster and is what distinguishes P from E on Apple silicon.
inline platform_topology topology_sysctl() {
    platform_topology t;
    t.source = "sysctl";
    t.name = sysctl_string("machdep.cpu.brand_string");
    if (t.name.empty()) t.name = sysctl_string("hw.model");

    t.logical_processors = static_cast<unsigned>(sysctl_size("hw.logicalcpu"));
    t.physical_cores = static_cast<unsigned>(sysctl_size("hw.physicalcpu"));
    t.cache_line_bytes = sysctl_size("hw.cachelinesize");
    t.l3_bytes = sysctl_size("hw.l3cachesize");
    if (t.l3_bytes != 0) t.l3_caches.push_back({t.l3_bytes, 0, ""});
    t.packages = static_cast<unsigned>(std::max<std::size_t>(1, sysctl_size("hw.packages")));
    t.numa_domains = 1;

    t.capacity_source = "perflevel";
    const std::size_t levels = std::max<std::size_t>(1, sysctl_size("hw.nperflevels"));
    for (std::size_t i = 0; i < levels; ++i) {
        const std::string p = "hw.perflevel" + std::to_string(i) + ".";
        core_cluster c;
        c.physical_cores = static_cast<unsigned>(sysctl_size((p + "physicalcpu").c_str()));
        c.logical_processors =
            static_cast<unsigned>(sysctl_size((p + "logicalcpu").c_str()));
        c.l1d_bytes = sysctl_size((p + "l1dcachesize").c_str());
        c.l1i_bytes = sysctl_size((p + "l1icachesize").c_str());
        c.l2_bytes = sysctl_size((p + "l2cachesize").c_str());
        // hw.perflevelN.l1dcachesize is documented as the L1 data cache size
        // *for a CPU in this performance level* -- a per-CPU quantity, unlike
        // l2cachesize which describes the shared instance. So the sharing count
        // is 1 by the sysctl's own semantics, not by an assumption about the
        // hardware. Recorded explicitly rather than left at 0, which would
        // render as "sharing unknown" and imply a detection failure.
        if (c.l1d_bytes != 0) c.l1d_sharing_cores = 1;
        // Cores sharing an L2 within a perflevel: macOS reports
        // cpusperl2 on some versions; when absent, leave unknown rather than
        // assume private.
        c.l2_sharing_cores = sysctl_size((p + "cpusperl2").c_str());
        // perflevel 0 is the fastest by definition, so rank descending.
        c.capacity = levels - i;  // perflevel 0 is the fastest by definition
        if (c.physical_cores == 0 && levels == 1) {
            c.physical_cores = t.physical_cores;
            c.logical_processors = t.logical_processors;
            c.l1d_bytes = sysctl_size("hw.l1dcachesize");
            c.l2_bytes = sysctl_size("hw.l2cachesize");
        }
        if (c.physical_cores > 0) t.clusters.push_back(c);
    }
    return t;
}

#endif  // __APPLE__

#if defined(_WIN32)

/// Windows carries an EfficiencyClass per processor core (higher is faster) and
/// cache relationships with group masks. Clusters are formed by grouping cores
/// under a shared L2 mask, falling back to efficiency class when L2 is private.
inline platform_topology topology_win32() {
    platform_topology t;
    t.source = "win32";
    t.name = brand_registry();

    t.capacity_source = "efficiency_class";
    std::vector<std::pair<KAFFINITY, BYTE>> cores;  // mask, efficiency class
    std::vector<std::pair<KAFFINITY, std::size_t>> l1ds;
    std::vector<std::pair<KAFFINITY, std::size_t>> l1is;
    std::vector<std::pair<KAFFINITY, std::size_t>> l2s;
    std::vector<std::pair<KAFFINITY, std::size_t>> l3s;
    std::set<int> nodes;

    for (const LOGICAL_PROCESSOR_RELATIONSHIP rel :
         {RelationProcessorCore, RelationCache, RelationNumaNode,
          RelationProcessorPackage}) {
        DWORD len = 0;
        ::GetLogicalProcessorInformationEx(rel, nullptr, &len);
        if (len == 0) continue;
        std::vector<unsigned char> buf(len);
        if (!::GetLogicalProcessorInformationEx(
                rel, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data()),
                &len)) {
            continue;
        }
        for (DWORD off = 0; off < len;) {
            auto* info =
                reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buf.data() + off);
            if (info->Size == 0) break;
            if (info->Relationship == RelationProcessorCore) {
                cores.emplace_back(info->Processor.GroupMask[0].Mask,
                                   info->Processor.EfficiencyClass);
                ++t.physical_cores;
                t.logical_processors += popcount_affinity(info->Processor.GroupMask[0].Mask);
            } else if (info->Relationship == RelationCache) {
                const CACHE_RELATIONSHIP& c = info->Cache;
                // Level 1 was previously skipped entirely, so every Windows
                // cluster reported "L1d n/a". The instruction cache is kept
                // separately and must never be mistaken for L1d: they are the
                // same size on many parts, so the error would be invisible.
                if (c.Level == 1 && c.Type == CacheData) {
                    l1ds.emplace_back(c.GroupMask.Mask,
                                      static_cast<std::size_t>(c.CacheSize));
                } else if (c.Level == 1 && c.Type == CacheInstruction) {
                    l1is.emplace_back(c.GroupMask.Mask,
                                      static_cast<std::size_t>(c.CacheSize));
                } else if (c.Type == CacheInstruction) { /* higher-level I-cache */ }
                else if (c.Level == 2) {
                    l2s.emplace_back(c.GroupMask.Mask, static_cast<std::size_t>(c.CacheSize));
                } else if (c.Level == 3) {
                    l3s.emplace_back(c.GroupMask.Mask, static_cast<std::size_t>(c.CacheSize));
                }
                if (t.cache_line_bytes == 0 && c.LineSize != 0) t.cache_line_bytes = c.LineSize;
            } else if (info->Relationship == RelationNumaNode) {
                nodes.insert(static_cast<int>(info->NumaNode.NodeNumber));
            } else if (info->Relationship == RelationProcessorPackage) {
                ++t.packages;
            }
            off += info->Size;
        }
    }
    t.numa_domains = static_cast<unsigned>(nodes.size());
    if (t.packages == 0) t.packages = 1;

    // Physical cores covered by a group mask. Cores, not logical processors:
    // an SMT pair shares its L1d, so counting processors would halve every
    // private cache on a hyperthreaded machine.
    auto cores_under = [&cores](KAFFINITY mask) {
        std::size_t n = 0;
        for (const auto& core : cores) {
            if ((core.first & mask) != 0) ++n;
        }
        return n;
    };

    // One cluster per L2 instance; cores are attached to the L2 whose mask
    // covers them.
    for (const auto& l2 : l2s) {
        core_cluster c;
        c.l2_bytes = l2.second;
        for (const auto& core : cores) {
            if ((core.first & l2.first) != 0) {
                ++c.physical_cores;
                c.logical_processors += popcount_affinity(core.first);
                // EfficiencyClass: higher is faster on Windows.
                c.capacity = std::max<std::size_t>(c.capacity, core.second + 1);
            }
        }
        c.l2_sharing_cores = cores_under(l2.first);

        // Logical processor ids for this cluster, as bit indices of the group
        // mask. Without these there is nothing to pin to, and the per-cluster
        // measurement silently degrades to unpinned -- which is what the first
        // version did on every Windows machine while SetThreadAffinityMask sat
        // there unused. Group 0 only, matching pin_current_thread.
        for (int bit = 0; bit < 64; ++bit) {
            if ((l2.first >> bit) & 1u) c.cpu_ids.push_back(bit);
        }

        // Attach the L1 instances belonging to this cluster. Any L1d whose mask
        // overlaps the L2's belongs to a core in this cluster; its own mask
        // gives the real sharing count, which is 1 for a private L1d and more
        // on the rare part that shares one.
        for (const auto& l1 : l1ds) {
            if ((l1.first & l2.first) != 0) {
                c.l1d_bytes = l1.second;
                c.l1d_sharing_cores = cores_under(l1.first);
                break;
            }
        }
        for (const auto& l1 : l1is) {
            if ((l1.first & l2.first) != 0) {
                c.l1i_bytes = l1.second;
                break;
            }
        }

        if (c.physical_cores > 0) t.clusters.push_back(c);
    }

    // L3 sharing, from the same mask arithmetic. Previously left at 0, which
    // renders as "sharing unknown" on a machine where it is perfectly knowable.
    for (const auto& l3 : l3s) {
        t.l3_caches.push_back({l3.second, cores_under(l3.first), cpu_list_from_mask(l3.first)});
    }
    if (!t.l3_caches.empty()) {
        t.l3_bytes = t.l3_caches[0].bytes;
        t.l3_sharing_cores = t.l3_caches[0].sharing_cores;
    }
    return t;
}

#endif  // _WIN32

}  // namespace detect

/// Detect the machine's topology. Best effort; an empty cluster list means
/// nothing could be determined and callers must not invent one.
inline platform_topology detect_topology() {
    platform_topology t;
#if defined(__linux__)
    t = detect::topology_sysfs();
#elif defined(__APPLE__)
    t = detect::topology_sysctl();
#elif defined(_WIN32)
    t = detect::topology_win32();
#endif
#if PPE_HAS_X86_CPUID
    if (t.vendor.empty()) t.vendor = detect::vendor_string_x86();
    if (t.name.empty()) t.name = detect::brand_string_x86();
#endif
    if (t.name.empty()) t.name = std::string("host CPU (") + build_isa() + ")";
    detect::assign_roles(t);
    return t;
}

}  // namespace ppe

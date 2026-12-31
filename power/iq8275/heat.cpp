// heat: power virus for the Qualcomm IQ-8275 (QCS8275): 4x Cortex-A78C
// (cpu0-1 and cpu2-3, two frequency policies), 4x Cortex-A55 (cpu4-7),
// Adreno 623 GPU. The Hexagon NPU is loaded by npu_burn.py, which this
// program reads through --npu-stats.
//
// Engines and what each one runs:
//   A78C  NEON FMA with L1 operands, 2 per cycle                   (TFLOP/s)
//   A55   NEON streaming copy of 2 x 256 MiB per core, from DRAM    (GB/s, read + write)
//   GPU   Vulkan compute, 8 vec4 FMA chains per invocation, FP32    (TFLOP/s)
//   NPU   npu_burn.py: chained FP16 MatMuls on QNN HTP              (TFLOP/s)
//
// Every second it prints temperatures, clocks, the fan's speed and cooling
// state, and each engine's throughput,
// and optionally writes them to --csv. At the end it prints (and writes to
// --report) a Markdown table of each engine's mean, sustained (last 60 s) and
// best one-second throughput. It stops at --limit-c, after --seconds, or on
// Ctrl-C.
#include <arm_neon.h>
#include <vulkan/vulkan.h>
#include <pthread.h>
#include <sched.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
static std::atomic<bool> stop{false};

struct alignas(64) Counter { std::atomic<unsigned long long> v{0}; };
static Counter fma_flops[64], mem_bytes[64];
static std::atomic<unsigned long long> gpu_flops{0};
static std::atomic<bool> gpu_ready{false};

static void pin(int cpu) {
    cpu_set_t s; CPU_ZERO(&s); CPU_SET(cpu, &s);
    pthread_setaffinity_np(pthread_self(), sizeof s, &s);
}

// --- A78C: FMA with L1 operands --------------------------------------------
// 32 FMAs and 32 loads per step, which the A78C runs at its peak of 2 FMAs
// per cycle. In assembly because GCC spills the accumulators to the stack
// inside the loop when it is written with intrinsics.
// v0-15 += p * 0.5, then += q * -0.5 with q equal to p: each accumulator comes
// back to where it started, so no overflow or denormals however long it runs.
static void fma_burn(int cpu) {
    pin(cpu);
    alignas(64) float buf[128];                        // 512 bytes, stays in L1
    for (int i = 0; i < 128; ++i) buf[i] = 0.5f + (i % 64) * 1e-3f;
    constexpr long steps = 65536;
    constexpr unsigned long long flops_per_pass = steps * 32ull * 4 * 2;
    while (!stop.load(std::memory_order_relaxed)) {
        long n = steps;
        asm volatile(
            "fmov v30.4s, #0.5; fmov v31.4s, #-0.5;"
            "movi v0.4s, #0; movi v1.4s, #0; movi v2.4s, #0; movi v3.4s, #0;"
            "movi v4.4s, #0; movi v5.4s, #0; movi v6.4s, #0; movi v7.4s, #0;"
            "movi v8.4s, #0; movi v9.4s, #0; movi v10.4s, #0; movi v11.4s, #0;"
            "movi v12.4s, #0; movi v13.4s, #0; movi v14.4s, #0; movi v15.4s, #0;"
            "1:"
            "ldp q16, q17, [%[p], #0]; ldp q18, q19, [%[p], #32]; ldp q20, q21, [%[p], #64]; ldp q22, q23, [%[p], #96];"
            "fmla v0.4s, v16.4s, v30.4s; fmla v1.4s, v17.4s, v30.4s; fmla v2.4s, v18.4s, v30.4s; fmla v3.4s, v19.4s, v30.4s;"
            "fmla v4.4s, v20.4s, v30.4s; fmla v5.4s, v21.4s, v30.4s; fmla v6.4s, v22.4s, v30.4s; fmla v7.4s, v23.4s, v30.4s;"
            "ldp q16, q17, [%[p], #128]; ldp q18, q19, [%[p], #160]; ldp q20, q21, [%[p], #192]; ldp q22, q23, [%[p], #224];"
            "fmla v8.4s, v16.4s, v30.4s; fmla v9.4s, v17.4s, v30.4s; fmla v10.4s, v18.4s, v30.4s; fmla v11.4s, v19.4s, v30.4s;"
            "fmla v12.4s, v20.4s, v30.4s; fmla v13.4s, v21.4s, v30.4s; fmla v14.4s, v22.4s, v30.4s; fmla v15.4s, v23.4s, v30.4s;"
            "ldp q16, q17, [%[p], #256]; ldp q18, q19, [%[p], #288]; ldp q20, q21, [%[p], #320]; ldp q22, q23, [%[p], #352];"
            "fmla v0.4s, v16.4s, v31.4s; fmla v1.4s, v17.4s, v31.4s; fmla v2.4s, v18.4s, v31.4s; fmla v3.4s, v19.4s, v31.4s;"
            "fmla v4.4s, v20.4s, v31.4s; fmla v5.4s, v21.4s, v31.4s; fmla v6.4s, v22.4s, v31.4s; fmla v7.4s, v23.4s, v31.4s;"
            "ldp q16, q17, [%[p], #384]; ldp q18, q19, [%[p], #416]; ldp q20, q21, [%[p], #448]; ldp q22, q23, [%[p], #480];"
            "fmla v8.4s, v16.4s, v31.4s; fmla v9.4s, v17.4s, v31.4s; fmla v10.4s, v18.4s, v31.4s; fmla v11.4s, v19.4s, v31.4s;"
            "fmla v12.4s, v20.4s, v31.4s; fmla v13.4s, v21.4s, v31.4s; fmla v14.4s, v22.4s, v31.4s; fmla v15.4s, v23.4s, v31.4s;"
            "subs %[n], %[n], #1; b.ne 1b"
            : [n] "+r"(n) : [p] "r"(buf)
            : "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9",
              "v10", "v11", "v12", "v13", "v14", "v15", "v16", "v17", "v18", "v19",
              "v20", "v21", "v22", "v23", "v30", "v31", "cc", "memory");
        fma_flops[cpu].v.fetch_add(flops_per_pass, std::memory_order_relaxed);
    }
}

// --- A55: DRAM streaming copy ------------------------------------------------
static void mem_burn(int cpu, std::size_t bytes) {
    pin(cpu);
    const std::size_t n = bytes / sizeof(float);
    std::unique_ptr<float[]> src(new float[n]), dst(new float[n]);
    for (std::size_t i = 0; i < n; ++i) { src[i] = float(i & 1023); dst[i] = 0; }  // first touch on this core
    constexpr std::size_t chunk = (1u << 20) / sizeof(float);                  // 1 MiB per count
    std::size_t off = 0;
    while (!stop.load(std::memory_order_relaxed)) {
        const float* s = src.get() + off; float* d = dst.get() + off;
        for (std::size_t i = 0; i < chunk; i += 16) {
            float32x4_t v0 = vld1q_f32(s + i), v1 = vld1q_f32(s + i + 4);
            float32x4_t v2 = vld1q_f32(s + i + 8), v3 = vld1q_f32(s + i + 12);
            vst1q_f32(d + i, v0); vst1q_f32(d + i + 4, v1);
            vst1q_f32(d + i + 8, v2); vst1q_f32(d + i + 12, v3);
        }
        mem_bytes[cpu].v.fetch_add(2 * chunk * sizeof(float), std::memory_order_relaxed);  // read + write
        off += chunk; if (off + chunk > n) off = 0;
    }
    asm volatile("" : : "r"(dst.get()) : "memory");   // the stores are observable
}

// --- GPU: Vulkan FMA shader --------------------------------------------------
#define VK(x) do { VkResult r_ = (x); if (r_ != VK_SUCCESS) { std::fprintf(stderr, "%s: %d\n", #x, r_); std::exit(1); } } while (0)

static void gpu_burn(const std::string& spv_path) {
    std::ifstream f(spv_path, std::ios::binary);
    if (!f) { std::fprintf(stderr, "cannot open %s\n", spv_path.c_str()); std::exit(1); }
    std::vector<char> code((std::istreambuf_iterator<char>(f)), {});
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO}; app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO}; ici.pApplicationInfo = &app;
    VkInstance inst; VK(vkCreateInstance(&ici, nullptr, &inst));
    uint32_t nd = 0; vkEnumeratePhysicalDevices(inst, &nd, nullptr);
    std::vector<VkPhysicalDevice> pds(nd); vkEnumeratePhysicalDevices(inst, &nd, pds.data());
    VkPhysicalDevice pd = VK_NULL_HANDLE;
    for (auto d : pds) { VkPhysicalDeviceProperties p; vkGetPhysicalDeviceProperties(d, &p);
        if (p.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU) { pd = d; std::printf("GPU: %s\n", p.deviceName); break; } }
    if (!pd) { std::fprintf(stderr, "no GPU\n"); std::exit(1); }
    uint32_t nq = 0; vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, nullptr);
    std::vector<VkQueueFamilyProperties> qf(nq); vkGetPhysicalDeviceQueueFamilyProperties(pd, &nq, qf.data());
    uint32_t qi = 0; while (!(qf[qi].queueFlags & VK_QUEUE_COMPUTE_BIT)) ++qi;
    float prio = 1.f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO}; qci.queueFamilyIndex = qi; qci.queueCount = 1; qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO}; dci.queueCreateInfoCount = 1; dci.pQueueCreateInfos = &qci;
    VkDevice dev; VK(vkCreateDevice(pd, &dci, nullptr, &dev));
    VkQueue q; vkGetDeviceQueue(dev, qi, 0, &q);

    const uint32_t local = 128, groups = 1024, threads = groups * local;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO}; bci.size = threads * 16; bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    VkBuffer buf; VK(vkCreateBuffer(dev, &bci, nullptr, &buf));
    VkMemoryRequirements mr; vkGetBufferMemoryRequirements(dev, buf, &mr);
    uint32_t mt = 0; while (!(mr.memoryTypeBits & (1u << mt))) ++mt;
    VkMemoryAllocateInfo mai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO}; mai.allocationSize = mr.size; mai.memoryTypeIndex = mt;
    VkDeviceMemory mem; VK(vkAllocateMemory(dev, &mai, nullptr, &mem)); VK(vkBindBufferMemory(dev, buf, mem, 0));

    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO}; dl.bindingCount = 1; dl.pBindings = &b;
    VkDescriptorSetLayout dsl; VK(vkCreateDescriptorSetLayout(dev, &dl, nullptr, &dsl));
    VkPushConstantRange pcr{VK_SHADER_STAGE_COMPUTE_BIT, 0, 4};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}; pl.setLayoutCount = 1; pl.pSetLayouts = &dsl; pl.pushConstantRangeCount = 1; pl.pPushConstantRanges = &pcr;
    VkPipelineLayout layout; VK(vkCreatePipelineLayout(dev, &pl, nullptr, &layout));
    VkShaderModuleCreateInfo smi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO}; smi.codeSize = code.size(); smi.pCode = reinterpret_cast<const uint32_t*>(code.data());
    VkShaderModule sm; VK(vkCreateShaderModule(dev, &smi, nullptr, &sm));
    VkComputePipelineCreateInfo cpi{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    cpi.stage = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_COMPUTE_BIT, sm, "main", nullptr};
    cpi.layout = layout;
    VkPipeline pipe; VK(vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, nullptr, &pipe));
    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
    VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO}; dpi.maxSets = 1; dpi.poolSizeCount = 1; dpi.pPoolSizes = &ps;
    VkDescriptorPool pool; VK(vkCreateDescriptorPool(dev, &dpi, nullptr, &pool));
    VkDescriptorSetAllocateInfo dsa{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO}; dsa.descriptorPool = pool; dsa.descriptorSetCount = 1; dsa.pSetLayouts = &dsl;
    VkDescriptorSet ds; VK(vkAllocateDescriptorSets(dev, &dsa, &ds));
    VkDescriptorBufferInfo dbi{buf, 0, VK_WHOLE_SIZE};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}; w.dstSet = ds; w.descriptorCount = 1; w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER; w.pBufferInfo = &dbi;
    vkUpdateDescriptorSets(dev, 1, &w, 0, nullptr);

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}; cpci.queueFamilyIndex = qi; cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VkCommandPool cp; VK(vkCreateCommandPool(dev, &cpci, nullptr, &cp));
    VkCommandBuffer cb[2];
    VkCommandBufferAllocateInfo cba{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO}; cba.commandPool = cp; cba.commandBufferCount = 2; cba.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    VK(vkAllocateCommandBuffers(dev, &cba, cb));
    VkFence fence[2]; VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    for (auto& fe : fence) VK(vkCreateFence(dev, &fci, nullptr, &fe));
    bool pending[2] = {false, false};

    auto record = [&](VkCommandBuffer c, uint32_t iters) {
        vkResetCommandBuffer(c, 0);
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        vkBeginCommandBuffer(c, &bi);
        vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_COMPUTE, pipe);
        vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &ds, 0, nullptr);
        vkCmdPushConstants(c, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, 4, &iters);
        vkCmdDispatch(c, groups, 1, 1);
        vkEndCommandBuffer(c);
    };
    auto submit = [&](int k) {
        VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO}; si.commandBufferCount = 1; si.pCommandBuffers = &cb[k];
        VK(vkResetFences(dev, 1, &fence[k])); VK(vkQueueSubmit(q, 1, &si, fence[k]));
    };
    // Calibrate: one dispatch should take ~100 ms (the Adreno driver kills a
    // dispatch that runs near 1 s).
    uint32_t iters = 256;
    for (;;) {
        record(cb[0], iters);
        auto t0 = std::chrono::steady_clock::now();
        submit(0); VK(vkWaitForFences(dev, 1, &fence[0], VK_TRUE, UINT64_MAX));
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (ms > 50 || iters >= (1u << 24)) { iters = std::max(1u, uint32_t(iters * (100.0 / ms))); break; }
        iters *= 2;
    }
    // Per invocation and iteration: 16 vec4 FMAs = 16 * 4 * 2 flops.
    const unsigned long long flops_per_dispatch = 1ull * threads * iters * 16 * 4 * 2;
    std::printf("GPU: %u iterations per dispatch (~100 ms)\n", iters);
    record(cb[0], iters); record(cb[1], iters);
    gpu_ready = true;
    for (int k = 0; !stop.load(std::memory_order_relaxed); k ^= 1) {
        VK(vkWaitForFences(dev, 1, &fence[k], VK_TRUE, UINT64_MAX));
        if (pending[k]) gpu_flops += flops_per_dispatch;   // count completed dispatches only
        submit(k); pending[k] = true;
    }
    vkWaitForFences(dev, 2, fence, VK_TRUE, UINT64_MAX);
    vkDeviceWaitIdle(dev);
    vkDestroyDevice(dev, nullptr); vkDestroyInstance(inst, nullptr);
}

// --- Monitor -----------------------------------------------------------------
struct Zone { std::string type, path; };
static long read_long(const std::string& p) { std::ifstream f(p); long v = -1; f >> v; return v; }
static double read_double(const std::string& p, double fallback) {
    std::ifstream f(p); double v; return (f >> v) ? v : fallback;
}
static bool parse_range(const char* s, int& lo, int& hi) {
    if (std::strcmp(s, "none") == 0) { lo = 0; hi = -1; return true; }
    int n = std::sscanf(s, "%d-%d", &lo, &hi); if (n == 1) hi = lo; return n >= 1;
}

int main(int argc, char** argv) {
    int seconds = 600; double limit_c = 120; bool gpu = true;
    int fma_lo = 0, fma_hi = 3, mem_lo = 4, mem_hi = 7; std::size_t mem_mib = 256;
    std::string spv = (fs::path(argv[0]).parent_path() / "burn.spv").string();
    std::string npu_stats, csv_path, report_path;
    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> const char* { if (i + 1 >= argc) { std::fprintf(stderr, "%s needs a value\n", a.c_str()); std::exit(2); } return argv[++i]; };
        if (a == "--seconds") seconds = std::atoi(next());
        else if (a == "--limit-c") limit_c = std::atof(next());
        else if (a == "--no-gpu") gpu = false;
        else if (a == "--fma-cpus") { if (!parse_range(next(), fma_lo, fma_hi)) return 2; }
        else if (a == "--mem-cpus") { if (!parse_range(next(), mem_lo, mem_hi)) return 2; }
        else if (a == "--mem-mib") mem_mib = std::strtoul(next(), nullptr, 10);
        else if (a == "--npu-stats") npu_stats = next();
        else if (a == "--csv") csv_path = next();
        else if (a == "--report") report_path = next();
        else {
            std::fprintf(stderr,
                "usage: %s [--seconds N] [--limit-c T] [--fma-cpus 0-3|none] [--mem-cpus 4-7|none]\n"
                "          [--mem-mib M] [--no-gpu] [--npu-stats FILE] [--csv FILE] [--report FILE]\n", argv[0]);
            return a == "--help" ? 0 : 2;
        }
    }
    std::signal(SIGINT, [](int) { stop = true; });
    std::signal(SIGTERM, [](int) { stop = true; });

    std::vector<Zone> zones;
    for (auto& e : fs::directory_iterator("/sys/class/thermal"))
        if (e.path().filename().string().rfind("thermal_zone", 0) == 0) {
            std::ifstream t(e.path() / "type"); std::string ty; t >> ty;
            zones.push_back({ty, (e.path() / "temp").string()});
        }

    // The board's fan: the first hwmon with a fan1_input, and the thermal
    // cooling device that drives it (its state, 0 to max_state).
    std::string fan_rpm, fan_state;
    for (auto& e : fs::directory_iterator("/sys/class/hwmon"))
        if (fan_rpm.empty() && fs::exists(e.path() / "fan1_input")) fan_rpm = (e.path() / "fan1_input").string();
    for (auto& e : fs::directory_iterator("/sys/class/thermal")) {
        std::ifstream t(e.path() / "type"); std::string ty; t >> ty;
        if (fan_state.empty() && ty.find("fan") != std::string::npos) fan_state = (e.path() / "cur_state").string();
    }

    std::vector<std::thread> th;
    for (int c = fma_lo; c <= fma_hi; ++c) th.emplace_back(fma_burn, c);
    for (int c = mem_lo; c <= mem_hi; ++c) th.emplace_back(mem_burn, c, mem_mib << 20);
    if (gpu) th.emplace_back(gpu_burn, spv);
    while (gpu && !gpu_ready && !stop) std::this_thread::sleep_for(std::chrono::milliseconds(50));

    auto sum = [](Counter* c, int lo, int hi) { unsigned long long s = 0; for (int i = lo; i <= hi; ++i) s += c[i].v.load(); return s; };
    auto npu_now = [&]() { return npu_stats.empty() ? 0.0 : read_double(npu_stats, -1); };

    std::printf("heat: FMA on cpu%d-%d, streaming on cpu%d-%d (%zu MiB x 2 each), GPU %s, NPU %s; %d s, stop at %.0f C\n",
                fma_lo, fma_hi, mem_lo, mem_hi, mem_mib, gpu ? "on" : "off", npu_stats.empty() ? "not read" : npu_stats.c_str(), seconds, limit_c);
    std::printf("%5s %6s %6s %6s %6s  %5s %5s %5s %4s %5s %3s  %7s %7s %7s %7s\n", "t[s]", "cpu C", "gpu C", "ddr C", "nsp C",
                "cpu0", "cpu2", "cpu4", "gpu", "fan", "st", "A78 TF", "A55 GBs", "GPU TF", "NPU TF");
    std::FILE* csv = csv_path.empty() ? nullptr : std::fopen(csv_path.c_str(), "w");
    if (csv) std::fprintf(csv, "t_s,cpu_max_c,gpu_max_c,ddr_max_c,nsp_max_c,pmic_max_c,hottest_zone,cpu0_mhz,cpu2_mhz,cpu4_mhz,gpu_mhz,fan_rpm,fan_state,a78_tflops,a55_gbs,gpu_tflops,npu_tflops\n");

    struct Sample { double a78, a55, gpu, npu; };
    std::vector<Sample> samples;
    auto t0 = std::chrono::steady_clock::now(), tp = t0;
    unsigned long long pf = sum(fma_flops, 0, 63), pm = sum(mem_bytes, 0, 63), pg = gpu_flops.load();
    double pn = npu_now(); double peak = 0; std::string peak_zone; std::string stop_reason = "duration";
    for (int s = 1; !stop; ++s) {
        std::this_thread::sleep_until(t0 + std::chrono::seconds(s));
        auto tn = std::chrono::steady_clock::now(); double dt = std::chrono::duration<double>(tn - tp).count(); tp = tn;
        unsigned long long f = sum(fma_flops, 0, 63), m = sum(mem_bytes, 0, 63), g = gpu_flops.load(); double nn = npu_now();
        Sample x{(f - pf) / dt / 1e12, (m - pm) / dt / 1e9, (g - pg) / dt / 1e12, (nn >= 0 && pn >= 0) ? (nn - pn) / dt / 1e12 : 0};
        pf = f; pm = m; pg = g; if (nn >= 0) pn = nn;
        samples.push_back(x);
        double cpuM = 0, gpuM = 0, ddr = 0, nsp = 0, pmic = 0, hot = 0; std::string hz;
        for (auto& z : zones) {
            double c = read_long(z.path) / 1000.0;
            if (z.type.rfind("cpu", 0) == 0) cpuM = std::max(cpuM, c);
            else if (z.type.rfind("gpuss", 0) == 0) gpuM = std::max(gpuM, c);
            else if (z.type.rfind("ddrss", 0) == 0) ddr = std::max(ddr, c);
            else if (z.type.rfind("nsp", 0) == 0) nsp = std::max(nsp, c);
            else if (z.type.rfind("pmm", 0) == 0) pmic = std::max(pmic, c);
            if (c > hot) { hot = c; hz = z.type; }
        }
        if (hot > peak) { peak = hot; peak_zone = hz; }
        long f0 = read_long("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq") / 1000;
        long f2 = read_long("/sys/devices/system/cpu/cpu2/cpufreq/scaling_cur_freq") / 1000;
        long f4 = read_long("/sys/devices/system/cpu/cpu4/cpufreq/scaling_cur_freq") / 1000;
        long fg = read_long("/sys/class/devfreq/3d00000.gpu/cur_freq") / 1000000;
        long rpm = fan_rpm.empty() ? -1 : read_long(fan_rpm), fst = fan_state.empty() ? -1 : read_long(fan_state);
        std::printf("%5d %6.1f %6.1f %6.1f %6.1f  %5ld %5ld %5ld %4ld %5ld %3ld  %7.3f %7.2f %7.3f %7.3f\n",
                    s, cpuM, gpuM, ddr, nsp, f0, f2, f4, fg, rpm, fst, x.a78, x.a55, x.gpu, x.npu);
        std::fflush(stdout);
        if (csv) { std::fprintf(csv, "%d,%.1f,%.1f,%.1f,%.1f,%.1f,%s,%ld,%ld,%ld,%ld,%ld,%ld,%.4f,%.3f,%.4f,%.4f\n",
                                s, cpuM, gpuM, ddr, nsp, pmic, hz.c_str(), f0, f2, f4, fg, rpm, fst, x.a78, x.a55, x.gpu, x.npu); std::fflush(csv); }
        if (hot >= limit_c) { stop_reason = "limit: " + hz; stop = true; }
        if (s >= seconds) stop = true;
    }
    if (stop_reason == "duration" && (int)samples.size() < seconds) stop_reason = "interrupted";
    for (auto& t : th) t.join();
    if (csv) std::fclose(csv);

    // Summary: mean over the run, sustained (last 60 s), best second.
    auto stat = [&](auto get, double& mean, double& last, double& best) {
        mean = last = best = 0; if (samples.empty()) return;
        std::size_t n = samples.size(), from = n > 60 ? n - 60 : 0;
        for (std::size_t i = 0; i < n; ++i) { double v = get(samples[i]); mean += v; best = std::max(best, v); if (i >= from) last += v; }
        mean /= n; last /= (n - from);
    };
    std::ostringstream r;
    r << "| Engine | Load | Unit | Mean | Sustained (last 60 s) | Best second |\n|---|---|---|---:|---:|---:|\n";
    auto row = [&](const char* eng, const char* load, const char* unit, auto get, int prec) {
        double a, b, c; stat(get, a, b, c); char line[256];
        std::snprintf(line, sizeof line, "| %s | %s | %s | %.*f | %.*f | %.*f |\n", eng, load, unit, prec, a, prec, b, prec, c);
        r << line;
    };
    char lbl[96];
    if (fma_hi >= fma_lo) { std::snprintf(lbl, sizeof lbl, "%d x Cortex-A78C (cpu%d-%d)", fma_hi - fma_lo + 1, fma_lo, fma_hi);
        row(lbl, "NEON FP32 FMA", "TFLOP/s", [](const Sample& x) { return x.a78; }, 3); }
    if (mem_hi >= mem_lo) { std::snprintf(lbl, sizeof lbl, "%d x Cortex-A55 (cpu%d-%d)", mem_hi - mem_lo + 1, mem_lo, mem_hi);
        row(lbl, "DRAM streaming copy", "GB/s", [](const Sample& x) { return x.a55; }, 2); }
    if (gpu) row("Adreno 623", "Vulkan FP32 FMA", "TFLOP/s", [](const Sample& x) { return x.gpu; }, 3);
    if (!npu_stats.empty()) row("Hexagon NPU (HTP)", "QNN FP16 MatMul chain", "TFLOP/s", [](const Sample& x) { return x.npu; }, 3);
    char tail[256];
    std::snprintf(tail, sizeof tail, "\n%zu s, stopped by %s; peak %.1f C (%s)\n", samples.size(), stop_reason.c_str(), peak, peak_zone.c_str());
    r << tail;
    std::printf("\n%s", r.str().c_str());
    if (!report_path.empty()) { std::ofstream o(report_path); o << r.str(); }
}

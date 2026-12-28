// The CUDA kernels of the Jetson Orin Nano power virus. They are apart from
// heat.cpp because nvcc cannot parse GCC's arm_neon.h.
#include <cuda_runtime.h>
#include <cstddef>

// 8 FMA chains per thread, 32 FMAs per iteration, all in registers. m and c
// are arguments, so the compiler cannot fold them.
__global__ void fma_kernel(float* out, int iters, float m, float c) {
    const int id = blockIdx.x * blockDim.x + threadIdx.x;
    float a[8];
#pragma unroll
    for (int k = 0; k < 8; ++k) a[k] = (id & 255) * 1e-3f + 0.1f * k;
    for (int i = 0; i < iters; ++i) {
#pragma unroll
        for (int u = 0; u < 4; ++u) {
#pragma unroll
            for (int k = 0; k < 8; ++k) a[k] = fmaf(a[k], m, c);
        }
    }
    float s = 0;
#pragma unroll
    for (int k = 0; k < 8; ++k) s += a[k];
    out[id] = s;
}

__global__ void copy_kernel(float4* dst, const float4* src, int n) {
    for (int i = blockIdx.x * blockDim.x + threadIdx.x; i < n; i += gridDim.x * blockDim.x) dst[i] = src[i];
}

void launch_fma(float* out, int threads, int iters, cudaStream_t st) {
    fma_kernel<<<threads / 256, 256, 0, st>>>(out, iters, 0.999999f, 1e-6f);
}

void launch_copy(void* dst, const void* src, std::size_t bytes, cudaStream_t st) {
    copy_kernel<<<1024, 256, 0, st>>>(static_cast<float4*>(dst), static_cast<const float4*>(src), int(bytes / sizeof(float4)));
}

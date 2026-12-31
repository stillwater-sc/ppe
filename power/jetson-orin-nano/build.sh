#!/bin/sh
# Build heat on the Jetson Orin Nano itself (g++ and CUDA 12).
set -e
cd "$(dirname "$0")"
CUDA=${CUDA:-/usr/local/cuda}
"$CUDA/bin/nvcc" -O2 -std=c++17 -arch=sm_87 -c kernels.cu -o kernels.o
g++ -O2 -std=c++20 -mcpu=cortex-a78ae -Wall -I"$CUDA/include" heat.cpp kernels.o -o heat \
  -L"$CUDA/lib64" -Wl,-rpath,"$CUDA/lib64" -lcublas -lcudart -pthread

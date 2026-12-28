#!/bin/sh
# Build heat and its shader on the IQ-8275 itself (g++, glslc, Vulkan headers),
# and the NPU model if it is missing (needs the onnx package; it can also be
# made on another machine and copied over).
set -e
cd "$(dirname "$0")"
glslc -O --target-env=vulkan1.1 burn.comp -o burn.spv
g++ -O2 -std=c++20 -mcpu=cortex-a78c -Wall heat.cpp -o heat -lvulkan -pthread
[ -f npu_chain_2048_16.onnx ] || python3 make_npu_model.py 2048 16

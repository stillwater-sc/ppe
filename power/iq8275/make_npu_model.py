#!/usr/bin/env python3
"""npu_chain_<n>_<k>.onnx: X -> X W -> (X W) W ... k MatMuls with one shared n x n
weight, W ~ N(0, 1/n), so the values keep their size in FP16 along the chain."""
import sys
import numpy as np
import onnx
from onnx import TensorProto, helper, numpy_helper
n, k = int(sys.argv[1]), int(sys.argv[2])
w = (np.random.default_rng(1).standard_normal((n, n)) / np.sqrt(n)).astype(np.float32)
nodes = [helper.make_node("MatMul", ["X" if i == 0 else f"t{i}", "W"], ["Y" if i == k - 1 else f"t{i+1}"]) for i in range(k)]
g = helper.make_graph(nodes, "npu_chain",
                      [helper.make_tensor_value_info("X", TensorProto.FLOAT, [n, n])],
                      [helper.make_tensor_value_info("Y", TensorProto.FLOAT, [n, n])],
                      initializer=[numpy_helper.from_array(w, "W")])
m = helper.make_model(g, opset_imports=[helper.make_opsetid("", 17)]); m.ir_version = 9
onnx.checker.check_model(m); onnx.save(m, f"npu_chain_{n}_{k}.onnx"); print(f"npu_chain_{n}_{k}.onnx")

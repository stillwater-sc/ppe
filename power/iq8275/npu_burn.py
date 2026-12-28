#!/usr/bin/env python3
"""NPU part of the IQ-8275 power virus.

Runs npu_chain_<n>_<k>.onnx (make_npu_model.py) on the Hexagon NPU through
onnxruntime's QNN execution provider: HTP backend, FP16, burst performance
mode, CPU fallback disabled so nothing runs on the CPU by accident. It calls
the model back to back until SIGTERM, SIGINT or --seconds.

With --stats FILE it rewrites FILE after every call with the cumulative FLOP
count (2 n^3 k per call), which heat reads every second for its NPU column.

    npu_burn.py [--model npu_chain_2048_16.onnx] [--stats FILE] [--seconds S]
"""
import argparse
import os
import signal
import time
from pathlib import Path

import numpy as np
import onnxruntime as ort
import onnxruntime_qnn as oq

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument("--model", type=Path, default=Path(__file__).with_name("npu_chain_2048_16.onnx"))
ap.add_argument("--stats", type=Path)
ap.add_argument("--seconds", type=float, default=1e9)
a = ap.parse_args()
n, k = map(int, a.model.stem.split("_")[2:4])
flops_per_call = 2 * n**3 * k

stop = False
def on_signal(*_):
    global stop
    stop = True
signal.signal(signal.SIGTERM, on_signal)
signal.signal(signal.SIGINT, on_signal)

ort.register_execution_provider_library("QNNExecutionProvider", oq.get_library_path())
devices = [d for d in ort.get_ep_devices() if d.ep_name == "QNNExecutionProvider"]
os.environ.setdefault("ADSP_LIBRARY_PATH", "/usr/lib")   # the DSP-side libraries
so = ort.SessionOptions()
so.add_session_config_entry("session.disable_cpu_ep_fallback", "1")
so.add_provider_for_devices(devices, {"backend_path": "/usr/lib/libQnnHtp.so", "htp_performance_mode": "burst",
                                      "enable_htp_fp16_precision": "1"})
sess = ort.InferenceSession(str(a.model), so)
x = np.random.default_rng(2).standard_normal((n, n), dtype=np.float32)
y = sess.run(None, {"X": x})[0]
print(f"npu: ready, {a.model.name} on HTP, output finite {bool(np.isfinite(y).all())}, max |y| {np.abs(y).max():.2f}",
      flush=True)

def write_stats(total):
    if a.stats:
        tmp = a.stats.with_suffix(".tmp")
        tmp.write_text(f"{total}\n")
        os.replace(tmp, a.stats)   # atomic: the reader never sees a half-written file

write_stats(0)
t0 = tw = time.perf_counter()
calls = window = 0
while not stop and time.perf_counter() - t0 < a.seconds:
    sess.run(None, {"X": x})
    calls += 1
    window += 1
    write_stats(calls * flops_per_call)
    now = time.perf_counter()
    if now - tw >= 10:
        print(f"npu: {now - t0:6.0f} s  {window / (now - tw):5.2f} calls/s  "
              f"{window * flops_per_call / (now - tw) / 1e12:5.2f} TFLOP/s", flush=True)
        tw, window = now, 0
el = time.perf_counter() - t0
print(f"npu: {calls} calls in {el:.0f} s, {calls * flops_per_call / el / 1e12:.2f} TFLOP/s", flush=True)

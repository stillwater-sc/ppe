#!/bin/sh
# All engines of the IQ-8275 at once: npu_burn.py in the background, heat in
# the foreground (A78C FMA, A55 streaming, GPU). heat's exit (duration,
# temperature limit or Ctrl-C) stops the NPU load too.
#
#   ./heat_all.sh [heat options]      e.g. ./heat_all.sh --seconds 600 --csv run.csv --report run.md
#
# PYTHON is the interpreter with onnxruntime-qnn (default: ~/drone-bench-qnn-venv).
set -e
cd "$(dirname "$0")"
PYTHON=${PYTHON:-$HOME/drone-bench-qnn-venv/bin/python}
STATS=$(mktemp)
"$PYTHON" npu_burn.py --stats "$STATS" > npu.log 2>&1 &
NPU=$!
# The NPU load has normally exited by then: that must not become the exit status.
trap 'kill $NPU 2>/dev/null || true; rm -f "$STATS"' EXIT INT TERM
# Wait for the NPU session to load (graph preparation takes a few seconds).
i=0
until grep -q "^npu: ready" npu.log; do
  kill -0 $NPU 2>/dev/null || { cat npu.log >&2; echo "heat_all: npu_burn.py failed" >&2; exit 1; }
  i=$((i + 1)); [ $i -lt 120 ] || { echo "heat_all: NPU not ready after 60 s" >&2; exit 1; }
  sleep 0.5
done
./heat --npu-stats "$STATS" "$@"
kill $NPU 2>/dev/null || true
wait $NPU 2>/dev/null || true
grep "^npu:" npu.log

#!/bin/bash
# Run each load alone, then in combinations, for SECONDS_EACH seconds each (default 7),
# and print the median power, over-current events per second, clocks and
# throughput of each. One at a time: they share the power budget.
set -e
cd "$(dirname "$0")"
T=${SECONDS_EACH:-7}
[ "$T" -ge 3 ] || { echo "SECONDS_EACH must be at least 3" >&2; exit 2; }
OUT=$(mktemp -d); trap 'rm -rf "$OUT"' EXIT
# heat handles Ctrl-C itself and exits 0, so without this the next load would start.
trap 'echo "survey: interrupted" >&2; exit 130' INT
run() {
  local name=$1; shift
  ./heat --seconds "$T" --csv "$OUT/$name.csv" "$@" > "$OUT/$name.log" 2>&1 || { cat "$OUT/$name.log" >&2; exit 1; }
  # heat also exits 0 when it stops at its temperature limit, possibly at once.
  local rows=$(($(wc -l < "$OUT/$name.csv") - 1))
  [ "$rows" -ge 3 ] || { cat "$OUT/$name.log" >&2; echo "survey: $name stopped after $rows s, too short to measure" >&2; exit 1; }
  python3 - "$name" "$OUT/$name.csv" <<'PY'
import csv, sys
from statistics import median
rows = list(csv.DictReader(open(sys.argv[2])))
settled = rows[2:]                      # power takes about 2 s to settle
m = lambda k: median(float(r[k]) for r in settled)
oc = [round((int(rows[-1][k]) - int(rows[1][k])) / len(settled))
      for k in ("oc1_undervoltage", "oc2_average", "oc3_instantaneous")]
keys = list(rows[0])
print(f"{sys.argv[1]:20s} IN {m('vdd_in_w'):5.2f} W  CPU_GPU_CV {m('vdd_cpu_gpu_cv_w'):5.2f} W  SOC {m('vdd_soc_w'):4.2f} W  "
      f"oc1/2/3 per s {oc[0]}/{oc[1]}/{oc[2]}  MHz {m('cpu0_mhz'):.0f}/{m('cpu4_mhz'):.0f}/{m('gpu_mhz'):.0f}  "
      + "  ".join(f"{k} {m(k):.3f}" for k in keys[keys.index("cooling_active") + 1:]))
PY
}
IDLE="--fma-cpus none --mem-cpus none"
run cpu_fma        --gpu none --fma-cpus 0-5 --mem-cpus none
run cpu_stream     --gpu none --fma-cpus none --mem-cpus 0-5
run gpu_fma        $IDLE --gpu fma
run gpu_gemm       $IDLE --gpu gemm
run gpu_copy       $IDLE --gpu copy
run gpu_gemm+copy  $IDLE --gpu gemm,copy
run gpu_fma+copy   $IDLE --gpu fma,copy
run cpu_fma+gemm   --fma-cpus 0-5 --mem-cpus none --gpu gemm
run all_fma        --gpu fma
run all_gemm       --gpu gemm

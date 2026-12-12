#!/usr/bin/env bash
# Smoke test for the three compute modes of lego_bench.
#
#   scripts/smoke_modes.sh [path/to/lego_bench]
#
# 1. CPU only      one thread
# 2. Multi-core    OpenMP teams of 2 and 4, results must equal the 1-thread run
# 3. CUDA          GPU color matching, results must equal the CPU run
#
# The CUDA step is skipped when the binary has no CUDA backend or no GPU is
# visible. Set SMOKE_REQUIRE_CUDA=1 to turn that skip into a failure (use it in
# a GPU pod). Uses the built-in smoke catalog unless SMOKE_USE_DB=1, in which
# case LEGO_DB_PATH (or data/bricks.db) is used.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BENCH="${1:-$ROOT/native/build/lego_bench}"
if [[ ! -x "$BENCH" ]]; then
  echo "lego_bench not found at $BENCH (run: make build)" >&2
  exit 1
fi

OUT="${SMOKE_OUT:-$(mktemp -d "${TMPDIR:-/tmp}/lego-smoke.XXXXXX")}"
mkdir -p "$OUT"

if [[ "${SMOKE_USE_DB:-0}" == "1" ]]; then
  CATALOG=()
else
  CATALOG=(--smoke-catalog)
fi

WORKLOAD=(
  --input pattern:solid --input pattern:stripes --input pattern:checker
  --input pattern:gradient --input pattern:noise
  --sizes 8,16,32 --solvers greedy,anneal,dlx --repeats 2
  --seed 8420 --anneal-iters 1000 --solver-budget-ms 60000
)
if [[ -f "$ROOT/samples/BackgroundSS.png" ]]; then
  WORKLOAD+=(--input "$ROOT/samples/BackgroundSS.png")
fi

fail() {
  echo "SMOKE FAILED: $*" >&2
  exit 1
}

# run_case <name> [extra lego_bench args...]; prints the results digest.
run_case() {
  local name="$1"
  shift
  local log="$OUT/$name.log"
  if ! "$BENCH" run "${CATALOG[@]}" "${WORKLOAD[@]}" --quiet \
      --out "$OUT/$name" --run-id "smoke-$name" "$@" >"$log" 2>&1; then
    cat "$log" >&2
    fail "$name exited non-zero"
  fi
  grep -q 'reproducible=yes' "$log" || { cat "$log" >&2; fail "$name hit a wall-clock guard"; }
  local digest
  digest="$(sed -n 's/.*results_digest=\([0-9a-f]*\).*/\1/p' "$log")"
  [[ -n "$digest" ]] || { cat "$log" >&2; fail "$name printed no digest"; }
  echo "$digest"
}

team_of() {
  sed -n 's/.*team_size=\([0-9]*\) solve_batch_ms.*/\1/p' "$OUT/$1.log"
}

batch_ms_of() {
  sed -n 's/.*solve_batch_ms=\([0-9.e+]*\).*/\1/p' "$OUT/$1.log"
}

INFO="$("$BENCH" info)"
echo "$INFO" >"$OUT/info.json"
has_openmp=no
has_cuda_build=no
has_cuda_device=no
grep -q '"openmp": true' <<<"$INFO" && has_openmp=yes
grep -q '"compiled": true' <<<"$INFO" && has_cuda_build=yes
grep -q '"available": true' <<<"$INFO" && has_cuda_device=yes
echo "lego_bench: openmp=$has_openmp cuda_build=$has_cuda_build cuda_device=$has_cuda_device"
echo "output: $OUT"

echo "== 1. CPU only (1 thread) =="
ref="$(run_case cpu-1 --threads 1 --expect-threads 1)"
echo "   digest $ref  batch_ms $(batch_ms_of cpu-1)"

echo "== 2. Multi-core (OpenMP) =="
if [[ "$has_openmp" == yes ]]; then
  for n in 2 4; do
    d="$(run_case "omp-$n" --threads "$n" --expect-threads "$n")"
    [[ "$(team_of "omp-$n")" == "$n" ]] || fail "omp-$n ran with team $(team_of "omp-$n")"
    [[ "$d" == "$ref" ]] || fail "omp-$n digest $d differs from 1-thread digest $ref"
    echo "   $n threads: digest matches  batch_ms $(batch_ms_of "omp-$n")"
  done
  # The Kubernetes path: team size comes from OMP_NUM_THREADS, not a flag.
  d="$(OMP_NUM_THREADS=2 run_case omp-env-2 --expect-threads 2)"
  [[ "$d" == "$ref" ]] || fail "OMP_NUM_THREADS=2 digest $d differs from $ref"
  echo "   OMP_NUM_THREADS=2: digest matches"
else
  echo "   skipped: built without OpenMP"
fi

echo "== 3. CUDA color matching =="
if [[ "$has_cuda_device" == yes ]]; then
  d="$(run_case cuda --threads 1 --match-backend cuda)"
  [[ "$d" == "$ref" ]] || fail "cuda digest $d differs from cpu digest $ref"
  echo "   cuda matching: digest matches the CPU run"
  "$BENCH" match-bench "${CATALOG[@]}" --backends cuda --pixels 4096,1048576,8388608 \
    --out "$OUT/match-bench.jsonl" | tee "$OUT/match-bench.log"
else
  if [[ "$has_cuda_build" == yes ]]; then
    reason="CUDA build, but no usable GPU on this machine"
    # A CUDA build without a GPU must still run the CPU path and say so.
    d="$(run_case cuda-auto --threads 1 --match-backend auto)"
    [[ "$d" == "$ref" ]] || fail "auto backend digest $d differs from $ref"
    if "$BENCH" run "${CATALOG[@]}" --input pattern:solid --sizes 8 --solvers greedy \
        --match-backend cuda >"$OUT/cuda-required.log" 2>&1; then
      fail "--match-backend cuda succeeded without a GPU"
    fi
    echo "   auto fell back to cpu with the same digest; explicit cuda is refused"
  else
    reason="binary built without CUDA"
  fi
  if [[ "${SMOKE_REQUIRE_CUDA:-0}" == "1" ]]; then
    fail "SMOKE_REQUIRE_CUDA=1 but $reason"
  fi
  echo "   skipped: $reason"
  "$BENCH" match-bench "${CATALOG[@]}" --pixels 4096,262144 \
    --out "$OUT/match-bench.jsonl" | tee "$OUT/match-bench.log"
fi

echo "SMOKE OK ($OUT)"

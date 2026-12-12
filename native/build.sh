#!/usr/bin/env bash
# Configure, build and test the native engine.
#
#   bash native/build.sh                         multi-core build (OpenMP on, CUDA off)
#   LEGO_ENABLE_OPENMP=OFF bash native/build.sh  CPU-only build, no OpenMP runtime
#   LEGO_ENABLE_CUDA=ON bash native/build.sh     adds the CUDA color-matching backend
#
# BUILD_DIR overrides the output directory (default native/build).
# SKIP_TESTS=1 builds without running the tests.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
export CXX="${CXX:-/usr/bin/g++}"
export CC="${CC:-/usr/bin/gcc}"
if ! command -v "${CXX}" >/dev/null 2>&1; then
  CXX="$(command -v c++)"
fi
BUILD_DIR="${BUILD_DIR:-$ROOT/native/build}"
OPENMP="${LEGO_ENABLE_OPENMP:-ON}"
CUDA="${LEGO_ENABLE_CUDA:-OFF}"

if [[ "$CUDA" == "ON" ]] && ! command -v nvcc >/dev/null 2>&1 && [[ -x /usr/local/cuda/bin/nvcc ]]; then
  export PATH="/usr/local/cuda/bin:$PATH"
fi

cmake -S "$ROOT/native" -B "$BUILD_DIR" -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_COMPILER="$CXX" \
  -DLEGO_ENABLE_OPENMP="$OPENMP" -DLEGO_ENABLE_CUDA="$CUDA"
JOBS="$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 4)"
cmake --build "$BUILD_DIR" -j"$JOBS"

if [[ "${SKIP_TESTS:-0}" == "1" ]]; then
  exit 0
fi
"$BUILD_DIR/lego_native_tests"
"$BUILD_DIR/lego_host_tests"
"$BUILD_DIR/lego_bench_tests"
bash "$ROOT/scripts/smoke_modes.sh" "$BUILD_DIR/lego_bench"

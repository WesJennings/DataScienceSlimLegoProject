#pragma once

#include "lego/color_matcher.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace lego {

/**
 * Where the nearest-palette-color search runs. Every backend returns exactly
 * the indices `nearestIndex()` returns, so the solvers see the same grid no
 * matter which one produced it.
 */
enum class MatchBackend {
  /** Upstream serial loop over `nearestIndex()`. The reference. */
  Cpu,
  /** Same per-pixel code, OpenMP `parallel for` over pixels. */
  OpenMp,
  /** CUDA kernel proposes an index per pixel, the host re-checks near-ties. */
  Cuda,
};

const char* matchBackendName(MatchBackend backend);

struct MatchBackendInfo {
  bool openmpCompiled = false;
  bool cudaCompiled = false;
  /** True only when a CUDA build also found a usable device at runtime. */
  bool cudaAvailable = false;
  std::string cudaDevice;
  /** Why CUDA is unavailable, empty when it is available. */
  std::string cudaReason;
};

/** Compile-time facts only; never touches the GPU. */
bool matchOpenMpCompiled();
bool matchCudaCompiled();
/**
 * GPU architectures the kernel was precompiled for, such as "75,80,86". Other
 * GPUs compile it from PTX at the first launch. Empty without CUDA.
 */
std::string matchCudaArchitectures();

/** Probes the CUDA device on first call (creates the context), then caches. */
const MatchBackendInfo& matchBackendInfo();

struct ResolvedMatchBackend {
  MatchBackend backend = MatchBackend::Cpu;
  /** Set when "auto" chose something other than CUDA. */
  std::string note;
};

/**
 * Accepts "cpu", "openmp", "cuda" or "auto". "auto" picks CUDA when a device
 * is usable and the CPU reference otherwise. An explicit backend that cannot
 * run throws, so a benchmark never silently measures a different backend.
 */
ResolvedMatchBackend resolveMatchBackend(const std::string& requested);

struct MatchStats {
  std::string backend;
  std::string device;
  int64_t pixels = 0;
  /** Threads used by the OpenMP backend, or by the CUDA backend's host re-check; otherwise 1. */
  int threads = 1;
  double totalMs = 0;
  /** CUDA only: host-to-device copy, kernel, device-to-host copy, host re-check. */
  double uploadMs = 0;
  double kernelMs = 0;
  double downloadMs = 0;
  double recheckMs = 0;
  /** CUDA only: pixels whose top two candidates were too close to trust the GPU. */
  int64_t rechecked = 0;
};

/** Palette index per pixel for `n` ARGB pixels. */
std::vector<int> matchPixels(MatchBackend backend, const int* argb, size_t n,
                             const std::vector<PaletteEntry>& palette,
                             MatchStats* stats = nullptr);

/** `matchImage()` equivalent on a chosen backend. */
MatchResult matchImageWith(MatchBackend backend, const int* studArgb, int width, int height,
                           const std::vector<PaletteEntry>& palette,
                           MatchStats* stats = nullptr);

namespace detail {

/**
 * Runs the CUDA kernel body on the host, then the same host re-check the CUDA
 * backend uses. `distanceNoise` scales every candidate distance by a pseudo-
 * random factor in [1 - noise, 1 + noise] to stand in for GPU rounding that
 * differs from the host. Tests use it to prove the re-check keeps the output
 * identical to the reference without needing a GPU.
 */
std::vector<int> matchPixelsKernelOnHost(const int* argb, size_t n,
                                         const std::vector<PaletteEntry>& palette,
                                         float distanceNoise = 0.0f,
                                         MatchStats* stats = nullptr);

}  // namespace detail

}  // namespace lego

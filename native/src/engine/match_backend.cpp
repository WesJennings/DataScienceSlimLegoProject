#include "lego/match_backend.hpp"

#include "match_cuda.hpp"
#include "match_kernel.hpp"

#include <chrono>
#include <mutex>
#include <stdexcept>

#if defined(_OPENMP)
#include <omp.h>
#endif

namespace lego {
namespace {

using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

/**
 * Palette laid out for the kernel: structure-of-arrays OKLab, with entries
 * that share exact coordinates collapsed onto the first one. The reference
 * keeps the first minimum on ties, so mapping back through `firstIndex`
 * gives the same answer, and duplicate colors never look like a near-tie.
 */
struct KernelPalette {
  std::vector<float> L;
  std::vector<float> A;
  std::vector<float> B;
  std::vector<int> firstIndex;
  float linear[256];
};

KernelPalette buildKernelPalette(const std::vector<PaletteEntry>& palette) {
  KernelPalette kp;
  for (int c = 0; c < 256; c++) {
    kp.linear[c] = srgbChannelToLinear(c);
  }
  for (size_t i = 0; i < palette.size(); i++) {
    const OkLab& ok = palette[i].ok;
    bool duplicate = false;
    for (size_t j = 0; j < kp.L.size(); j++) {
      if (kp.L[j] == ok.L && kp.A[j] == ok.a && kp.B[j] == ok.b) {
        duplicate = true;
        break;
      }
    }
    if (!duplicate) {
      kp.L.push_back(ok.L);
      kp.A.push_back(ok.a);
      kp.B.push_back(ok.b);
      kp.firstIndex.push_back(static_cast<int>(i));
    }
  }
  return kp;
}

/** Below this many pixels a thread team costs more than the re-check itself. */
constexpr int64_t kParallelRecheckMin = 1 << 16;

/**
 * Turns encoded kernel output into final indices; near-ties go to the
 * reference. Each pixel is independent, so large batches use the OpenMP team.
 * `threads` receives the team size used.
 */
int64_t decodeAndRecheck(const std::vector<int32_t>& encoded, const int* argb,
                         const std::vector<PaletteEntry>& palette, const KernelPalette& kp,
                         std::vector<int>& out, int* threads) {
  int64_t rechecked = 0;
  int team = 1;
  const int64_t n = static_cast<int64_t>(encoded.size());
#if defined(_OPENMP)
#pragma omp parallel if (n >= kParallelRecheckMin)
  {
#pragma omp single
    team = omp_get_num_threads();
#pragma omp for schedule(dynamic, 8192) reduction(+ : rechecked)
    for (int64_t i = 0; i < n; i++) {
      int32_t e = encoded[static_cast<size_t>(i)];
      if (e < 0) {
        out[static_cast<size_t>(i)] = nearestIndex(argb[i], palette);
        rechecked++;
      } else {
        out[static_cast<size_t>(i)] = kp.firstIndex[static_cast<size_t>(e)];
      }
    }
  }
#else
  for (int64_t i = 0; i < n; i++) {
    int32_t e = encoded[static_cast<size_t>(i)];
    if (e < 0) {
      out[static_cast<size_t>(i)] = nearestIndex(argb[i], palette);
      rechecked++;
    } else {
      out[static_cast<size_t>(i)] = kp.firstIndex[static_cast<size_t>(e)];
    }
  }
#endif
  if (threads) {
    *threads = team;
  }
  return rechecked;
}

void requirePalette(const std::vector<PaletteEntry>& palette) {
  if (palette.empty()) {
    throw std::invalid_argument("color matching needs a non-empty palette");
  }
}

std::vector<int> matchCuda(const int* argb, size_t n, const std::vector<PaletteEntry>& palette,
                           MatchStats* stats) {
  const MatchBackendInfo& info = matchBackendInfo();
  if (!info.cudaAvailable) {
    throw std::runtime_error("CUDA match backend unavailable: " + info.cudaReason);
  }
  KernelPalette kp = buildKernelPalette(palette);
  std::vector<int32_t> encoded(n);
  cudaimpl::Timings timings;
  static_assert(sizeof(int) == sizeof(uint32_t), "ARGB pixels must be 32-bit");
  cudaimpl::matchEncoded(reinterpret_cast<const uint32_t*>(argb), n, kp.linear, kp.L.data(),
                         kp.A.data(), kp.B.data(), static_cast<int>(kp.L.size()),
                         matchkernel::kRecheckMargin, encoded.data(), &timings);
  std::vector<int> out(n);
  auto t0 = Clock::now();
  int recheckThreads = 1;
  int64_t rechecked = decodeAndRecheck(encoded, argb, palette, kp, out, &recheckThreads);
  if (stats) {
    stats->threads = recheckThreads;
    stats->device = info.cudaDevice;
    stats->uploadMs = timings.uploadMs;
    stats->kernelMs = timings.kernelMs;
    stats->downloadMs = timings.downloadMs;
    stats->recheckMs = msSince(t0);
    stats->rechecked = rechecked;
  }
  return out;
}

}  // namespace

const char* matchBackendName(MatchBackend backend) {
  switch (backend) {
    case MatchBackend::Cpu:
      return "cpu";
    case MatchBackend::OpenMp:
      return "openmp";
    case MatchBackend::Cuda:
      return "cuda";
  }
  return "unknown";
}

bool matchOpenMpCompiled() {
#if defined(_OPENMP)
  return true;
#else
  return false;
#endif
}

bool matchCudaCompiled() {
  return cudaimpl::compiled();
}

std::string matchCudaArchitectures() {
  return cudaimpl::architectures();
}

const MatchBackendInfo& matchBackendInfo() {
  static std::once_flag once;
  static MatchBackendInfo info;
  std::call_once(once, [] {
    info.openmpCompiled = matchOpenMpCompiled();
    info.cudaCompiled = matchCudaCompiled();
    info.cudaAvailable = cudaimpl::probe(&info.cudaDevice, &info.cudaReason);
    if (info.cudaAvailable) {
      info.cudaReason.clear();
    }
  });
  return info;
}

ResolvedMatchBackend resolveMatchBackend(const std::string& requested) {
  ResolvedMatchBackend out;
  if (requested == "cpu") {
    out.backend = MatchBackend::Cpu;
    return out;
  }
  if (requested == "openmp" || requested == "omp") {
#if defined(_OPENMP)
    out.backend = MatchBackend::OpenMp;
    return out;
#else
    throw std::runtime_error(
        "openmp match backend requested but this binary was built without OpenMP");
#endif
  }
  if (requested == "cuda") {
    const MatchBackendInfo& info = matchBackendInfo();
    if (!info.cudaAvailable) {
      throw std::runtime_error("cuda match backend requested but unavailable: " +
                               info.cudaReason);
    }
    out.backend = MatchBackend::Cuda;
    return out;
  }
  if (requested == "auto") {
    const MatchBackendInfo& info = matchBackendInfo();
    if (info.cudaAvailable) {
      out.backend = MatchBackend::Cuda;
    } else {
      out.backend = MatchBackend::Cpu;
      out.note = "auto fell back to cpu: " + info.cudaReason;
    }
    return out;
  }
  throw std::invalid_argument("unknown match backend: " + requested +
                              " (expected cpu, openmp, cuda or auto)");
}

std::vector<int> matchPixels(MatchBackend backend, const int* argb, size_t n,
                             const std::vector<PaletteEntry>& palette, MatchStats* stats) {
  requirePalette(palette);
  if (stats) {
    *stats = MatchStats{};
    stats->backend = matchBackendName(backend);
    stats->pixels = static_cast<int64_t>(n);
  }
  auto t0 = Clock::now();
  std::vector<int> out;
  switch (backend) {
    case MatchBackend::Cpu: {
      out.resize(n);
      for (size_t i = 0; i < n; i++) {
        out[i] = nearestIndex(argb[i], palette);
      }
      break;
    }
    case MatchBackend::OpenMp: {
#if defined(_OPENMP)
      out.resize(n);
      int threads = 1;
      const int64_t count = static_cast<int64_t>(n);
#pragma omp parallel
      {
#pragma omp single
        threads = omp_get_num_threads();
#pragma omp for schedule(static)
        for (int64_t i = 0; i < count; i++) {
          out[static_cast<size_t>(i)] = nearestIndex(argb[i], palette);
        }
      }
      if (stats) {
        stats->threads = threads;
      }
      break;
#else
      throw std::runtime_error("openmp match backend unavailable: built without OpenMP");
#endif
    }
    case MatchBackend::Cuda: {
      out = matchCuda(argb, n, palette, stats);
      break;
    }
  }
  if (stats) {
    stats->totalMs = msSince(t0);
  }
  return out;
}

MatchResult matchImageWith(MatchBackend backend, const int* studArgb, int width, int height,
                           const std::vector<PaletteEntry>& palette, MatchStats* stats) {
  if (width < 0 || height < 0) {
    throw std::invalid_argument("image dimensions must not be negative");
  }
  const size_t n = static_cast<size_t>(width) * static_cast<size_t>(height);
  MatchResult out;
  out.paletteIndex = matchPixels(backend, studArgb, n, palette, stats);
  out.matchedArgb.resize(n);
  for (size_t i = 0; i < n; i++) {
    const PaletteEntry& el = palette[static_cast<size_t>(out.paletteIndex[i])];
    out.matchedArgb[i] = (0xFF << 24) | (el.r << 16) | (el.g << 8) | el.b;
  }
  return out;
}

namespace detail {

std::vector<int> matchPixelsKernelOnHost(const int* argb, size_t n,
                                         const std::vector<PaletteEntry>& palette,
                                         float distanceNoise, MatchStats* stats) {
  requirePalette(palette);
  auto t0 = Clock::now();
  KernelPalette kp = buildKernelPalette(palette);
  std::vector<int32_t> encoded(n);
  const int count = static_cast<int>(kp.L.size());
  for (size_t i = 0; i < n; i++) {
    uint32_t seed = distanceNoise > 0.0f ? static_cast<uint32_t>(i) * 2654435761u + 1u : 0u;
    if (distanceNoise > 0.0f && seed == 0u) {
      seed = 1u;
    }
    encoded[i] = matchkernel::matchPixelEncoded(static_cast<uint32_t>(argb[i]), kp.linear,
                                                kp.L.data(), kp.A.data(), kp.B.data(), count,
                                                matchkernel::kRecheckMargin, distanceNoise,
                                                seed);
  }
  std::vector<int> out(n);
  int recheckThreads = 1;
  int64_t rechecked = decodeAndRecheck(encoded, argb, palette, kp, out, &recheckThreads);
  if (stats) {
    *stats = MatchStats{};
    stats->threads = recheckThreads;
    stats->backend = "kernel-on-host";
    stats->pixels = static_cast<int64_t>(n);
    stats->rechecked = rechecked;
    stats->totalMs = msSince(t0);
  }
  return out;
}

}  // namespace detail

}  // namespace lego

#pragma once

// Narrow host-side interface to the CUDA translation unit. Implemented by
// match_cuda.cu when LEGO_ENABLE_CUDA=ON and by match_cuda_stub.cpp otherwise,
// so the rest of the engine never includes a CUDA header.

#include <cstddef>
#include <cstdint>
#include <string>

namespace lego {
namespace cudaimpl {

struct Timings {
  double uploadMs = 0;
  double kernelMs = 0;
  double downloadMs = 0;
};

/** True when this binary was built with the CUDA kernel. */
bool compiled();

/** CMAKE_CUDA_ARCHITECTURES of the build, comma-separated; empty in the stub. */
std::string architectures();

/**
 * Creates the CUDA context on device 0 if needed. Returns false and fills
 * `reason` when no device is usable. Never throws.
 */
bool probe(std::string* device, std::string* reason);

/**
 * Runs matchkernel::matchPixelEncoded for `n` pixels on the device and copies
 * the encoded results into `out`. Serialized internally, so it is safe to call
 * from several threads. Throws std::runtime_error on any CUDA failure.
 */
void matchEncoded(const uint32_t* argb, size_t n, const float* linear256, const float* palL,
                  const float* palA, const float* palB, int count, float recheckMargin,
                  int32_t* out, Timings* timings);

}  // namespace cudaimpl
}  // namespace lego

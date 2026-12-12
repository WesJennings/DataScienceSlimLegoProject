#pragma once

// Per-pixel nearest-palette search shared by the CUDA kernel and its host
// stand-in. Compiled by both nvcc and the host C++ compiler, so it sticks to
// plain C-style code.

#include <cmath>
#include <cstdint>

#if defined(__CUDACC__)
#define LEGO_KERNEL_FN __host__ __device__ inline
#else
#define LEGO_KERNEL_FN inline
#endif

namespace lego {
namespace matchkernel {

/**
 * Candidates closer than this (squared OKLab distance) are handed back to the
 * host reference. GPU and host float math can differ by a few ULP in cbrt and
 * in contracted multiply-adds, which moves a squared distance by under 1e-5.
 * The margin leaves a factor of ten on top of that.
 *
 * It is deliberately wide: 2.8% of random pixels are re-checked with the
 * 69-color catalog palette (0.29% at 1e-5). Lower it only after measuring
 * the largest device-vs-host difference on a real GPU; a margin below that
 * difference silently breaks the "identical to the CPU" guarantee.
 */
constexpr float kRecheckMargin = 1e-4f;

/** Pixels per kernel launch; bounds device memory to ~128 MiB of buffers. */
constexpr int kMaxPixelsPerLaunch = 1 << 24;

/**
 * Returns the palette slot for one pixel, or its bitwise complement when the
 * runner-up is within `recheckMargin` and the host must decide.
 *
 * `linear` is the 256-entry sRGB-to-linear table built on the host with the
 * reference transfer function. `palL/palA/palB` are the palette's OKLab
 * coordinates, also computed on the host. `noiseSeed` != 0 perturbs each
 * distance by up to `noise` (host tests only).
 */
LEGO_KERNEL_FN int32_t matchPixelEncoded(uint32_t argb, const float* linear, const float* palL,
                                         const float* palA, const float* palB, int count,
                                         float recheckMargin, float noise, uint32_t noiseSeed) {
  float lr = linear[(argb >> 16) & 0xFFu];
  float lg = linear[(argb >> 8) & 0xFFu];
  float lb = linear[argb & 0xFFu];

  float l = cbrtf(0.4122214708f * lr + 0.5363325363f * lg + 0.0514459929f * lb);
  float m = cbrtf(0.2119034982f * lr + 0.6806995451f * lg + 0.1073969566f * lb);
  float s = cbrtf(0.0883024619f * lr + 0.2817188376f * lg + 0.6309787005f * lb);

  float qL = 0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s;
  float qA = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
  float qB = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;

  int best = 0;
  float bestDist = 3.0e38f;
  float secondDist = 3.0e38f;
  uint32_t rng = noiseSeed;
  for (int i = 0; i < count; i++) {
    float dL = qL - palL[i];
    float dA = qA - palA[i];
    float dB = qB - palB[i];
    float dist = dL * dL + dA * dA + dB * dB;
    if (noiseSeed != 0u) {
      rng = rng * 1664525u + 1013904223u;
      float unit = static_cast<float>(rng >> 8) * (1.0f / 16777216.0f);
      dist *= 1.0f + noise * (2.0f * unit - 1.0f);
    }
    if (dist < bestDist) {
      secondDist = bestDist;
      bestDist = dist;
      best = i;
    } else if (dist < secondDist) {
      secondDist = dist;
    }
  }
  return (secondDist - bestDist < recheckMargin) ? ~best : best;
}

}  // namespace matchkernel
}  // namespace lego

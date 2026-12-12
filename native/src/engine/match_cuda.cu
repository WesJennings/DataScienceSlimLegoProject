#include "match_cuda.hpp"
#include "match_kernel.hpp"

#include <cuda_runtime.h>

#include <algorithm>
#include <chrono>
#include <mutex>
#include <stdexcept>
#include <string>

namespace lego {
namespace cudaimpl {
namespace {

constexpr int kThreadsPerBlock = 256;

__global__ void matchKernel(const uint32_t* argb, int n, const float* linear, const float* palL,
                            const float* palA, const float* palB, int count,
                            float recheckMargin, int32_t* out) {
  int i = blockIdx.x * blockDim.x + threadIdx.x;
  if (i < n) {
    out[i] = matchkernel::matchPixelEncoded(argb[i], linear, palL, palA, palB, count,
                                            recheckMargin, 0.0f, 0u);
  }
}

void check(cudaError_t err, const char* what) {
  if (err != cudaSuccess) {
    throw std::runtime_error(std::string("CUDA ") + what + " failed: " +
                             cudaGetErrorString(err));
  }
}

template <typename T>
class DeviceArray {
 public:
  DeviceArray(size_t count, const char* what) {
    check(cudaMalloc(&ptr_, count * sizeof(T)), what);
  }
  DeviceArray(const DeviceArray&) = delete;
  DeviceArray& operator=(const DeviceArray&) = delete;
  ~DeviceArray() {
    if (ptr_) {
      cudaFree(ptr_);
    }
  }
  T* get() const { return static_cast<T*>(ptr_); }

 private:
  void* ptr_ = nullptr;
};

double msSince(std::chrono::steady_clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0)
      .count();
}

std::mutex& deviceMutex() {
  static std::mutex m;
  return m;
}

}  // namespace

bool compiled() {
  return true;
}

std::string architectures() {
#if defined(LEGO_CUDA_ARCHITECTURES)
  return LEGO_CUDA_ARCHITECTURES;
#else
  return "";
#endif
}

bool probe(std::string* device, std::string* reason) {
  std::lock_guard<std::mutex> lock(deviceMutex());
  int count = 0;
  cudaError_t err = cudaGetDeviceCount(&count);
  if (err != cudaSuccess) {
    if (reason) {
      *reason = std::string("cudaGetDeviceCount: ") + cudaGetErrorString(err);
    }
    return false;
  }
  if (count < 1) {
    if (reason) {
      *reason = "no CUDA device visible to this process";
    }
    return false;
  }
  err = cudaSetDevice(0);
  if (err == cudaSuccess) {
    // Forces context creation so a broken driver shows up here, not mid-benchmark.
    err = cudaFree(nullptr);
  }
  if (err != cudaSuccess) {
    if (reason) {
      *reason = std::string("CUDA context creation: ") + cudaGetErrorString(err);
    }
    return false;
  }
  cudaDeviceProp prop;
  if (cudaGetDeviceProperties(&prop, 0) == cudaSuccess && device) {
    *device = std::string(prop.name) + " (" +
              std::to_string(prop.totalGlobalMem / (1024 * 1024)) + " MiB, sm_" +
              std::to_string(prop.major) + std::to_string(prop.minor) + ")";
  }
  return true;
}

void matchEncoded(const uint32_t* argb, size_t n, const float* linear256, const float* palL,
                  const float* palA, const float* palB, int count, float recheckMargin,
                  int32_t* out, Timings* timings) {
  if (n == 0) {
    return;
  }
  if (count < 1) {
    throw std::runtime_error("CUDA match needs a non-empty palette");
  }
  std::lock_guard<std::mutex> lock(deviceMutex());
  check(cudaSetDevice(0), "cudaSetDevice");

  const size_t chunkCap = std::min(n, static_cast<size_t>(matchkernel::kMaxPixelsPerLaunch));
  DeviceArray<float> dLinear(256, "cudaMalloc(linear)");
  DeviceArray<float> dPalL(static_cast<size_t>(count), "cudaMalloc(palette L)");
  DeviceArray<float> dPalA(static_cast<size_t>(count), "cudaMalloc(palette a)");
  DeviceArray<float> dPalB(static_cast<size_t>(count), "cudaMalloc(palette b)");
  DeviceArray<uint32_t> dArgb(chunkCap, "cudaMalloc(pixels)");
  DeviceArray<int32_t> dOut(chunkCap, "cudaMalloc(result)");

  Timings local;
  auto t0 = std::chrono::steady_clock::now();
  const size_t palBytes = static_cast<size_t>(count) * sizeof(float);
  check(cudaMemcpy(dLinear.get(), linear256, 256 * sizeof(float), cudaMemcpyHostToDevice),
        "cudaMemcpy(linear)");
  check(cudaMemcpy(dPalL.get(), palL, palBytes, cudaMemcpyHostToDevice), "cudaMemcpy(palette)");
  check(cudaMemcpy(dPalA.get(), palA, palBytes, cudaMemcpyHostToDevice), "cudaMemcpy(palette)");
  check(cudaMemcpy(dPalB.get(), palB, palBytes, cudaMemcpyHostToDevice), "cudaMemcpy(palette)");
  local.uploadMs += msSince(t0);

  for (size_t offset = 0; offset < n; offset += chunkCap) {
    const size_t len = std::min(chunkCap, n - offset);

    t0 = std::chrono::steady_clock::now();
    check(cudaMemcpy(dArgb.get(), argb + offset, len * sizeof(uint32_t),
                     cudaMemcpyHostToDevice),
          "cudaMemcpy(pixels)");
    local.uploadMs += msSince(t0);

    t0 = std::chrono::steady_clock::now();
    const unsigned blocks =
        static_cast<unsigned>((len + kThreadsPerBlock - 1) / kThreadsPerBlock);
    matchKernel<<<blocks, kThreadsPerBlock>>>(dArgb.get(), static_cast<int>(len),
                                              dLinear.get(), dPalL.get(), dPalA.get(),
                                              dPalB.get(), count, recheckMargin, dOut.get());
    check(cudaGetLastError(), "kernel launch");
    check(cudaDeviceSynchronize(), "kernel execution");
    local.kernelMs += msSince(t0);

    t0 = std::chrono::steady_clock::now();
    check(cudaMemcpy(out + offset, dOut.get(), len * sizeof(int32_t), cudaMemcpyDeviceToHost),
          "cudaMemcpy(result)");
    local.downloadMs += msSince(t0);
  }
  if (timings) {
    *timings = local;
  }
}

}  // namespace cudaimpl
}  // namespace lego

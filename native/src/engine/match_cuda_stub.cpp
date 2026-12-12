#include "match_cuda.hpp"

#include <stdexcept>

namespace lego {
namespace cudaimpl {

bool compiled() {
  return false;
}

std::string architectures() {
  return "";
}

bool probe(std::string* device, std::string* reason) {
  if (device) {
    device->clear();
  }
  if (reason) {
    *reason = "built without CUDA (configure with -DLEGO_ENABLE_CUDA=ON)";
  }
  return false;
}

void matchEncoded(const uint32_t*, size_t, const float*, const float*, const float*,
                  const float*, int, float, int32_t*, Timings*) {
  throw std::runtime_error("CUDA backend requested but this binary was built without CUDA");
}

}  // namespace cudaimpl
}  // namespace lego

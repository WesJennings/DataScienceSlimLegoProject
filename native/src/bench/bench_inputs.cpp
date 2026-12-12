#include "lego/bench.hpp"

#include "lego/layout_check.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <stdexcept>

namespace lego {
namespace bench {
namespace {

constexpr int kPatternSize = 256;
/** Stripe and checker cells are 32 px, so 8-, 16- and 32-stud grids sample pure colors. */
constexpr int kPatternCell = 32;
constexpr int kNoiseCell = 8;
constexpr int kBlack = static_cast<int>(0xFF000000u);
constexpr int kWhite = static_cast<int>(0xFFFFFFFFu);

int rgb(int r, int g, int b) {
  return static_cast<int>(0xFF000000u | (static_cast<uint32_t>(r) << 16) |
                          (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b));
}

std::string trim(const std::string& s) {
  auto notSpace = [](unsigned char c) { return !std::isspace(c); };
  auto first = std::find_if(s.begin(), s.end(), notSpace);
  auto last = std::find_if(s.rbegin(), s.rend(), notSpace).base();
  return first < last ? std::string(first, last) : std::string();
}

uint64_t splitmix64(uint64_t z) {
  z += 0x9e3779b97f4a7c15ULL;
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
  return z ^ (z >> 31);
}

}  // namespace

const std::vector<std::string>& patternNames() {
  static const std::vector<std::string> names = {"solid", "stripes", "checker", "gradient",
                                                 "noise"};
  return names;
}

DecodedImage makePattern(const std::string& name) {
  DecodedImage img;
  img.width = kPatternSize;
  img.height = kPatternSize;
  img.argb.resize(static_cast<size_t>(kPatternSize) * kPatternSize);
  auto at = [&img](int x, int y) -> int& {
    return img.argb[static_cast<size_t>(y) * kPatternSize + x];
  };

  if (name == "solid") {
    std::fill(img.argb.begin(), img.argb.end(), kWhite);
  } else if (name == "stripes") {
    for (int y = 0; y < kPatternSize; y++) {
      for (int x = 0; x < kPatternSize; x++) {
        at(x, y) = (x / kPatternCell) % 2 == 0 ? kBlack : kWhite;
      }
    }
  } else if (name == "checker") {
    for (int y = 0; y < kPatternSize; y++) {
      for (int x = 0; x < kPatternSize; x++) {
        at(x, y) = ((x / kPatternCell) + (y / kPatternCell)) % 2 == 0 ? kBlack : kWhite;
      }
    }
  } else if (name == "gradient") {
    for (int y = 0; y < kPatternSize; y++) {
      for (int x = 0; x < kPatternSize; x++) {
        at(x, y) = rgb(x, y, 255 - x);
      }
    }
  } else if (name == "noise") {
    const int cells = kPatternSize / kNoiseCell;
    std::vector<int> colors(static_cast<size_t>(cells) * cells);
    uint64_t state = 0x8420ULL;
    for (int& c : colors) {
      state = splitmix64(state);
      c = rgb(static_cast<int>(state & 0xFF), static_cast<int>((state >> 8) & 0xFF),
              static_cast<int>((state >> 16) & 0xFF));
    }
    for (int y = 0; y < kPatternSize; y++) {
      for (int x = 0; x < kPatternSize; x++) {
        at(x, y) = colors[static_cast<size_t>(y / kNoiseCell) * cells + (x / kNoiseCell)];
      }
    }
  } else {
    std::string known;
    for (const auto& n : patternNames()) {
      known += (known.empty() ? "" : ", ") + n;
    }
    throw std::invalid_argument("unknown pattern: " + name + " (known: " + known + ")");
  }
  return img;
}

std::string defaultInputId(const std::string& spec) {
  const std::string prefix = "pattern:";
  if (spec.compare(0, prefix.size(), prefix) == 0) {
    return "pattern-" + spec.substr(prefix.size());
  }
  return std::filesystem::path(spec).stem().string();
}

std::vector<BenchInput> readManifest(const std::string& path) {
  std::ifstream in(path);
  if (!in) {
    throw std::runtime_error("could not read manifest: " + path);
  }
  std::vector<BenchInput> out;
  std::string line;
  while (std::getline(in, line)) {
    line = trim(line);
    if (line.empty() || line[0] == '#') {
      continue;
    }
    BenchInput input;
    size_t comma = line.find(',');
    if (comma == std::string::npos) {
      input.spec = line;
      input.id = defaultInputId(input.spec);
    } else {
      input.id = trim(line.substr(0, comma));
      input.spec = trim(line.substr(comma + 1));
    }
    if (input.id.empty() || input.spec.empty()) {
      throw std::runtime_error("bad manifest line in " + path + ": " + line);
    }
    out.push_back(std::move(input));
  }
  return out;
}

uint64_t taskSeed(uint64_t baseSeed, const std::string& inputId, int targetStuds,
                  const std::string& solver, int repeat) {
  const std::string key = inputId + "|" + std::to_string(targetStuds) + "|" + solver + "|" +
                          std::to_string(repeat);
  return splitmix64(fnv1a64(key) ^ splitmix64(baseSeed));
}

}  // namespace bench
}  // namespace lego

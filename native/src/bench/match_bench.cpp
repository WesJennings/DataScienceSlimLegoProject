#include "lego/bench.hpp"

#include "json_out.hpp"
#include "runtime_info.hpp"

#include "json.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <ostream>
#include <stdexcept>

namespace lego {
namespace bench {
namespace {

using json = nlohmann::ordered_json;
using Clock = std::chrono::steady_clock;

const char* kKernelHost = "kernel-host";

double round3(double v) {
  return std::round(v * 1000.0) / 1000.0;
}

uint64_t splitmix64(uint64_t& state) {
  state += 0x9e3779b97f4a7c15ULL;
  uint64_t z = state;
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
  return z ^ (z >> 31);
}

std::vector<int> makePixels(int64_t n, uint64_t seed, const DecodedImage* image) {
  std::vector<int> out(static_cast<size_t>(n));
  if (image) {
    const size_t len = image->argb.size();
    for (size_t i = 0; i < out.size(); i++) {
      out[i] = image->argb[i % len];
    }
    return out;
  }
  uint64_t state = seed ^ static_cast<uint64_t>(n);
  for (int& p : out) {
    p = static_cast<int>(0xFF000000u | static_cast<uint32_t>(splitmix64(state) & 0xFFFFFFu));
  }
  return out;
}

struct Timed {
  std::vector<int> index;
  std::vector<double> ms;
  MatchStats best;
};

Timed timeBackend(const std::string& backend, const std::vector<int>& pixels,
                  const std::vector<PaletteEntry>& palette, int reps, bool warmUp) {
  auto run = [&](MatchStats* stats) {
    if (backend == kKernelHost) {
      return detail::matchPixelsKernelOnHost(pixels.data(), pixels.size(), palette, 0.0f, stats);
    }
    MatchBackend which = resolveMatchBackend(backend).backend;
    return matchPixels(which, pixels.data(), pixels.size(), palette, stats);
  };
  Timed out;
  if (warmUp) {
    run(nullptr);
  }
  for (int r = 0; r < reps; r++) {
    MatchStats stats;
    auto t0 = Clock::now();
    std::vector<int> index = run(&stats);
    double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    if (out.ms.empty() || ms < *std::min_element(out.ms.begin(), out.ms.end())) {
      out.best = stats;
    }
    out.ms.push_back(ms);
    out.index = std::move(index);
  }
  return out;
}

json rowToJson(const MatchBenchRow& row) {
  json o;
  o["record"] = "match_bench";
  o["backend"] = row.backend;
  o["pixels"] = row.pixels;
  o["palette_colors"] = row.paletteSize;
  o["skipped"] = row.skipped;
  if (row.skipped) {
    o["skip_reason"] = row.skipReason;
    return o;
  }
  o["threads"] = row.threads;
  o["best_ms"] = round3(row.bestMs);
  o["median_ms"] = round3(row.medianMs);
  o["megapixels_per_second"] = round3(row.megapixelsPerSecond);
  o["speedup_vs_cpu"] = round3(row.speedupVsCpu);
  o["mismatches_vs_cpu"] = row.mismatches;
  if (row.backend == "cuda" || row.backend == kKernelHost) {
    o["rechecked"] = row.stats.rechecked;
  }
  if (row.backend == "cuda") {
    o["device"] = row.stats.device;
    o["upload_ms"] = round3(row.stats.uploadMs);
    o["kernel_ms"] = round3(row.stats.kernelMs);
    o["download_ms"] = round3(row.stats.downloadMs);
    o["recheck_ms"] = round3(row.stats.recheckMs);
  }
  return o;
}

}  // namespace

std::vector<MatchBenchRow> runMatchBench(const Catalog& catalog, const MatchBenchConfig& cfg,
                                         std::ostream* log) {
  if (cfg.reps < 1) {
    throw std::invalid_argument("reps must be >= 1");
  }
  if (cfg.pixelCounts.empty()) {
    throw std::invalid_argument("no pixel counts");
  }
  for (int64_t n : cfg.pixelCounts) {
    if (n < 1 || n > (int64_t{1} << 28)) {
      throw std::invalid_argument("pixel counts must be in [1, 2^28]");
    }
  }
  applyThreadRequest(cfg.threads);
  const std::vector<PaletteEntry> palette = paletteRgb(catalog.palette);
  if (palette.empty()) {
    throw std::invalid_argument("catalog has no palette colors");
  }

  const bool all = cfg.backends.size() == 1 && cfg.backends[0] == "all";
  std::vector<std::string> backends;
  if (all) {
    backends = {"openmp", "cuda"};
  } else {
    for (const std::string& b : cfg.backends) {
      std::string name = b == "omp" ? "openmp" : b;
      if (name == "cpu") {
        continue;  // Always measured: it is the reference.
      }
      if (name != "openmp" && name != "cuda" && name != kKernelHost) {
        throw std::invalid_argument("unknown match backend: " + b);
      }
      backends.push_back(name);
    }
  }

  DecodedImage image;
  if (!cfg.imagePath.empty()) {
    image = loadImageArgb(cfg.imagePath);
  }

  std::ofstream file;
  if (!cfg.outPath.empty()) {
    const std::filesystem::path parent = std::filesystem::path(cfg.outPath).parent_path();
    if (!parent.empty()) {
      std::error_code ec;
      std::filesystem::create_directories(parent, ec);
    }
    file.open(cfg.outPath, std::ios::out | std::ios::trunc);
    if (!file) {
      throw std::runtime_error("could not write " + cfg.outPath);
    }
  }
  if (log) {
    *log << std::left << std::setw(13) << "backend" << std::right << std::setw(11) << "pixels"
         << std::setw(9) << "threads" << std::setw(12) << "best_ms" << std::setw(12)
         << "median_ms" << std::setw(10) << "Mpx/s" << std::setw(10) << "speedup"
         << std::setw(12) << "mismatch" << std::setw(11) << "rechecked" << std::endl;
  }

  std::vector<MatchBenchRow> rows;
  auto publish = [&](const MatchBenchRow& row) {
    if (file.is_open()) {
      file << dumpJson(rowToJson(row)) << '\n';
      file.flush();
    }
    if (log) {
      *log << std::left << std::setw(13) << row.backend << std::right << std::setw(11)
           << row.pixels;
      if (row.skipped) {
        *log << "  skipped: " << row.skipReason << std::endl;
      } else {
        *log << std::setw(9) << row.threads << std::setw(12) << round3(row.bestMs)
             << std::setw(12) << round3(row.medianMs) << std::setw(10)
             << round3(row.megapixelsPerSecond) << std::setw(10) << round3(row.speedupVsCpu)
             << std::setw(12) << row.mismatches << std::setw(11) << row.stats.rechecked
             << std::endl;
      }
    }
    rows.push_back(row);
  };

  auto fill = [&](MatchBenchRow& row, const Timed& timed, double cpuBestMs) {
    std::vector<double> sorted = timed.ms;
    std::sort(sorted.begin(), sorted.end());
    row.bestMs = sorted.front();
    row.medianMs = sorted.size() % 2 == 1
                       ? sorted[sorted.size() / 2]
                       : 0.5 * (sorted[sorted.size() / 2 - 1] + sorted[sorted.size() / 2]);
    row.megapixelsPerSecond = row.bestMs > 0 ? (row.pixels / 1e6) / (row.bestMs / 1e3) : 0;
    row.speedupVsCpu = row.bestMs > 0 ? cpuBestMs / row.bestMs : 0;
    row.stats = timed.best;
    row.threads = timed.best.threads;
  };

  for (int64_t n : cfg.pixelCounts) {
    const std::vector<int> pixels =
        makePixels(n, cfg.seed, cfg.imagePath.empty() ? nullptr : &image);

    Timed reference = timeBackend("cpu", pixels, palette, cfg.reps, false);
    MatchBenchRow cpuRow;
    cpuRow.backend = "cpu";
    cpuRow.pixels = n;
    cpuRow.paletteSize = static_cast<int>(palette.size());
    fill(cpuRow, reference, *std::min_element(reference.ms.begin(), reference.ms.end()));
    publish(cpuRow);

    for (const std::string& backend : backends) {
      MatchBenchRow row;
      row.backend = backend;
      row.pixels = n;
      row.paletteSize = static_cast<int>(palette.size());
      if (backend == "openmp" && !matchOpenMpCompiled()) {
        if (!all) {
          throw std::runtime_error("openmp backend requested but built without OpenMP");
        }
        row.skipped = true;
        row.skipReason = "built without OpenMP";
        publish(row);
        continue;
      }
      if (backend == "cuda" && !matchBackendInfo().cudaAvailable) {
        if (!all) {
          throw std::runtime_error("cuda backend requested but unavailable: " +
                                   matchBackendInfo().cudaReason);
        }
        row.skipped = true;
        row.skipReason = matchBackendInfo().cudaReason;
        publish(row);
        continue;
      }
      Timed timed = timeBackend(backend, pixels, palette, cfg.reps, backend == "cuda");
      fill(row, timed, cpuRow.bestMs);
      for (size_t i = 0; i < pixels.size(); i++) {
        if (timed.index[i] != reference.index[i]) {
          row.mismatches++;
        }
      }
      publish(row);
    }
  }
  return rows;
}

}  // namespace bench
}  // namespace lego

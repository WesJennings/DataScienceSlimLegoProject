// Tests for the course compute modes: solver options and instrumentation, the
// layout validator, color-matching backends (CPU / OpenMP / CUDA), and the
// OpenMP batch runner's reproducibility across thread counts.

#include "lego/bench.hpp"
#include "lego/catalog.hpp"
#include "lego/color_matcher.hpp"
#include "lego/image_io.hpp"
#include "lego/image_sampler.hpp"
#include "lego/layout_check.hpp"
#include "lego/match_backend.hpp"
#include "lego/packers.hpp"
#include "runtime_info.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

using namespace lego;
using namespace lego::bench;

#define CHECK(cond)                                                                  \
  do {                                                                               \
    if (!(cond)) {                                                                   \
      std::cerr << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond << "\n";  \
      std::exit(1);                                                                  \
    }                                                                                \
  } while (0)

namespace {

struct TempDir {
  std::filesystem::path path;
  TempDir() {
    auto base = std::filesystem::temp_directory_path() / "lego-bench-tests";
    std::filesystem::create_directories(base);
    path = base / ("t-" + std::to_string(nowMs()) + "-" + std::to_string(std::rand()));
    std::filesystem::create_directories(path);
  }
  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
  }
};

LegoElement element(int colorId, const std::string& name) {
  LegoElement e;
  e.present = true;
  e.colorId = colorId;
  e.colorName = name;
  e.partNum = "3024";
  e.rgbHex = "000000";
  return e;
}

StudGrid solidGrid(int w, int h, int colorId) {
  return StudGrid(static_cast<size_t>(h),
                  std::vector<LegoElement>(static_cast<size_t>(w), element(colorId, "c")));
}

PlateCatalog smallPlates(int colorId) {
  PlateCatalog cat;
  cat.byColor[colorId] = {
      PlateSize{"3022", 2, 2},
      PlateSize{"3023", 1, 2},
      PlateSize{"3023", 2, 1},
      PlateSize{"3024", 1, 1},
  };
  return cat;
}

uint64_t nextRandom(uint64_t& state) {
  state += 0x9e3779b97f4a7c15ULL;
  uint64_t z = state;
  z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
  z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
  return z ^ (z >> 31);
}

std::vector<int> randomPixels(size_t n, uint64_t seed) {
  std::vector<int> out(n);
  uint64_t state = seed;
  for (int& p : out) {
    p = static_cast<int>(0xFF000000u | static_cast<uint32_t>(nextRandom(state) & 0xFFFFFFu));
  }
  return out;
}

std::vector<int> referenceIndex(const std::vector<int>& pixels,
                                const std::vector<PaletteEntry>& palette) {
  std::vector<int> out(pixels.size());
  for (size_t i = 0; i < pixels.size(); i++) {
    out[i] = nearestIndex(pixels[i], palette);
  }
  return out;
}

BenchConfig smokeConfig() {
  BenchConfig cfg;
  for (const std::string& name : patternNames()) {
    cfg.inputs.push_back(BenchInput{"pattern-" + name, "pattern:" + name});
  }
  cfg.sizes = {8, 16};
  cfg.solvers = {"greedy", "anneal", "dlx"};
  cfg.repeats = 2;
  cfg.seed = 8420;
  cfg.annealIters = 400;
  cfg.solverBudgetMs = 60'000;
  return cfg;
}

std::string taskKey(const TaskRecord& t) {
  return t.inputId + "|" + std::to_string(t.targetStuds) + "|" + t.solver + "|" +
         std::to_string(t.repeat);
}

std::map<std::string, TaskRecord> byKey(const BenchSummary& s) {
  std::map<std::string, TaskRecord> out;
  for (const TaskRecord& t : s.tasks) {
    CHECK(out.emplace(taskKey(t), t).second);
  }
  return out;
}

void checkSameResults(const BenchSummary& a, const BenchSummary& b) {
  CHECK(a.tasks.size() == b.tasks.size());
  auto left = byKey(a);
  auto right = byKey(b);
  for (const auto& kv : left) {
    auto it = right.find(kv.first);
    CHECK(it != right.end());
    const TaskRecord& x = kv.second;
    const TaskRecord& y = it->second;
    CHECK(x.seed == y.seed);
    CHECK(x.gridHash == y.gridHash);
    CHECK(x.pieces == y.pieces);
    CHECK(x.layoutHash == y.layoutHash);
    CHECK(x.outcome == y.outcome);
    CHECK(x.valid == y.valid);
    CHECK(x.greedyPieces == y.greedyPieces);
  }
  CHECK(a.resultsDigest == b.resultsDigest);
}

}  // namespace

static void testGridSizing() {
  int w = 0;
  int h = 0;
  gridSizeForLongestSide(1024, 768, 32, &w, &h);
  CHECK(w == 32 && h == 24);
  gridSizeForLongestSide(768, 1024, 32, &w, &h);
  CHECK(w == 24 && h == 32);
  gridSizeForLongestSide(256, 256, 8, &w, &h);
  CHECK(w == 8 && h == 8);
  gridSizeForLongestSide(1000, 10, 16, &w, &h);
  CHECK(w == 16 && h == 1);
  gridSizeForLongestSide(4, 3, 32, &w, &h);
  CHECK(w == 4 && h == 3);

  std::vector<int> src(20 * 10);
  for (int y = 0; y < 10; y++) {
    for (int x = 0; x < 20; x++) {
      src[y * 20 + x] = x < 10 ? 0xFF000000 : 0xFFFFFFFF;
    }
  }
  ImageBuffer exact = toStudGridExact(src.data(), 20, 10, 4, 2);
  ImageBuffer byWidth = toStudGrid(src.data(), 20, 10, 4);
  CHECK(exact.width == 4 && exact.height == 2);
  CHECK(exact.argb == byWidth.argb);
}

static void testCgroupLimitParsing() {
  CHECK(parseCgroupCpuMax("max 100000") == 0);
  CHECK(parseCgroupCpuMax("400000 100000") == 4.0);
  CHECK(parseCgroupCpuMax("50000 100000") == 0.5);
  CHECK(parseCgroupCpuMax("-1 100000") == 0);
  CHECK(parseCgroupCpuMax("") == 0);
  CHECK(parseCgroupCpuMax("garbage") == 0);
}

static void testTaskSeeds() {
  uint64_t a = taskSeed(8420, "img", 16, "anneal", 0);
  CHECK(a == taskSeed(8420, "img", 16, "anneal", 0));
  std::set<uint64_t> distinct = {
      a,
      taskSeed(8420, "img", 16, "anneal", 1),
      taskSeed(8420, "img", 32, "anneal", 0),
      taskSeed(8420, "img2", 16, "anneal", 0),
      taskSeed(8420, "img", 16, "dlx", 0),
      taskSeed(8421, "img", 16, "anneal", 0),
  };
  CHECK(distinct.size() == 6);
}

static void testManifestAndPatterns() {
  TempDir tmp;
  auto path = (tmp.path / "inputs.txt").string();
  {
    std::ofstream out(path);
    out << "# comment\n\n";
    out << "beach, images/0001.jpg\n";
    out << "pattern:checker\n";
    out << "images/night sky.png\n";
  }
  auto inputs = readManifest(path);
  CHECK(inputs.size() == 3);
  CHECK(inputs[0].id == "beach" && inputs[0].spec == "images/0001.jpg");
  CHECK(inputs[1].id == "pattern-checker" && inputs[1].spec == "pattern:checker");
  CHECK(inputs[2].id == "night sky" && inputs[2].spec == "images/night sky.png");

  for (const std::string& name : patternNames()) {
    DecodedImage a = makePattern(name);
    DecodedImage b = makePattern(name);
    CHECK(a.width == 256 && a.height == 256);
    CHECK(a.argb == b.argb);
  }
  bool threw = false;
  try {
    makePattern("plaid");
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  CHECK(threw);
}

static void testValidator() {
  PlateCatalog cat = smallPlates(0);
  StudGrid grid = solidGrid(4, 2, 0);
  std::vector<PlacedPart> good = {
      PlacedPart{"3022", 0, "c", 0, 0, 2, 2},
      PlacedPart{"3023", 0, "c", 2, 0, 2, 1},
      PlacedPart{"3024", 0, "c", 2, 1, 1, 1},
      PlacedPart{"3024", 0, "c", 3, 1, 1, 1},
  };
  LayoutCheck ok = validateLayout(cat, grid, good);
  CHECK(ok.ok);
  CHECK(ok.coveredStuds == 8);
  CHECK(ok.unlisted1x1 == 0);

  // A 1x1 plate in a color that does not list it is the packers' last resort:
  // accepted, but counted. Any other unlisted footprint is rejected.
  PlateCatalog noStud = cat;
  noStud.byColor[0].pop_back();
  LayoutCheck lastResort = validateLayout(noStud, grid, good);
  CHECK(lastResort.ok);
  CHECK(lastResort.unlisted1x1 == 2);
  PlateCatalog noColor;
  CHECK(!validateLayout(noColor, grid, good).ok);
  LayoutCheck allStuds = validateLayout(noColor, solidGrid(2, 1, 7),
                                        {PlacedPart{"3024", 7, "c", 0, 0, 1, 1},
                                         PlacedPart{"3024", 7, "c", 1, 0, 1, 1}});
  CHECK(allStuds.ok);
  CHECK(allStuds.unlisted1x1 == 2);

  auto overlap = good;
  overlap[1] = PlacedPart{"3023", 0, "c", 1, 0, 2, 1};
  CHECK(!validateLayout(cat, grid, overlap).ok);

  auto outside = good;
  outside[1] = PlacedPart{"3023", 0, "c", 3, 0, 2, 1};
  CHECK(!validateLayout(cat, grid, outside).ok);

  auto missing = good;
  missing.pop_back();
  LayoutCheck uncovered = validateLayout(cat, grid, missing);
  CHECK(!uncovered.ok);
  CHECK(uncovered.error.find("uncovered") != std::string::npos);

  auto unlisted = good;
  unlisted[0] = PlacedPart{"3020", 0, "c", 0, 0, 2, 2};
  CHECK(!validateLayout(cat, grid, unlisted).ok);

  auto wrongColor = good;
  wrongColor[3].colorId = 15;
  CHECK(!validateLayout(cat, grid, wrongColor).ok);

  auto reordered = good;
  std::reverse(reordered.begin(), reordered.end());
  CHECK(layoutHash(good) == layoutHash(reordered));
  CHECK(layoutHash(good) != layoutHash(missing));
}

static void testPackOptions() {
  Catalog catalog = makeSmokeCatalog();
  DecodedImage noise = makePattern("noise");
  ImageBuffer buf = toStudGridExact(noise.argb.data(), noise.width, noise.height, 16, 16);
  auto palette = paletteRgb(catalog.palette);
  MatchResult matched = matchImage(buf.argb.data(), 16, 16, palette);
  StudGrid grid(16, std::vector<LegoElement>(16));
  for (int y = 0; y < 16; y++) {
    for (int x = 0; x < 16; x++) {
      grid[y][x] = catalog.palette[static_cast<size_t>(matched.paletteIndex[y * 16 + x])];
    }
  }

  // Defaults reproduce the upstream solver (seed 42, 4000 iterations).
  PackResult upstream = packAnneal(catalog.plates, grid);
  PackResult defaults = packAnneal(catalog.plates, grid, PackOptions{});
  CHECK(layoutHash(upstream.placed) == layoutHash(defaults.placed));
  CHECK(upstream.stats.iterations == 4000);
  CHECK(!upstream.stats.budgetExhausted);

  PackOptions seeded;
  seeded.seed = 7;
  seeded.annealMaxIters = 500;
  PackResult first = packAnneal(catalog.plates, grid, seeded);
  PackResult second = packAnneal(catalog.plates, grid, seeded);
  CHECK(first.stats.iterations == 500);
  CHECK(layoutHash(first.placed) == layoutHash(second.placed));
  CHECK(validateLayout(catalog.plates, grid, first.placed).ok);
  CHECK(first.pieceCount() <= packGreedy(catalog.plates, grid).pieceCount());

  for (const char* mode : {"greedy", "rle", "component", "ilp", "dlx", "anneal"}) {
    PackResult r = pack(mode, catalog.plates, grid, seeded);
    LayoutCheck check = validateLayout(catalog.plates, grid, r.placed);
    if (!check.ok) {
      std::cerr << mode << ": " << check.error << "\n";
    }
    CHECK(check.ok);
  }
}

static void testExactSolverStats() {
  PlateCatalog cat = smallPlates(0);

  StudGrid small = solidGrid(4, 4, 0);
  PackResult proven = packDlx(cat, small);
  CHECK(proven.status == "optimal");
  CHECK(proven.pieceCount() == 4);
  CHECK(proven.stats.components == 1);
  CHECK(proven.stats.exactComponents == 1);
  CHECK(proven.stats.fallbackSizeLimit == 0);
  CHECK(proven.stats.fallbackTimeBudget == 0);
  CHECK(!proven.stats.budgetExhausted);

  // 81 cells is over the 64-bit mask limit: deterministic greedy fallback.
  StudGrid large = solidGrid(9, 9, 0);
  PackResult sizeLimited = packDlx(cat, large);
  CHECK(sizeLimited.status.find("exact_partial") == 0);
  CHECK(sizeLimited.stats.fallbackSizeLimit == 1);
  CHECK(sizeLimited.stats.fallbackTimeBudget == 0);
  CHECK(!sizeLimited.stats.budgetExhausted);
  CHECK(validateLayout(cat, large, sizeLimited.placed).ok);

  // 7x9 with only 2x2 and 1x1 plates has no perfect tiling, so proving the
  // minimum needs a search far longer than the budget: the time-budget path.
  PlateCatalog squares;
  squares.byColor[0] = {PlateSize{"3022", 2, 2}, PlateSize{"3024", 1, 1}};
  StudGrid hard = solidGrid(7, 9, 0);
  PackOptions tight;
  tight.timeBudgetMs = 30;
  PackResult timedOut = packDlx(squares, hard, tight);
  CHECK(timedOut.stats.components == 1);
  CHECK(timedOut.stats.exactComponents == 0);
  CHECK(timedOut.stats.fallbackTimeBudget == 1);
  CHECK(timedOut.stats.budgetExhausted);
  CHECK(timedOut.status.find("exact_partial") == 0);
  CHECK(validateLayout(squares, hard, timedOut.placed).ok);
}

static void testMatchBackendsAgree() {
  Catalog catalog = makeSmokeCatalog();
  std::vector<std::vector<PaletteEntry>> palettes;
  palettes.push_back(paletteRgb(catalog.palette));
  palettes.push_back({makePaletteEntry(10, 20, 30)});
  {
    // Exact duplicates and near-duplicates: ties must resolve to the first entry.
    std::vector<PaletteEntry> dup = paletteRgb(catalog.palette);
    dup.push_back(makePaletteEntry(255, 255, 255));
    dup.push_back(makePaletteEntry(254, 255, 255));
    dup.insert(dup.begin(), makePaletteEntry(201, 26, 9));
    palettes.push_back(dup);
  }
  {
    std::vector<PaletteEntry> big;
    uint64_t state = 99;
    for (int i = 0; i < 96; i++) {
      uint64_t v = nextRandom(state);
      big.push_back(makePaletteEntry(static_cast<int>(v & 0xFF), static_cast<int>((v >> 8) & 0xFF),
                                     static_cast<int>((v >> 16) & 0xFF)));
    }
    palettes.push_back(big);
  }

  std::vector<int> pixels = randomPixels(60'000, 1234);
  // A lattice over the whole RGB cube, plus the exact palette colors.
  for (int r = 0; r < 256; r += 5) {
    for (int g = 0; g < 256; g += 5) {
      for (int b = 0; b < 256; b += 5) {
        pixels.push_back(static_cast<int>(0xFF000000u | (r << 16) | (g << 8) | b));
      }
    }
  }
  for (const LegoElement& el : catalog.palette) {
    pixels.push_back(el.toArgb());
  }

  int64_t recheckedTotal = 0;
  for (const auto& palette : palettes) {
    std::vector<int> reference = referenceIndex(pixels, palette);

    MatchStats stats;
    CHECK(matchPixels(MatchBackend::Cpu, pixels.data(), pixels.size(), palette, &stats) ==
          reference);
    CHECK(stats.backend == "cpu");
    CHECK(stats.pixels == static_cast<int64_t>(pixels.size()));

    if (matchOpenMpCompiled()) {
      CHECK(matchPixels(MatchBackend::OpenMp, pixels.data(), pixels.size(), palette, &stats) ==
            reference);
      CHECK(stats.threads >= 1);
    }

    // The CUDA kernel body on the host, first with host rounding, then with
    // injected rounding noise as large as a GPU could plausibly produce.
    CHECK(detail::matchPixelsKernelOnHost(pixels.data(), pixels.size(), palette, 0.0f, &stats) ==
          reference);
    recheckedTotal += stats.rechecked;
    // This many pixels takes the parallel re-check path in an OpenMP build.
    CHECK(pixels.size() >= (size_t{1} << 16));
    CHECK(stats.threads >= 1);
    CHECK(detail::matchPixelsKernelOnHost(pixels.data(), pixels.size(), palette, 2e-5f) ==
          reference);
    // A small batch stays on the calling thread.
    std::vector<int> few(reference.begin(), reference.begin() + 500);
    CHECK(detail::matchPixelsKernelOnHost(pixels.data(), 500, palette, 2e-5f, &stats) == few);
    CHECK(stats.threads == 1);
  }
  // The re-check is a rare path, not the common one.
  CHECK(recheckedTotal < static_cast<int64_t>(pixels.size()) * 4 / 10);

  // Control: noise far beyond the re-check margin must change some answers,
  // otherwise the comparisons above could not fail.
  const auto& big = palettes.back();
  CHECK(detail::matchPixelsKernelOnHost(pixels.data(), pixels.size(), big, 0.3f) !=
        referenceIndex(pixels, big));

  const auto& smoke = palettes.front();
  MatchResult a = matchImage(pixels.data(), 100, 100, smoke);
  MatchResult b = matchImageWith(MatchBackend::Cpu, pixels.data(), 100, 100, smoke);
  CHECK(a.paletteIndex == b.paletteIndex);
  CHECK(a.matchedArgb == b.matchedArgb);
}

static void testCudaAgainstCpu() {
  const MatchBackendInfo& info = matchBackendInfo();
  CHECK(info.cudaCompiled == matchCudaCompiled());
  if (!info.cudaAvailable) {
    bool threw = false;
    try {
      resolveMatchBackend("cuda");
    } catch (const std::runtime_error&) {
      threw = true;
    }
    CHECK(threw);
    ResolvedMatchBackend fallback = resolveMatchBackend("auto");
    CHECK(fallback.backend == MatchBackend::Cpu);
    CHECK(!fallback.note.empty());
    std::cout << "  cuda-vs-cpu: SKIPPED (" << info.cudaReason << ")\n";
    return;
  }

  CHECK(resolveMatchBackend("auto").backend == MatchBackend::Cuda);
  Catalog catalog = makeSmokeCatalog();
  std::vector<PaletteEntry> palette = paletteRgb(catalog.palette);

  // Tiny fixture: the checker pattern at 8 studs.
  DecodedImage checker = makePattern("checker");
  ImageBuffer grid = toStudGridExact(checker.argb.data(), 256, 256, 8, 8);
  MatchResult cpu = matchImage(grid.argb.data(), 8, 8, palette);
  MatchResult gpu = matchImageWith(MatchBackend::Cuda, grid.argb.data(), 8, 8, palette);
  CHECK(cpu.paletteIndex == gpu.paletteIndex);
  CHECK(cpu.matchedArgb == gpu.matchedArgb);

  // Larger random batch, crossing the single-launch size.
  std::vector<int> pixels = randomPixels((size_t{1} << 24) + 4097, 777);
  MatchStats stats;
  std::vector<int> fromGpu =
      matchPixels(MatchBackend::Cuda, pixels.data(), pixels.size(), palette, &stats);
  CHECK(fromGpu == referenceIndex(pixels, palette));
  std::cout << "  cuda-vs-cpu: identical on " << pixels.size() << " pixels (" << stats.device
            << ", rechecked " << stats.rechecked << ")\n";
}

static void testOpenMpReproducibility() {
  Catalog catalog = makeSmokeCatalog();
  BenchConfig cfg = smokeConfig();
  const size_t expectedTasks = cfg.inputs.size() * cfg.sizes.size() * cfg.solvers.size() * 2;

  std::vector<BenchSummary> runs;
  for (int threads : {1, 2, 4}) {
    cfg.threads = threads;
    BenchSummary s = runBench(catalog, cfg, nullptr);
    CHECK(s.tasks.size() == expectedTasks);
    CHECK(s.allValid());
    CHECK(s.validMosaics == static_cast<int>(expectedTasks));
    CHECK(s.tasksTimeout == 0);
    if (matchOpenMpCompiled()) {
      CHECK(s.teamSize == threads);
    } else {
      CHECK(s.teamSize == 1);
    }
    std::set<int> threadsSeen;
    for (const TaskRecord& t : s.tasks) {
      CHECK(t.valid);
      CHECK(t.thread >= 0 && t.thread < s.teamSize);
      CHECK(t.seed == taskSeed(cfg.seed, t.inputId, t.targetStuds, t.solver, t.repeat));
      CHECK(t.pieces > 0 && t.pieces <= t.studs);
      CHECK(t.greedyPieces > 0);
      if (t.solver == "greedy") {
        CHECK(t.pieces == t.greedyPieces);
      }
      if (t.solver == "anneal") {
        CHECK(t.pieces <= t.greedyPieces);
        CHECK(t.stats.iterations == cfg.annealIters);
      }
      threadsSeen.insert(t.thread);
    }
    CHECK(static_cast<int>(threadsSeen.size()) <= s.teamSize);
    runs.push_back(std::move(s));
  }
  checkSameResults(runs[0], runs[1]);
  checkSameResults(runs[0], runs[2]);

  // Same thread count twice: scheduling differs run to run, results do not.
  cfg.threads = 4;
  checkSameResults(runs[2], runBench(catalog, cfg, nullptr));

  // Task order must not matter either: seeds come from task identity.
  BenchConfig reversed = cfg;
  std::reverse(reversed.inputs.begin(), reversed.inputs.end());
  std::reverse(reversed.sizes.begin(), reversed.sizes.end());
  std::reverse(reversed.solvers.begin(), reversed.solvers.end());
  checkSameResults(runs[0], runBench(catalog, reversed, nullptr));

  // A subset keeps the seeds and results of the tasks it shares with the full run.
  BenchConfig subset = cfg;
  subset.inputs = {BenchInput{"pattern-noise", "pattern:noise"}};
  subset.solvers = {"anneal"};
  BenchSummary part = runBench(catalog, subset, nullptr);
  auto full = byKey(runs[0]);
  for (const TaskRecord& t : part.tasks) {
    const TaskRecord& same = full.at(taskKey(t));
    CHECK(t.seed == same.seed);
    CHECK(t.layoutHash == same.layoutHash);
  }

  // Repeats and base seeds get their own RNG streams.
  auto records = byKey(runs[0]);
  CHECK(records.at("pattern-noise|16|anneal|0").seed !=
        records.at("pattern-noise|16|anneal|1").seed);
  BenchConfig reseeded = cfg;
  reseeded.seed = 1;
  CHECK(runBench(catalog, reseeded, nullptr).resultsDigest != runs[0].resultsDigest);

  // Expected solver outcomes on the known patterns.
  const TaskRecord& checker8 = records.at("pattern-checker|8|dlx|0");
  CHECK(checker8.outcome == "ok");
  CHECK(checker8.provenOptimal);
  CHECK(checker8.pieces == 64);
  CHECK(checker8.largestComponent == 1);
  const TaskRecord& solid16 = records.at("pattern-solid|16|dlx|0");
  CHECK(solid16.outcome == "fallback");
  CHECK(!solid16.provenOptimal);
  CHECK(solid16.largestComponent == 256);
  CHECK(solid16.stats.fallbackSizeLimit == 1);
  CHECK(records.at("pattern-solid|8|greedy|0").pieces == 1);
}

static void testBenchOutputs() {
  Catalog catalog = makeSmokeCatalog();
  TempDir tmp;
  BenchConfig cfg = smokeConfig();
  cfg.repeats = 1;
  cfg.threads = 4;
  cfg.outDir = (tmp.path / "run").string();
  cfg.writePlacements = true;
  cfg.runId = "unit";
  BenchSummary s = runBench(catalog, cfg, nullptr);
  CHECK(s.allValid());

  std::ifstream in(cfg.outDir + "/records.jsonl");
  CHECK(static_cast<bool>(in));
  std::string line;
  size_t lines = 0;
  std::set<std::string> indexes;
  while (std::getline(in, line)) {
    lines++;
    CHECK(line.find("\"record\":\"task\"") != std::string::npos);
    CHECK(line.find("\"run_id\":\"unit\"") != std::string::npos);
    size_t at = line.find("\"task_index\":");
    CHECK(at != std::string::npos);
    indexes.insert(line.substr(at, line.find(',', at) - at));
  }
  CHECK(lines == s.tasks.size());
  CHECK(indexes.size() == s.tasks.size());

  std::ifstream summary(cfg.outDir + "/summary.json");
  std::string text((std::istreambuf_iterator<char>(summary)), std::istreambuf_iterator<char>());
  CHECK(text.find("\"output_ms_sum\"") != std::string::npos);
  CHECK(text.find("\"unlisted_1x1\": 0") != std::string::npos);
  CHECK(s.outputMsSum > 0);
  CHECK(s.outputMsMax > 0 && s.outputMsMax <= s.outputMsSum);
  CHECK(s.unlisted1x1 == 0);
  CHECK(text.find("\"results_digest\": \"" + s.resultsDigest + "\"") != std::string::npos);
  CHECK(text.find("\"team_size\": " + std::to_string(s.teamSize)) != std::string::npos);
  CHECK(text.find("\"path\": \"builtin-smoke\"") != std::string::npos);

  // One layout file per task, each written by the task that produced it.
  size_t placementFiles = 0;
  for (const auto& entry : std::filesystem::directory_iterator(cfg.outDir + "/placements")) {
    (void)entry;
    placementFiles++;
  }
  CHECK(placementFiles == s.tasks.size());
}

static void testFileInputsMatchPatterns() {
  Catalog catalog = makeSmokeCatalog();
  TempDir tmp;
  BenchConfig patterns;
  BenchConfig files;
  files.inputRoot = tmp.path.string();
  for (const std::string& name : patternNames()) {
    patterns.inputs.push_back(BenchInput{name, "pattern:" + name});
    // Same pixels through the PNG decoder, loaded by several threads at once.
    DecodedImage img = makePattern(name);
    writePngArgb((tmp.path / (name + ".png")).string(), img.argb.data(), img.width, img.height);
    files.inputs.push_back(BenchInput{name, name + ".png"});
  }
  for (BenchConfig* cfg : {&patterns, &files}) {
    cfg->sizes = {8, 32};
    cfg->solvers = {"greedy", "anneal"};
    cfg->annealIters = 200;
    cfg->threads = 4;
  }
  BenchSummary fromPatterns = runBench(catalog, patterns, nullptr);
  BenchSummary fromFiles = runBench(catalog, files, nullptr);
  CHECK(fromFiles.allValid());
  checkSameResults(fromPatterns, fromFiles);
}

static void testBenchFailuresAreRecorded() {
  Catalog catalog = makeSmokeCatalog();
  BenchConfig cfg;
  cfg.inputs = {BenchInput{"missing", "/nonexistent/image.png"},
                BenchInput{"pattern-solid", "pattern:solid"}};
  cfg.sizes = {8};
  cfg.solvers = {"greedy"};
  cfg.threads = 2;
  BenchSummary s = runBench(catalog, cfg, nullptr);
  CHECK(s.tasks.size() == 2);
  CHECK(!s.allValid());
  CHECK(s.tasksError == 1);
  CHECK(s.validMosaics == 1);
  auto records = byKey(s);
  CHECK(records.at("missing|8|greedy|0").outcome == "input_error");
  CHECK(!records.at("missing|8|greedy|0").error.empty());
  CHECK(records.at("pattern-solid|8|greedy|0").outcome == "ok");

  // Ids and error text are arbitrary bytes (a Latin-1 file name here). They
  // must not end the run from inside the parallel batch, and the output files
  // must still be valid UTF-8 JSON.
  {
    TempDir tmp;
    BenchConfig odd = cfg;
    odd.inputs[0] = BenchInput{"caf\xE9", (tmp.path / "caf\xE9.png").string()};
    odd.inputs.push_back(BenchInput{"na\xEFve", "pattern:checker"});
    odd.outDir = (tmp.path / "run").string();
    odd.writePlacements = true;
    BenchSummary o = runBench(catalog, odd, nullptr);
    CHECK(o.tasks.size() == 3);
    CHECK(o.tasksError == 1);
    CHECK(o.validMosaics == 2);
    CHECK(byKey(o).at("caf\xE9|8|greedy|0").outcome == "input_error");
    std::ifstream in(odd.outDir + "/records.jsonl");
    std::string line;
    size_t lines = 0;
    bool sawReplacement = false;
    while (std::getline(in, line)) {
      lines++;
      CHECK(line.find('\xE9') == std::string::npos);
      CHECK(line.find('\xEF') == std::string::npos || line.find("\xEF\xBF\xBD") != std::string::npos);
      sawReplacement = sawReplacement || line.find("caf\xEF\xBF\xBD") != std::string::npos;
    }
    CHECK(lines == 3);
    CHECK(sawReplacement);
    std::ifstream summary(odd.outDir + "/summary.json");
    std::string text((std::istreambuf_iterator<char>(summary)),
                     std::istreambuf_iterator<char>());
    CHECK(text.find("\"results_digest\"") != std::string::npos);
    CHECK(text.find("caf\xEF\xBF\xBD") != std::string::npos);
  }

  // An output directory that cannot be created fails before any work, with the path named.
  {
    bool refused = false;
    try {
      BenchConfig blocked = cfg;
      blocked.outDir = "/proc/lego-bench-no-such-dir/run";
      runBench(catalog, blocked, nullptr);
    } catch (const std::runtime_error& e) {
      refused = std::string(e.what()).find("/proc/lego-bench-no-such-dir/run") != std::string::npos;
    }
    CHECK(refused);
  }

  // A wall-clock-limited solver is reported as a timeout, never as ok.
  BenchConfig tight;
  tight.inputs = {BenchInput{"pattern-gradient", "pattern:gradient"}};
  tight.sizes = {32};
  tight.solvers = {"anneal"};
  tight.annealIters = 50'000'000;
  tight.solverBudgetMs = 20;
  tight.threads = 1;
  BenchSummary limited = runBench(catalog, tight, nullptr);
  CHECK(limited.tasks.size() == 1);
  CHECK(limited.tasks[0].outcome == "timeout");
  CHECK(limited.tasks[0].valid);
  CHECK(limited.tasksTimeout == 1);
  CHECK(limited.allValid());

  bool threw = false;
  try {
    BenchConfig bad = cfg;
    bad.expectThreads = 3;
    bad.threads = 2;
    runBench(catalog, bad, nullptr);
  } catch (const std::runtime_error&) {
    threw = true;
  }
  CHECK(threw);

  threw = false;
  try {
    BenchConfig bad = cfg;
    bad.inputs.push_back(cfg.inputs[1]);
    runBench(catalog, bad, nullptr);
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  CHECK(threw);
}

static void testMatchBenchRows() {
  Catalog catalog = makeSmokeCatalog();
  MatchBenchConfig cfg;
  cfg.pixelCounts = {1000, 5000};
  cfg.reps = 2;
  cfg.threads = 2;
  auto rows = runMatchBench(catalog, cfg, nullptr);
  int cpuRows = 0;
  for (const MatchBenchRow& row : rows) {
    CHECK(row.mismatches == 0);
    if (row.backend == "cpu") {
      cpuRows++;
      CHECK(!row.skipped);
      CHECK(row.bestMs > 0);
    }
    if (row.backend == "cuda" && !matchBackendInfo().cudaAvailable) {
      CHECK(row.skipped);
    }
  }
  CHECK(cpuRows == 2);
  CHECK(rows.size() == 6);
}

int main() {
  std::cout << "bench tests: openmp=" << (matchOpenMpCompiled() ? "on" : "off")
            << " cuda=" << (matchCudaCompiled() ? "compiled" : "off") << "\n";
  testGridSizing();
  testCgroupLimitParsing();
  testTaskSeeds();
  testManifestAndPatterns();
  testValidator();
  testPackOptions();
  testExactSolverStats();
  testMatchBackendsAgree();
  testCudaAgainstCpu();
  testOpenMpReproducibility();
  testBenchOutputs();
  testFileInputsMatchPatterns();
  testBenchFailuresAreRecorded();
  testMatchBenchRows();
  std::cout << "bench tests ok\n";
  return 0;
}

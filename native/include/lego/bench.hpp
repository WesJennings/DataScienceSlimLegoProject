#pragma once

#include "lego/catalog.hpp"
#include "lego/image_io.hpp"
#include "lego/match_backend.hpp"
#include "lego/types.hpp"

#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>

namespace lego {
namespace bench {

/** One benchmark input: an image file path or `pattern:<name>`. */
struct BenchInput {
  std::string id;
  std::string spec;
};

/** Names accepted after `pattern:`. */
const std::vector<std::string>& patternNames();

/** Deterministic 256x256 source image for a built-in pattern. Throws on unknown names. */
DecodedImage makePattern(const std::string& name);

/** Default id for a spec: `pattern-<name>` or the file name without its extension. */
std::string defaultInputId(const std::string& spec);

/**
 * Reads a manifest: one input per line, `id,spec` or just `spec`. Blank lines
 * and lines starting with `#` are skipped.
 */
std::vector<BenchInput> readManifest(const std::string& path);

/**
 * Seed for one task. A function of the task's identity only, so it does not
 * depend on thread count, scheduling, or where the task sits in the batch.
 */
uint64_t taskSeed(uint64_t baseSeed, const std::string& inputId, int targetStuds,
                  const std::string& solver, int repeat);

struct BenchConfig {
  std::vector<BenchInput> inputs;
  /** Relative file specs resolve against this directory when set. */
  std::string inputRoot;
  /** Studs on the longest side of each grid. */
  std::vector<int> sizes{8, 16, 32};
  std::vector<std::string> solvers{"greedy", "anneal"};
  int repeats = 1;
  uint64_t seed = 8420;
  /** OpenMP team size. 0 keeps the runtime default (OMP_NUM_THREADS). */
  int threads = 0;
  /** When > 0, fail before the batch unless the team has exactly this many threads. */
  int expectThreads = 0;
  /** Wall-clock guard per solver call. */
  int64_t solverBudgetMs = 10'000;
  /** Fixed annealing iteration budget. */
  int annealIters = 4000;
  /** "cpu", "openmp", "cuda" or "auto". */
  std::string matchBackend = "cpu";
  /** Directory for records.jsonl and summary.json. Empty writes nothing. */
  std::string outDir;
  /** Also write each task's placements to its own JSON file under outDir/placements. */
  bool writePlacements = false;
  std::string runId;
};

struct TaskRecord {
  int taskIndex = 0;
  std::string inputId;
  int targetStuds = 0;
  std::string solver;
  int repeat = 0;
  uint64_t seed = 0;

  int gridWidth = 0;
  int gridHeight = 0;
  int studs = 0;
  std::string gridHash;
  int gridColors = 0;
  int largestComponent = 0;
  /** Greedy piece count on the same grid, the paired baseline. -1 if unavailable. */
  int greedyPieces = -1;

  /**
   * ok          valid layout, solver ran to completion
   * fallback    valid layout, exact solver used greedy on components over the size limit
   * timeout     valid layout, a wall-clock guard cut the solver short (not reproducible)
   * invalid     layout rejected by the validator
   * error       solver threw
   * input_error the input could not be loaded or sampled
   */
  std::string outcome;
  /** Raw status string from the engine. */
  std::string solverStatus;
  std::string error;
  int pieces = 0;
  bool valid = false;
  /** Exact solvers only: every component's minimum was proven. */
  bool provenOptimal = false;
  std::string layoutHash;
  /**
   * 1x1 plates (part 3024) the layout uses in a color whose catalog entry does
   * not list that part. The packers emit these as a last resort and the
   * validator accepts them, so they are counted. Always 0 with a catalog from
   * bricks.db, where the palette is exactly the colors that have part 3024.
   */
  int unlisted1x1 = 0;
  PackStats stats;

  double solverMs = 0;
  double validateMs = 0;
  /** OpenMP thread that ran the task. */
  int thread = 0;
};

struct SolverAggregate {
  std::string solver;
  int targetStuds = 0;
  int tasks = 0;
  int valid = 0;
  int64_t pieces = 0;
  double solverMsSum = 0;
  double solverMsMedian = 0;
};

struct BenchSummary {
  std::string runId;
  std::string startedUtc;

  /** Thread accounting. `teamSize` is what the solve batch actually ran with. */
  int threadsRequested = 0;
  int teamSize = 1;
  int ompMaxThreads = 1;
  std::string ompNumThreadsEnv;
  double cgroupCpuLimit = 0;
  int affinityCpus = 0;

  MatchStats match;
  std::string matchBackendRequested;
  std::string matchNote;

  double loadSampleMs = 0;
  double matchMs = 0;
  double gridBuildMs = 0;
  double solveBatchMs = 0;
  double totalMs = 0;
  double solverMsSum = 0;
  double validateMsSum = 0;
  /**
   * Thread time tasks spent on their own output inside the solve batch:
   * serializing and writing the record (including waiting for the writer
   * lock) and the placements file. Sum over tasks, and the longest single call.
   */
  double outputMsSum = 0;
  double outputMsMax = 0;
  /** Process CPU seconds spent inside the solve batch. */
  double batchCpuSeconds = 0;
  double cpuUserSeconds = 0;
  double cpuSystemSeconds = 0;
  int64_t peakRssKb = 0;

  int tasksTotal = 0;
  int tasksOk = 0;
  int tasksFallback = 0;
  int tasksTimeout = 0;
  int tasksInvalid = 0;
  int tasksError = 0;
  int validMosaics = 0;
  /** Sum of TaskRecord::unlisted1x1. */
  int64_t unlisted1x1 = 0;

  /**
   * Fingerprint of every task's identity, seed, grid, piece count and layout,
   * in an order independent of scheduling. Two runs of the same workload
   * agree on it at any thread count as long as `tasksTimeout` is 0 in both.
   */
  std::string resultsDigest;

  std::vector<SolverAggregate> bySolver;
  /** Canonical task order (repeat, input, size, solver), not completion order. */
  std::vector<TaskRecord> tasks;

  /** True when every task produced a valid layout. */
  bool allValid() const { return tasksInvalid == 0 && tasksError == 0; }
};

/**
 * Preprocesses every (input, size) grid, then runs every (grid, solver,
 * repeat) task in an OpenMP parallel loop. The catalog is shared read-only.
 * Each task owns its solver state, RNG and output record. `log` may be null.
 */
BenchSummary runBench(const Catalog& catalog, const BenchConfig& config, std::ostream* log);

struct MatchBenchConfig {
  std::vector<int64_t> pixelCounts{4096, 65536, 1048576};
  /** Backend names, or the single entry "all". */
  std::vector<std::string> backends{"all"};
  int reps = 3;
  int threads = 0;
  uint64_t seed = 8420;
  /** Optional image whose pixels are tiled to each size instead of random colors. */
  std::string imagePath;
  /** JSONL output file. Empty writes nothing. */
  std::string outPath;
};

struct MatchBenchRow {
  std::string backend;
  int64_t pixels = 0;
  int paletteSize = 0;
  int threads = 1;
  bool skipped = false;
  std::string skipReason;
  double bestMs = 0;
  double medianMs = 0;
  double megapixelsPerSecond = 0;
  double speedupVsCpu = 0;
  /** Pixels whose index differs from the CPU reference. Must be 0. */
  int64_t mismatches = 0;
  MatchStats stats;
};

/** Times the color-matching stage alone on each backend and checks it against the reference. */
std::vector<MatchBenchRow> runMatchBench(const Catalog& catalog, const MatchBenchConfig& config,
                                         std::ostream* log);

/** Build and runtime facts as a JSON object string (`lego_bench info`). */
std::string describeEnvironment(bool probeCuda);

}  // namespace bench
}  // namespace lego

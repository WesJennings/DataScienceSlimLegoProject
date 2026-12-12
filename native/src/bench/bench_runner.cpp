#include "lego/bench.hpp"

#include "lego/image_sampler.hpp"
#include "lego/layout_check.hpp"
#include "lego/packers.hpp"
#include "lego/pipeline.hpp"
#include "json_out.hpp"
#include "runtime_info.hpp"

#include "json.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <ostream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>

#include <unistd.h>

#if defined(_OPENMP)
#include <omp.h>
#endif

namespace lego {
namespace bench {
namespace {

using json = nlohmann::ordered_json;
using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point t0) {
  return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
}

double round3(double v) {
  return std::round(v * 1000.0) / 1000.0;
}

struct PreparedGrid {
  int inputIndex = 0;
  int targetStuds = 0;
  bool ok = false;
  std::string error;
  int width = 0;
  int height = 0;
  std::vector<int> argb;
  StudGrid studs;
  std::string hash;
  int colors = 0;
  int largestComponent = 0;
  int greedyPieces = -1;
};

struct Task {
  int gridIndex = 0;
  std::string solver;
  int repeat = 0;
};

std::string resolveSpecPath(const std::string& spec, const std::string& root) {
  std::filesystem::path p(spec);
  if (root.empty() || p.is_absolute()) {
    return spec;
  }
  return (std::filesystem::path(root) / p).string();
}

DecodedImage loadInput(const BenchInput& input, const std::string& root) {
  const std::string prefix = "pattern:";
  if (input.spec.compare(0, prefix.size(), prefix) == 0) {
    return makePattern(input.spec.substr(prefix.size()));
  }
  return loadImageArgb(resolveSpecPath(input.spec, root));
}

std::string safeFileName(const std::string& s) {
  std::string out = s;
  for (char& c : out) {
    bool keep = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                c == '.' || c == '-' || c == '_';
    if (!keep) {
      c = '_';
    }
  }
  return out;
}

void validateConfig(const BenchConfig& cfg) {
  if (cfg.inputs.empty()) {
    throw std::invalid_argument("no inputs: pass --input or --manifest");
  }
  if (cfg.sizes.empty()) {
    throw std::invalid_argument("no grid sizes");
  }
  for (int s : cfg.sizes) {
    if (s < 1 || s > 512) {
      throw std::invalid_argument("grid size must be in [1, 512] studs");
    }
  }
  if (cfg.solvers.empty()) {
    throw std::invalid_argument("no solvers");
  }
  if (cfg.repeats < 1) {
    throw std::invalid_argument("repeats must be >= 1");
  }
  if (cfg.annealIters < 0) {
    throw std::invalid_argument("anneal iterations must be >= 0");
  }
  if (cfg.solverBudgetMs < 1) {
    throw std::invalid_argument("solver budget must be >= 1 ms");
  }
  if (cfg.threads < 0 || cfg.expectThreads < 0) {
    throw std::invalid_argument("thread counts must not be negative");
  }
  std::set<std::string> ids;
  for (const BenchInput& in : cfg.inputs) {
    if (in.id.empty() || in.spec.empty()) {
      throw std::invalid_argument("inputs need a non-empty id and spec");
    }
    if (!ids.insert(in.id).second) {
      throw std::invalid_argument("duplicate input id: " + in.id);
    }
  }
}

json statsToJson(const PackStats& s) {
  json o;
  o["components"] = s.components;
  o["exact_components"] = s.exactComponents;
  o["fallback_size_limit"] = s.fallbackSizeLimit;
  o["fallback_time_budget"] = s.fallbackTimeBudget;
  o["iterations"] = s.iterations;
  o["budget_exhausted"] = s.budgetExhausted;
  return o;
}

json taskToJson(const TaskRecord& t, const std::string& runId) {
  json o;
  o["record"] = "task";
  o["run_id"] = runId;
  o["task_index"] = t.taskIndex;
  o["input"] = t.inputId;
  o["target_studs"] = t.targetStuds;
  o["solver"] = t.solver;
  o["repeat"] = t.repeat;
  o["seed"] = t.seed;
  o["grid_width"] = t.gridWidth;
  o["grid_height"] = t.gridHeight;
  o["studs"] = t.studs;
  o["grid_hash"] = t.gridHash;
  o["grid_colors"] = t.gridColors;
  o["largest_component"] = t.largestComponent;
  o["greedy_pieces"] = t.greedyPieces;
  o["outcome"] = t.outcome;
  o["solver_status"] = t.solverStatus;
  o["valid"] = t.valid;
  o["proven_optimal"] = t.provenOptimal;
  o["pieces"] = t.pieces;
  o["layout_hash"] = t.layoutHash;
  o["unlisted_1x1"] = t.unlisted1x1;
  o["solver_ms"] = round3(t.solverMs);
  o["validate_ms"] = round3(t.validateMs);
  o["thread"] = t.thread;
  o["stats"] = statsToJson(t.stats);
  if (!t.error.empty()) {
    o["error"] = t.error;
  }
  return o;
}

json matchToJson(const MatchStats& m) {
  json o;
  o["backend"] = m.backend;
  o["device"] = m.device;
  o["pixels"] = m.pixels;
  o["threads"] = m.threads;
  o["total_ms"] = round3(m.totalMs);
  o["upload_ms"] = round3(m.uploadMs);
  o["kernel_ms"] = round3(m.kernelMs);
  o["download_ms"] = round3(m.downloadMs);
  o["recheck_ms"] = round3(m.recheckMs);
  o["rechecked"] = m.rechecked;
  return o;
}

json buildToJson() {
  json o;
  o["git_commit"] = buildGitCommit();
  o["build_type"] = buildType();
  o["compiler"] = buildCompiler();
  o["openmp"] = matchOpenMpCompiled();
  o["cuda"] = matchCudaCompiled();
  if (matchCudaCompiled()) {
    o["cuda_architectures"] = matchCudaArchitectures();
  }
  return o;
}

json runtimeToJson(const RuntimeInfo& rt) {
  json o;
  o["hostname"] = rt.hostname;
  o["cpu_model"] = rt.cpuModel;
  o["hardware_concurrency"] = rt.hardwareConcurrency;
  o["affinity_cpus"] = rt.affinityCpus;
  o["cgroup_cpu_limit"] = round3(rt.cgroupCpuLimit);
  o["openmp_version"] = rt.openmpVersion;
  o["omp_num_threads_env"] = rt.ompNumThreadsEnv;
  o["omp_max_threads"] = rt.ompMaxThreads;
  return o;
}

/** Job metadata a Kubernetes manifest can pass in; recorded verbatim when set. */
json environmentToJson() {
  json o = json::object();
  for (const char* name : {"LEGO_IMAGE", "LEGO_IMAGE_DIGEST", "JOB_NAME", "POD_NAME", "NODE_NAME",
                           "POD_NAMESPACE", "CPU_REQUEST", "CPU_LIMIT"}) {
    const char* v = std::getenv(name);
    if (v && v[0]) {
      o[name] = v;
    }
  }
  return o;
}

double median(std::vector<double> v) {
  if (v.empty()) {
    return 0;
  }
  std::sort(v.begin(), v.end());
  size_t mid = v.size() / 2;
  return v.size() % 2 == 1 ? v[mid] : 0.5 * (v[mid - 1] + v[mid]);
}

std::string digestOf(const std::vector<TaskRecord>& tasks) {
  std::vector<std::string> lines;
  lines.reserve(tasks.size());
  for (const TaskRecord& t : tasks) {
    std::ostringstream ss;
    ss << t.inputId << '|' << std::setw(6) << std::setfill('0') << t.targetStuds << '|'
       << t.solver << '|' << std::setw(6) << t.repeat << '|' << t.seed << '|' << t.gridHash
       << '|' << t.pieces << '|' << t.layoutHash << '|' << (t.valid ? 1 : 0);
    lines.push_back(ss.str());
  }
  std::sort(lines.begin(), lines.end());
  uint64_t h = fnv1a64(std::string("lego-bench-digest-v1"));
  for (const std::string& line : lines) {
    h = fnv1a64(line, h);
    h = fnv1a64("\n", 1, h);
  }
  return hex64(h);
}

class RecordSink {
 public:
  RecordSink(const std::string& outDir, const std::string& runId, std::ostream* log, int total)
      : runId_(runId), log_(log), total_(total) {
    if (!outDir.empty()) {
      const std::string path = outDir + "/records.jsonl";
      file_.open(path, std::ios::out | std::ios::trunc);
      if (!file_) {
        throw std::runtime_error("could not write " + path);
      }
    }
  }

  /** Called by the worker that finished the task. One line, flushed, so a killed Job keeps it. */
  void emit(const TaskRecord& t) {
    const auto t0 = Clock::now();
    std::string line = dumpJson(taskToJson(t, runId_));
    std::lock_guard<std::mutex> lock(mutex_);
    done_++;
    if (file_.is_open()) {
      file_ << line << '\n';
      file_.flush();
      if (!file_) {
        throw std::runtime_error("writing records.jsonl failed");
      }
    }
    if (log_) {
      *log_ << "[task " << done_ << "/" << total_ << "] " << t.inputId << " " << t.targetStuds
            << " " << t.solver << " r" << t.repeat << " -> " << t.outcome
            << " pieces=" << t.pieces << " solver_ms=" << round3(t.solverMs)
            << " thread=" << t.thread;
      if (!t.error.empty()) {
        *log_ << " error=" << t.error;
      }
      *log_ << std::endl;
    }
    addOutputTimeLocked(msSince(t0));
  }

  /** Output work a task did outside emit(), such as its placements file. */
  void addOutputTime(double ms) {
    std::lock_guard<std::mutex> lock(mutex_);
    addOutputTimeLocked(ms);
  }

  /** Only read after the batch, when no worker is running. */
  double outputMsSum() const { return outputMsSum_; }
  double outputMsMax() const { return outputMsMax_; }

 private:
  void addOutputTimeLocked(double ms) {
    outputMsSum_ += ms;
    outputMsMax_ = std::max(outputMsMax_, ms);
  }

  std::string runId_;
  std::ostream* log_;
  int total_;
  int done_ = 0;
  double outputMsSum_ = 0;
  double outputMsMax_ = 0;
  std::ofstream file_;
  std::mutex mutex_;
};

void makeOutputDir(const std::string& dir) {
  std::error_code ec;
  std::filesystem::create_directories(dir, ec);
  if (ec) {
    throw std::runtime_error("cannot create output directory " + dir + ": " + ec.message() +
                             " (running as uid " + std::to_string(::getuid()) +
                             "; that user must be able to write there)");
  }
}

void writePlacements(const std::string& path, const TaskRecord& t,
                     const std::vector<PlacedPart>& placed) {
  json parts = json::array();
  for (const PlacedPart& p : placed) {
    json o;
    o["partNum"] = p.partNum;
    o["colorId"] = p.colorId;
    o["colorName"] = p.colorName;
    o["x"] = p.x;
    o["y"] = p.y;
    o["w"] = p.w;
    o["h"] = p.h;
    parts.push_back(std::move(o));
  }
  json doc;
  doc["input"] = t.inputId;
  doc["target_studs"] = t.targetStuds;
  doc["solver"] = t.solver;
  doc["repeat"] = t.repeat;
  doc["seed"] = t.seed;
  doc["grid_width"] = t.gridWidth;
  doc["grid_height"] = t.gridHeight;
  doc["layout_hash"] = t.layoutHash;
  doc["placed"] = std::move(parts);
  std::ofstream out(path);
  if (!out) {
    throw std::runtime_error("could not write " + path);
  }
  out << dumpJson(doc, 1) << '\n';
  if (!out) {
    throw std::runtime_error("writing " + path + " failed");
  }
}

json summaryToJson(const BenchSummary& s, const BenchConfig& cfg, const Catalog& catalog,
                   const RuntimeInfo& rt) {
  json o;
  o["record"] = "summary";
  o["run_id"] = s.runId;
  o["started_utc"] = s.startedUtc;
  o["build"] = buildToJson();
  o["runtime"] = runtimeToJson(rt);
  o["environment"] = environmentToJson();

  json threads;
  threads["requested"] = s.threadsRequested;
  threads["omp_num_threads_env"] = s.ompNumThreadsEnv;
  threads["omp_max_threads"] = s.ompMaxThreads;
  threads["team_size"] = s.teamSize;
  threads["cgroup_cpu_limit"] = round3(s.cgroupCpuLimit);
  threads["affinity_cpus"] = s.affinityCpus;
  o["threads"] = std::move(threads);

  json cat;
  cat["path"] = catalog.dbPath;
  cat["palette_colors"] = catalog.palette.size();
  cat["fingerprint"] = catalogFingerprint(catalog);
  o["catalog"] = std::move(cat);

  json config;
  json inputs = json::array();
  for (const BenchInput& in : cfg.inputs) {
    inputs.push_back({{"id", in.id}, {"spec", in.spec}});
  }
  config["inputs"] = std::move(inputs);
  config["input_root"] = cfg.inputRoot;
  config["sizes"] = cfg.sizes;
  config["solvers"] = cfg.solvers;
  config["repeats"] = cfg.repeats;
  config["seed"] = cfg.seed;
  config["solver_budget_ms"] = cfg.solverBudgetMs;
  config["anneal_iters"] = cfg.annealIters;
  config["match_backend"] = cfg.matchBackend;
  o["config"] = std::move(config);

  json match = matchToJson(s.match);
  match["requested"] = s.matchBackendRequested;
  match["note"] = s.matchNote;
  o["match"] = std::move(match);

  json phases;
  phases["load_sample"] = round3(s.loadSampleMs);
  phases["match"] = round3(s.matchMs);
  phases["grid_build"] = round3(s.gridBuildMs);
  phases["solve_batch"] = round3(s.solveBatchMs);
  phases["total"] = round3(s.totalMs);
  o["phases_ms"] = std::move(phases);

  json tasks;
  tasks["total"] = s.tasksTotal;
  tasks["ok"] = s.tasksOk;
  tasks["fallback"] = s.tasksFallback;
  tasks["timeout"] = s.tasksTimeout;
  tasks["invalid"] = s.tasksInvalid;
  tasks["error"] = s.tasksError;
  tasks["valid_mosaics"] = s.validMosaics;
  tasks["unlisted_1x1"] = s.unlisted1x1;
  o["tasks"] = std::move(tasks);

  const double batchSeconds = s.solveBatchMs / 1000.0;
  json perf;
  perf["solver_ms_sum"] = round3(s.solverMsSum);
  perf["validate_ms_sum"] = round3(s.validateMsSum);
  perf["output_ms_sum"] = round3(s.outputMsSum);
  perf["output_ms_max"] = round3(s.outputMsMax);
  perf["mosaics_per_second"] = batchSeconds > 0 ? round3(s.validMosaics / batchSeconds) : 0.0;
  perf["batch_cpu_seconds"] = round3(s.batchCpuSeconds);
  perf["batch_cpu_utilization"] =
      (batchSeconds > 0 && s.teamSize > 0)
          ? round3(s.batchCpuSeconds / (batchSeconds * s.teamSize))
          : 0.0;
  perf["process_cpu_user_seconds"] = round3(s.cpuUserSeconds);
  perf["process_cpu_system_seconds"] = round3(s.cpuSystemSeconds);
  perf["peak_rss_kb"] = s.peakRssKb;
  o["performance"] = std::move(perf);

  json by = json::array();
  for (const SolverAggregate& a : s.bySolver) {
    json row;
    row["solver"] = a.solver;
    row["target_studs"] = a.targetStuds;
    row["tasks"] = a.tasks;
    row["valid"] = a.valid;
    row["pieces"] = a.pieces;
    row["solver_ms_sum"] = round3(a.solverMsSum);
    row["solver_ms_median"] = round3(a.solverMsMedian);
    by.push_back(std::move(row));
  }
  o["by_solver"] = std::move(by);

  o["results_digest"] = s.resultsDigest;
  o["reproducible"] = s.tasksTimeout == 0;
  return o;
}

}  // namespace

BenchSummary runBench(const Catalog& catalog, const BenchConfig& configIn, std::ostream* log) {
  BenchConfig cfg = configIn;
  validateConfig(cfg);
  for (std::string& solver : cfg.solvers) {
    solver = canonicalPackMode(solver);
  }
  if (catalog.palette.empty()) {
    throw std::invalid_argument("catalog has no palette colors");
  }

  const auto runStart = Clock::now();
  BenchSummary summary;
  summary.startedUtc = utcNow();
  summary.runId = cfg.runId.empty() ? "run-" + summary.startedUtc : cfg.runId;
  summary.threadsRequested = cfg.threads;
  summary.matchBackendRequested = cfg.matchBackend;

  summary.ompMaxThreads = applyThreadRequest(cfg.threads);
  RuntimeInfo rt = queryRuntime();
  summary.ompNumThreadsEnv = rt.ompNumThreadsEnv;
  summary.cgroupCpuLimit = rt.cgroupCpuLimit;
  summary.affinityCpus = rt.affinityCpus;

  const int probedTeam = measureTeamSize();
  if (log) {
    *log << "[omp] compiled=" << (rt.openmpCompiled ? "yes" : "no") << " team_size="
         << probedTeam << " omp_max_threads=" << summary.ompMaxThreads << " OMP_NUM_THREADS="
         << (rt.ompNumThreadsEnv.empty() ? "(unset)" : rt.ompNumThreadsEnv)
         << " requested=" << cfg.threads << " affinity_cpus=" << rt.affinityCpus
         << " cgroup_cpu_limit=";
    if (rt.cgroupCpuLimit > 0) {
      *log << rt.cgroupCpuLimit;
    } else {
      *log << "none";
    }
    *log << std::endl;
    if (!rt.openmpCompiled && cfg.threads > 1) {
      *log << "[omp] WARNING: " << cfg.threads
           << " threads requested but this binary was built without OpenMP" << std::endl;
    }
    if (rt.cgroupCpuLimit > 0 && probedTeam > static_cast<int>(std::ceil(rt.cgroupCpuLimit))) {
      *log << "[omp] WARNING: team of " << probedTeam << " threads exceeds the container CPU "
           << "limit of " << rt.cgroupCpuLimit
           << "; set OMP_NUM_THREADS (or --threads) to the allocation" << std::endl;
    }
  }
  if (cfg.expectThreads > 0 && probedTeam != cfg.expectThreads) {
    throw std::runtime_error("expected an OpenMP team of " + std::to_string(cfg.expectThreads) +
                             " threads but the runtime provides " +
                             std::to_string(probedTeam));
  }

  ResolvedMatchBackend resolved = resolveMatchBackend(cfg.matchBackend);
  summary.matchNote = resolved.note;
  if (log && !resolved.note.empty()) {
    *log << "[match] " << resolved.note << std::endl;
  }

  if (!cfg.outDir.empty()) {
    makeOutputDir(cfg.outDir);
    if (cfg.writePlacements) {
      makeOutputDir(cfg.outDir + "/placements");
    }
  }

  const int inputCount = static_cast<int>(cfg.inputs.size());
  const int sizeCount = static_cast<int>(cfg.sizes.size());
  std::vector<PreparedGrid> grids(static_cast<size_t>(inputCount) * sizeCount);

  // Phase 1: decode and area-average each input. Inputs are independent.
  auto phaseStart = Clock::now();
#if defined(_OPENMP)
#pragma omp parallel for schedule(dynamic, 1)
#endif
  for (int i = 0; i < inputCount; i++) {
    std::string error;
    try {
      DecodedImage src = loadInput(cfg.inputs[i], cfg.inputRoot);
      for (int s = 0; s < sizeCount; s++) {
        PreparedGrid& g = grids[static_cast<size_t>(i) * sizeCount + s];
        g.inputIndex = i;
        g.targetStuds = cfg.sizes[s];
        gridSizeForLongestSide(src.width, src.height, g.targetStuds, &g.width, &g.height);
        ImageBuffer buf =
            toStudGridExact(src.argb.data(), src.width, src.height, g.width, g.height);
        g.width = buf.width;
        g.height = buf.height;
        g.argb = std::move(buf.argb);
        g.ok = true;
      }
    } catch (const std::exception& e) {
      error = e.what();
    }
    if (!error.empty()) {
      for (int s = 0; s < sizeCount; s++) {
        PreparedGrid& g = grids[static_cast<size_t>(i) * sizeCount + s];
        g.inputIndex = i;
        g.targetStuds = cfg.sizes[s];
        g.ok = false;
        g.error = error;
      }
    }
  }
  summary.loadSampleMs = msSince(phaseStart);

  // Phase 2: one color-matching call over every grid's pixels. This is the
  // stage the CUDA backend accelerates, and batching it keeps the GPU out of
  // the per-task loop.
  phaseStart = Clock::now();
  std::vector<int> allPixels;
  for (const PreparedGrid& g : grids) {
    if (g.ok) {
      allPixels.insert(allPixels.end(), g.argb.begin(), g.argb.end());
    }
  }
  const std::vector<PaletteEntry> palette = paletteRgb(catalog.palette);
  std::vector<int> allIndex =
      matchPixels(resolved.backend, allPixels.data(), allPixels.size(), palette, &summary.match);
  summary.matchMs = msSince(phaseStart);
  if (log) {
    *log << "[match] backend=" << summary.match.backend << " pixels=" << summary.match.pixels
         << " ms=" << round3(summary.match.totalMs);
    if (!summary.match.device.empty()) {
      *log << " device=\"" << summary.match.device << "\" rechecked="
           << summary.match.rechecked;
    }
    *log << std::endl;
  }

  // Phase 3: build each solver grid and its fingerprints.
  phaseStart = Clock::now();
  std::vector<size_t> pixelOffset(grids.size(), 0);
  {
    size_t offset = 0;
    for (size_t gi = 0; gi < grids.size(); gi++) {
      pixelOffset[gi] = offset;
      if (grids[gi].ok) {
        offset += grids[gi].argb.size();
      }
    }
  }
  const int gridCount = static_cast<int>(grids.size());
#if defined(_OPENMP)
#pragma omp parallel for schedule(dynamic, 1)
#endif
  for (int gi = 0; gi < gridCount; gi++) {
    PreparedGrid& g = grids[static_cast<size_t>(gi)];
    if (!g.ok) {
      continue;
    }
    try {
      g.studs.assign(static_cast<size_t>(g.height),
                     std::vector<LegoElement>(static_cast<size_t>(g.width)));
      std::set<int> colors;
      const size_t base = pixelOffset[static_cast<size_t>(gi)];
      for (int y = 0; y < g.height; y++) {
        for (int x = 0; x < g.width; x++) {
          int idx = allIndex[base + static_cast<size_t>(y) * g.width + x];
          const LegoElement& el = catalog.palette.at(static_cast<size_t>(idx));
          g.studs[y][x] = el;
          colors.insert(el.colorId);
        }
      }
      g.colors = static_cast<int>(colors.size());
      g.hash = hex64(gridHash(g.studs));
      g.largestComponent = largestComponent(g.studs);
      g.greedyPieces = packGreedy(catalog.plates, g.studs).pieceCount();
    } catch (const std::exception& e) {
      g.ok = false;
      g.error = e.what();
    }
  }
  summary.gridBuildMs = msSince(phaseStart);

  // Canonical task order. Results never depend on it, only the listing does.
  std::vector<Task> tasks;
  for (int r = 0; r < cfg.repeats; r++) {
    for (int gi = 0; gi < gridCount; gi++) {
      for (const std::string& solver : cfg.solvers) {
        tasks.push_back(Task{gi, solver, r});
      }
    }
  }
  const int taskCount = static_cast<int>(tasks.size());
  summary.tasks.assign(static_cast<size_t>(taskCount), TaskRecord{});
  RecordSink sink(cfg.outDir, summary.runId, log, taskCount);

  auto runTask = [&](int ti) {
    const Task& task = tasks[static_cast<size_t>(ti)];
    const PreparedGrid& g = grids[static_cast<size_t>(task.gridIndex)];
    const BenchInput& input = cfg.inputs[static_cast<size_t>(g.inputIndex)];
    // The record lives in this task's own slot; no other thread touches it.
    TaskRecord& rec = summary.tasks[static_cast<size_t>(ti)];
    rec.taskIndex = ti;
    rec.inputId = input.id;
    rec.targetStuds = g.targetStuds;
    rec.solver = task.solver;
    rec.repeat = task.repeat;
    rec.seed = taskSeed(cfg.seed, input.id, g.targetStuds, task.solver, task.repeat);
    rec.thread = currentThread();
    if (!g.ok) {
      rec.outcome = "input_error";
      rec.error = g.error;
      sink.emit(rec);
      return;
    }
    rec.gridWidth = g.width;
    rec.gridHeight = g.height;
    rec.studs = g.width * g.height;
    rec.gridHash = g.hash;
    rec.gridColors = g.colors;
    rec.largestComponent = g.largestComponent;
    rec.greedyPieces = g.greedyPieces;
    try {
      PackOptions options;
      options.seed = static_cast<int64_t>(rec.seed);
      options.annealMaxIters = cfg.annealIters;
      options.timeBudgetMs = cfg.solverBudgetMs;

      auto t0 = Clock::now();
      PackResult result = pack(task.solver, catalog.plates, g.studs, options);
      rec.solverMs = msSince(t0);

      t0 = Clock::now();
      LayoutCheck check = validateLayout(catalog.plates, g.studs, result.placed);
      rec.validateMs = msSince(t0);

      rec.solverStatus = result.status;
      rec.stats = result.stats;
      rec.pieces = result.pieceCount();
      rec.valid = check.ok;
      rec.unlisted1x1 = check.unlisted1x1;
      rec.layoutHash = hex64(layoutHash(result.placed));
      rec.provenOptimal = (task.solver == "dlx" || task.solver == "ilp") && check.ok &&
                          result.stats.exactComponents == result.stats.components;
      if (!check.ok) {
        rec.outcome = "invalid";
        rec.error = check.error;
      } else if (result.stats.budgetExhausted) {
        rec.outcome = "timeout";
      } else if (result.stats.fallbackSizeLimit > 0) {
        rec.outcome = "fallback";
      } else {
        rec.outcome = "ok";
      }
      if (cfg.writePlacements && !cfg.outDir.empty()) {
        const std::string name = safeFileName(input.id) + "_s" +
                                 std::to_string(g.targetStuds) + "_" + task.solver + "_r" +
                                 std::to_string(task.repeat) + ".json";
        t0 = Clock::now();
        writePlacements(cfg.outDir + "/placements/" + name, rec, result.placed);
        sink.addOutputTime(msSince(t0));
      }
    } catch (const std::exception& e) {
      rec.outcome = "error";
      rec.valid = false;
      rec.error = e.what();
    }
    sink.emit(rec);
  };

  // An exception must not leave an OpenMP region (that ends the process with
  // no summary). Solver failures are already recorded per task; what can
  // still throw is writing the record itself, which stops the run cleanly.
  std::mutex failureMutex;
  std::string batchFailure;
  auto runTaskGuarded = [&](int ti) {
    try {
      runTask(ti);
    } catch (const std::exception& e) {
      std::lock_guard<std::mutex> lock(failureMutex);
      if (batchFailure.empty()) {
        batchFailure = e.what();
      }
    } catch (...) {
      std::lock_guard<std::mutex> lock(failureMutex);
      if (batchFailure.empty()) {
        batchFailure = "unknown error";
      }
    }
  };

  // Phase 4: the measured batch. Tasks are independent, so a dynamic schedule
  // hands each idle thread the next one.
  int team = 1;
  const ResourceUsage usageBefore = queryResourceUsage();
  const auto batchStart = Clock::now();
#if defined(_OPENMP)
#pragma omp parallel
  {
#pragma omp single
    team = omp_get_num_threads();
#pragma omp for schedule(dynamic, 1)
    for (int ti = 0; ti < taskCount; ti++) {
      runTaskGuarded(ti);
    }
  }
#else
  for (int ti = 0; ti < taskCount; ti++) {
    runTaskGuarded(ti);
  }
#endif
  summary.solveBatchMs = msSince(batchStart);
  const ResourceUsage usageAfter = queryResourceUsage();
  summary.teamSize = team;
  summary.batchCpuSeconds = (usageAfter.userSeconds + usageAfter.systemSeconds) -
                            (usageBefore.userSeconds + usageBefore.systemSeconds);
  summary.cpuUserSeconds = usageAfter.userSeconds;
  summary.cpuSystemSeconds = usageAfter.systemSeconds;
  summary.peakRssKb = usageAfter.peakRssKb;
  summary.outputMsSum = sink.outputMsSum();
  summary.outputMsMax = sink.outputMsMax();
  if (!batchFailure.empty()) {
    throw std::runtime_error("task output failed, run stopped: " + batchFailure);
  }

  std::map<std::pair<std::string, int>, std::vector<double>> timesByGroup;
  std::map<std::pair<std::string, int>, SolverAggregate> groups;
  summary.tasksTotal = taskCount;
  for (const TaskRecord& t : summary.tasks) {
    if (t.outcome == "ok") {
      summary.tasksOk++;
    } else if (t.outcome == "fallback") {
      summary.tasksFallback++;
    } else if (t.outcome == "timeout") {
      summary.tasksTimeout++;
    } else if (t.outcome == "invalid") {
      summary.tasksInvalid++;
    } else {
      summary.tasksError++;
    }
    if (t.valid) {
      summary.validMosaics++;
    }
    summary.unlisted1x1 += t.unlisted1x1;
    summary.solverMsSum += t.solverMs;
    summary.validateMsSum += t.validateMs;
    auto key = std::make_pair(t.solver, t.targetStuds);
    SolverAggregate& agg = groups[key];
    agg.solver = t.solver;
    agg.targetStuds = t.targetStuds;
    agg.tasks++;
    if (t.valid) {
      agg.valid++;
      agg.pieces += t.pieces;
      agg.solverMsSum += t.solverMs;
      timesByGroup[key].push_back(t.solverMs);
    }
  }
  for (const std::string& solver : cfg.solvers) {
    for (int size : cfg.sizes) {
      auto key = std::make_pair(solver, size);
      auto it = groups.find(key);
      if (it == groups.end()) {
        continue;
      }
      it->second.solverMsMedian = median(timesByGroup[key]);
      summary.bySolver.push_back(it->second);
      groups.erase(it);
    }
  }
  summary.resultsDigest = digestOf(summary.tasks);
  summary.totalMs = msSince(runStart);

  if (log) {
    *log << "[omp] solve batch ran with team_size=" << summary.teamSize << std::endl;
  }
  if (!cfg.outDir.empty()) {
    const std::string path = cfg.outDir + "/summary.json";
    std::ofstream out(path);
    if (!out) {
      throw std::runtime_error("could not write " + path);
    }
    out << dumpJson(summaryToJson(summary, cfg, catalog, rt), 2) << '\n';
    if (!out) {
      throw std::runtime_error("writing " + path + " failed");
    }
  }
  return summary;
}

std::string describeEnvironment(bool probeCuda) {
  applyThreadRequest(0);
  RuntimeInfo rt = queryRuntime();
  json o;
  o["build"] = buildToJson();
  json runtime = runtimeToJson(rt);
  runtime["team_size"] = measureTeamSize();
  o["runtime"] = std::move(runtime);
  json cuda;
  cuda["compiled"] = matchCudaCompiled();
  if (probeCuda) {
    const MatchBackendInfo& info = matchBackendInfo();
    cuda["available"] = info.cudaAvailable;
    cuda["device"] = info.cudaDevice;
    cuda["reason"] = info.cudaReason;
  }
  cuda["architectures"] = matchCudaArchitectures();
  o["cuda"] = std::move(cuda);
  return dumpJson(o, 2);
}

}  // namespace bench
}  // namespace lego

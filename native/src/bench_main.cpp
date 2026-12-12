// lego_bench: headless batch benchmark for the DATA SCI 8420 mosaic study.
//
//   lego_bench run          solver batch over independent mosaics (OpenMP)
//   lego_bench match-bench  color-matching stage on cpu / openmp / cuda
//   lego_bench info         build and runtime capabilities as JSON

#include "lego/bench.hpp"
#include "lego/catalog.hpp"
#include "lego/pipeline.hpp"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using lego::bench::BenchConfig;
using lego::bench::BenchInput;
using lego::bench::BenchSummary;
using lego::bench::MatchBenchConfig;

constexpr int kExitOk = 0;
constexpr int kExitUsage = 1;
constexpr int kExitFailedTasks = 3;

const char* kUsage = R"(lego_bench - headless LEGO mosaic benchmark

Usage:
  lego_bench run [options]          run solvers over independent mosaics
  lego_bench match-bench [options]  time the color-matching stage per backend
  lego_bench info                   print build/runtime capabilities (JSON)

Catalog (run, match-bench):
  --catalog PATH        SQLite catalog (default: $LEGO_DB_PATH, then data/bricks.db)
  --smoke-catalog       built-in 8-color catalog for smoke tests (not for results)

run options:
  --input SPEC          image path or pattern:<solid|stripes|checker|gradient|noise>
                        (repeatable; id defaults to the file stem / pattern name)
  --manifest FILE       one input per line: "id,spec" or "spec"; '#' comments
  --input-root DIR      base directory for relative image paths
  --sizes LIST          studs on the longest side (default 8,16,32)
  --solvers LIST        greedy,anneal,dlx,ilp,rle,component (default greedy,anneal)
  --repeats N           repeats per (input, size, solver) (default 1)
  --seed N              base seed; each task derives its own from its identity (default 8420)
  --threads N           OpenMP team size (default: OMP_NUM_THREADS)
  --expect-threads N    fail unless the OpenMP team has exactly N threads
  --solver-budget-ms N  wall-clock guard per solver call (default 10000)
  --anneal-iters N      fixed annealing iteration budget (default 4000)
  --match-backend B     cpu | openmp | cuda | auto (default cpu)
  --out DIR             write records.jsonl and summary.json here
  --write-placements    also write each task's layout under DIR/placements
  --run-id ID           label stored in every record
  --quiet               only print the final summary

match-bench options:
  --pixels LIST         pixel counts (default 4096,65536,1048576)
  --backends LIST       cpu,openmp,cuda or all (default all; cpu always runs)
  --reps N              timed repetitions per backend (default 3)
  --threads N           OpenMP team size for the openmp backend
  --image FILE          tile this image's pixels instead of random colors
  --seed N              seed for random colors (default 8420)
  --out FILE            write JSONL rows here

Exit codes: 0 success, 1 usage or runtime error, 3 run finished but some
tasks were invalid/errored (run) or a backend disagreed with the CPU (match-bench).
)";

std::vector<std::string> splitList(const std::string& raw) {
  std::vector<std::string> out;
  std::stringstream ss(raw);
  std::string item;
  while (std::getline(ss, item, ',')) {
    size_t a = item.find_first_not_of(" \t");
    size_t b = item.find_last_not_of(" \t");
    if (a != std::string::npos) {
      out.push_back(item.substr(a, b - a + 1));
    }
  }
  return out;
}

int64_t parseInt(const std::string& flag, const std::string& value) {
  size_t idx = 0;
  int64_t v = 0;
  try {
    v = std::stoll(value, &idx, 10);
  } catch (const std::exception&) {
    idx = 0;
  }
  if (idx == 0 || idx != value.size()) {
    throw std::invalid_argument(flag + " expects an integer, got '" + value + "'");
  }
  return v;
}

uint64_t parseSeed(const std::string& flag, const std::string& value) {
  size_t idx = 0;
  uint64_t v = 0;
  try {
    v = std::stoull(value, &idx, 10);
  } catch (const std::exception&) {
    idx = 0;
  }
  if (idx == 0 || idx != value.size() || value[0] == '-') {
    throw std::invalid_argument(flag + " expects a non-negative integer, got '" + value + "'");
  }
  return v;
}

class Args {
 public:
  Args(int argc, char** argv, int first) {
    for (int i = first; i < argc; i++) {
      args_.push_back(argv[i]);
    }
  }
  bool done() const { return pos_ >= args_.size(); }
  std::string next() { return args_[pos_++]; }
  std::string value(const std::string& flag) {
    if (done()) {
      throw std::invalid_argument(flag + " needs a value");
    }
    return args_[pos_++];
  }

 private:
  std::vector<std::string> args_;
  size_t pos_ = 0;
};

struct CatalogChoice {
  std::string path;
  bool smoke = false;
};

lego::Catalog openCatalog(const CatalogChoice& choice) {
  if (choice.smoke) {
    return lego::makeSmokeCatalog();
  }
  std::string path = choice.path;
  if (path.empty()) {
    const char* env = std::getenv("LEGO_DB_PATH");
    path = (env && env[0]) ? env : "data/bricks.db";
  }
  return lego::loadCatalog(path);
}

bool parseCatalogFlag(const std::string& flag, Args& args, CatalogChoice& choice) {
  if (flag == "--catalog") {
    choice.path = args.value(flag);
    return true;
  }
  if (flag == "--smoke-catalog") {
    choice.smoke = true;
    return true;
  }
  return false;
}

int runCommand(Args& args) {
  BenchConfig cfg;
  CatalogChoice catalogChoice;
  bool quiet = false;
  while (!args.done()) {
    std::string flag = args.next();
    if (parseCatalogFlag(flag, args, catalogChoice)) {
      continue;
    }
    if (flag == "--input") {
      BenchInput in;
      in.spec = args.value(flag);
      in.id = lego::bench::defaultInputId(in.spec);
      cfg.inputs.push_back(in);
    } else if (flag == "--manifest") {
      for (auto& in : lego::bench::readManifest(args.value(flag))) {
        cfg.inputs.push_back(std::move(in));
      }
    } else if (flag == "--input-root") {
      cfg.inputRoot = args.value(flag);
    } else if (flag == "--sizes") {
      cfg.sizes.clear();
      for (const auto& s : splitList(args.value(flag))) {
        cfg.sizes.push_back(static_cast<int>(parseInt(flag, s)));
      }
    } else if (flag == "--solvers") {
      cfg.solvers = splitList(args.value(flag));
    } else if (flag == "--repeats") {
      cfg.repeats = static_cast<int>(parseInt(flag, args.value(flag)));
    } else if (flag == "--seed") {
      cfg.seed = parseSeed(flag, args.value(flag));
    } else if (flag == "--threads") {
      cfg.threads = static_cast<int>(parseInt(flag, args.value(flag)));
    } else if (flag == "--expect-threads") {
      cfg.expectThreads = static_cast<int>(parseInt(flag, args.value(flag)));
    } else if (flag == "--solver-budget-ms") {
      cfg.solverBudgetMs = parseInt(flag, args.value(flag));
    } else if (flag == "--anneal-iters") {
      cfg.annealIters = static_cast<int>(parseInt(flag, args.value(flag)));
    } else if (flag == "--match-backend") {
      cfg.matchBackend = args.value(flag);
    } else if (flag == "--out") {
      cfg.outDir = args.value(flag);
    } else if (flag == "--write-placements") {
      cfg.writePlacements = true;
    } else if (flag == "--run-id") {
      cfg.runId = args.value(flag);
    } else if (flag == "--quiet") {
      quiet = true;
    } else {
      throw std::invalid_argument("unknown option for run: " + flag);
    }
  }

  lego::Catalog catalog = openCatalog(catalogChoice);
  if (catalogChoice.smoke) {
    std::cout << "[catalog] WARNING: built-in smoke catalog (" << catalog.palette.size()
              << " colors). Use the real bricks.db for report results." << std::endl;
  } else {
    std::cout << "[catalog] " << catalog.dbPath << " (" << catalog.palette.size()
              << " colors)" << std::endl;
  }

  BenchSummary s = lego::bench::runBench(catalog, cfg, quiet ? nullptr : &std::cout);

  const double batchSeconds = s.solveBatchMs / 1000.0;
  std::cout << "[summary] run_id=" << s.runId << " tasks=" << s.tasksTotal << " ok=" << s.tasksOk
            << " fallback=" << s.tasksFallback << " timeout=" << s.tasksTimeout
            << " invalid=" << s.tasksInvalid << " error=" << s.tasksError << "\n";
  std::cout << "[summary] team_size=" << s.teamSize << " solve_batch_ms=" << s.solveBatchMs
            << " mosaics_per_s=" << (batchSeconds > 0 ? s.validMosaics / batchSeconds : 0.0)
            << " batch_cpu_s=" << s.batchCpuSeconds << " peak_rss_kb=" << s.peakRssKb << "\n";
  std::cout << "[summary] phases_ms load_sample=" << s.loadSampleMs << " match=" << s.matchMs
            << " (" << s.match.backend << ") grid_build=" << s.gridBuildMs
            << " total=" << s.totalMs << " task_output_sum=" << s.outputMsSum << "\n";
  std::cout << "[summary] results_digest=" << s.resultsDigest
            << " reproducible=" << (s.tasksTimeout == 0 ? "yes" : "no") << "\n";
  if (!cfg.outDir.empty()) {
    std::cout << "[summary] wrote " << cfg.outDir << "/records.jsonl and " << cfg.outDir
              << "/summary.json\n";
  }
  std::cout.flush();
  return s.allValid() ? kExitOk : kExitFailedTasks;
}

int matchBenchCommand(Args& args) {
  MatchBenchConfig cfg;
  CatalogChoice catalogChoice;
  while (!args.done()) {
    std::string flag = args.next();
    if (parseCatalogFlag(flag, args, catalogChoice)) {
      continue;
    }
    if (flag == "--pixels") {
      cfg.pixelCounts.clear();
      for (const auto& s : splitList(args.value(flag))) {
        cfg.pixelCounts.push_back(parseInt(flag, s));
      }
    } else if (flag == "--backends") {
      cfg.backends = splitList(args.value(flag));
    } else if (flag == "--reps") {
      cfg.reps = static_cast<int>(parseInt(flag, args.value(flag)));
    } else if (flag == "--threads") {
      cfg.threads = static_cast<int>(parseInt(flag, args.value(flag)));
    } else if (flag == "--image") {
      cfg.imagePath = args.value(flag);
    } else if (flag == "--seed") {
      cfg.seed = parseSeed(flag, args.value(flag));
    } else if (flag == "--out") {
      cfg.outPath = args.value(flag);
    } else {
      throw std::invalid_argument("unknown option for match-bench: " + flag);
    }
  }
  lego::Catalog catalog = openCatalog(catalogChoice);
  std::cout << "[catalog] " << catalog.dbPath << " (" << catalog.palette.size() << " colors)"
            << std::endl;
  auto rows = lego::bench::runMatchBench(catalog, cfg, &std::cout);
  int64_t mismatches = 0;
  for (const auto& row : rows) {
    mismatches += row.mismatches;
  }
  if (mismatches > 0) {
    std::cout << "[match-bench] FAILED: " << mismatches
              << " pixels differ from the CPU reference" << std::endl;
    return kExitFailedTasks;
  }
  std::cout << "[match-bench] every backend matched the CPU reference exactly" << std::endl;
  return kExitOk;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) {
    std::cerr << kUsage;
    return kExitUsage;
  }
  const std::string command = argv[1];
  try {
    Args args(argc, argv, 2);
    if (command == "run") {
      return runCommand(args);
    }
    if (command == "match-bench") {
      return matchBenchCommand(args);
    }
    if (command == "info") {
      std::cout << lego::bench::describeEnvironment(true) << std::endl;
      return kExitOk;
    }
    if (command == "-h" || command == "--help" || command == "help") {
      std::cout << kUsage;
      return kExitOk;
    }
    std::cerr << "unknown command: " << command << "\n\n" << kUsage;
    return kExitUsage;
  } catch (const std::exception& e) {
    std::cerr << "lego_bench: " << e.what() << std::endl;
    return kExitUsage;
  }
}

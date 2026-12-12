#pragma once

#include <cstdint>
#include <string>

namespace lego {
namespace bench {

struct RuntimeInfo {
  bool openmpCompiled = false;
  /** Value of the _OPENMP macro (yyyymm), 0 without OpenMP. */
  int openmpVersion = 0;
  int ompMaxThreads = 1;
  std::string ompNumThreadsEnv;
  int hardwareConcurrency = 0;
  /** CPUs this process may run on (sched_getaffinity). */
  int affinityCpus = 0;
  /** CPU quota from the container cgroup in cores. 0 means no limit. */
  double cgroupCpuLimit = 0;
  std::string cpuModel;
  std::string hostname;
};

RuntimeInfo queryRuntime();

/**
 * Cores allowed by a cgroup CPU quota line: "<quota> <period>" (v2 cpu.max, or
 * v1 quota and period joined). "max" or a non-positive quota means no limit: 0.
 */
double parseCgroupCpuMax(const std::string& line);

struct ResourceUsage {
  double userSeconds = 0;
  double systemSeconds = 0;
  int64_t peakRssKb = 0;
};

ResourceUsage queryResourceUsage();

std::string utcNow();

/** Commit the binary was built from, or "unknown". Set through -DLEGO_GIT_COMMIT. */
const char* buildGitCommit();
const char* buildCompiler();
const char* buildType();

/** Applies a thread request (0 keeps the default) and returns the resulting max team size. */
int applyThreadRequest(int threads);

/** Opens a parallel region and reports how many threads the runtime really gave it. */
int measureTeamSize();

int currentThread();

}  // namespace bench
}  // namespace lego

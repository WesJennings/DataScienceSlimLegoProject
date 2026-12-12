#include "runtime_info.hpp"

#include <cstdlib>
#include <ctime>
#include <fstream>
#include <sstream>
#include <thread>

#if defined(__linux__)
#include <sched.h>
#endif
#if defined(__unix__) || defined(__APPLE__)
#include <sys/resource.h>
#include <unistd.h>
#endif
#if defined(_OPENMP)
#include <omp.h>
#endif

#ifndef LEGO_GIT_COMMIT
#define LEGO_GIT_COMMIT "unknown"
#endif
#ifndef LEGO_BUILD_TYPE
#define LEGO_BUILD_TYPE "unknown"
#endif

namespace lego {
namespace bench {
namespace {

std::string readFirstLine(const std::string& path) {
  std::ifstream in(path);
  std::string line;
  if (in) {
    std::getline(in, line);
  }
  return line;
}

/** This process's cgroup v2 directory, e.g. "/sys/fs/cgroup" inside a container. */
std::string ownCgroupV2Dir() {
  std::ifstream in("/proc/self/cgroup");
  std::string line;
  while (std::getline(in, line)) {
    if (line.compare(0, 3, "0::") == 0) {
      std::string rel = line.substr(3);
      if (rel == "/") {
        rel.clear();
      }
      return "/sys/fs/cgroup" + rel;
    }
  }
  return "/sys/fs/cgroup";
}

double cgroupCpuLimit() {
  for (const std::string& dir : {ownCgroupV2Dir(), std::string("/sys/fs/cgroup")}) {
    std::string v2 = readFirstLine(dir + "/cpu.max");
    if (!v2.empty()) {
      return parseCgroupCpuMax(v2);
    }
  }
  // cgroup v1.
  for (const char* dir : {"/sys/fs/cgroup/cpu", "/sys/fs/cgroup/cpu,cpuacct"}) {
    std::string quota = readFirstLine(std::string(dir) + "/cpu.cfs_quota_us");
    std::string period = readFirstLine(std::string(dir) + "/cpu.cfs_period_us");
    if (quota.empty() || period.empty()) {
      continue;
    }
    return parseCgroupCpuMax(quota + " " + period);
  }
  return 0;
}

std::string cpuModel() {
  std::ifstream in("/proc/cpuinfo");
  std::string line;
  while (std::getline(in, line)) {
    if (line.compare(0, 10, "model name") == 0) {
      size_t colon = line.find(':');
      if (colon != std::string::npos) {
        size_t start = line.find_first_not_of(" \t", colon + 1);
        return start == std::string::npos ? std::string() : line.substr(start);
      }
    }
  }
  return {};
}

}  // namespace

double parseCgroupCpuMax(const std::string& line) {
  std::istringstream ss(line);
  std::string quota;
  double period = 0;
  ss >> quota >> period;
  if (quota.empty() || quota == "max" || period <= 0) {
    return 0;
  }
  try {
    double q = std::stod(quota);
    return q > 0 ? q / period : 0;
  } catch (const std::exception&) {
    return 0;
  }
}

RuntimeInfo queryRuntime() {
  RuntimeInfo info;
#if defined(_OPENMP)
  info.openmpCompiled = true;
  info.openmpVersion = _OPENMP;
  info.ompMaxThreads = omp_get_max_threads();
#endif
  const char* env = std::getenv("OMP_NUM_THREADS");
  info.ompNumThreadsEnv = env ? env : "";
  info.hardwareConcurrency = static_cast<int>(std::thread::hardware_concurrency());
#if defined(__linux__)
  cpu_set_t set;
  CPU_ZERO(&set);
  if (sched_getaffinity(0, sizeof(set), &set) == 0) {
    info.affinityCpus = CPU_COUNT(&set);
  }
#endif
  info.cgroupCpuLimit = cgroupCpuLimit();
  info.cpuModel = cpuModel();
#if defined(__unix__) || defined(__APPLE__)
  char host[256] = {0};
  if (gethostname(host, sizeof(host) - 1) == 0) {
    info.hostname = host;
  }
#endif
  return info;
}

ResourceUsage queryResourceUsage() {
  ResourceUsage out;
#if defined(__unix__) || defined(__APPLE__)
  struct rusage ru;
  if (getrusage(RUSAGE_SELF, &ru) == 0) {
    out.userSeconds = static_cast<double>(ru.ru_utime.tv_sec) + ru.ru_utime.tv_usec / 1e6;
    out.systemSeconds = static_cast<double>(ru.ru_stime.tv_sec) + ru.ru_stime.tv_usec / 1e6;
#if defined(__APPLE__)
    out.peakRssKb = static_cast<int64_t>(ru.ru_maxrss) / 1024;
#else
    out.peakRssKb = static_cast<int64_t>(ru.ru_maxrss);
#endif
  }
#endif
  return out;
}

std::string utcNow() {
  std::time_t now = std::time(nullptr);
  std::tm tm{};
#if defined(_WIN32)
  gmtime_s(&tm, &now);
#else
  gmtime_r(&now, &tm);
#endif
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
  return buf;
}

const char* buildGitCommit() {
  return LEGO_GIT_COMMIT;
}

const char* buildCompiler() {
#if defined(__clang__)
  return "clang " __clang_version__;
#elif defined(__GNUC__)
  return "gcc " __VERSION__;
#else
  return "unknown";
#endif
}

const char* buildType() {
  return LEGO_BUILD_TYPE;
}

int applyThreadRequest(int threads) {
#if defined(_OPENMP)
  // A fixed team: the runtime must not shrink it under load.
  omp_set_dynamic(0);
  if (threads > 0) {
    omp_set_num_threads(threads);
  }
  return omp_get_max_threads();
#else
  (void)threads;
  return 1;
#endif
}

int measureTeamSize() {
  int team = 1;
#if defined(_OPENMP)
#pragma omp parallel
  {
#pragma omp single
    team = omp_get_num_threads();
  }
#endif
  return team;
}

int currentThread() {
#if defined(_OPENMP)
  return omp_get_thread_num();
#else
  return 0;
#endif
}

}  // namespace bench
}  // namespace lego

# native/

C++17 mosaic **engine**, local **host** (HTTP API, jobs, CLI) and the course
**benchmark** (`lego_bench`).
Build with `bash native/build.sh` (or `make setup` from the repo root).

Requires a C++17 compiler, CMake, and SQLite 3. No JDK. OpenMP is used when the
compiler has it (`-DLEGO_ENABLE_OPENMP=OFF` to disable); CUDA is opt-in
(`-DLEGO_ENABLE_CUDA=ON`, needs `nvcc`).

Repo-wide diagrams: [`../ARCHITECTURE.md`](../ARCHITECTURE.md).
Parity notes: [`../docs/native.md`](../docs/native.md).
CPU / OpenMP / CUDA modes: [`../docs/compute-modes.md`](../docs/compute-modes.md).

## Layout

```text
native/
├── CMakeLists.txt       # liblegocore + lego_bench / lego_cli / lego_server / tests
├── build.sh             # cmake + build + run tests + mode smoke test
├── include/lego/        # public headers (one per module)
├── src/
│   ├── engine/          # mosaic math — no HTTP, no jobs
│   ├── host/            # catalog, pipeline, jobs, HTTP
│   ├── bench/           # benchmark runner: inputs, OpenMP task batch, records
│   ├── bench_main.cpp   # lego_bench
│   ├── server_main.cpp  # lego_server
│   └── cli_main.cpp     # lego_cli
├── tests/
│   ├── native_tests.cpp # sampler / packer / RNG
│   ├── host_tests.cpp   # upload, pipeline, jobs, HTTP contract
│   └── bench_tests.cpp  # runner, OpenMP reproducibility, backend consistency
└── third_party/         # cpp-httplib, nlohmann/json, stb
```

Headers stay flat under `include/lego/` so includes are `#include "lego/jobs.hpp"`.
Sources are split so engine code cannot grow HTTP knowledge by accident.

### Engine — `src/engine/`

| File | Role |
|------|------|
| `image_sampler.cpp` | Photo → stud grid (box average, aspect-preserving width) |
| `color_matcher.cpp` | Nearest LEGO color (Euclidean OKLab) |
| `packers.cpp` | Six packers: greedy, ILP, RLE, component, DLX, anneal |
| `renderer.cpp` | Stud-texture and packed-plate PNG pixels |
| `match_backend.cpp` | `matchPixels()`: CPU / OpenMP / CUDA color matching with identical output |
| `match_kernel.hpp` | Per-pixel matching kernel shared by `nvcc` and the host compiler |
| `match_cuda.cu` / `match_cuda_stub.cpp` | CUDA backend, or its stub when `LEGO_ENABLE_CUDA=OFF` |
| `layout_check.cpp` | Independent layout validator, grid / layout hashes |

### Bench — `src/bench/`

| File | Role |
|------|------|
| `bench_inputs.cpp` | Image / synthetic pattern inputs, manifest, per-task seeds |
| `bench_runner.cpp` | Load → match → OpenMP task batch → `records.jsonl` / `summary.json` |
| `match_bench.cpp` | Color-matching timing per backend |
| `runtime_info.cpp` | OpenMP team size, cgroup CPU limit, build info, resource usage |

### Host — `src/host/`

| File | Role |
|------|------|
| `catalog.cpp` | Load palette + plate footprints from `bricks.db` |
| `image_io.cpp` | PNG/JPEG decode and PNG encode (stb) |
| `pipeline.cpp` | One full run: sample → match → pack → render + artifacts |
| `jobs.cpp` | Queue, worker, timeouts, retention, `FileJobRepository` |
| `http_server.cpp` | Routes, Host check, SPA files, artifact serving |
| `upload_validator.cpp` | Magic bytes, size, megapixel cap |
| `piece_target.cpp` | “Aim for N pieces” DLX search |
| `text.cpp` | BOM / color-count formatting |
| `config.cpp` | Env vars (`LEGO_PORT`, `LEGO_DB_PATH`, …) |

## Binaries

After `bash native/build.sh`:

| Binary | Role |
|--------|------|
| `native/build/lego_server` | HTTP API + optional `web/dist` on `127.0.0.1` |
| `native/build/lego_cli` | Same pipeline, no server |
| `native/build/lego_bench` | Headless batch benchmark (CPU / OpenMP / CUDA) |
| `native/build/lego_native_tests` | Sampler / packer / RNG |
| `native/build/lego_host_tests` | Upload, pipeline, jobs, HTTP contract |
| `native/build/lego_bench_tests` | Bench runner, OpenMP reproducibility, backend consistency |

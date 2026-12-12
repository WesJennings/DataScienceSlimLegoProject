# Native C++ host and engine

Sampling, color matching, packing, rendering, the HTTP API, job queue, SQLite
catalog load, PNG I/O, and the CLI all run in **C++** (`native/`). The React
UI talks to the same `/api/v1` contract.

Packers keep the **same control flow** as the original Java (including DLX/ILP
time budgets and `Random(42)` for annealing). Pixel kernels
(`averageRegion` / `nearestIndex`) are isolated C++ functions; `nearestIndex`
has an optional CUDA backend (see [compute-modes.md](compute-modes.md)).

File-by-file map: [`native/README.md`](../native/README.md).
Repo layout: [`ARCHITECTURE.md`](../ARCHITECTURE.md).

## Layout

```text
native/
  include/lego/        public C++ headers (one per module)
  src/engine/          sample · match · pack · render
  src/host/            catalog · jobs · HTTP · pipeline
  src/bench/           lego_bench runner (OpenMP task batch, records)
  src/server_main.cpp  lego_server
  src/cli_main.cpp     lego_cli
  src/bench_main.cpp   lego_bench
  tests/               engine checks + host/API checks + bench checks
  third_party/         cpp-httplib, nlohmann/json, stb
  build.sh             cmake + run tests
```

Binaries (after `bash native/build.sh`):

| Binary | Role |
|---|---|
| `native/build/lego_server` | HTTP API + optional `web/dist` SPA on `127.0.0.1` |
| `native/build/lego_cli` | Same pipeline, no server |
| `native/build/lego_bench` | Headless batch benchmark (CPU / OpenMP / CUDA) |
| `native/build/lego_native_tests` | Sampler / packer / RNG checks |
| `native/build/lego_host_tests` | Upload, pipeline, jobs, HTTP contract |
| `native/build/lego_bench_tests` | Bench runner, OpenMP reproducibility, backend consistency |

## What stayed the same

| Stage | Logic |
|---|---|
| Box-average sample | Integer mean RGB, `floor(w/B)×floor(h/B)` block path, aspect-preserving width path |
| Greedy / RLE / component | Same scan orders, repair, flood-fill neighbor order |
| ILP / DLX | 64-cell bitmasks, same lower bound, same branching (lowest bit vs fewest options) |
| Anneal | Seed 42 via OpenJDK `java.util.Random` LCG, same window size / cooling |
| Catalog | Parameterized SQLite; footprints-for-color lists largest-first |
| HTTP / jobs | Same routes, JSON shapes, queue, timeouts, retention, Host check |

## What is allowed to differ

- **Color match** uses OKLab Euclidean distance instead of the original Java sRGB Euclidean. Palette order and first-best ties are unchanged; which brick wins can differ.
- **Elapsed milliseconds** in BOM / compare text (C++ is often faster).
- **Knob antialiasing** in packed PNGs: software ellipse rasterizer instead of Java2D. Plate layout, shade factors (0.62 / 0.88 / 1.18 / 0.85 / 1.35), and geometry match.
- ILP/DLX on huge blobs that hit the wall-clock budget may search farther in the same 30s/60s because C++ is faster; small mosaics (and tests) finish to the same optimum.
- PNG encoder bytes (stb vs ImageIO) — pixel values match; compressed files may not be byte-identical.

## Build

CMake + a C++17 compiler + SQLite 3 (`libsqlite3-dev`). No JDK. OpenMP is on by
default; CUDA is opt-in.

```bash
bash native/build.sh                      # OpenMP on, CUDA off
LEGO_ENABLE_OPENMP=OFF BUILD_DIR=native/build-serial bash native/build.sh
LEGO_ENABLE_CUDA=ON BUILD_DIR=native/build-cuda bash native/build.sh
make test
```

## Compute modes

See [compute-modes.md](compute-modes.md). In short:

- Packers stay sequential on the CPU. `lego_bench` runs independent mosaic
  tasks in an OpenMP loop; `packAnneal` / `packDlx` / `packIlp` take a
  `PackOptions` (seed, iteration budget, wall-clock guard) whose defaults
  reproduce the upstream behavior exactly.
- `nearestIndex` / `matchImage` have CPU, OpenMP and CUDA backends behind
  `matchPixels()` (`lego/match_backend.hpp`). The CUDA backend re-checks
  near-tie pixels on the host, so its output equals the CPU output.
- `averageRegion` / `toStudGrid*` stay on the CPU: sampling is about 1 ms per
  image, far below image decoding.

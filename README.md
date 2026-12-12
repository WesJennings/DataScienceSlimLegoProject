# DATA SCI 8420 — LEGO Mosaic Benchmark (slim course tree)

Headless C++17 mosaic engine for Wesley Jennings' DATA SCI 8420 final project:
solver comparison (greedy / annealing / exact-cover `dlx`) and batch runs that
can be tested in three compute modes: CPU only, multi-core (OpenMP), and CUDA.
Details: [`docs/compute-modes.md`](docs/compute-modes.md).

## Upstream

- Source: https://github.com/WesJennings/LegoPictureGenerator
- Exact commit: see [`UPSTREAM_COMMIT`](UPSTREAM_COMMIT)  
  (`0dc4cccfc0fb3072f60187f5f301eccdd5102cfd`)

This tree is a **trimmed copy** of that commit for the course GitLab layout
(`project_files/`), plus the course-only pieces: the `lego_bench` benchmark
CLI, OpenMP task parallelism, an optional CUDA color-matching backend, images
and Kubernetes Job templates.

## Kept

| Path | Why |
|------|-----|
| `native/` | C++17 engine (sample / match / pack / render), catalog + pipeline host, CLI, CMake, tests, third_party |
| `data/README.md` | How to obtain `bricks.db`; `LEGO_DB_PATH` |
| `docs/` (packing, native, algorithm walkthrough, color/sampling/sizing math) | Solver and engine docs useful for the report |
| `ARCHITECTURE.md` | Engine/host layout overview |
| `samples/BackgroundSS.png` | Small smoke-test input |
| `Dockerfile` | CPU / multi-core image; entry point `lego_bench` |
| `Makefile` | Native-only build / test / smoke / CLI targets |
| `LICENSE` | Upstream license |

HTTP host sources (`http_server`, `jobs`, `upload_validator`) remain inside
`liblegocore` because the existing host tests and pipeline wiring use them.
They are **not** the course product surface.

## Dropped

| Path | Why |
|------|-----|
| `web/` | React UI / Vite frontend |
| `docker-compose.yml`, `Caddyfile`, `.env.example` | Website / tunnel / VPS hosting |
| `docs/api.md`, `docs/deploy.md` | HTTP API and deploy guides |
| `samples/Jarvis.png` | Large demo asset (~22 MB); not needed for native tests |
| `native/build/`, `node_modules`, secrets, `*.db` | Build artifacts / runtime / gitignored catalog |

`lego_server` still **builds** from `native/src/server_main.cpp`. Use
`lego_bench` (batch runs) and `lego_cli` (one mosaic with artifacts) for course
work.

## Added for the course

| Path | Why |
|------|-----|
| `native/src/bench_main.cpp`, `native/src/bench/` | `lego_bench`: headless batch runner, structured records, OpenMP over independent mosaics |
| `native/src/engine/match_backend.cpp`, `match_kernel.hpp`, `match_cuda.cu` | Color matching on CPU, OpenMP or CUDA with identical output |
| `native/src/engine/layout_check.cpp` | Independent layout validator and result hashes |
| `native/tests/bench_tests.cpp` | OpenMP reproducibility, backend consistency, runner tests |
| `scripts/smoke_modes.sh` | One smoke test for all three modes |
| `Dockerfile.cuda` | CUDA image |
| `k8s/` | Job templates for CPU / multi-core and GPU runs (not yet run on Nautilus) |
| `docs/compute-modes.md` | How to build, run and test each mode |

## Local build and test

Dependencies: C++17 compiler (`g++`), CMake ≥ 3.16, SQLite 3 development
headers (`libsqlite3-dev` on Debian/Ubuntu). OpenMP ships with GCC. The CUDA
build additionally needs the CUDA toolkit (`nvcc`).

```bash
make setup         # Release build (OpenMP on, CUDA off) + all tests + mode smoke test
make build-serial  # CPU-only build without OpenMP (native/build-serial) + tests
make build-cuda    # OpenMP + CUDA build (native/build-cuda) + tests; needs nvcc
```

`bash native/build.sh` is the same as `make setup`; it honors `BUILD_DIR`,
`LEGO_ENABLE_OPENMP`, `LEGO_ENABLE_CUDA` and `SKIP_TESTS=1`.

Binaries land in `native/build/`:

| Binary | Role |
|--------|------|
| `lego_bench` | Headless batch benchmark: solvers × inputs × sizes, CPU / OpenMP / CUDA |
| `lego_cli` | One mosaic with artifacts (sample → match → pack → render) |
| `lego_native_tests` | Sampler / packer / RNG (no DB) |
| `lego_host_tests` | Catalog fixture DB, pipeline piece counts, jobs/HTTP contract |
| `lego_bench_tests` | Benchmark runner, OpenMP reproducibility, CPU vs OpenMP vs CUDA matching |
| `lego_server` | Upstream HTTP entry (not used for the course batch path) |

## Compute modes

Full guide: [`docs/compute-modes.md`](docs/compute-modes.md).

| Mode | Parallel unit | Run |
|------|---------------|-----|
| CPU only | none | `lego_bench run ... --threads 1` |
| Multi-core | one OpenMP thread per independent mosaic task | `OMP_NUM_THREADS=4 lego_bench run ... --expect-threads 4` |
| CUDA | color matching of all pixels on one GPU | `lego_bench run ... --match-backend cuda` (CUDA build) |

Smoke test for all three (no catalog needed; the CUDA step is skipped when the
binary or the machine has no GPU support):

```bash
make smoke
```

It checks that 2 and 4 threads, and CUDA matching, reproduce the 1-thread
results exactly. Typical runs with the real catalog:

```bash
export LEGO_DB_PATH=$PWD/data/bricks.db

# solver comparison, CPU only
./native/build/lego_bench run --input samples/BackgroundSS.png \
  --sizes 16,32 --solvers greedy,anneal,dlx --threads 1 --out runtime/compare

# OpenMP scaling: same workload at 1, 2, 4 threads
for n in 1 2 4; do
  OMP_NUM_THREADS=$n ./native/build/lego_bench run --input samples/BackgroundSS.png \
    --input pattern:gradient --input pattern:noise --sizes 32,48 --solvers anneal \
    --repeats 3 --expect-threads $n --out runtime/scale-$n
done

# color-matching time per backend (cpu, openmp, cuda when available)
./native/build/lego_bench match-bench --backends all
```

Each run prints the OpenMP team size it actually used and a `results_digest`;
equal digests mean equal mosaics. `--out DIR` writes `records.jsonl` (one line
per task) and `summary.json`.

One mosaic with images and a parts list:

```bash
make cli
# equivalent:
# LEGO_DB_PATH=data/bricks.db ./native/build/lego_cli samples/BackgroundSS.png runtime/cli 32 greedy
```

## Images and Kubernetes

```bash
docker build -t lego-bench:cpu --build-arg GIT_COMMIT="$(git rev-parse HEAD)" .
docker build -f Dockerfile.cuda -t lego-bench:cuda --build-arg GIT_COMMIT="$(git rev-parse HEAD)" .
```

Both images run the tests during the build, start `lego_bench` and run as
uid/gid 10001. Job templates are in [`k8s/`](k8s/): `pvc-prep-job.yaml` makes
the output directory on the PVC writable for that user (run it once),
`bench-cpu-job.yaml` ties `OMP_NUM_THREADS` to the CPU limit,
`bench-cuda-job.yaml` requests `nvidia.com/gpu: "1"`. See
[`docs/compute-modes.md`](docs/compute-modes.md#kubernetes).

## Catalog (`data/bricks.db`)

`bricks.db` is **not** shipped (upstream gitignores `*.db`). Do not invent a
fake production DB.

- Obtain/recreate via [rebrickable-sqlite](https://github.com/jncraton/rebrickable-sqlite)
  (or any dump with the same core tables). Schema and callers are documented in
  [`data/README.md`](data/README.md).
- Place the file at `data/bricks.db`, or set `LEGO_DB_PATH` to its absolute path
  (PVC mount on Nautilus later).
- Host tests create a **temporary fixture SQLite** themselves; they do not need
  the production catalog.

## Course follow-ups

- Run the Job templates on Nautilus (they are validated but not yet applied)
- Run the CUDA tests and smoke test in a GPU pod: the CUDA backend compiles
  and is tested on the host, but has not yet executed on a GPU
- Input manifests, SETUP.md, CLOUDSETUP.md

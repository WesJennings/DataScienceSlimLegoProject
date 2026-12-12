# Compute modes: CPU, multi-core (OpenMP), CUDA

The mosaic workload can be built and tested in three modes. All three run the
same engine and must produce the same mosaics; only the time changes.

| Mode | What runs in parallel | Build | How to select at run time |
|------|-----------------------|-------|---------------------------|
| CPU only | nothing | any build (`LEGO_ENABLE_OPENMP=OFF` removes OpenMP entirely) | `--threads 1` or `OMP_NUM_THREADS=1` |
| Multi-core | independent mosaic tasks, one OpenMP thread each | default build (`LEGO_ENABLE_OPENMP=ON`) | `OMP_NUM_THREADS=N` or `--threads N` |
| CUDA | color matching of all pixels on one GPU | `LEGO_ENABLE_CUDA=ON` (needs `nvcc`) | `--match-backend cuda` (or `auto`) |

The entry point for all of them is `lego_bench` (`native/src/bench_main.cpp`).

## What is parallel, and why

One mosaic is: decode image, box-average to a stud grid, match every stud to a
LEGO color, pack plates with a solver, validate.

- **Solvers (greedy, anneal, dlx, ...) stay sequential.** They are branchy
  searches whose steps depend on the previous step. The parallel unit is the
  whole task `(input, size, solver, repeat)`: tasks share only the read-only
  catalog and stud grids, and each owns its solver state, RNG and result slot.
  This is the OpenMP loop (`schedule(dynamic, 1)`) in
  `native/src/bench/bench_runner.cpp`.
- **Color matching is the CUDA stage.** Every pixel is independent and the
  palette is small, so it maps directly to one GPU thread per pixel. The same
  loop also has an OpenMP backend (`--match-backend openmp`).
- **Sampling and solvers are not on the GPU.** Decoding the sample image takes
  about 59 ms and sampling it about 1 ms, so there is nothing to gain; the
  solvers do not fit a GPU.

Where CUDA pays off: a 32 or 48 stud mosaic has only a few thousand studs, so
the batch itself is not faster on a GPU (the transfer costs more than the
match). The GPU matters when many pixels are matched at once.
`lego_bench match-bench` measures exactly that, per backend, from 4 thousand to
16 million pixels, so the crossover can be read off its table.

## Build

Dependencies for the CPU builds: `g++` (C++17), CMake 3.16 or newer,
`libsqlite3-dev`. OpenMP comes with GCC (`libgomp`). The CUDA build also needs
the CUDA toolkit (`nvcc`, tested with 12.4 and 12.6).

```bash
make setup         # default: OpenMP on, CUDA off, runs all tests + smoke test
make build-serial  # no OpenMP at all, in native/build-serial
make build-cuda    # OpenMP + CUDA, in native/build-cuda (nvcc must be on PATH)
```

The same with CMake directly:

```bash
cmake -S native -B native/build -DCMAKE_BUILD_TYPE=Release \
  -DLEGO_ENABLE_OPENMP=ON -DLEGO_ENABLE_CUDA=OFF
cmake --build native/build -j
ctest --test-dir native/build --output-on-failure
```

| CMake option | Default | Effect |
|--------------|---------|--------|
| `LEGO_ENABLE_OPENMP` | `ON` | OpenMP task loop and OpenMP matcher. If the compiler has no OpenMP, the build continues serially with a warning. |
| `LEGO_ENABLE_CUDA` | `OFF` | Compiles `match_cuda.cu`. Configure fails with a clear message if no CUDA compiler is found. Without it a stub is linked and nothing depends on CUDA. |
| `LEGO_GIT_COMMIT` | detected | Commit recorded in every summary (pass it in Docker builds). |

A CUDA build still runs on a machine with no GPU: the backend reports itself
unavailable, `--match-backend auto` uses the CPU and says so, and
`--match-backend cuda` fails instead of silently falling back. The CUDA runtime
is linked statically, so the binary needs only the NVIDIA driver library that
the GPU node injects.

`lego_bench info` prints what a binary was built with and what it sees
(OpenMP, CUDA device or the reason there is none, CPU count, cgroup CPU limit).

### Container images

```bash
# CPU and multi-core image (Debian slim, about 140 MB)
docker build -t lego-bench:cpu --build-arg GIT_COMMIT="$(git rev-parse HEAD)" .

# CPU-only image without OpenMP (optional; --threads 1 on the image above is equivalent)
docker build -t lego-bench:serial --build-arg LEGO_ENABLE_OPENMP=OFF .

# CUDA image (nvidia/cuda 12.4.1 on Ubuntu 22.04, about 375 MB)
docker build -f Dockerfile.cuda -t lego-bench:cuda \
  --build-arg GIT_COMMIT="$(git rev-parse HEAD)" .
```

Both builds run the unit tests and the smoke test (`--build-arg RUN_TESTS=0`
skips them). No GPU exists during an image build, so the GPU checks skip there
and must be run in a GPU pod (below). `CUDA_VERSION` in `Dockerfile.cuda` must
not be newer than the cluster's NVIDIA driver supports. On Nautilus build for
`linux/amd64` and push to the course registry, then reference the image by
digest.

The image entry point is `lego_bench`; the catalog is expected at
`LEGO_DB_PATH` (default `/data/bricks.db`):

```bash
docker run --rm --cpus 2 -e OMP_NUM_THREADS=2 \
  -v "$PWD/data:/data:ro" -v "$PWD/runtime:/jobs" lego-bench:cpu \
  run --input /app/samples/BackgroundSS.png --sizes 32 --solvers greedy,anneal \
      --expect-threads 2 --out /jobs/demo
```

## How to test each mode

One command covers all three on whatever the machine has:

```bash
make smoke                       # or: bash scripts/smoke_modes.sh [path/to/lego_bench]
```

It runs the same workload (5 synthetic patterns plus the sample image, sizes
8/16/32, greedy + anneal + dlx, 2 repeats) and compares the `results_digest`:

1. CPU only, 1 thread: the reference.
2. OpenMP with 2 and 4 threads, and with `OMP_NUM_THREADS=2`: the team size
   must be what was asked for and the digest must equal the reference.
3. CUDA matching: the digest must equal the reference. Skipped when the binary
   has no CUDA backend or no GPU is visible; `SMOKE_REQUIRE_CUDA=1` turns the
   skip into a failure (`make smoke-cuda`).

The smoke test uses a built-in 8-color catalog so it needs no `bricks.db`.
`SMOKE_USE_DB=1` uses the real catalog instead.

Individual modes with the real catalog:

```bash
export LEGO_DB_PATH=$PWD/data/bricks.db

# 1. CPU only
./native/build/lego_bench run --input samples/BackgroundSS.png \
  --sizes 16,32 --solvers greedy,anneal,dlx --threads 1 --out runtime/cpu

# 2. Multi-core: same command at 1, 2 and 4 threads; digests must be equal
for n in 1 2 4; do
  OMP_NUM_THREADS=$n ./native/build/lego_bench run --manifest inputs/manifest.txt \
    --sizes 32 --solvers anneal --expect-threads $n --out runtime/omp-$n
done

# 3. CUDA: correctness against the CPU, then timing per backend
./native/build-cuda/lego_bench_tests
./native/build-cuda/lego_bench match-bench --backends all \
  --pixels 4096,65536,1048576,16777216
./native/build-cuda/lego_bench run --input samples/BackgroundSS.png \
  --sizes 32 --solvers greedy --match-backend cuda --out runtime/cuda
```

Unit tests (`lego_bench_tests`, also run by `make setup` and `ctest`) cover:
task seeds, the layout validator, solver options, OpenMP reproducibility at
1/2/4 threads and under reordered task lists, CPU vs OpenMP vs GPU-kernel
matching, the output files, and failure reporting. The CUDA-vs-CPU test runs
when a GPU is present and prints `SKIPPED` with the reason otherwise.

## `lego_bench`

```text
lego_bench run [options]          run solvers over independent mosaics
lego_bench match-bench [options]  time the color-matching stage per backend
lego_bench info                   print build/runtime capabilities (JSON)
```

`lego_bench --help` lists every option. The important ones for `run`:

| Option | Meaning |
|--------|---------|
| `--input SPEC` / `--manifest FILE` | Image path or `pattern:<solid\|stripes\|checker\|gradient\|noise>`. A manifest has one `id,spec` or `spec` per line; `#` starts a comment. |
| `--sizes 8,16,32` | Studs on the longest side (aspect ratio preserved). |
| `--solvers greedy,anneal,dlx` | Also `ilp`, `rle`, `component`. |
| `--repeats N`, `--seed N` | Repeats per case and the base seed. |
| `--threads N` | OpenMP team size; default is `OMP_NUM_THREADS`. |
| `--expect-threads N` | Fail before doing work unless the team has exactly N threads. |
| `--anneal-iters N` | Fixed annealing iteration budget (default 4000, the upstream value). |
| `--solver-budget-ms N` | Wall-clock guard per solver call (default 10000). |
| `--match-backend cpu\|openmp\|cuda\|auto` | Color-matching backend (default `cpu`). |
| `--out DIR` | Writes `records.jsonl` (one line per task, flushed as tasks finish) and `summary.json`. |

Every run logs the OpenMP team it actually got, measured inside a parallel
region, next to what was requested and what the container allows:

```text
[omp] compiled=yes team_size=2 omp_max_threads=2 OMP_NUM_THREADS=2 requested=0 affinity_cpus=4 cgroup_cpu_limit=2
```

A warning is printed when the team is larger than the cgroup CPU limit, since
that run would be throttled and its timing would be misleading.

Exit codes: `0` success; `1` usage or runtime error (including a thread-count
mismatch or an unavailable backend); `3` the run finished but a task was
invalid or errored, or a matching backend disagreed with the CPU.

### Records

Each task record has its identity (`input`, `target_studs`, `solver`,
`repeat`, `seed`), the grid (`grid_width`, `grid_height`, `studs`, `grid_hash`,
`grid_colors`, `largest_component`), the greedy baseline (`greedy_pieces`), the
result (`outcome`, `solver_status`, `valid`, `proven_optimal`, `pieces`,
`layout_hash`), timing (`solver_ms`, `validate_ms`, `thread`) and solver
counters (`stats`). `summary.json` adds the build, runtime and thread
information, the Kubernetes environment variables when present (`JOB_NAME`,
`POD_NAME`, `NODE_NAME`, `CPU_LIMIT`, `LEGO_IMAGE`, ...), the catalog path and
fingerprint, phase times, CPU time, peak memory and per-solver totals.

`outcome` values:

| Outcome | Meaning |
|---------|---------|
| `ok` | Valid layout. For `dlx`/`ilp` every component was solved exactly (`proven_optimal: true`). |
| `fallback` | Valid layout, but `dlx`/`ilp` used the greedy fallback for components above its 64-cell limit. Reproducible. |
| `timeout` | Valid layout, but a wall-clock guard cut the solver short. Not reproducible. |
| `invalid` | The independent validator rejected the layout (overlap, gap, wrong color, plate not in the catalog). |
| `error` | The solver threw. |
| `input_error` | The image could not be loaded. Counted, and the rest of the batch still runs. |

Every layout is checked by `validateLayout` (`native/src/engine/layout_check.cpp`),
which does not share code with the packers.

## Reproducibility rules

- A task's seed is derived from its identity only:
  `splitmix64(fnv1a64("input|size|solver|repeat") ^ splitmix64(base seed))`.
  It does not depend on the thread that runs it, on the order of tasks, or on
  which other tasks are in the batch.
- Annealing runs a fixed number of iterations, so the result does not depend
  on how fast the machine is. The wall-clock budget is only a guard.
- `results_digest` hashes the sorted per-task results (identity, seed, grid
  hash, piece count, layout hash, validity). Two runs of the same workload
  must print the same digest at any thread count and with any matching
  backend.
- `reproducible=no` is printed when any task ended in `timeout`. Such a run is
  not comparable across thread counts; raise `--solver-budget-ms` or use
  smaller cases. This applies in particular to `dlx` on large mosaics.
- Timings are never part of the digest.

For the scaling experiment keep the workload, seed and image identical and
change only the CPU allocation; `solve_batch_ms` in `summary.json` is the
measured parallel section. Speedup is `T(1) / T(p)`.

## CUDA matching is exact

GPU floating point does not have to round like the host, so a plain port could
pick a different color when two palette entries are almost equally close. The
CUDA backend avoids that:

1. The kernel finds the nearest palette color per pixel and also tracks the
   runner-up. When the two are closer than a small margin (`1e-4` in squared
   OKLab distance) it flags the pixel.
2. The host re-evaluates flagged pixels with the reference CPU function.
3. Palette entries with identical OKLab coordinates are merged before upload,
   so exact ties resolve to the first index, as on the CPU.

The result is bit-identical to the CPU for every pixel, which is what the
tests and the smoke test assert. `match-bench` reports how many pixels were
re-checked (about 2 to 3 percent with the real 69-color catalog).

The kernel body lives in one header (`native/src/engine/match_kernel.hpp`)
compiled both by `nvcc` and by the host compiler. Tests run it on the host with
injected rounding noise, so the flag-and-recheck logic is exercised even on a
machine with no GPU.

## Kubernetes

Templates (filled with `envsubst`, see the header of each file):

- `k8s/bench-cpu-job.yaml`: CPU and multi-core. `CPUS` sets the request, the
  limit and, through `resourceFieldRef: limits.cpu`, `OMP_NUM_THREADS`, so the
  team size cannot drift from the allocation. `--expect-threads` fails the Job
  if it does. Use `CPUS=1` for CPU-only runs and `1`, `2`, `4` for scaling.
- `k8s/bench-cuda-job.yaml`: the CUDA image with one GPU.

Requesting a GPU is one resource on the container, set equal in requests and
limits:

```yaml
resources:
  requests:
    cpu: "4"
    memory: 2Gi
    nvidia.com/gpu: "1"
  limits:
    cpu: "4"
    memory: 2Gi
    nvidia.com/gpu: "1"
```

To keep repeated GPU runs comparable, pin the GPU model with a node affinity
on `nvidia.com/gpu.product` (commented example in the template). The GPU Job
first runs `lego_bench_tests` and the smoke test with `SMOKE_REQUIRE_CUDA=1`,
then `match-bench`, then a batch with `--match-backend cuda`.

Both templates expect the PVC to hold `lego/bricks.db`,
`lego/inputs/manifest.txt` and the images, and write to `lego/runs/<RUN_ID>/`.

## Verified and not yet verified

Verified on the development VM (4 vCPU, GCC 13, no GPU):

- Default, no-OpenMP and CUDA builds compile; all tests pass in each. The
  tests also pass under AddressSanitizer and UndefinedBehaviorSanitizer.
- The smoke digest is identical at 1, 2 and 4 threads and in the no-OpenMP
  build.
- Both images build and pass their tests; the CUDA image runs on a machine
  without a GPU and falls back as described.
- `lego_cli` output for greedy, anneal and dlx is byte-identical to the
  upstream commit apart from the elapsed-time line.
- Sanity timing with a real Rebrickable catalog (40 tasks, greedy + anneal,
  sizes 32 and 48): the task batch took 5.70 s, 2.84 s and 1.49 s at 1, 2 and
  4 threads. These are not report results.

Not yet verified:

- **The CUDA kernel has never run on a GPU.** It compiles and links, and its
  logic is tested on the host, but the first real execution will be in a GPU
  pod. Run `lego_bench_tests` and `SMOKE_REQUIRE_CUDA=1 scripts/smoke_modes.sh`
  there before using any GPU timing.
- The Kubernetes templates pass schema validation but have not been applied on
  Nautilus.

# DATA SCI 8420 — LEGO Mosaic Benchmark (slim course tree)

Headless C++17 mosaic engine for Wesley Jennings' DATA SCI 8420 final project:
solver comparison (greedy / annealing / exact-cover `dlx`), later OpenMP batch
runs on Nautilus/Kubernetes.

## Upstream

- Source: https://github.com/WesJennings/LegoPictureGenerator
- Exact commit: see [`UPSTREAM_COMMIT`](UPSTREAM_COMMIT)  
  (`0dc4cccfc0fb3072f60187f5f301eccdd5102cfd`)

This tree is a **trimmed copy** of that commit for the course GitLab layout
(`project_files/`). Course-only pieces (benchmark CLI, OpenMP, K8s YAML,
SETUP/CLOUDSETUP) will be added in later sessions.

## Kept

| Path | Why |
|------|-----|
| `native/` | C++17 engine (sample / match / pack / render), catalog + pipeline host, CLI, CMake, tests, third_party |
| `data/README.md` | How to obtain `bricks.db`; `LEGO_DB_PATH` |
| `docs/` (packing, native, algorithm walkthrough, color/sampling/sizing math) | Solver and engine docs useful for the report |
| `ARCHITECTURE.md` | Engine/host layout overview |
| `samples/BackgroundSS.png` | Small smoke-test input |
| `Dockerfile` | Native Release build stage (course entry point TBD) |
| `Makefile` | Native-only build / test / CLI targets |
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

`lego_server` still **builds** from `native/src/server_main.cpp` (same upstream
CMake). Prefer `lego_cli` and the upcoming benchmark entry point for course work.

## Local build and test

Dependencies: C++17 compiler (`g++`), CMake ≥ 3.16, SQLite 3 development
headers (`libsqlite3-dev` on Debian/Ubuntu).

```bash
make setup    # Release build + run native + host tests
# or
bash native/build.sh
```

Binaries land in `native/build/`:

| Binary | Role |
|--------|------|
| `lego_cli` | Headless pipeline (sample → match → pack → render) |
| `lego_native_tests` | Sampler / packer / RNG (no DB) |
| `lego_host_tests` | Catalog fixture DB, pipeline piece counts, jobs/HTTP contract |
| `lego_server` | Upstream HTTP entry (not used for the course batch path) |

Smoke CLI (requires a real catalog — see below):

```bash
make cli
# equivalent:
# LEGO_DB_PATH=data/bricks.db ./native/build/lego_cli samples/BackgroundSS.png runtime/cli 32 greedy
```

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

## Course follow-ups (not in this slim cut)

- Benchmark CLI / structured result records
- OpenMP over independent mosaics (`OMP_NUM_THREADS`)
- Course Dockerfile `ENTRYPOINT` → benchmark binary (currently TODO)
- Kubernetes Job YAML, SETUP.md, CLOUDSETUP.md, input manifests

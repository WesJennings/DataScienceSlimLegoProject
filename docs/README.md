# Docs (slim course tree)

Start at the root [`ARCHITECTURE.md`](../ARCHITECTURE.md) for repository
layout and system diagrams. This folder is long-form reference for the
engine and packers used in DATA SCI 8420.

| Doc | What it covers |
|-----|----------------|
| [architecture.md](architecture.md) | Ops: safety table, retention, env vars |
| [compute-modes.md](compute-modes.md) | CPU / OpenMP / CUDA: build, run, test, `lego_bench`, K8s |
| [native.md](native.md) | C++ engine + host, parity notes |
| [image.md](image.md) | Sampling and rendering |
| [color.md](color.md) | LEGO color matching (OKLab) |
| [packing.md](packing.md) | Packing overview, types, BOM, papers |
| [algorithm-walkthrough.md](algorithm-walkthrough.md) | Packers step by step (incl. greedy / anneal / dlx) |
| [MATH.md](MATH.md) | Formula index → sampling / color / sizing / packing |
| [sizing/MATH.md](sizing/MATH.md) | Classic / stud-aim / piece-aim search |

Dropped from upstream for this course cut: `api.md`, `deploy.md` (HTTP UI hosting).

Code maps:

- C++ files: [`../native/README.md`](../native/README.md)
- Catalog: [`../data/README.md`](../data/README.md)

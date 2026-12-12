# data

Holds the Rebrickable-derived SQLite database used for colors and part availability.

## Expected file

| File | Role |
|------|------|
| `bricks.db` | SQLite DB (gitignored via `*.db`) |

Build or download via [rebrickable-sqlite](https://github.com/jncraton/rebrickable-sqlite) (or any dump with the same core tables).

## Tables used by this project

| Table | Used for |
|-------|----------|
| `colors` | `id`, `name`, `rgb`, `is_trans` — palette for matching |
| `elements` | `part_num` + `color_id` — which colors exist for a part |
| `parts` | Optional / tooling (e.g. verifying plate names) |

### Callers

- [`color_matcher.cpp`](../docs/color.md) — `loadElements` / `loadColors` (default part `3024`)
- [`catalog.cpp`](../docs/packing.md) — which plate sizes exist in which colors

Both are loaded once at startup by `native/src/host/catalog.cpp`.
`lego_cli` and `lego_server` refuse to run a real mosaic without this file.
Host unit tests create a temporary fixture DB instead (no production dump required).

## Course / Nautilus notes

- Do **not** invent a fake production `bricks.db`. Obtain a real Rebrickable-derived
  dump and record its checksum for the report.
- On Nautilus, mount the catalog from the PVC and set `LEGO_DB_PATH` (the course
  Dockerfile defaults to `/data/bricks.db`).

## Path

Code expects `data/bricks.db` relative to the **repo root** (where `make setup`
/ `make cli` run). Override with the `LEGO_DB_PATH` environment variable.

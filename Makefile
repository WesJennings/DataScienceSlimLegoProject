# DATA SCI 8420 slim tree — native engine only
#
#   make setup        - Release build (OpenMP on) + all tests + mode smoke test
#   make test         - same as setup
#   make build        - Release binaries only (no tests)
#   make build-serial - CPU-only build without OpenMP in native/build-serial + tests
#   make build-cuda   - CUDA build in native/build-cuda + tests (needs nvcc)
#   make smoke        - CPU / OpenMP / CUDA smoke test on the default build
#   make smoke-cuda   - same on the CUDA build; fails if no GPU is usable
#   make cli          - headless CLI on samples/BackgroundSS.png (needs bricks.db)
#   make clean        - remove native/build* and runtime/

.PHONY: setup test build build-serial build-cuda smoke smoke-cuda cli clean

setup test:
	bash native/build.sh

build:
	SKIP_TESTS=1 bash native/build.sh

build-serial:
	BUILD_DIR=native/build-serial LEGO_ENABLE_OPENMP=OFF bash native/build.sh

build-cuda:
	BUILD_DIR=native/build-cuda LEGO_ENABLE_CUDA=ON bash native/build.sh

smoke: build
	bash scripts/smoke_modes.sh native/build/lego_bench

smoke-cuda:
	SMOKE_REQUIRE_CUDA=1 bash scripts/smoke_modes.sh native/build-cuda/lego_bench

cli: build
	@test -f "$${LEGO_DB_PATH:-data/bricks.db}" || { \
	  echo "Missing catalog: set LEGO_DB_PATH or place data/bricks.db (see data/README.md)"; exit 1; }
	LEGO_DB_PATH=$${LEGO_DB_PATH:-data/bricks.db} \
	  ./native/build/lego_cli samples/BackgroundSS.png runtime/cli 32 greedy

clean:
	rm -rf native/build native/build-serial native/build-cuda runtime

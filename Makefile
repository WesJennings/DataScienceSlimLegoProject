# DATA SCI 8420 slim tree — native engine only
#
#   make setup  - Release build + run native/host tests
#   make test   - same as setup
#   make build  - Release binaries only (no tests)
#   make cli    - headless CLI on samples/BackgroundSS.png (needs bricks.db)
#   make clean  - remove native/build and runtime/

.PHONY: setup test build cli clean

setup test:
	bash native/build.sh

build:
	bash -c 'set -euo pipefail; ROOT="$$(pwd)"; \
	  export CXX="$${CXX:-/usr/bin/g++}"; \
	  cmake -S "$$ROOT/native" -B "$$ROOT/native/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER="$$CXX"; \
	  cmake --build "$$ROOT/native/build" -j"$$(nproc)"'

cli: build
	@test -f "$${LEGO_DB_PATH:-data/bricks.db}" || { \
	  echo "Missing catalog: set LEGO_DB_PATH or place data/bricks.db (see data/README.md)"; exit 1; }
	LEGO_DB_PATH=$${LEGO_DB_PATH:-data/bricks.db} \
	  ./native/build/lego_cli samples/BackgroundSS.png runtime/cli 32 greedy

clean:
	rm -rf native/build runtime

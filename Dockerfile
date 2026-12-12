# syntax=docker/dockerfile:1
# Course image for the CPU and multi-core modes: lego_bench with OpenMP, no CUDA.
# The CUDA image is Dockerfile.cuda. Both are documented in docs/compute-modes.md.
#
#   docker build -t lego-bench:cpu --build-arg GIT_COMMIT="$(git rev-parse HEAD)" .

# ---------- Stage 1: C++ engine + benchmark (Release) ----------
FROM debian:bookworm-slim AS native
ARG GIT_COMMIT=unknown
# OFF builds a serial binary with no OpenMP runtime dependency.
ARG LEGO_ENABLE_OPENMP=ON
# Set to 0 to skip the unit tests and mode smoke test during the image build.
ARG RUN_TESTS=1
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake libsqlite3-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY native/ native/
COPY scripts/ scripts/
COPY samples/ samples/
RUN cmake -S native -B native/build -DCMAKE_BUILD_TYPE=Release \
      -DLEGO_ENABLE_OPENMP=${LEGO_ENABLE_OPENMP} -DLEGO_ENABLE_CUDA=OFF \
      -DLEGO_GIT_COMMIT=${GIT_COMMIT} \
    && cmake --build native/build -j"$(nproc)" \
      --target lego_bench lego_cli lego_native_tests lego_host_tests lego_bench_tests
RUN if [ "${RUN_TESTS}" = "1" ]; then \
      ./native/build/lego_native_tests \
      && ./native/build/lego_host_tests \
      && ./native/build/lego_bench_tests \
      && bash scripts/smoke_modes.sh native/build/lego_bench; \
    fi

# ---------- Stage 2: runtime ----------
FROM debian:bookworm-slim
# libgomp1 is the OpenMP runtime; harmless when the binary was built serial.
RUN apt-get update && apt-get install -y --no-install-recommends \
      libsqlite3-0 libgomp1 ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && groupadd --system --gid 10001 lego \
    && useradd --system --uid 10001 --gid 10001 --home /app lego \
    && mkdir -p /app/scripts /app/samples /data /jobs \
    && chown -R lego:lego /app /data /jobs
WORKDIR /app
COPY --from=native /src/native/build/lego_bench /src/native/build/lego_cli /app/
# Test binaries and the smoke script, for smoke Jobs on the cluster.
COPY --from=native /src/native/build/lego_native_tests /src/native/build/lego_host_tests \
     /src/native/build/lego_bench_tests /app/
COPY --from=native /src/scripts/smoke_modes.sh /app/scripts/
COPY --from=native /src/samples/ /app/samples/

# Numeric, so Kubernetes can verify runAsNonRoot. Output directories on a
# mounted volume must be writable by 10001:10001 (see docs/compute-modes.md).
USER 10001:10001
ENV PATH=/app:$PATH \
    LEGO_DB_PATH=/data/bricks.db \
    LEGO_JOBS_PATH=/jobs
VOLUME ["/data", "/jobs"]

# Batch entry point. Set OMP_NUM_THREADS to the CPU allocation (see k8s/).
#   docker run --rm lego-bench:cpu run --smoke-catalog --input pattern:checker --sizes 8
#   docker run --rm --entrypoint bash lego-bench:cpu scripts/smoke_modes.sh /app/lego_bench
ENTRYPOINT ["/app/lego_bench"]
CMD ["--help"]

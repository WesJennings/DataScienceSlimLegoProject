# syntax=docker/dockerfile:1
# Slim course image: native C++ engine only (no React UI).
# Course benchmark ENTRYPOINT is TODO — use lego_cli until the batch runner lands.

# ---------- Stage 1: C++ host + engine (Release) ----------
FROM debian:bookworm-slim AS native
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake libsqlite3-dev \
    && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY native/ native/
RUN cmake -S native -B native/build -DCMAKE_BUILD_TYPE=Release \
    && cmake --build native/build -j"$(nproc)" --target lego_cli lego_native_tests lego_host_tests

# ---------- Stage 2: runtime ----------
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
      libsqlite3-0 ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && useradd --system --uid 10001 --home /app lego \
    && mkdir -p /app /data /jobs \
    && chown -R lego:lego /app /data /jobs
WORKDIR /app
COPY --from=native /src/native/build/lego_cli /app/
# Optional test binaries for smoke Jobs (not required at runtime)
COPY --from=native /src/native/build/lego_native_tests /src/native/build/lego_host_tests /app/

USER lego
ENV LEGO_DB_PATH=/data/bricks.db \
    LEGO_JOBS_PATH=/jobs
VOLUME ["/data", "/jobs"]

# TODO(DSA8420): replace with benchmark CLI once implemented.
# Example smoke: docker run --rm -v "$PWD/data:/data:ro" IMAGE lego_cli /path/in.png /jobs/out 32 greedy
ENTRYPOINT ["/app/lego_cli"]

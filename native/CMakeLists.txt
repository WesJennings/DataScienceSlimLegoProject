cmake_minimum_required(VERSION 3.16)
# Prefer g++ when the `c++` alternative is Clang without libstdc++.
if(NOT CMAKE_CXX_COMPILER AND EXISTS "/usr/bin/g++")
  set(CMAKE_CXX_COMPILER "/usr/bin/g++")
endif()
if(POLICY CMP0104)
  # Let CMake pass nvcc its default target architecture explicitly.
  cmake_policy(SET CMP0104 NEW)
endif()
project(legocore CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

# Compute modes. The same sources build all three:
#   CPU only   -DLEGO_ENABLE_OPENMP=OFF
#   multi-core default (OpenMP on, CUDA off)
#   CUDA       -DLEGO_ENABLE_CUDA=ON (needs nvcc; OpenMP stays on)
option(LEGO_ENABLE_OPENMP "Run independent mosaics in an OpenMP parallel loop" ON)
option(LEGO_ENABLE_CUDA "Build the CUDA color-matching backend (needs the CUDA toolkit)" OFF)
set(LEGO_GIT_COMMIT "" CACHE STRING "Source commit recorded in benchmark output")
# GPU generations the kernel is precompiled for. A GPU that is not listed still
# works: the driver compiles the kernel from PTX at the first launch, which is
# slow and would land inside a timed phase. 52 keeps every GPU the toolkit
# supports usable. -DCMAKE_CUDA_ARCHITECTURES=... overrides this list.
set(LEGO_CUDA_ARCHITECTURES "52;61;70;75;80;86;89;90" CACHE STRING
    "CUDA architectures to precompile the matching kernel for")

find_package(SQLite3 REQUIRED)
find_package(Threads REQUIRED)

set(LEGO_HAVE_OPENMP OFF)
if(LEGO_ENABLE_OPENMP)
  find_package(OpenMP COMPONENTS CXX)
  if(OpenMP_CXX_FOUND)
    set(LEGO_HAVE_OPENMP ON)
  else()
    message(WARNING "LEGO_ENABLE_OPENMP=ON but no OpenMP runtime was found; building serial. "
                    "lego_bench will report openmp=false and a team size of 1.")
  endif()
endif()

if(LEGO_ENABLE_CUDA)
  include(CheckLanguage)
  check_language(CUDA)
  if(NOT CMAKE_CUDA_COMPILER)
    message(FATAL_ERROR
      "LEGO_ENABLE_CUDA=ON but no CUDA compiler was found. Put nvcc on PATH, pass "
      "-DCMAKE_CUDA_COMPILER=/usr/local/cuda/bin/nvcc, or build with -DLEGO_ENABLE_CUDA=OFF.")
  endif()
  if(NOT DEFINED CMAKE_CUDA_STANDARD)
    set(CMAKE_CUDA_STANDARD 14)
    set(CMAKE_CUDA_STANDARD_REQUIRED ON)
  endif()
  # Link cudart statically so the runtime image only needs the driver libraries
  # the NVIDIA container runtime injects.
  if(NOT DEFINED CMAKE_CUDA_RUNTIME_LIBRARY)
    set(CMAKE_CUDA_RUNTIME_LIBRARY Static)
  endif()
  if(NOT DEFINED CMAKE_CUDA_ARCHITECTURES AND NOT DEFINED ENV{CUDAARCHS})
    set(CMAKE_CUDA_ARCHITECTURES "${LEGO_CUDA_ARCHITECTURES}")
  endif()
  enable_language(CUDA)
  string(REPLACE ";" "," LEGO_CUDA_ARCH_TEXT "${CMAKE_CUDA_ARCHITECTURES}")
endif()

if("${LEGO_GIT_COMMIT}" STREQUAL "")
  find_package(Git QUIET)
  if(GIT_FOUND)
    execute_process(
      COMMAND ${GIT_EXECUTABLE} -C ${CMAKE_CURRENT_SOURCE_DIR} rev-parse HEAD
      OUTPUT_VARIABLE LEGO_GIT_COMMIT_DETECTED
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET)
  endif()
  if("${LEGO_GIT_COMMIT_DETECTED}" STREQUAL "")
    set(LEGO_GIT_COMMIT_DETECTED "unknown")
  endif()
else()
  set(LEGO_GIT_COMMIT_DETECTED "${LEGO_GIT_COMMIT}")
endif()

message(STATUS "LEGO compute modes: OpenMP=${LEGO_HAVE_OPENMP} CUDA=${LEGO_ENABLE_CUDA} "
               "commit=${LEGO_GIT_COMMIT_DETECTED}")
if(LEGO_ENABLE_CUDA)
  message(STATUS "LEGO CUDA architectures: ${LEGO_CUDA_ARCH_TEXT}")
endif()

# Engine: mosaic math. No HTTP, no job knowledge.
set(LEGO_ENGINE_SRC
  src/engine/image_sampler.cpp
  src/engine/color_matcher.cpp
  src/engine/match_backend.cpp
  src/engine/packers.cpp
  src/engine/layout_check.cpp
  src/engine/renderer.cpp
)
if(LEGO_ENABLE_CUDA)
  list(APPEND LEGO_ENGINE_SRC src/engine/match_cuda.cu)
  # Keep GPU arithmetic close to the host's: no fused multiply-add contraction.
  set_source_files_properties(src/engine/match_cuda.cu PROPERTIES
    COMPILE_OPTIONS "--fmad=false;-Wno-deprecated-gpu-targets"
    COMPILE_DEFINITIONS "LEGO_CUDA_ARCHITECTURES=\"${LEGO_CUDA_ARCH_TEXT}\"")
else()
  list(APPEND LEGO_ENGINE_SRC src/engine/match_cuda_stub.cpp)
endif()

# Host: catalog, pipeline, jobs, HTTP. Depends on the engine, not vice versa.
set(LEGO_HOST_SRC
  src/host/catalog.cpp
  src/host/image_io.cpp
  src/host/text.cpp
  src/host/piece_target.cpp
  src/host/pipeline.cpp
  src/host/jobs.cpp
  src/host/upload_validator.cpp
  src/host/config.cpp
  src/host/http_server.cpp
)

# Course batch runner: inputs, OpenMP task loop, records. Depends on engine + host.
set(LEGO_BENCH_SRC
  src/bench/bench_inputs.cpp
  src/bench/bench_runner.cpp
  src/bench/match_bench.cpp
  src/bench/runtime_info.cpp
)

function(lego_compile_options target)
  if(UNIX AND NOT APPLE)
    # CXX only: nvcc does not accept these flags for .cu sources.
    target_compile_options(${target} PRIVATE
      "$<$<COMPILE_LANGUAGE:CXX>:-O2;-Wall;-Wextra;-Wno-unused-parameter>")
  endif()
endfunction()

add_library(legocore STATIC ${LEGO_ENGINE_SRC} ${LEGO_HOST_SRC})
target_include_directories(legocore PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}/third_party
)
if(TARGET SQLite3::SQLite3)
  target_link_libraries(legocore PUBLIC SQLite3::SQLite3 Threads::Threads)
else()
  target_link_libraries(legocore PUBLIC SQLite::SQLite3 Threads::Threads)
endif()
if(LEGO_HAVE_OPENMP)
  target_link_libraries(legocore PUBLIC OpenMP::OpenMP_CXX)
endif()
lego_compile_options(legocore)

add_library(legobench STATIC ${LEGO_BENCH_SRC})
target_link_libraries(legobench PUBLIC legocore)
lego_compile_options(legobench)
set_property(SOURCE src/bench/runtime_info.cpp APPEND PROPERTY COMPILE_DEFINITIONS
  "LEGO_GIT_COMMIT=\"${LEGO_GIT_COMMIT_DETECTED}\""
  "LEGO_BUILD_TYPE=\"${CMAKE_BUILD_TYPE}\"")

add_executable(lego_server src/server_main.cpp)
target_link_libraries(lego_server PRIVATE legocore)

add_executable(lego_cli src/cli_main.cpp)
target_link_libraries(lego_cli PRIVATE legocore)

add_executable(lego_bench src/bench_main.cpp)
target_link_libraries(lego_bench PRIVATE legobench)
lego_compile_options(lego_bench)

# Tests rely on assert(). Release builds define NDEBUG, which would compile
# every assert away, so the test targets undo it.
add_executable(lego_native_tests tests/native_tests.cpp)
target_link_libraries(lego_native_tests PRIVATE legocore)
target_compile_options(lego_native_tests PRIVATE -O2 -UNDEBUG)

add_executable(lego_host_tests tests/host_tests.cpp)
target_link_libraries(lego_host_tests PRIVATE legocore)
target_compile_options(lego_host_tests PRIVATE -O2 -UNDEBUG)

add_executable(lego_bench_tests tests/bench_tests.cpp)
target_link_libraries(lego_bench_tests PRIVATE legobench)
target_include_directories(lego_bench_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/bench)
target_compile_options(lego_bench_tests PRIVATE -O2 -UNDEBUG)

enable_testing()
add_test(NAME native COMMAND lego_native_tests)
add_test(NAME host COMMAND lego_host_tests)
add_test(NAME bench COMMAND lego_bench_tests)
add_test(NAME modes_smoke
  COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/../scripts/smoke_modes.sh $<TARGET_FILE:lego_bench>)

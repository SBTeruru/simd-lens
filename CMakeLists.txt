cmake_minimum_required(VERSION 3.28)
project(simd_lens VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(SIMD_LENS_BUILD_TESTS "Build the simd-lens-cli unit tests" ON)

# Samples need an LLVM-based compiler that supports -fsave-optimization-record.
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|IntelLLVM")
  set(_simd_lens_samples_default ON)
else()
  set(_simd_lens_samples_default OFF)
endif()
option(SIMD_LENS_BUILD_SAMPLES "Build samples/ with optimization records and run simd-lens-cli after the build"
       ${_simd_lens_samples_default})

# ---------------------------------------------------------------------------
# simd-lens-cli
# ---------------------------------------------------------------------------
add_library(simd_lens_core STATIC
  cli/src/aggregator.cpp
  cli/src/hash.cpp
  cli/src/loop_scanner.cpp
  cli/src/optrpt_parser.cpp
  cli/src/path_normalizer.cpp
  cli/src/perf_parser.cpp
  cli/src/profile_join.cpp
  cli/src/schema.cpp
  cli/src/vtune_parser.cpp
  cli/src/yaml_parser.cpp
)
target_include_directories(simd_lens_core PUBLIC cli/include)
if(MSVC AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  target_compile_options(simd_lens_core PUBLIC /W4 /utf-8)
else()
  target_compile_options(simd_lens_core PUBLIC -Wall -Wextra -Wpedantic)
endif()

add_executable(simd-lens-cli cli/src/main.cpp)
target_link_libraries(simd-lens-cli PRIVATE simd_lens_core)

if(SIMD_LENS_BUILD_TESTS)
  enable_testing()
  add_executable(simd-lens-tests cli/tests/test_main.cpp)
  target_link_libraries(simd-lens-tests PRIVATE simd_lens_core)
  add_test(NAME simd-lens-tests COMMAND simd-lens-tests)
endif()

# ---------------------------------------------------------------------------
# samples: compiled with optimization records; simd-lens.json is regenerated
# after every build (docs/SPECIFICATION.md §7).
# ---------------------------------------------------------------------------
if(SIMD_LENS_BUILD_SAMPLES)
  # Optional profile for the sample: a VTune hotspots CSV (a real one, or
  # samples/hotspots.synthetic.csv with made-up numbers) or a perf report.
  set(SIMD_LENS_SAMPLE_VTUNE_CSV "" CACHE FILEPATH "VTune hotspots CSV passed to simd-lens-cli for the sample")
  set(SIMD_LENS_SAMPLE_PERF_REPORT "" CACHE FILEPATH "perf report output passed to simd-lens-cli for the sample")
  set(_simd_lens_profile_args "")
  if(SIMD_LENS_SAMPLE_VTUNE_CSV AND SIMD_LENS_SAMPLE_PERF_REPORT)
    message(FATAL_ERROR "Set only one of SIMD_LENS_SAMPLE_VTUNE_CSV and SIMD_LENS_SAMPLE_PERF_REPORT")
  elseif(SIMD_LENS_SAMPLE_VTUNE_CSV)
    set(_simd_lens_profile_args --vtune-csv "${SIMD_LENS_SAMPLE_VTUNE_CSV}")
  elseif(SIMD_LENS_SAMPLE_PERF_REPORT)
    set(_simd_lens_profile_args --perf-report "${SIMD_LENS_SAMPLE_PERF_REPORT}")
  endif()

  add_executable(vector_bench samples/vector_bench.cpp)
  # icx on Windows writes the records to the working directory, and icpx names
  # its report after the source (vector_bench.optrpt). Name them next to the
  # object instead, where simd-lens-cli --clean-yaml looks for the sibling
  # object (§5.6): vector_bench.cpp.optrpt pairs with vector_bench.cpp.o(bj).
  set(_records "${CMAKE_CURRENT_BINARY_DIR}/CMakeFiles/vector_bench.dir/samples/vector_bench.cpp")
  if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
    # icx on Windows (MSVC-style driver).
    target_compile_options(vector_bench PRIVATE
      /O3 /QxHost "/clang:-foptimization-record-file=${_records}.opt.yaml")
  else()
    target_compile_options(vector_bench PRIVATE
      -O3 -march=native -fsave-optimization-record=yaml)
  endif()
  if(CMAKE_CXX_COMPILER_ID STREQUAL "IntelLLVM")
    # icx/icpx keep loop vectorization results out of the YAML record (only
    # intel-slp-vectorizer appears there): they go to the text report.
    if(CMAKE_CXX_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
      target_compile_options(vector_bench PRIVATE /Qopt-report:3 "/Qopt-report-file:${_records}.optrpt")
    else()
      target_compile_options(vector_bench PRIVATE -qopt-report=3 "-qopt-report-file=${_records}.optrpt")
    endif()
  endif()
  # No -g is needed for the records (Clang turns on line tables when it writes
  # one). On Windows VTune maps samples to source lines through the PDB, which
  # needs CodeView line tables and /DEBUG, as cmake/simd-lens-records.cmake
  # adds them; /OPT:REF /OPT:ICF keep the release defaults that /DEBUG turns off.
  if(WIN32)
    target_compile_options(vector_bench PRIVATE -gline-tables-only)
    target_link_options(vector_bench PRIVATE "LINKER:/DEBUG" "LINKER:/OPT:REF" "LINKER:/OPT:ICF")
  endif()

  # Regenerate simd-lens.json after the targets of this directory, and only
  # when one of them was rebuilt. Naming an executable or library target in
  # DEPENDS orders the command after it and reruns it whenever that target is
  # relinked, which a recompile (and so a new record) always causes. A
  # POST_BUILD step on vector_bench raced with the other targets' compiles
  # (with cmake/simd-lens-records.cmake they write records too) and was
  # skipped when vector_bench was not relinked.
  get_property(_simd_lens_all_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
  set(_simd_lens_targets "")
  foreach(_t IN LISTS _simd_lens_all_targets)
    get_target_property(_type ${_t} TYPE)
    if(_type MATCHES "^(EXECUTABLE|STATIC_LIBRARY|SHARED_LIBRARY|MODULE_LIBRARY)$")
      list(APPEND _simd_lens_targets ${_t})
    endif()
  endforeach()
  set(_simd_lens_json "${CMAKE_BINARY_DIR}/simd-lens.json")
  add_custom_command(OUTPUT "${_simd_lens_json}"
    COMMAND simd-lens-cli
            --workspace "${CMAKE_SOURCE_DIR}"
            --build-dir "${CMAKE_BINARY_DIR}"
            --clean-yaml
            ${_simd_lens_profile_args}
    DEPENDS ${_simd_lens_targets} ${SIMD_LENS_SAMPLE_VTUNE_CSV} ${SIMD_LENS_SAMPLE_PERF_REPORT}
    COMMENT "simd-lens: updating ${_simd_lens_json}"
    VERBATIM)
  add_custom_target(simd-lens-json ALL DEPENDS "${_simd_lens_json}")
endif()

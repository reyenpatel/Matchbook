cmake_minimum_required(VERSION 3.20)

project(matchbook
  VERSION 0.1.0
  DESCRIPTION "Limit order book and matching engine"
  LANGUAGES CXX)

# Only allow in-tree configuration from a separate build directory.
if(PROJECT_SOURCE_DIR STREQUAL PROJECT_BINARY_DIR)
  message(FATAL_ERROR "In-source builds are not allowed. Use a build directory, e.g. `cmake --preset debug`.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON) # used by clang-tidy and editors

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Debug CACHE STRING "Build type" FORCE)
endif()

option(MATCHBOOK_BUILD_TESTS "Build unit tests" ON)
option(MATCHBOOK_BUILD_BENCH "Build Google Benchmark microbenchmarks" OFF)
option(MATCHBOOK_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)
set(MATCHBOOK_SANITIZE "" CACHE STRING
  "Sanitizers to enable: empty, 'address,undefined', or 'thread'")

list(APPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include(CompilerWarnings)
include(Sanitizers)

add_subdirectory(src)
add_subdirectory(tools)

if(MATCHBOOK_BUILD_TESTS OR MATCHBOOK_BUILD_BENCH)
  include(Dependencies)
endif()

if(MATCHBOOK_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(MATCHBOOK_BUILD_BENCH)
  add_subdirectory(bench)
endif()

# 0001: Build system and dependencies

- **Status:** Accepted
- **Date:** 2026-12-18

## Context

The project needs a portable build on macOS and Linux, unit tests, microbenchmarks,
and sanitizer builds, with as few dependencies as possible so the engine code is our own.

## Options

1. **CMake + FetchContent.** CMake is the de facto standard for C++. FetchContent
   downloads dependencies at configure time with no extra tools to install.
2. **CMake + a package manager (vcpkg or Conan).** Better caching and binary packages,
   but another tool to install and learn, and more moving parts in CI.
3. **Bazel or Meson.** Good tools, but less common in job postings and less familiar
   to most reviewers.

## Decision

CMake with FetchContent. Dependencies are limited to GoogleTest (v1.18.0) and Google
Benchmark (v1.10.0), pinned to release tags and fetched shallowly over git.

Supporting choices:

- **CMake presets** (`CMakePresets.json`) give one-command `debug`, `release`, `asan`
  and `tsan` workflows, so builds are reproducible and documented in one place.
- **A static library** (`matchbook_core`) holds the engine. Tests, benchmarks and the
  server link the same compiled code.
- **Warnings via an INTERFACE target**, so strict flags apply only to our code. Warnings
  are errors in CI (`MATCHBOOK_WARNINGS_AS_ERRORS=ON`) but not by default, which keeps
  local experiments easy.
- **Sanitizers via one cache option** (`MATCHBOOK_SANITIZE`) applied globally, because
  ThreadSanitizer needs every part of the program instrumented to avoid false reports.

## Consequences

- The first configure downloads and builds the dependencies (about 10 to 20 seconds).
- Presets require CMake 3.25+, even though the project itself needs only 3.20+.
- Adding any other dependency requires a new decision record.

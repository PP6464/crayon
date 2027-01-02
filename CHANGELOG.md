# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

No changes yet.

## [0.1.0] - 2027-01-02

First release.

### Added

- `TaskPool`: runs independent tasks submitted with `submit(fn, args...)` and
  returns each result through a `std::future`. Exceptions thrown by a task are
  rethrown from the future's `get()`. Arguments are decayed, so use `std::ref`
  to pass references.
- `BatchPool`: runs a function over a random-access, sized range in parallel.
  - `parallel_for_each` calls the function on each element, which it can
    change in place.
  - `parallel_transform` collects the results into a `std::vector`, in input
    order.
  - Both block until done, take an optional chunk size (chosen automatically by
    default), and rethrow the first exception after skipping chunks that have
    not started.
- A work-stealing executor behind both pools. Each worker has its own queue,
  takes tasks from other workers when its own is empty, and spins briefly
  before sleeping.
- Executor sharing: `executor()` returns the pool's executor as a
  `std::shared_ptr`, so any mix of `TaskPool`s and `BatchPool`s can run on one
  set of threads.
- Pools default to `std::thread::hardware_concurrency()` threads, or 4 if that
  is unknown. Constructing a pool with 0 threads throws `std::invalid_argument`.
- CMake build with the `crayon::crayon` target, for use with FetchContent or
  `add_subdirectory`, plus the `CRAYON_BUILD_TESTS`, `CRAYON_BUILD_BENCHMARKS`,
  `CRAYON_BUILD_EXAMPLES` and `CRAYON_WARNINGS_AS_ERRORS` options.
- Example programs for `TaskPool`, `BatchPool` and a shared executor.
- GoogleTest suite and Google Benchmark suite.

### Known limitations

- A task must not wait on the future of another task on the same executor, and
  `parallel_for_each` / `parallel_transform` must not be called from inside a
  task or another batch call on the same executor. Either can deadlock. This is
  documented, not checked at runtime.
- No install rules yet, so `find_package(crayon)` is not supported.

[Unreleased]: https://github.com/PP6464/crayon/compare/v0.1.0...HEAD
[0.1.0]: https://github.com/PP6464/crayon/releases/tag/v0.1.0

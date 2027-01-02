# crayon

A thread pooling library in C++.

crayon has two kinds of pool:

- **`TaskPool`** runs independent tasks and gives you each result through a `std::future`.
- **`BatchPool`** runs one function over every element of a range in parallel, either in place (`parallel_for_each`) or collecting the results into a new vector (`parallel_transform`).

Both run on a work-stealing executor. Pools can share one executor, so a program that needs both kinds of parallelism still uses one set of threads.

## Requirements

- A C++20 compiler (GCC, Clang or MSVC)
- CMake 3.21 or newer
- Optional, for development: [just](https://github.com/casey/just) to run the shortcuts in the `justfile`

The library itself has no dependencies. GoogleTest and Google Benchmark are downloaded only when the tests or benchmarks are built.

## Installation

crayon is built as part of your project with CMake. It has no install rules yet, so `find_package(crayon)` isn't supported.

### With FetchContent

```cmake
include(FetchContent)

FetchContent_Declare(
    crayon
    GIT_REPOSITORY https://github.com/PP6464/crayon.git
    GIT_TAG        v0.1.0
)
FetchContent_MakeAvailable(crayon)

target_link_libraries(your_target PRIVATE crayon::crayon)
```

### As a subdirectory

Copy or add crayon as a git submodule, then:

```cmake
add_subdirectory(external/crayon)
target_link_libraries(your_target PRIVATE crayon::crayon)
```

In both cases, the tests, benchmarks and examples are off by default when crayon isn't the top-level project, so only the library is built. Linking `crayon::crayon` adds its include directory and requires C++20 from your target.

### Build options

| Option | Default | Effect |
| --- | --- | --- |
| `CRAYON_BUILD_TESTS` | On when top-level | Build the GoogleTest suite |
| `CRAYON_BUILD_BENCHMARKS` | On when top-level | Build the Google Benchmark suite |
| `CRAYON_BUILD_EXAMPLES` | On when top-level | Build the example programs |
| `CRAYON_WARNINGS_AS_ERRORS` | `ON` | Treat warnings as errors in crayon's own targets (never in yours) |

## Usage

Include `<crayon/crayon.hpp>` for everything, or `<crayon/task_pool.hpp>` and `<crayon/batch_pool.hpp>` separately.

```cpp
#include <crayon/crayon.hpp>

#include <cmath>
#include <iostream>
#include <vector>

int main() {
    crayon::TaskPool tasks;                      // one thread per hardware thread
    crayon::BatchPool batches(tasks.executor()); // shares the same threads

    // Submit a task: the result arrives through a std::future.
    auto product = tasks.submit([](int a, int b) { return a * b; }, 6, 7);

    // Transform a range in parallel: blocks until done, results keep input order.
    std::vector<double> values{1, 4, 9, 16};
    std::vector<double> roots = batches.parallel_transform([](double x) { return std::sqrt(x); }, values);

    // Change a range in place.
    batches.parallel_for_each([](double &x) { x *= 2; }, values);

    std::cout << product.get() << ' ' << roots[3] << ' ' << values[3] << '\n'; // 42 4 32
}
```

### `TaskPool`

- `TaskPool()` uses `std::thread::hardware_concurrency()` threads (uses `crayon::detail::FALLBACK_THREADS` if that is unknown). `TaskPool(n)` uses exactly `n`, and throws `std::invalid_argument` if `n` is 0.
- `submit(fn, args...)` returns a `std::future` holding the result of `fn(args...)`. Arguments are copied or moved into the task, like `std::thread`; wrap one in `std::ref` to pass a reference.
- An exception thrown by a task is stored in its future and rethrown by `get()`.
- Destroying a pool doesn't wait for its tasks. They still run, and their futures still receive results.

### `BatchPool`

- Constructed the same way as a `TaskPool`.
- `parallel_for_each(fn, range)` calls `fn` on each element and returns nothing. `fn` gets each element by reference, so it can change it.
- `parallel_transform(fn, range)` returns a `std::vector` of `fn`'s results, in input order.
- The range must be random-access and sized, such as a `std::vector`, `std::array` or `std::span`.
- Both calls block until every element is done, and `fn` must be safe to call from many threads at once.
- The work is split into chunks of consecutive elements. Pass a third argument to set the chunk size: bigger for very cheap elements, smaller when costs vary a lot. The default, 0, chooses one automatically.
- If `fn` throws, chunks already running finish, the rest are skipped, and the first exception is rethrown.

### Sharing an executor

Every pool runs its work on an executor, a fixed set of worker threads. `pool.executor()` returns it as a `std::shared_ptr`, and any `TaskPool` or `BatchPool` can be built from it:

```cpp
crayon::TaskPool tasks;
crayon::BatchPool batches(tasks.executor());
```

Both pools now use the same threads, instead of each creating a full set and competing for the cores. The executor lives until the last pool using it is destroyed, so shared pools can be destroyed in any order.

Sharing also means the rules in [Known limitations](#known-limitations) apply across all the pools on that executor.

## Examples

Small, self-contained programs in [`examples/`](examples/) showing how to use crayon:

| Example | Shows |
| --- | --- |
| [`task_pool.cpp`](examples/task_pool.cpp) | Submitting tasks to a `TaskPool`, getting results from futures, passing references, and handling exceptions |
| [`batch_pool.cpp`](examples/batch_pool.cpp) | Running a function over a range with a `BatchPool`, in place or into a new vector, choosing chunk sizes, and handling exceptions |
| [`shared_executor.cpp`](examples/shared_executor.cpp) | A `TaskPool` and a `BatchPool` sharing the same worker threads |

Run one with `just example <name>`, for example `just example task_pool`. They are also run as tests: `just test -L example`.

## Development

The build is driven by `CMakePresets.json`, with two presets: `debug` and `release`. Each builds into `build-<preset>/` with the tests, benchmarks and examples on. The `justfile` wraps the common commands:

| Command | Does |
| --- | --- |
| `just build [debug\|release]` | Configure if needed, then build |
| `just test [ctest args]` | Build and run the tests in debug |
| `just test-release [ctest args]` | Build and run the tests in release |
| `just bench [benchmark args]` | Build and run the benchmarks in release |
| `just example <name>` | Build and run one example |
| `just format` | Format all sources with `clang-format` |

Without just, use the presets directly:

```bash
cmake --preset release
cmake --build --preset release
ctest --preset release
```

## Roadmap

### Known limitations

- **No blocking on pool work from inside a task.** A task running on a `TaskPool` must not wait on another task's future from the same pool, or from a pool sharing its executor. A worker that blocks can't run other work, so if enough tasks block at once the pool deadlocks.
- **No nested calls.** Calling `parallel_for_each` or `parallel_transform` from inside a task, or from inside another call, on the same pool or one sharing its executor, has the same deadlock risk. This is documented, not checked at runtime.

### Planned

- **Help-while-waiting.** Instead of sleeping, a worker that has to wait for a future or a batch would run other queued tasks until its result is ready. This removes both limitations above, because a waiting worker keeps making progress and can't starve the pool. It builds on the existing work-stealing, which lets a waiting worker take tasks from any other worker's queue.
- **Async batch calls** (`async_par_for_each` / `async_par_map`), returning instead of blocking and built on the same per-batch counter that the blocking calls use.

## License

crayon is licensed under the [Apache License 2.0](LICENSE).

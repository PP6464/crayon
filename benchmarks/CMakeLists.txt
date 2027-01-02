include(FetchContent)

FetchContent_Declare(
    benchmark
    GIT_REPOSITORY https://github.com/google/benchmark.git
    GIT_TAG        v1.10.0
    GIT_SHALLOW    TRUE
)
# Skip Google Benchmark's own tests (which would also pull in GoogleTest)
# and its install rules.
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(benchmark)

add_executable(crayon_benchmarks
    batch_pool.cpp
    shared_executor.cpp
    task_pool.cpp
    detail/executor.cpp
    detail/task.cpp
    detail/worker_deque.cpp
)
target_link_libraries(crayon_benchmarks PRIVATE crayon::crayon benchmark::benchmark_main)
crayon_set_warnings(crayon_benchmarks)

# `cmake --build <dir> --target run_benchmarks` (or the `bench` build preset)
# builds the benchmarks if needed and then runs them.
add_custom_target(run_benchmarks
    COMMAND crayon_benchmarks
    USES_TERMINAL
    COMMENT "Running crayon benchmarks"
)

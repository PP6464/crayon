#include <crayon/detail/task.hpp>

#include <benchmark/benchmark.h>

using crayon::detail::Task;

// Baseline: the cost of building and destroying one Task, with no deque.
static void BM_TaskConstruction(benchmark::State &state) {
    for (auto _ : state) {
        Task t([] {});
        benchmark::DoNotOptimize(t);
    }
}
BENCHMARK(BM_TaskConstruction);

#include <crayon/crayon.hpp>

#include <benchmark/benchmark.h>

#include <cstdint>

// Placeholder showing the shape of a benchmark. Replace the loop body with a
// call into crayon once the API has something to measure.
static void BM_Placeholder(benchmark::State& state) {
    std::int64_t value = 0;
    for (auto _ : state) {
        // DoNotOptimize keeps the compiler from deleting work whose result
        // is never used, which would otherwise make the loop measure nothing.
        benchmark::DoNotOptimize(value += 1);
    }
}
BENCHMARK(BM_Placeholder);

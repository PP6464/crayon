#include <crayon/batch_pool.hpp>
#include <crayon/detail/constants.hpp>
#include <crayon/task_pool.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <thread>
#include <vector>

// These benchmarks compare a BatchPool and a TaskPool that share one executor
// with the same two pools on separate executors, while both are busy at once.
// This file spans two classes, so it is the one exception to the rule of one
// benchmark file per source file. (BM_BatchPool_TwoCallers in batch_pool.cpp
// does the same comparison for two BatchPools.)
//
// Argument for every benchmark: how the pools get their workers.
//   0: both pools share one executor with the default thread count.
//   1: each pool has its own executor with the default thread count, so
//      there are twice as many workers as cores (oversubscribed).
//   2: each pool has its own executor with half the default thread count,
//      so the total matches mode 0.
//
// Every benchmark uses real (wall-clock) time.

namespace {
    /// A cheap but not removable amount of work: `rounds` rounds of a 64-bit
    /// mixing function. Compilers can't shortcut it, unlike a loop of no-ops.
    inline std::uint64_t burn(std::uint64_t x, int rounds) {
        for (int r = 0; r < rounds; ++r) {
            x ^= x >> 33;
            x *= 0xff51afd7ed558ccdULL;
            x ^= x >> 33;
        }
        return x;
    }

    /// Rounds per element of a batch job: about 100-200ns.
    constexpr int item_rounds = 64;

    /// Elements in one batch job.
    constexpr std::size_t n_batch_items = 1 << 14;

    /// Rounds per task, worth 64 batch elements.
    constexpr int task_rounds = 64 * item_rounds;

    /// Tasks in one burst. Chosen so a burst does the same total work as one
    /// batch job, so neither side of the mixed benchmark dwarfs the other.
    constexpr std::size_t n_burst_tasks = n_batch_items / 64;

    enum class ExecutorMode : std::int64_t { Shared = 0, SeparateFull = 1, SeparateHalf = 2 };

    const char *mode_name(ExecutorMode mode) {
        switch (mode) {
        case ExecutorMode::Shared:
            return "shared";
        case ExecutorMode::SeparateFull:
            return "separate, full size each";
        case ExecutorMode::SeparateHalf:
            return "separate, half size each";
        }
        return "";
    }

    /// One pool of each kind, set up according to an `ExecutorMode`.
    struct Pools {
        std::unique_ptr<crayon::BatchPool> batch;
        std::unique_ptr<crayon::TaskPool> tasks;
    };

    Pools make_pools(ExecutorMode mode) {
        const unsigned int full = crayon::detail::default_threads();
        Pools pools;

        if (mode == ExecutorMode::Shared) {
            pools.batch = std::make_unique<crayon::BatchPool>(full);
            pools.tasks = std::make_unique<crayon::TaskPool>(pools.batch->executor());
        } else {
            const unsigned int each = mode == ExecutorMode::SeparateFull ? full : std::max(1u, full / 2);
            pools.batch = std::make_unique<crayon::BatchPool>(each);
            pools.tasks = std::make_unique<crayon::TaskPool>(each);
        }
        return pools;
    }

    /// Runs one batch job over `data`.
    void batch_job(crayon::BatchPool &pool, std::vector<std::uint64_t> &data) {
        pool.parallel_for_each([](std::uint64_t &x) { x = burn(x, item_rounds); }, data);
        benchmark::ClobberMemory();
    }

    /// Submits one burst of tasks, then waits for all of them.
    void task_burst(crayon::TaskPool &pool, std::vector<std::future<std::uint64_t>> &futures) {
        futures.clear();
        for (std::size_t i = 0; i < n_burst_tasks; ++i) {
            futures.push_back(pool.submit(burn, static_cast<std::uint64_t>(i), task_rounds));
        }
        for (auto &fut : futures) {
            benchmark::DoNotOptimize(fut.get());
        }
    }
} // namespace

/*
-------------------------------------------------
* Throughput: batch jobs and task bursts at the same time
-------------------------------------------------
*/

// Benchmark thread 0 runs batch jobs and thread 1 runs task bursts, at the
// same time. Both do the same work per iteration, measured in batch-element
// units, so items_per_second is the combined throughput of the two. The
// `batch_items` and `task_items` counters split it by side, to show whether
// one side starves the other.
static void BM_Shared_MixedThroughput(benchmark::State &state) {
    // The library makes its threads wait for each other at the start and end
    // of the timed loop, so only thread 0 touches `pools` outside of it.
    static Pools pools;
    const auto mode = static_cast<ExecutorMode>(state.range(0));
    const bool is_batch_side = state.thread_index() == 0;

    if (is_batch_side) {
        pools = make_pools(mode);
        state.SetLabel(mode_name(mode));
    }

    std::vector<std::uint64_t> data(n_batch_items, 1);
    std::vector<std::future<std::uint64_t>> futures;
    futures.reserve(n_burst_tasks);

    for (auto _ : state) {
        if (is_batch_side) {
            batch_job(*pools.batch, data);
        } else {
            task_burst(*pools.tasks, futures);
        }
    }

    const auto items = static_cast<double>(state.iterations() * static_cast<std::int64_t>(n_batch_items));
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(n_batch_items));
    state.counters["batch_items"] = benchmark::Counter(is_batch_side ? items : 0.0, benchmark::Counter::kIsRate);
    state.counters["task_items"] = benchmark::Counter(is_batch_side ? 0.0 : items, benchmark::Counter::kIsRate);

    if (is_batch_side) {
        pools = {};
    }
}
BENCHMARK(BM_Shared_MixedThroughput)->DenseRange(0, 2)->Threads(2)->UseRealTime();

/*
-------------------------------------------------
* Latency: a small task while batch jobs keep the workers busy
-------------------------------------------------
*/

// A background thread runs batch jobs back to back for the whole benchmark,
// and the timed loop submits one empty task and waits for it. With a shared
// executor the task queues behind batch chunks, so expect its latency to be
// close to the length of a chunk. With separate executors the OS scheduler
// decides instead. Compare the time per iteration with BM_TaskPool_RoundTrip,
// which has no background load.
static void BM_Shared_TaskLatencyUnderBatchLoad(benchmark::State &state) {
    const auto mode = static_cast<ExecutorMode>(state.range(0));
    Pools pools = make_pools(mode);
    state.SetLabel(mode_name(mode));

    std::atomic<bool> stop{false};
    std::thread background([&pools, &stop] {
        std::vector<std::uint64_t> data(n_batch_items, 1);
        while (!stop.load(std::memory_order_relaxed)) {
            batch_job(*pools.batch, data);
        }
    });

    for (auto _ : state) {
        pools.tasks->submit([] {}).get();
    }
    state.SetItemsProcessed(state.iterations());

    stop.store(true, std::memory_order_relaxed);
    background.join();
}
BENCHMARK(BM_Shared_TaskLatencyUnderBatchLoad)->DenseRange(0, 2)->UseRealTime();

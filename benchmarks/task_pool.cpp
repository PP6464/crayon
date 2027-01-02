#include <crayon/batch_pool.hpp>
#include <crayon/detail/constants.hpp>
#include <crayon/task_pool.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <string>
#include <vector>

// Every benchmark here uses real (wall-clock) time. The default measures the
// CPU time of the benchmark's own thread, which mostly sleeps while the
// workers run, so parallel runs would look impossibly fast.
//
// Pools are built outside the timed loop. Constructing a TaskPool costs the
// same as constructing a BatchPool (both just start an Executor), so
// BM_BatchPool_Construct already covers it. Compare runs by items_per_second.

namespace {
    /// Rounds of mixing in one "heavy" task. About 10-20us on a typical
    /// desktop core: big enough that the pool's cost per task is small
    /// next to it, small enough that a run has many tasks.
    constexpr int task_rounds = 4096;

    /// How many heavy tasks each iteration submits.
    constexpr std::size_t n_heavy_tasks = 256;

    /// How many empty tasks each iteration submits in the throughput benchmark.
    constexpr std::size_t n_empty_tasks = 4096;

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

    /// `n` task costs that are all the same.
    std::vector<int> even_costs(std::size_t n) { return std::vector<int>(n, task_rounds); }

    /// `n` task costs that grow linearly from 1 round up to about twice
    /// `task_rounds`, so the total matches `even_costs`. The tasks submitted
    /// last hold most of the work, which a static split handles badly.
    std::vector<int> uneven_costs(std::size_t n) {
        std::vector<int> costs(n);
        for (std::size_t i = 0; i < n; ++i) {
            costs[i] = 1 + static_cast<int>((2 * static_cast<std::size_t>(task_rounds) * i) / n);
        }
        return costs;
    }

    /// Submits one task per entry of `costs`, then waits for all of them.
    /// `futures` is reused between iterations so its allocation is not timed.
    void run_tasks(crayon::TaskPool &pool, const std::vector<int> &costs,
                   std::vector<std::future<std::uint64_t>> &futures) {
        futures.clear();
        for (std::size_t i = 0; i < costs.size(); ++i) {
            futures.push_back(pool.submit(burn, static_cast<std::uint64_t>(i), costs[i]));
        }
        for (auto &fut : futures) {
            benchmark::DoNotOptimize(fut.get());
        }
    }

    /// Turns a thread-count argument into a number of threads, where 0 stands
    /// for the default constructor. Labels the run so the output shows how
    /// many threads the default picked.
    unsigned int resolve_threads(benchmark::State &state, std::int64_t arg) {
        if (arg == 0) {
            const unsigned int n = crayon::detail::default_threads();
            state.SetLabel("default (" + std::to_string(n) + " threads)");
            return n;
        }
        return static_cast<unsigned int>(arg);
    }

    /// Records that each iteration processed `n` items.
    void set_items(benchmark::State &state, std::size_t n) {
        state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(n));
    }

    // Thread counts to compare, where 0 is the default constructor.
    const std::vector<std::int64_t> thread_counts = {1, 2, 4, 8, 0};
} // namespace

/*
-------------------------------------------------
* Overhead: the fixed cost of a task
-------------------------------------------------
*/

// Submits an empty task and waits for it, one at a time, so the time per
// iteration is the full round trip: wrapping the task, posting it, waking a
// worker, running it, and handing the result back through the future.
// Argument: thread count (0 = default).
static void BM_TaskPool_RoundTrip(benchmark::State &state) {
    crayon::TaskPool pool(resolve_threads(state, state.range(0)));

    for (auto _ : state) {
        pool.submit([] {}).get();
    }
    set_items(state, 1);
}
BENCHMARK(BM_TaskPool_RoundTrip)->Arg(1)->Arg(4)->Arg(0)->UseRealTime();

// The same round trip with `std::async`, which starts a new thread for every
// task. This is the baseline a pool exists to beat.
static void BM_Async_RoundTrip(benchmark::State &state) {
    for (auto _ : state) {
        std::async(std::launch::async, [] {}).get();
    }
    set_items(state, 1);
}
BENCHMARK(BM_Async_RoundTrip)->UseRealTime();

// Submits many empty tasks, then waits for them all, so workers and the
// submitting thread overlap. Compare items_per_second with
// BM_Executor_PostUntilFinished to see what the packaged_task and future add
// on top of a bare Task (that benchmark also includes starting and joining
// the threads, so it is slightly pessimistic).
static void BM_TaskPool_EmptyThroughput(benchmark::State &state) {
    crayon::TaskPool pool(resolve_threads(state, state.range(0)));
    std::vector<std::future<void>> futures;
    futures.reserve(n_empty_tasks);

    for (auto _ : state) {
        futures.clear();
        for (std::size_t i = 0; i < n_empty_tasks; ++i) {
            futures.push_back(pool.submit([] {}));
        }
        for (auto &fut : futures) {
            fut.get();
        }
    }
    set_items(state, n_empty_tasks);
}
BENCHMARK(BM_TaskPool_EmptyThroughput)->Arg(1)->Arg(4)->Arg(0)->UseRealTime();

/*
-------------------------------------------------
* Scaling: heavy tasks
-------------------------------------------------
*/

// Every task does the same real computation, so this should scale almost
// linearly with threads, up to the number of physical cores.

static void BM_Serial_HeavyTasks(benchmark::State &state) {
    const auto costs = even_costs(n_heavy_tasks);

    for (auto _ : state) {
        for (std::size_t i = 0; i < costs.size(); ++i) {
            benchmark::DoNotOptimize(burn(i, costs[i]));
        }
    }
    set_items(state, n_heavy_tasks);
}
BENCHMARK(BM_Serial_HeavyTasks)->UseRealTime();

// Argument: thread count (0 = default).
static void BM_TaskPool_HeavyTasks(benchmark::State &state) {
    crayon::TaskPool pool(resolve_threads(state, state.range(0)));
    const auto costs = even_costs(n_heavy_tasks);
    std::vector<std::future<std::uint64_t>> futures;
    futures.reserve(n_heavy_tasks);

    for (auto _ : state) {
        run_tasks(pool, costs, futures);
    }
    set_items(state, n_heavy_tasks);
}
BENCHMARK(BM_TaskPool_HeavyTasks)->ArgsProduct({thread_counts})->UseRealTime();

// The same tasks with one `std::async` thread each.
static void BM_Async_HeavyTasks(benchmark::State &state) {
    const auto costs = even_costs(n_heavy_tasks);
    std::vector<std::future<std::uint64_t>> futures;
    futures.reserve(n_heavy_tasks);

    for (auto _ : state) {
        futures.clear();
        for (std::size_t i = 0; i < costs.size(); ++i) {
            futures.push_back(std::async(std::launch::async, burn, static_cast<std::uint64_t>(i), costs[i]));
        }
        for (auto &fut : futures) {
            benchmark::DoNotOptimize(fut.get());
        }
    }
    set_items(state, n_heavy_tasks);
}
BENCHMARK(BM_Async_HeavyTasks)->UseRealTime();

/*
-------------------------------------------------
* Load balancing: uneven tasks
-------------------------------------------------
*/

// The same total work as the heavy tasks above, but the later tasks are much
// longer. Tasks are handed out round-robin, so without stealing some workers
// would sit idle while others still have long tasks queued. Compare with
// BM_TaskPool_HeavyTasks at the same thread count.

static void BM_Serial_UnevenTasks(benchmark::State &state) {
    const auto costs = uneven_costs(n_heavy_tasks);

    for (auto _ : state) {
        for (std::size_t i = 0; i < costs.size(); ++i) {
            benchmark::DoNotOptimize(burn(i, costs[i]));
        }
    }
    set_items(state, n_heavy_tasks);
}
BENCHMARK(BM_Serial_UnevenTasks)->UseRealTime();

// Argument: thread count (0 = default).
static void BM_TaskPool_UnevenTasks(benchmark::State &state) {
    crayon::TaskPool pool(resolve_threads(state, state.range(0)));
    const auto costs = uneven_costs(n_heavy_tasks);
    std::vector<std::future<std::uint64_t>> futures;
    futures.reserve(n_heavy_tasks);

    for (auto _ : state) {
        run_tasks(pool, costs, futures);
    }
    set_items(state, n_heavy_tasks);
}
BENCHMARK(BM_TaskPool_UnevenTasks)->ArgsProduct({thread_counts})->UseRealTime();

/*
-------------------------------------------------
* Contention: several threads submitting to one pool
-------------------------------------------------
*/

// Each benchmark thread submits a burst of empty tasks to the same pool and
// waits for its own futures. They all compete for `state_mutex` and the
// deques, so this shows how much the single lock costs as submitters grow.
static void BM_TaskPool_ContendedSubmit(benchmark::State &state) {
    static std::unique_ptr<crayon::TaskPool> pool;
    constexpr std::size_t burst = 256;

    // The library makes all threads wait for each other at the start and end
    // of the timed loop, so only thread 0 uses `pool` outside of it.
    if (state.thread_index() == 0) {
        pool = std::make_unique<crayon::TaskPool>(crayon::detail::default_threads());
    }

    std::vector<std::future<void>> futures;
    futures.reserve(burst);
    for (auto _ : state) {
        futures.clear();
        for (std::size_t i = 0; i < burst; ++i) {
            futures.push_back(pool->submit([] {}));
        }
        for (auto &fut : futures) {
            fut.get();
        }
    }
    set_items(state, burst);

    if (state.thread_index() == 0) {
        pool.reset();
    }
}
BENCHMARK(BM_TaskPool_ContendedSubmit)->ThreadRange(1, 8)->UseRealTime();

/*
-------------------------------------------------
* Fine-grained work: TaskPool versus BatchPool
-------------------------------------------------
*/

// Many tiny items, processed three ways. One task per item pays the full
// per-task cost every time; grouping items into a few tasks by hand, or
// letting BatchPool chunk them, pays it only once per chunk. This is the case
// BatchPool exists for.

namespace {
    /// Rounds per tiny item: about 100-200ns, far below the cost of a task.
    constexpr int tiny_rounds = 64;

    constexpr std::size_t n_tiny_items = 1 << 14;
} // namespace

static void BM_TaskPool_TinyItems_OneTaskEach(benchmark::State &state) {
    crayon::TaskPool pool(crayon::detail::default_threads());
    std::vector<std::uint64_t> data(n_tiny_items, 1);
    std::vector<std::future<void>> futures;
    futures.reserve(n_tiny_items);

    for (auto _ : state) {
        futures.clear();
        for (std::size_t i = 0; i < n_tiny_items; ++i) {
            futures.push_back(pool.submit([&data, i] { data[i] = burn(data[i], tiny_rounds); }));
        }
        for (auto &fut : futures) {
            fut.get();
        }
        benchmark::ClobberMemory();
    }
    set_items(state, n_tiny_items);
}
BENCHMARK(BM_TaskPool_TinyItems_OneTaskEach)->UseRealTime();

// Splits the items into `4 * threads` tasks by hand, the same number of
// chunks BatchPool would aim for by default.
static void BM_TaskPool_TinyItems_ManualChunks(benchmark::State &state) {
    const unsigned int threads = crayon::detail::default_threads();
    crayon::TaskPool pool(threads);
    std::vector<std::uint64_t> data(n_tiny_items, 1);
    const std::size_t n_chunks = 4 * static_cast<std::size_t>(threads);
    const std::size_t chunk = (n_tiny_items + n_chunks - 1) / n_chunks;
    std::vector<std::future<void>> futures;
    futures.reserve(n_chunks);

    for (auto _ : state) {
        futures.clear();
        for (std::size_t start = 0; start < n_tiny_items; start += chunk) {
            const std::size_t end = std::min(start + chunk, n_tiny_items);
            futures.push_back(pool.submit([&data, start, end] {
                for (std::size_t i = start; i < end; ++i) {
                    data[i] = burn(data[i], tiny_rounds);
                }
            }));
        }
        for (auto &fut : futures) {
            fut.get();
        }
        benchmark::ClobberMemory();
    }
    set_items(state, n_tiny_items);
}
BENCHMARK(BM_TaskPool_TinyItems_ManualChunks)->UseRealTime();

static void BM_BatchPool_TinyItems(benchmark::State &state) {
    crayon::BatchPool pool(crayon::detail::default_threads());
    std::vector<std::uint64_t> data(n_tiny_items, 1);

    for (auto _ : state) {
        pool.parallel_for_each([](std::uint64_t &x) { x = burn(x, tiny_rounds); }, data);
        benchmark::ClobberMemory();
    }
    set_items(state, n_tiny_items);
}
BENCHMARK(BM_BatchPool_TinyItems)->UseRealTime();

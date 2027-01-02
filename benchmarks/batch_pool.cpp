#include <crayon/batch_pool.hpp>
#include <crayon/detail/constants.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <numeric>
#include <string>
#include <vector>

// Every benchmark here uses real (wall-clock) time. The default measures the
// CPU time of the benchmark's own thread, which mostly sleeps while the
// workers run, so parallel runs would look impossibly fast.
//
// Pools are built outside the timed loop, except in the construction
// benchmark at the end. Compare runs by items_per_second.

namespace {
    /// Rounds of mixing per element for the "heavy" workloads. About
    /// 100-200ns per element on a typical desktop core.
    constexpr int heavy_rounds = 64;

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

    /// One element of a compute-heavy workload: how much work it needs, and
    /// where its result goes.
    struct Item {
        std::uint64_t value;
        int rounds;
    };

    /// `n` items that all cost the same.
    std::vector<Item> even_items(std::size_t n) {
        std::vector<Item> items(n);
        for (std::size_t i = 0; i < n; ++i) {
            items[i] = {i, heavy_rounds};
        }
        return items;
    }

    /// `n` items whose cost grows linearly with the index, from 1 round up to
    /// about twice `heavy_rounds`, so the total matches `even_items`. The last
    /// chunks hold most of the work, which a static split handles badly.
    std::vector<Item> uneven_items(std::size_t n) {
        std::vector<Item> items(n);
        for (std::size_t i = 0; i < n; ++i) {
            items[i] = {i, 1 + static_cast<int>((2 * heavy_rounds * i) / n)};
        }
        return items;
    }

    /// The heavy per-element function, shared by the serial and pool runs.
    inline void run_item(Item &item) { item.value = burn(item.value, item.rounds); }

    /// The cheap per-element function: limited by memory speed, not the CPU.
    inline void bump(std::uint32_t &x) { x = x * 3 + 1; }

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

    /// Records that each iteration processed `n` elements.
    void set_items(benchmark::State &state, std::size_t n) {
        state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(n));
    }

    // Thread counts to compare, where 0 is the default constructor.
    const std::vector<std::int64_t> thread_counts = {1, 2, 4, 8, 0};
} // namespace

/*
-------------------------------------------------
* Scaling: cheap work (limited by memory speed)
-------------------------------------------------
*/

// Each element costs about a nanosecond, so the pool's fixed cost per call
// dominates small sizes, and memory bandwidth limits large ones. Expect little
// gain past a few threads.

static void BM_Serial_Cheap(benchmark::State &state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    std::vector<std::uint32_t> data(n, 1);

    for (auto _ : state) {
        std::ranges::for_each(data, bump);
        benchmark::ClobberMemory();
    }
    set_items(state, n);
}
BENCHMARK(BM_Serial_Cheap)->RangeMultiplier(16)->Range(1 << 10, 1 << 22)->UseRealTime();

// Arguments: thread count (0 = default), number of elements.
static void BM_BatchPool_Cheap(benchmark::State &state) {
    crayon::BatchPool pool(resolve_threads(state, state.range(0)));
    const auto n = static_cast<std::size_t>(state.range(1));
    std::vector<std::uint32_t> data(n, 1);

    for (auto _ : state) {
        pool.parallel_for_each(bump, data);
        benchmark::ClobberMemory();
    }
    set_items(state, n);
}
BENCHMARK(BM_BatchPool_Cheap)
    ->ArgsProduct({thread_counts, benchmark::CreateRange(1 << 10, 1 << 22, 16)})
    ->UseRealTime();

/*
-------------------------------------------------
* Scaling: heavy work (limited by the CPU)
-------------------------------------------------
*/

// Each element does real computation, so this should scale almost linearly
// with threads, up to the number of physical cores.

static void BM_Serial_Heavy(benchmark::State &state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    auto items = even_items(n);

    for (auto _ : state) {
        std::ranges::for_each(items, run_item);
        benchmark::ClobberMemory();
    }
    set_items(state, n);
}
BENCHMARK(BM_Serial_Heavy)->RangeMultiplier(8)->Range(1 << 8, 1 << 17)->UseRealTime();

// Arguments: thread count (0 = default), number of elements.
static void BM_BatchPool_Heavy(benchmark::State &state) {
    crayon::BatchPool pool(resolve_threads(state, state.range(0)));
    const auto n = static_cast<std::size_t>(state.range(1));
    auto items = even_items(n);

    for (auto _ : state) {
        pool.parallel_for_each(run_item, items);
        benchmark::ClobberMemory();
    }
    set_items(state, n);
}
BENCHMARK(BM_BatchPool_Heavy)
    ->ArgsProduct({thread_counts, benchmark::CreateRange(1 << 8, 1 << 17, 8)})
    ->UseRealTime();

/*
-------------------------------------------------
* Scaling: uneven work
-------------------------------------------------
*/

// The same total work as BM_*_Heavy, but piled up towards the end of the
// range. Compare with BM_BatchPool_Heavy to see what the imbalance costs.
// This is the benchmark that should improve once work-stealing is on.

static void BM_Serial_Uneven(benchmark::State &state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    auto items = uneven_items(n);

    for (auto _ : state) {
        std::ranges::for_each(items, run_item);
        benchmark::ClobberMemory();
    }
    set_items(state, n);
}
BENCHMARK(BM_Serial_Uneven)->Arg(1 << 16)->UseRealTime();

// Arguments: thread count (0 = default), number of elements.
static void BM_BatchPool_Uneven(benchmark::State &state) {
    crayon::BatchPool pool(resolve_threads(state, state.range(0)));
    const auto n = static_cast<std::size_t>(state.range(1));
    auto items = uneven_items(n);

    for (auto _ : state) {
        pool.parallel_for_each(run_item, items);
        benchmark::ClobberMemory();
    }
    set_items(state, n);
}
BENCHMARK(BM_BatchPool_Uneven)->ArgsProduct({thread_counts, {1 << 16}})->UseRealTime();

/*
-------------------------------------------------
* Small inputs: fixed cost per call and break-even size
-------------------------------------------------
*/

// Each iteration is one whole call on a tiny range, so this measures the
// cost of building tasks, posting, waking workers and waiting. Compare with
// the serial runs to find the size below which the pool is slower.

static void BM_Serial_Small(benchmark::State &state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    auto items = even_items(n);

    for (auto _ : state) {
        std::ranges::for_each(items, run_item);
        benchmark::ClobberMemory();
    }
    set_items(state, n);
}
BENCHMARK(BM_Serial_Small)->RangeMultiplier(2)->Range(1, 256)->UseRealTime();

static void BM_BatchPool_Small(benchmark::State &state) {
    crayon::BatchPool pool(resolve_threads(state, 0));
    const auto n = static_cast<std::size_t>(state.range(0));
    auto items = even_items(n);

    for (auto _ : state) {
        pool.parallel_for_each(run_item, items);
        benchmark::ClobberMemory();
    }
    set_items(state, n);
}
BENCHMARK(BM_BatchPool_Small)->RangeMultiplier(2)->Range(1, 256)->UseRealTime();

// The floor: a call on an empty range does no work at all.
static void BM_BatchPool_EmptyCall(benchmark::State &state) {
    crayon::BatchPool pool(resolve_threads(state, 0));
    std::vector<Item> empty;

    for (auto _ : state) {
        pool.parallel_for_each(run_item, empty);
    }
}
BENCHMARK(BM_BatchPool_EmptyCall)->UseRealTime();

/*
-------------------------------------------------
* Chunk size
-------------------------------------------------
*/

// Argument: chunk size, where 0 is the automatic default. Small chunks mean
// more tasks to post and more locking; large chunks mean fewer threads have
// work, especially when the work is uneven.

static void BM_BatchPool_ChunkSize_Cheap(benchmark::State &state) {
    crayon::BatchPool pool(resolve_threads(state, 0));
    const auto chunk_size = static_cast<std::size_t>(state.range(0));
    const std::size_t n = 1 << 20;
    std::vector<std::uint32_t> data(n, 1);

    for (auto _ : state) {
        pool.parallel_for_each(bump, data, chunk_size);
        benchmark::ClobberMemory();
    }
    set_items(state, n);
}
BENCHMARK(BM_BatchPool_ChunkSize_Cheap)->Arg(0)->RangeMultiplier(8)->Range(64, 1 << 20)->UseRealTime();

static void BM_BatchPool_ChunkSize_Heavy(benchmark::State &state) {
    crayon::BatchPool pool(resolve_threads(state, 0));
    const auto chunk_size = static_cast<std::size_t>(state.range(0));
    const std::size_t n = 1 << 16;
    auto items = even_items(n);

    for (auto _ : state) {
        pool.parallel_for_each(run_item, items, chunk_size);
        benchmark::ClobberMemory();
    }
    set_items(state, n);
}
BENCHMARK(BM_BatchPool_ChunkSize_Heavy)->Arg(0)->RangeMultiplier(4)->Range(1, 1 << 16)->UseRealTime();

static void BM_BatchPool_ChunkSize_Uneven(benchmark::State &state) {
    crayon::BatchPool pool(resolve_threads(state, 0));
    const auto chunk_size = static_cast<std::size_t>(state.range(0));
    const std::size_t n = 1 << 16;
    auto items = uneven_items(n);

    for (auto _ : state) {
        pool.parallel_for_each(run_item, items, chunk_size);
        benchmark::ClobberMemory();
    }
    set_items(state, n);
}
BENCHMARK(BM_BatchPool_ChunkSize_Uneven)->Arg(0)->RangeMultiplier(4)->Range(1, 1 << 16)->UseRealTime();

/*
-------------------------------------------------
* Shared versus separate executors
-------------------------------------------------
*/

// Two benchmark threads each run heavy jobs on their own BatchPool at the
// same time. Argument: how the pools get their workers.
//   0: both pools share one executor with the default thread count.
//   1: each pool has its own executor with the default thread count, so
//      there are twice as many workers as cores (oversubscribed).
//   2: each pool has its own executor with half the default thread count,
//      so the total matches mode 0.

namespace {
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
} // namespace

static void BM_BatchPool_TwoCallers(benchmark::State &state) {
    // The library makes its threads wait for each other at the start and end
    // of the timed loop, so only thread 0 touches `pools` outside of it.
    static std::vector<std::unique_ptr<crayon::BatchPool>> pools;
    const auto mode = static_cast<ExecutorMode>(state.range(0));
    const unsigned int full = crayon::detail::default_threads();

    if (state.thread_index() == 0) {
        pools.clear();
        if (mode == ExecutorMode::Shared) {
            pools.push_back(std::make_unique<crayon::BatchPool>(full));
            pools.push_back(std::make_unique<crayon::BatchPool>(pools[0]->executor()));
        } else {
            const unsigned int each = mode == ExecutorMode::SeparateFull ? full : std::max(1u, full / 2);
            pools.push_back(std::make_unique<crayon::BatchPool>(each));
            pools.push_back(std::make_unique<crayon::BatchPool>(each));
        }
        state.SetLabel(mode_name(mode));
    }

    const std::size_t n = 1 << 15;
    auto items = even_items(n);

    for (auto _ : state) {
        pools[static_cast<std::size_t>(state.thread_index())]->parallel_for_each(run_item, items);
        benchmark::ClobberMemory();
    }
    set_items(state, n);

    if (state.thread_index() == 0) {
        pools.clear();
    }
}
BENCHMARK(BM_BatchPool_TwoCallers)->DenseRange(0, 2)->Threads(2)->UseRealTime();

/*
-------------------------------------------------
* parallel_transform
-------------------------------------------------
*/

// Compares parallel_transform with parallel_for_each writing into a vector
// made beforehand, and with a serial std::ranges::transform. The difference
// between the first two is the cost of the raw buffer and the move-out pass.
// `int` results are cheap to move; `std::string` results (long enough to be
// heap allocated) are not.

namespace {
    constexpr std::size_t transform_n = 1 << 18;

    // These are lambdas rather than functions on purpose. Passing a function
    // by name makes `fn` a function reference, so every element goes through
    // an indirect call. A lambda has its own type, so the call can be inlined,
    // which keeps the comparisons with ForEachInto fair.
    inline constexpr auto to_int = [](std::uint64_t i) { return burn(i, 4); };

    inline constexpr auto to_string = [](std::uint64_t i) {
        return std::string(32, static_cast<char>('a' + i % 26));
    };

    std::vector<std::uint64_t> transform_input() {
        std::vector<std::uint64_t> input(transform_n);
        std::iota(input.begin(), input.end(), std::uint64_t{0});
        return input;
    }
} // namespace

static void BM_Serial_Transform_Int(benchmark::State &state) {
    const auto input = transform_input();
    std::vector<std::uint64_t> out(transform_n);

    for (auto _ : state) {
        std::ranges::transform(input, out.begin(), to_int);
        benchmark::ClobberMemory();
    }
    set_items(state, transform_n);
}
BENCHMARK(BM_Serial_Transform_Int)->UseRealTime();

static void BM_BatchPool_Transform_Int(benchmark::State &state) {
    crayon::BatchPool pool(resolve_threads(state, 0));
    const auto input = transform_input();

    for (auto _ : state) {
        auto out = pool.parallel_transform(to_int, input);
        benchmark::DoNotOptimize(out.data());
    }
    set_items(state, transform_n);
}
BENCHMARK(BM_BatchPool_Transform_Int)->UseRealTime();

static void BM_BatchPool_ForEachInto_Int(benchmark::State &state) {
    crayon::BatchPool pool(resolve_threads(state, 0));
    const auto input = transform_input();

    for (auto _ : state) {
        std::vector<std::uint64_t> out(transform_n);
        pool.parallel_for_each([&out](std::uint64_t i) { out[i] = to_int(i); }, input);
        benchmark::DoNotOptimize(out.data());
    }
    set_items(state, transform_n);
}
BENCHMARK(BM_BatchPool_ForEachInto_Int)->UseRealTime();

static void BM_Serial_Transform_String(benchmark::State &state) {
    const auto input = transform_input();

    for (auto _ : state) {
        std::vector<std::string> out(transform_n);
        std::ranges::transform(input, out.begin(), to_string);
        benchmark::DoNotOptimize(out.data());
    }
    set_items(state, transform_n);
}
BENCHMARK(BM_Serial_Transform_String)->UseRealTime();

static void BM_BatchPool_Transform_String(benchmark::State &state) {
    crayon::BatchPool pool(resolve_threads(state, 0));
    const auto input = transform_input();

    for (auto _ : state) {
        auto out = pool.parallel_transform(to_string, input);
        benchmark::DoNotOptimize(out.data());
    }
    set_items(state, transform_n);
}
BENCHMARK(BM_BatchPool_Transform_String)->UseRealTime();

static void BM_BatchPool_ForEachInto_String(benchmark::State &state) {
    crayon::BatchPool pool(resolve_threads(state, 0));
    const auto input = transform_input();

    for (auto _ : state) {
        std::vector<std::string> out(transform_n);
        pool.parallel_for_each([&out](std::uint64_t i) { out[i] = to_string(i); }, input);
        benchmark::DoNotOptimize(out.data());
    }
    set_items(state, transform_n);
}
BENCHMARK(BM_BatchPool_ForEachInto_String)->UseRealTime();

/*
-------------------------------------------------
* Construction and destruction
-------------------------------------------------
*/

// Starting and joining the worker threads. Kept out of every benchmark
// above, so measured here on its own. Argument: thread count (0 = default).
static void BM_BatchPool_Construct(benchmark::State &state) {
    const unsigned int threads = resolve_threads(state, state.range(0));

    for (auto _ : state) {
        crayon::BatchPool pool(threads);
        benchmark::DoNotOptimize(pool);
    }
}
BENCHMARK(BM_BatchPool_Construct)->Arg(1)->Arg(2)->Arg(4)->Arg(8)->Arg(0)->UseRealTime();

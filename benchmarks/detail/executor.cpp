#include <crayon/detail/executor.hpp>
#include <crayon/detail/task.hpp>

#include <benchmark/benchmark.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

using crayon::detail::Executor;
using crayon::detail::Task;

namespace {
    using Clock = std::chrono::steady_clock;

    constexpr unsigned int n_workers = 4;

    /// The number of tasks posted per iteration by the benchmarks that post
    /// from a single thread. It never changes, so all of them can be compared.
    constexpr std::size_t n_tasks = 4096;

    /// Fixed because the untimed setup takes far longer than some of the
    /// posting, so letting the library choose makes the run take minutes.
    constexpr int n_iterations = 2000;

    /// Fills `tasks` with `n_tasks` new tasks that do nothing, so that the
    /// benchmarks measure the executor rather than the tasks.
    void refill(std::vector<Task> &tasks) {
        tasks.clear();
        for (std::size_t i = 0; i < n_tasks; ++i) {
            tasks.emplace_back([] {});
        }
    }

    /// Posts every task with its own call to `post`.
    void post_each(Executor &executor, std::span<Task> tasks) {
        for (auto &task : tasks) {
            executor.post(std::move(task));
        }
    }

    /// Posts every task with calls to `post_batch` of up to `batch_size`.
    void post_in_batches(Executor &executor, std::span<Task> tasks,
                         std::size_t batch_size) {
        for (std::size_t i = 0; i < tasks.size(); i += batch_size) {
            executor.post_batch(
                tasks.subspan(i, std::min(batch_size, tasks.size() - i)));
        }
    }

    /// Runs `post_all(executor, tasks)` on a new executor every iteration.
    /// Times only that call, or if `until_finished` is true, also the
    /// destructor, which returns once every task has run.
    ///
    /// The time is measured by hand (so needs `UseManualTime`), because
    /// making the tasks and starting the threads should not be counted.
    template <typename PostAll>
    void time_posting(benchmark::State &state, bool until_finished,
                      PostAll post_all) {
        std::vector<Task> tasks;
        tasks.reserve(n_tasks);

        for (auto _ : state) {
            refill(tasks);
            std::optional<Executor> executor;
            executor.emplace(n_workers);

            const auto start = Clock::now();
            post_all(*executor, tasks);
            if (until_finished) {
                executor.reset();
            }
            const auto end = Clock::now();

            state.SetIterationTime(
                std::chrono::duration<double>(end - start).count());
        }
        state.SetItemsProcessed(state.iterations() *
                                static_cast<std::int64_t>(n_tasks));
    }
} // namespace

/*
-------------------------------------------------
* Cost to the caller: how long until the posting calls return
-------------------------------------------------
*/

// Posts the tasks one at a time.
static void BM_Executor_Post(benchmark::State &state) {
    time_posting(state, false, [](Executor &executor, std::span<Task> tasks) {
        post_each(executor, tasks);
    });
}
BENCHMARK(BM_Executor_Post)
    ->Iterations(n_iterations)
    ->UseManualTime();

// Posts the same tasks in batches, where the argument is the batch size.
// Compare items_per_second with BM_Executor_Post to see how large a batch
// has to be before `post_batch` is worth it.
static void BM_Executor_PostBatch(benchmark::State &state) {
    const auto batch_size = static_cast<std::size_t>(state.range(0));
    time_posting(state, false,
                 [batch_size](Executor &executor, std::span<Task> tasks) {
                     post_in_batches(executor, tasks, batch_size);
                 });
}
BENCHMARK(BM_Executor_PostBatch)
    ->RangeMultiplier(8)
    ->Range(1, n_tasks)
    ->Iterations(n_iterations)
    ->UseManualTime();

/*
-------------------------------------------------
* Throughput: how long until every task has run
-------------------------------------------------
*/

// These include joining the threads, which adds the same small cost to each.
// They only mean something once the workers run the tasks they are given.

static void BM_Executor_PostUntilFinished(benchmark::State &state) {
    time_posting(state, true, [](Executor &executor, std::span<Task> tasks) {
        post_each(executor, tasks);
    });
}
BENCHMARK(BM_Executor_PostUntilFinished)
    ->Iterations(n_iterations)
    ->UseManualTime();

static void BM_Executor_PostBatchUntilFinished(benchmark::State &state) {
    time_posting(state, true, [](Executor &executor, std::span<Task> tasks) {
        executor.post_batch(tasks);
    });
}
BENCHMARK(BM_Executor_PostBatchUntilFinished)
    ->Iterations(n_iterations)
    ->UseManualTime();

/*
-------------------------------------------------
* Contention: several threads posting to one executor
-------------------------------------------------
*/

// Each benchmark thread posts to the same executor, so they compete for the
// round-robin index and the deques. Making each Task is included in the time;
// BM_TaskConstruction measures that on its own.
//
// The number of iterations is fixed to limit how many tasks can queue up if
// they are posted faster than the workers run them.
static void BM_Executor_ContendedPost(benchmark::State &state) {
    static std::unique_ptr<Executor> executor;

    // The library makes all threads wait for each other at the start and end
    // of the timed loop, so only thread 0 uses `executor` outside of it.
    if (state.thread_index() == 0) {
        executor = std::make_unique<Executor>(n_workers);
    }
    for (auto _ : state) {
        executor->post([] {});
    }
    if (state.thread_index() == 0) {
        executor.reset();
    }
    state.SetItemsProcessed(state.iterations());
}
BENCHMARK(BM_Executor_ContendedPost)
    ->ThreadRange(1, 8)
    ->Iterations(200'000)
    ->UseRealTime();

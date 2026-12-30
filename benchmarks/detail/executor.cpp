#include <crayon/detail/constants.hpp>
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
#include <string>
#include <thread>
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
    void post_in_batches(Executor &executor, std::span<Task> tasks, std::size_t batch_size) {
        for (std::size_t i = 0; i < tasks.size(); i += batch_size) {
            executor.post_batch(tasks.subspan(i, std::min(batch_size, tasks.size() - i)));
        }
    }

    /// Runs `post_all(executor, tasks)` on a new executor every iteration.
    /// Times only that call, or if `until_finished` is true, also the
    /// destructor, which returns once every task has run.
    ///
    /// The time is measured by hand (so needs `UseManualTime`), because
    /// making the tasks and starting the threads should not be counted.
    template <typename PostAll> void time_posting(benchmark::State &state, bool until_finished, PostAll post_all) {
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

            state.SetIterationTime(std::chrono::duration<double>(end - start).count());
        }
        state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(n_tasks));
    }
} // namespace

/*
-------------------------------------------------
* Cost to the caller: how long until the posting calls return
-------------------------------------------------
*/

// Posts the tasks one at a time.
static void BM_Executor_Post(benchmark::State &state) {
    time_posting(state, false, [](Executor &executor, std::span<Task> tasks) { post_each(executor, tasks); });
}
BENCHMARK(BM_Executor_Post)->Iterations(n_iterations)->UseManualTime();

// Posts the same tasks in batches, where the argument is the batch size.
// Compare items_per_second with BM_Executor_Post to see how large a batch
// has to be before `post_batch` is worth it.
static void BM_Executor_PostBatch(benchmark::State &state) {
    const auto batch_size = static_cast<std::size_t>(state.range(0));
    time_posting(state, false, [batch_size](Executor &executor, std::span<Task> tasks) {
        post_in_batches(executor, tasks, batch_size);
    });
}
BENCHMARK(BM_Executor_PostBatch)->RangeMultiplier(8)->Range(1, n_tasks)->Iterations(n_iterations)->UseManualTime();

/*
-------------------------------------------------
* Throughput: how long until every task has run
-------------------------------------------------
*/

// These include joining the threads, which adds the same small cost to each.
// They only mean something once the workers run the tasks they are given.

static void BM_Executor_PostUntilFinished(benchmark::State &state) {
    time_posting(state, true, [](Executor &executor, std::span<Task> tasks) { post_each(executor, tasks); });
}
BENCHMARK(BM_Executor_PostUntilFinished)->Iterations(n_iterations)->UseManualTime();

static void BM_Executor_PostBatchUntilFinished(benchmark::State &state) {
    time_posting(state, true, [](Executor &executor, std::span<Task> tasks) { executor.post_batch(tasks); });
}
BENCHMARK(BM_Executor_PostBatchUntilFinished)->Iterations(n_iterations)->UseManualTime();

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
BENCHMARK(BM_Executor_ContendedPost)->ThreadRange(1, 8)->Iterations(200'000)->UseRealTime();

/*
-------------------------------------------------
* Helpers for the benchmarks below
-------------------------------------------------
*/

// Unlike the benchmarks above, these reuse one executor and finish each
// iteration with `wait_idle`, so starting and joining threads isn't counted.

namespace {
    /// Keeps the calling thread busy for `duration`. It spins rather than
    /// sleeps, so that each task really occupies a core, as real work would.
    void spin_for(std::chrono::nanoseconds duration) {
        const auto end = Clock::now() + duration;
        while (Clock::now() < end) {
            // Spin.
        }
    }

    /// Adds `count` tasks to `tasks` which each spin for `duration`, or do
    /// nothing if `duration` is zero.
    void add_spinning_tasks(std::vector<Task> &tasks, std::size_t count, std::chrono::nanoseconds duration) {
        for (std::size_t i = 0; i < count; ++i) {
            if (duration == std::chrono::nanoseconds::zero()) {
                tasks.emplace_back([] {});
            } else {
                tasks.emplace_back([duration] { spin_for(duration); });
            }
        }
    }

    /// Turns a benchmark's thread-count argument into a number of threads,
    /// where 0 stands for the default constructor. Labels the run when it is
    /// the default, so the output shows how many threads that picked.
    unsigned int resolve_threads(benchmark::State &state, std::int64_t arg) {
        if (arg == 0) {
            const unsigned int n = crayon::detail::default_threads();
            state.SetLabel("default (" + std::to_string(n) + " threads)");
            return n;
        }
        return static_cast<unsigned int>(arg);
    }

    /// Makes an executor for a thread-count argument, calling the default
    /// constructor itself when the argument is 0.
    std::unique_ptr<Executor> make_executor(benchmark::State &state, std::int64_t arg) {
        const unsigned int n = resolve_threads(state, arg);
        return arg == 0 ? std::make_unique<Executor>() : std::make_unique<Executor>(n);
    }

    /// Registers thread counts 1, 2, 4, ... up to twice the default, then 0
    /// for the default constructor. Going past the default shows what
    /// oversubscribing the cores costs.
    void thread_counts(benchmark::Benchmark *b) {
        const auto max = 2 * static_cast<std::int64_t>(crayon::detail::default_threads());
        for (std::int64_t n = 1; n <= max; n *= 2) {
            b->Arg(n);
        }
        b->Arg(0);
    }

    /// Every iteration, refills `tasks` with `make_tasks`, which isn't timed,
    /// then times posting them as one batch and waiting until all have run.
    /// Needs `UseManualTime`.
    template <typename MakeTasks>
    void time_batch_until_idle(benchmark::State &state, Executor &executor, MakeTasks make_tasks) {
        std::vector<Task> tasks;
        std::int64_t n_run = 0;

        for (auto _ : state) {
            tasks.clear();
            make_tasks(tasks);
            n_run += static_cast<std::int64_t>(tasks.size());

            const auto start = Clock::now();
            executor.post_batch(tasks);
            executor.wait_idle();
            const auto end = Clock::now();

            state.SetIterationTime(std::chrono::duration<double>(end - start).count());
        }
        state.SetItemsProcessed(n_run);
    }

    /// The work used by the thread-count benchmarks and their baselines:
    /// about 10 ms on one core, split into many short tasks.
    constexpr std::size_t n_scaling_tasks = 1024;
    constexpr std::chrono::microseconds scaling_task_work{10};
} // namespace

/*
-------------------------------------------------
* Task size: the executor's own cost against the work it runs
-------------------------------------------------
*/

// The argument is how long each task spins for, in nanoseconds. With empty
// tasks, this measures the executor's overhead per task. As tasks get longer,
// that overhead should vanish, and items_per_second should approach
// n_workers / task length.
static void BM_Executor_TaskSize(benchmark::State &state) {
    const std::chrono::nanoseconds work{state.range(0)};
    // Fewer of the longest tasks, so that an iteration stays short.
    const std::size_t count = work >= std::chrono::microseconds{100} ? 256 : n_tasks;
    Executor executor(n_workers);

    time_batch_until_idle(state, executor,
                          [&](std::vector<Task> &tasks) { add_spinning_tasks(tasks, count, work); });
}
BENCHMARK(BM_Executor_TaskSize)->ArgName("task_ns")->Arg(0)->Arg(1'000)->Arg(100'000)->UseManualTime();

/*
-------------------------------------------------
* Scaling: the same work on different numbers of threads
-------------------------------------------------
*/

// The argument is the number of worker threads, where 0 is the default
// constructor (`hardware_concurrency`). The time should fall until the
// thread count reaches the number of cores, then flatten or rise, and the
// default should be at or near the fastest.
static void BM_Executor_ThreadCount(benchmark::State &state) {
    const auto executor = make_executor(state, state.range(0));

    time_batch_until_idle(state, *executor, [](std::vector<Task> &tasks) {
        add_spinning_tasks(tasks, n_scaling_tasks, scaling_task_work);
    });
}
BENCHMARK(BM_Executor_ThreadCount)->ArgName("threads")->Apply(thread_counts)->UseManualTime();

/*
-------------------------------------------------
* Baselines: the same work without the executor
-------------------------------------------------
*/

// Runs BM_Executor_ThreadCount's work on the calling thread. Dividing this
// by the executor's time gives its speedup, which can't exceed the core count.
static void BM_Baseline_Serial(benchmark::State &state) {
    for (auto _ : state) {
        for (std::size_t i = 0; i < n_scaling_tasks; ++i) {
            spin_for(scaling_task_work);
        }
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(n_scaling_tasks));
}
BENCHMARK(BM_Baseline_Serial)->UseRealTime();

// Starts new std::threads every iteration, gives each an equal contiguous
// share of the same work, then joins them. This is the naive approach a pool
// replaces, so compare it with BM_Executor_ThreadCount at the same argument.
static void BM_Baseline_ThreadPerChunk(benchmark::State &state) {
    const std::size_t n = resolve_threads(state, state.range(0));

    for (auto _ : state) {
        std::vector<std::thread> threads;
        threads.reserve(n);
        for (std::size_t t = 0; t < n; ++t) {
            threads.emplace_back([t, n] {
                for (std::size_t i = t * n_scaling_tasks / n; i < (t + 1) * n_scaling_tasks / n; ++i) {
                    spin_for(scaling_task_work);
                }
            });
        }
        for (auto &thread : threads) {
            thread.join();
        }
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(n_scaling_tasks));
}
BENCHMARK(BM_Baseline_ThreadPerChunk)->ArgName("threads")->Apply(thread_counts)->UseRealTime();

/*
-------------------------------------------------
* Uneven work: whether idle workers help the busy one
-------------------------------------------------
*/

// Both benchmarks run the same total work (about 10 ms on one core) on
// n_workers threads. `post_batch` hands each worker a contiguous chunk, so in
// the uneven one every slow task lands on worker 0's deque. Without stealing,
// it takes about as long as running the slow tasks on one thread. With
// stealing, it should be close to the even one. Keep the results as a
// baseline to compare later versions of stealing against.

namespace {
    constexpr std::size_t n_uneven_tasks = 1024;
    constexpr std::size_t n_slow_tasks = n_uneven_tasks / n_workers;
    constexpr std::chrono::nanoseconds slow_task_work{39'000};
    constexpr std::chrono::nanoseconds fast_task_work{390};

    /// Each task's share when the uneven benchmark's total work is spread equally.
    constexpr std::chrono::nanoseconds even_task_work =
        (slow_task_work * n_slow_tasks + fast_task_work * (n_uneven_tasks - n_slow_tasks)) / n_uneven_tasks;
} // namespace

static void BM_Executor_EvenWork(benchmark::State &state) {
    Executor executor(n_workers);

    time_batch_until_idle(state, executor, [](std::vector<Task> &tasks) {
        add_spinning_tasks(tasks, n_uneven_tasks, even_task_work);
    });
}
BENCHMARK(BM_Executor_EvenWork)->UseManualTime();

static void BM_Executor_UnevenWork(benchmark::State &state) {
    Executor executor(n_workers);

    time_batch_until_idle(state, executor, [](std::vector<Task> &tasks) {
        add_spinning_tasks(tasks, n_slow_tasks, slow_task_work);
        add_spinning_tasks(tasks, n_uneven_tasks - n_slow_tasks, fast_task_work);
    });
}
BENCHMARK(BM_Executor_UnevenWork)->UseManualTime();

/*
-------------------------------------------------
* Latency: one task from post to wait_idle returning
-------------------------------------------------
*/

// Times posting one empty task and waiting for it, which batches hide. With
// `asleep:0` the tasks come back to back, so the workers may still be awake.
// With `asleep:1` the workers are given time to fall asleep first, so this
// includes the cost of waking one through `work_cv`.
static void BM_Executor_RoundTrip(benchmark::State &state) {
    const bool let_workers_sleep = state.range(0) != 0;
    Executor executor(n_workers);

    for (auto _ : state) {
        if (let_workers_sleep) {
            std::this_thread::sleep_for(std::chrono::microseconds{200});
        }

        const auto start = Clock::now();
        executor.post([] {});
        executor.wait_idle();
        const auto end = Clock::now();

        state.SetIterationTime(std::chrono::duration<double>(end - start).count());
    }
    state.SetItemsProcessed(state.iterations());
}
// Fixed, because the untimed sleeps would otherwise make the run take minutes.
BENCHMARK(BM_Executor_RoundTrip)->ArgName("asleep")->Arg(0)->Arg(1)->Iterations(5000)->UseManualTime();

#include <crayon/detail/executor.hpp>
#include <crayon/detail/task.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <future>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <vector>

using crayon::detail::Executor;
using crayon::detail::Task;

// These tests only use the executor's public interface. Most of them post
// tasks, let the executor go out of scope, then check what ran, because the
// destructor promises to finish every task already posted.

namespace {
    /// How long to wait for a task before deciding that it will never run.
    constexpr std::chrono::seconds timeout{5};

    /// Counts how many times each task ran. Task `i` adds 1 to `runs[i]`.
    using RunCounts = std::vector<std::atomic<int>>;

    /// Makes `n` tasks which count their runs in `runs`, starting at `first`.
    std::vector<Task> counting_tasks(RunCounts &runs, std::size_t first, std::size_t n) {
        std::vector<Task> tasks;
        tasks.reserve(n);
        for (std::size_t i = first; i < first + n; ++i) {
            tasks.emplace_back([&runs, i] { ++runs[i]; });
        }
        return tasks;
    }

    /// Returns how many tasks did not run exactly once.
    int count_wrong(const RunCounts &runs) {
        int wrong = 0;
        for (const auto &count : runs) {
            if (count.load() != 1) {
                ++wrong;
            }
        }
        return wrong;
    }
} // namespace

/*
-------------------------------------------------
* Constructors
-------------------------------------------------
*/

// The constructor should throw when given 0 threads, but not when given a
// positive number. The default constructor should always pick a positive
// number.

TEST(Executor, ZeroThreadsThrows) {
    EXPECT_THROW({ crayon::detail::Executor(0); }, std::invalid_argument);
}

TEST(Executor, PositiveThreadsDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::detail::Executor(4); });
}

TEST(Executor, DefaultConstructorDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::detail::Executor(); });
}

/*
-------------------------------------------------
* post
-------------------------------------------------
*/

TEST(Executor, PostRunsEveryTaskExactlyOnce) {
    RunCounts runs(100);
    {
        Executor executor(4);
        for (std::size_t i = 0; i < runs.size(); ++i) {
            executor.post([&runs, i] { ++runs[i]; });
        }
    }

    EXPECT_EQ(count_wrong(runs), 0) << "tasks that did not run exactly once";
}

TEST(Executor, PostRunsTheTaskOnAnotherThread) {
    std::thread::id task_thread;
    {
        Executor executor(1);
        executor.post([&task_thread] { task_thread = std::this_thread::get_id(); });
    }

    EXPECT_NE(task_thread, std::thread::id{}) << "the task never ran";
    EXPECT_NE(task_thread, std::this_thread::get_id());
}

// The first task can't finish until the test releases it, so this only
// passes if `post` returns without waiting.
TEST(Executor, PostDoesNotWaitForTheTask) {
    std::promise<void> release;
    std::atomic<bool> released_in_time{false};
    {
        Executor executor(1);
        executor.post([&, released = release.get_future()] {
            released_in_time = released.wait_for(timeout) == std::future_status::ready;
        });
        release.set_value();
    }

    EXPECT_TRUE(released_in_time);
}

TEST(Executor, TaskCanPostAnotherTask) {
    std::promise<void> inner_ran;
    std::future<void> done = inner_ran.get_future();
    Executor executor(2);

    executor.post([&] { executor.post([&] { inner_ran.set_value(); }); });

    EXPECT_EQ(done.wait_for(timeout), std::future_status::ready);
}

// Gives the workers time to run out of work and fall asleep between posts,
// so a worker that isn't woken up makes this fail.
TEST(Executor, PostWakesIdleWorkers) {
    constexpr int n_rounds = 20;
    std::vector<std::promise<void>> ran(n_rounds);
    Executor executor(4);

    for (int i = 0; i < n_rounds; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        std::future<void> done = ran[i].get_future();
        executor.post([&ran, i] { ran[i].set_value(); });

        ASSERT_EQ(done.wait_for(timeout), std::future_status::ready)
            << "the task posted in round " << i << " never ran";
    }
}

/*
-------------------------------------------------
* post_batch
-------------------------------------------------
*/

// Covers an empty batch, fewer tasks than threads, an exact multiple of the
// number of threads, and batches with some tasks left over.
TEST(Executor, PostBatchRunsEveryTaskExactlyOnce) {
    for (unsigned int n_threads : {1u, 3u, 4u}) {
        for (std::size_t n_tasks : {0u, 1u, 3u, 4u, 8u, 10u, 1001u}) {
            SCOPED_TRACE(testing::Message() << n_tasks << " tasks on " << n_threads << " threads");
            RunCounts runs(n_tasks);
            {
                Executor executor(n_threads);
                std::vector<Task> tasks = counting_tasks(runs, 0, n_tasks);
                executor.post_batch(tasks);
            }

            EXPECT_EQ(count_wrong(runs), 0) << "tasks that did not run exactly once";
        }
    }
}

TEST(Executor, PostBatchMovesTasksOutOfTheInput) {
    RunCounts runs(10);
    Executor executor(4);
    std::vector<Task> tasks = counting_tasks(runs, 0, runs.size());

    executor.post_batch(tasks);

    ASSERT_EQ(tasks.size(), runs.size());
    for (const auto &task : tasks) {
        EXPECT_FALSE(task);
    }
}

TEST(Executor, PostBatchWakesIdleWorkers) {
    constexpr std::size_t n_tasks = 6;
    std::vector<std::promise<void>> ran(n_tasks);
    Executor executor(4);
    std::vector<Task> tasks;
    for (auto &promise : ran) {
        tasks.emplace_back([&promise] { promise.set_value(); });
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    executor.post_batch(tasks);

    for (auto &promise : ran) {
        ASSERT_EQ(promise.get_future().wait_for(timeout), std::future_status::ready);
    }
}

/*
-------------------------------------------------
* Destructor
-------------------------------------------------
*/

// The single worker is kept busy, so most tasks are still queued when the
// destructor starts.
TEST(Executor, DestructorFinishesQueuedTasks) {
    RunCounts runs(50);
    {
        Executor executor(1);
        executor.post([] { std::this_thread::sleep_for(std::chrono::milliseconds(50)); });
        std::vector<Task> tasks = counting_tasks(runs, 0, runs.size());
        executor.post_batch(tasks);
    }

    EXPECT_EQ(count_wrong(runs), 0) << "tasks that did not run exactly once";
}

/*
-------------------------------------------------
* Concurrency
-------------------------------------------------
*/

// Several threads mix `post` and `post_batch` on the same executor. No task
// may be lost or run twice.
TEST(Executor, ConcurrentPostersRunEveryTaskExactlyOnce) {
    constexpr std::size_t n_posters = 4;
    constexpr std::size_t n_rounds = 500;
    constexpr std::size_t batch_size = 10;
    // Each round posts one batch and one single task.
    constexpr std::size_t per_round = batch_size + 1;

    RunCounts runs(n_posters * n_rounds * per_round);
    {
        Executor executor(3);
        std::vector<std::thread> posters;
        for (std::size_t p = 0; p < n_posters; ++p) {
            posters.emplace_back([&, p] {
                for (std::size_t round = 0; round < n_rounds; ++round) {
                    std::size_t first = (p * n_rounds + round) * per_round;
                    std::vector<Task> tasks = counting_tasks(runs, first, batch_size);
                    executor.post_batch(tasks);

                    std::size_t last = first + batch_size;
                    executor.post([&runs, last] { ++runs[last]; });
                }
            });
        }
        for (auto &poster : posters) {
            poster.join();
        }
    }

    EXPECT_EQ(count_wrong(runs), 0) << "tasks that did not run exactly once";
}

/*
-------------------------------------------------
* wait_idle
-------------------------------------------------
*/

// Most of these hold a task back on a gate, so they can check that
// `wait_idle` is still waiting while work is left, then returns once it's done.

namespace {
    /// Holds tasks back until the test opens it. A task gives up after twice
    /// `timeout`, so a failing test can't hang on a gate that never opens.
    /// It's twice so that the test's own waits, of `timeout`, always run out
    /// first. Otherwise the gate could give up just before them, and a
    /// broken executor could pass.
    class Gate {
    private:
        std::promise<void> opened;
        std::shared_future<void> open_future = opened.get_future().share();

    public:
        void open() { opened.set_value(); }
        void wait() const { static_cast<void>(open_future.wait_for(2 * timeout)); }
    };

    /// How long `wait_idle` must keep waiting, while work is left, to count
    /// as correctly still waiting.
    constexpr std::chrono::milliseconds still_waiting{50};

    /// Calls `executor.wait_idle()` on another thread, so that the test can
    /// check whether it has returned yet. The future must be destroyed
    /// before `executor`.
    std::future<void> wait_idle_async(Executor &executor) {
        return std::async(std::launch::async, [&executor] { executor.wait_idle(); });
    }

    /// Returns whether `f` becomes ready within `limit`.
    template <typename Rep, typename Period>
    bool ready_within(const std::future<void> &f, std::chrono::duration<Rep, Period> limit) {
        return f.wait_for(limit) == std::future_status::ready;
    }
} // namespace

TEST(Executor, WaitIdleReturnsAtOnceWhenNothingWasPosted) {
    Executor executor(2);
    const std::future<void> waited = wait_idle_async(executor);

    EXPECT_TRUE(ready_within(waited, timeout));
}

TEST(Executor, WaitIdleWaitsUntilEveryTaskHasRun) {
    Gate gate;
    RunCounts runs(100);
    Executor executor(4);

    executor.post([&gate] { gate.wait(); });
    std::vector<Task> tasks = counting_tasks(runs, 0, runs.size());
    executor.post_batch(tasks);

    const std::future<void> waited = wait_idle_async(executor);
    EXPECT_FALSE(ready_within(waited, still_waiting)) << "wait_idle returned whilst a task was still running";

    gate.open();
    ASSERT_TRUE(ready_within(waited, timeout)) << "wait_idle never returned";
    EXPECT_EQ(count_wrong(runs), 0) << "tasks that had not run exactly once when wait_idle returned";
}

// Each round posts more work after the last `wait_idle` returned, so this
// fails if the executor can't go from idle back to busy.
TEST(Executor, WaitIdleCanBeCalledRepeatedly) {
    constexpr std::size_t n_rounds = 50;
    constexpr std::size_t per_round = 20;
    RunCounts runs(n_rounds * per_round);
    Executor executor(3);

    for (std::size_t round = 0; round < n_rounds; ++round) {
        std::vector<Task> tasks = counting_tasks(runs, round * per_round, per_round);
        executor.post_batch(tasks);
        executor.wait_idle();

        for (std::size_t i = 0; i < (round + 1) * per_round; ++i) {
            ASSERT_EQ(runs[i].load(), 1) << "task " << i << " after the wait_idle in round " << round;
        }
    }
}

TEST(Executor, WaitIdleWorksFromSeveralThreadsAtOnce) {
    Gate gate;
    Executor executor(2);
    executor.post([&gate] { gate.wait(); });

    std::vector<std::future<void>> waiters;
    for (int i = 0; i < 4; ++i) {
        waiters.push_back(wait_idle_async(executor));
    }

    EXPECT_FALSE(ready_within(waiters[0], still_waiting)) << "wait_idle returned whilst a task was still running";
    for (const auto &waiter : waiters) {
        EXPECT_FALSE(ready_within(waiter, std::chrono::milliseconds{0}));
    }

    gate.open();
    for (const auto &waiter : waiters) {
        EXPECT_TRUE(ready_within(waiter, timeout)) << "a wait_idle never returned";
    }
}

// The child is posted before the parent finishes, so the count of remaining
// tasks never reaches 0 in between, and `wait_idle` must wait for both.
TEST(Executor, WaitIdleWaitsForTasksPostedByTasks) {
    std::atomic<bool> child_ran{false};
    Executor executor(2);

    executor.post([&] {
        executor.post([&child_ran] {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
            child_ran = true;
        });
    });
    executor.wait_idle();

    EXPECT_TRUE(child_ran) << "wait_idle returned before the task posted by a task had run";
}

/*
-------------------------------------------------
* Stealing
-------------------------------------------------
*/

// One worker is stuck on a gated task. `post` hands out tasks round-robin, so
// some of the quick tasks land in the stuck worker's deque, and they can only
// run if the other worker steals them. The quick tasks are posted only once
// the gated task has started, because a worker pops from the back of its
// deque, so would otherwise run them before the gated task.
TEST(Executor, IdleWorkersStealFromABlockedWorker) {
    constexpr int n_quick = 20;
    Gate gate;
    std::promise<void> gated_started;
    std::atomic<int> n_ran{0};
    std::promise<void> all_ran;
    Executor executor(2);

    executor.post([&] {
        gated_started.set_value();
        gate.wait();
    });
    if (gated_started.get_future().wait_for(timeout) != std::future_status::ready) {
        gate.open();
        FAIL() << "the gated task never started";
    }

    for (int i = 0; i < n_quick; ++i) {
        executor.post([&] {
            if (++n_ran == n_quick) {
                all_ran.set_value();
            }
        });
    }

    const bool finished = all_ran.get_future().wait_for(timeout) == std::future_status::ready;
    gate.open();
    EXPECT_TRUE(finished) << "only " << n_ran.load() << " of " << n_quick
                          << " quick tasks ran whilst one worker was blocked";
}

// `post_batch` gives each worker a contiguous chunk, so every slow task starts
// in the first worker's deque. Without stealing, they would all run on one
// thread.
TEST(Executor, StealingSpreadsSlowTasksOverSeveralThreads) {
    constexpr unsigned int n_threads = 4;
    constexpr std::size_t n_slow = 16;
    std::mutex ids_mutex;
    std::set<std::thread::id> slow_task_threads;

    std::vector<Task> tasks;
    for (std::size_t i = 0; i < n_slow; ++i) {
        tasks.emplace_back([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            std::lock_guard<std::mutex> lock(ids_mutex);
            slow_task_threads.insert(std::this_thread::get_id());
        });
    }
    for (std::size_t i = 0; i < n_slow * (n_threads - 1); ++i) {
        tasks.emplace_back([] {});
    }

    {
        Executor executor(n_threads);
        executor.post_batch(tasks);
    }

    EXPECT_GT(slow_task_threads.size(), 1u) << "every slow task ran on the same thread";
}

/*
-------------------------------------------------
* Shutdown races
-------------------------------------------------
*/

// Races in shutdown only show up on some runs, so these repeat a short life
// many times. A hang here usually means a lost wake-up in the destructor.

namespace {
    constexpr int n_lives = 200;
} // namespace

// Passes if it neither hangs nor crashes. Some workers may not have started
// waiting yet when the destructor runs.
TEST(Executor, CreateAndDestroyRepeatedly) {
    for (int life = 0; life < n_lives; ++life) {
        Executor executor(4);
    }
}

TEST(Executor, DestroyRightAfterPosting) {
    for (int life = 0; life < n_lives; ++life) {
        RunCounts runs(32);
        {
            Executor executor(4);
            std::vector<Task> tasks = counting_tasks(runs, 0, runs.size());
            executor.post_batch(tasks);
        }
        ASSERT_EQ(count_wrong(runs), 0) << "tasks that did not run exactly once, in life " << life;
    }
}

TEST(Executor, DestroyWhileWorkersAreMidTask) {
    for (int life = 0; life < n_lives / 4; ++life) {
        RunCounts runs(8);
        {
            Executor executor(4);
            for (std::size_t i = 0; i < runs.size(); ++i) {
                executor.post([&runs, i] {
                    std::this_thread::sleep_for(std::chrono::microseconds(200));
                    ++runs[i];
                });
            }
        }
        ASSERT_EQ(count_wrong(runs), 0) << "tasks that did not run exactly once, in life " << life;
    }
}

// Gives every worker time to fall asleep, so the destructor must wake them
// all for them to exit.
TEST(Executor, DestroyWhileWorkersAreAsleep) {
    for (int life = 0; life < n_lives / 4; ++life) {
        Executor executor(4);
        executor.post([] {});
        executor.wait_idle();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

/*
-------------------------------------------------
* Empty tasks
-------------------------------------------------
*/

TEST(ExecutorDeathTest, PostingAnEmptyTaskFails) {
#ifdef NDEBUG
    GTEST_SKIP() << "The emptiness check is an assert so compiled out by NDEBUG";
#else
    EXPECT_DEATH(
        {
            Executor executor(1);
            executor.post(Task{});
        },
        "must not be empty");
#endif
}

TEST(ExecutorDeathTest, PostingABatchWithAnEmptyTaskFails) {
#ifdef NDEBUG
    GTEST_SKIP() << "The emptiness check is an assert so compiled out by NDEBUG";
#else
    EXPECT_DEATH(
        {
            Executor executor(1);
            std::vector<Task> tasks(1);
            executor.post_batch(tasks);
        },
        "provided tasks is empty");
#endif
}

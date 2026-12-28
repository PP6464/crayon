#include <crayon/detail/executor.hpp>
#include <crayon/detail/task.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <future>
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
    std::vector<Task> counting_tasks(RunCounts &runs, std::size_t first,
                                     std::size_t n) {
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
        executor.post([&task_thread] {
            task_thread = std::this_thread::get_id();
        });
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
            released_in_time =
                released.wait_for(timeout) == std::future_status::ready;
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
            SCOPED_TRACE(testing::Message() << n_tasks << " tasks on "
                                            << n_threads << " threads");
            RunCounts runs(n_tasks);
            {
                Executor executor(n_threads);
                std::vector<Task> tasks = counting_tasks(runs, 0, n_tasks);
                executor.post_batch(tasks);
            }

            EXPECT_EQ(count_wrong(runs), 0)
                << "tasks that did not run exactly once";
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
        ASSERT_EQ(promise.get_future().wait_for(timeout),
                  std::future_status::ready);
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
        executor.post(
            [] { std::this_thread::sleep_for(std::chrono::milliseconds(50)); });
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
                    std::vector<Task> tasks =
                        counting_tasks(runs, first, batch_size);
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

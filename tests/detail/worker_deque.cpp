#include <crayon/crayon.hpp>
#include <crayon/detail/task.hpp>
#include <crayon/detail/worker_deque.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <optional>
#include <thread>
#include <vector>

using crayon::detail::Task;
using crayon::detail::WorkerDeque;

namespace {
    /// A task that appends `id` to `log` when called, so a test can tell
    /// which task came out of the deque.
    Task tagged(int id, std::vector<int> &log) {
        return Task([id, &log] { log.push_back(id); });
    }

    /// Runs the task if there is one, returning whether there was.
    bool run(std::optional<Task> task) {
        if (!task) {
            return false;
        }
        (*task)();
        return true;
    }
} // namespace

/*
-------------------------------------------------
* Empty deque
-------------------------------------------------
*/

TEST(WorkerDeque, PopFromEmptyReturnsNullopt) {
    WorkerDeque deque;
    EXPECT_EQ(deque.pop(), std::nullopt);
}

TEST(WorkerDeque, StealFromEmptyReturnsNullopt) {
    WorkerDeque deque;
    EXPECT_EQ(deque.steal(), std::nullopt);
}

TEST(WorkerDeque, EmptyDequeIsEmptyAndSizeZero) {
    WorkerDeque deque;
    EXPECT_TRUE(deque.empty());
    EXPECT_EQ(deque.size(), 0u);
}

/*
-------------------------------------------------
* Size and emptiness
-------------------------------------------------
*/

TEST(WorkerDeque, PushAddsASingleTask) {
    WorkerDeque deque;

    deque.push({});

    EXPECT_EQ(deque.size(), 1u);
    EXPECT_FALSE(deque.empty());
}

TEST(WorkerDeque, PushBatchAddsAsManyTasksAsInputLength) {
    constexpr std::size_t len = 5;
    WorkerDeque deque;
    std::vector<Task> tasks(len);

    deque.push_batch(tasks);

    EXPECT_EQ(deque.size(), len);
}

TEST(WorkerDeque, PushBatchOfNothingLeavesDequeEmpty) {
    WorkerDeque deque;
    std::vector<Task> tasks;

    deque.push_batch(tasks);

    EXPECT_TRUE(deque.empty());
}

TEST(WorkerDeque, PopAndStealEachRemoveOneTask) {
    WorkerDeque deque;
    deque.push({});
    deque.push({});
    deque.push({});

    ASSERT_NE(deque.pop(), std::nullopt);
    EXPECT_EQ(deque.size(), 2u);

    ASSERT_NE(deque.steal(), std::nullopt);
    EXPECT_EQ(deque.size(), 1u);
}

TEST(WorkerDeque, DrainedDequeIsEmptyAgain) {
    WorkerDeque deque;
    deque.push({});

    ASSERT_NE(deque.pop(), std::nullopt);

    EXPECT_TRUE(deque.empty());
    EXPECT_EQ(deque.pop(), std::nullopt);
    EXPECT_EQ(deque.steal(), std::nullopt);
}

/*
-------------------------------------------------
* Which end each operation uses
-------------------------------------------------
*/

TEST(WorkerDeque, PopTakesFromTheBack) {
    std::vector<int> log;
    WorkerDeque deque;
    for (int i = 0; i < 3; ++i) {
        deque.push(tagged(i, log));
    }

    while (run(deque.pop())) {
    }

    EXPECT_EQ(log, (std::vector<int>{2, 1, 0}));
}

TEST(WorkerDeque, StealTakesFromTheFront) {
    std::vector<int> log;
    WorkerDeque deque;
    for (int i = 0; i < 3; ++i) {
        deque.push(tagged(i, log));
    }

    while (run(deque.steal())) {
    }

    EXPECT_EQ(log, (std::vector<int>{0, 1, 2}));
}

TEST(WorkerDeque, PopAndStealWorkFromOppositeEnds) {
    std::vector<int> log;
    WorkerDeque deque;
    for (int i = 0; i < 4; ++i) {
        deque.push(tagged(i, log));
    }

    run(deque.steal());
    run(deque.pop());
    run(deque.steal());
    run(deque.pop());

    EXPECT_EQ(log, (std::vector<int>{0, 3, 1, 2}));
}

TEST(WorkerDeque, PushBatchKeepsInputOrder) {
    std::vector<int> log;
    WorkerDeque deque;
    std::vector<Task> tasks;
    for (int i = 0; i < 4; ++i) {
        tasks.push_back(tagged(i, log));
    }

    deque.push_batch(tasks);
    while (run(deque.steal())) {
    }

    EXPECT_EQ(log, (std::vector<int>{0, 1, 2, 3}));
}

TEST(WorkerDeque, PushBatchAppendsAfterExistingTasks) {
    std::vector<int> log;
    WorkerDeque deque;
    deque.push(tagged(0, log));
    std::vector<Task> tasks;
    tasks.push_back(tagged(1, log));
    tasks.push_back(tagged(2, log));

    deque.push_batch(tasks);
    deque.push(tagged(3, log));
    while (run(deque.steal())) {
    }

    EXPECT_EQ(log, (std::vector<int>{0, 1, 2, 3}));
}

/*
-------------------------------------------------
* Ownership
-------------------------------------------------
*/

TEST(WorkerDeque, PushBatchMovesTasksOutOfTheInput) {
    WorkerDeque deque;
    std::vector<Task> tasks;
    tasks.emplace_back([] {});
    tasks.emplace_back([] {});

    deque.push_batch(tasks);

    ASSERT_EQ(tasks.size(), 2u);
    for (const auto &t : tasks) {
        EXPECT_FALSE(t);
    }
}

TEST(WorkerDeque, ReturnedTaskIsTheOnePushed) {
    int calls = 0;
    WorkerDeque deque;
    deque.push([&calls] { ++calls; });

    std::optional<Task> task = deque.pop();

    ASSERT_TRUE(task.has_value());
    ASSERT_TRUE(*task);
    (*task)();
    EXPECT_EQ(calls, 1);
}

/*
-------------------------------------------------
* Concurrency
-------------------------------------------------
*/

// The owner pushes and pops at the back while thieves steal from the front.
// Every task must come out of the deque exactly once: none lost, none run
// twice.
TEST(WorkerDeque, ConcurrentOwnerAndThievesRunEveryTaskExactlyOnce) {
    constexpr int n_tasks = 100'000;
    constexpr int n_thieves = 4;

    WorkerDeque deque;
    std::vector<std::atomic<int>> runs(n_tasks);
    std::atomic<bool> owner_done{false};

    std::vector<std::thread> thieves;
    for (int t = 0; t < n_thieves; ++t) {
        thieves.emplace_back([&] {
            while (!owner_done.load(std::memory_order_acquire)) {
                run(deque.steal());
            }
            while (run(deque.steal())) {
            }
        });
    }

    for (int i = 0; i < n_tasks; ++i) {
        deque.push([&runs, i] { runs[i].fetch_add(1, std::memory_order_relaxed); });
        // Pop every other push, so the owner and thieves contend over a
        // deque that is sometimes nearly empty.
        if (i % 2 == 1) {
            run(deque.pop());
        }
    }
    while (run(deque.pop())) {
    }
    owner_done.store(true, std::memory_order_release);

    for (auto &thief : thieves) {
        thief.join();
    }

    EXPECT_TRUE(deque.empty());
    int wrong = 0;
    for (int i = 0; i < n_tasks; ++i) {
        if (runs[i].load() != 1) {
            ++wrong;
        }
    }
    EXPECT_EQ(wrong, 0) << "tasks that did not run exactly once";
}

// Thieves racing over a pre-filled deque must split it between them
// without losing or duplicating a task.
TEST(WorkerDeque, ConcurrentThievesDrainEveryTaskExactlyOnce) {
    constexpr int n_tasks = 100'000;
    constexpr int n_thieves = 8;

    WorkerDeque deque;
    std::vector<std::atomic<int>> runs(n_tasks);
    std::vector<Task> tasks;
    tasks.reserve(n_tasks);
    for (int i = 0; i < n_tasks; ++i) {
        tasks.emplace_back([&runs, i] { runs[i].fetch_add(1, std::memory_order_relaxed); });
    }
    deque.push_batch(tasks);

    std::vector<std::thread> thieves;
    for (int t = 0; t < n_thieves; ++t) {
        thieves.emplace_back([&] {
            while (run(deque.steal())) {
            }
        });
    }
    for (auto &thief : thieves) {
        thief.join();
    }

    EXPECT_TRUE(deque.empty());
    int wrong = 0;
    for (int i = 0; i < n_tasks; ++i) {
        if (runs[i].load() != 1) {
            ++wrong;
        }
    }
    EXPECT_EQ(wrong, 0) << "tasks that did not run exactly once";
}

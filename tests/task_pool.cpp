#include <crayon/task_pool.hpp>

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <functional>
#include <future>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

// These tests only use the task pool's public interface. Most of them submit
// tasks and then check the futures, because a future only becomes ready once
// its task has finished (or thrown).

namespace {
    /// How long to wait for something before deciding that it will never happen.
    constexpr std::chrono::seconds timeout{5};

    /// Returns whether `fut` already holds a value or an exception.
    template <typename T> bool is_ready(const std::future<T> &fut) {
        return fut.wait_for(std::chrono::seconds{0}) == std::future_status::ready;
    }

    /// A one-shot gate that tasks can block on until the test opens it.
    /// This lets a test hold workers busy without relying on sleeps.
    class Gate {
    public:
        Gate() : opened(promise.get_future().share()) {}

        /// Lets every waiting task continue.
        void open() { promise.set_value(); }

        /// Returns a handle that a task can copy and wait on.
        std::shared_future<void> handle() const { return opened; }

    private:
        std::promise<void> promise;
        std::shared_future<void> opened;
    };

    /// Thrown by tasks in the exception tests.
    struct TaskError {
        int code;
    };

    int add(int a, int b) { return a + b; }

    struct Counter {
        int base = 10;
        int plus(int n) const { return base + n; }
    };

    /// Counts how many times each task ran. Task `i` adds 1 to `runs[i]`.
    using RunCounts = std::vector<std::atomic<int>>;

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

TEST(TaskPool, ZeroThreadsThrows) {
    EXPECT_THROW({ crayon::TaskPool(0); }, std::invalid_argument);
}

TEST(TaskPool, PositiveThreadsDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::TaskPool(4); });
}

TEST(TaskPool, DefaultConstructorDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::TaskPool(); });
}

// A pool built from another pool's executor should use that same executor.
TEST(TaskPool, SharedExecutorConstructorUsesThatExecutor) {
    crayon::TaskPool first(2);
    crayon::TaskPool second(first.executor());

    EXPECT_EQ(first.executor(), second.executor());
}

/*
-------------------------------------------------
* Return values
-------------------------------------------------
*/

// The future should hold whatever the task returned.

TEST(TaskPool, SubmitReturnsValue) {
    crayon::TaskPool pool(2);

    EXPECT_EQ(pool.submit([] { return 42; }).get(), 42);
}

TEST(TaskPool, VoidTaskRunsBeforeGetReturns) {
    crayon::TaskPool pool(2);
    std::atomic<bool> ran{false};

    pool.submit([&ran] { ran = true; }).get();

    EXPECT_TRUE(ran.load());
}

TEST(TaskPool, MoveOnlyResult) {
    crayon::TaskPool pool(2);

    std::unique_ptr<int> result = pool.submit([] { return std::make_unique<int>(7); }).get();

    ASSERT_NE(result, nullptr);
    EXPECT_EQ(*result, 7);
}

// A task returning a reference should give back the same object, not a copy.
TEST(TaskPool, ReferenceResultRefersToSameObject) {
    crayon::TaskPool pool(2);
    static int target = 0;

    int &result = pool.submit([]() -> int & { return target; }).get();

    EXPECT_EQ(&result, &target);
}

/*
-------------------------------------------------
* Arguments
-------------------------------------------------
*/

// Arguments are stored in the task (decayed), then passed to `fn` when it runs.

TEST(TaskPool, PassesArguments) {
    crayon::TaskPool pool(2);

    EXPECT_EQ(pool.submit(add, 2, 3).get(), 5);
}

TEST(TaskPool, MoveOnlyArgument) {
    crayon::TaskPool pool(2);
    auto ptr = std::make_unique<int>(9);

    int result = pool.submit([](std::unique_ptr<int> p) { return *p; }, std::move(ptr)).get();

    EXPECT_EQ(result, 9);
}

TEST(TaskPool, MoveOnlyFunctionObject) {
    crayon::TaskPool pool(2);
    auto ptr = std::make_unique<int>(4);

    int result = pool.submit([p = std::move(ptr)] { return *p; }).get();

    EXPECT_EQ(result, 4);
}

// An lvalue argument is copied when `submit` is called, so changing the
// original afterwards should not affect what the task sees.
TEST(TaskPool, LvalueArgumentsAreCopied) {
    crayon::TaskPool pool(2);
    Gate gate;
    std::string text = "before";

    auto fut = pool.submit(
        [](std::shared_future<void> opened, std::string copy) {
            opened.wait();
            return copy;
        },
        gate.handle(), text);
    text = "after";
    gate.open();

    EXPECT_EQ(fut.get(), "before");
}

// `std::ref` should let a task change the caller's variable.
TEST(TaskPool, StdRefPassesReference) {
    crayon::TaskPool pool(2);
    int value = 1;

    pool.submit([](int &v) { v = 8; }, std::ref(value)).get();

    EXPECT_EQ(value, 8);
}

// The task should be called with the same argument types that `submit`'s
// constraint checked, so `std::ref` arguments must stay `reference_wrapper`s
// rather than being unwrapped into plain references.
TEST(TaskPool, StdRefArgumentStaysReferenceWrapper) {
    crayon::TaskPool pool(2);
    int value = 1;

    bool kept = pool.submit([](auto r) { return std::is_same_v<decltype(r), std::reference_wrapper<int>>; },
                            std::ref(value))
                    .get();

    EXPECT_TRUE(kept);
}

// A string literal decays to `const char *`, which should still convert to a
// `std::string` parameter.
TEST(TaskPool, StringLiteralArgument) {
    crayon::TaskPool pool(2);

    EXPECT_EQ(pool.submit([](const std::string &s) { return s.size(); }, "hello").get(), 5u);
}

TEST(TaskPool, MemberFunctionWithObjectPointer) {
    crayon::TaskPool pool(2);
    Counter counter;

    EXPECT_EQ(pool.submit(&Counter::plus, &counter, 5).get(), 15);
}

/*
-------------------------------------------------
* Exceptions
-------------------------------------------------
*/

// An exception thrown by a task should be stored in its future and rethrown by
// `get`, without affecting the pool.

TEST(TaskPool, GetRethrowsTaskException) {
    crayon::TaskPool pool(2);

    auto fut = pool.submit([]() -> int { throw std::runtime_error("task failed"); });

    try {
        fut.get();
        FAIL() << "get() should have thrown";
    } catch (const std::runtime_error &e) {
        EXPECT_STREQ(e.what(), "task failed");
    }
}

TEST(TaskPool, GetRethrowsNonStandardException) {
    crayon::TaskPool pool(2);

    auto fut = pool.submit([] { throw TaskError{3}; });

    try {
        fut.get();
        FAIL() << "get() should have thrown";
    } catch (const TaskError &e) {
        EXPECT_EQ(e.code, 3);
    }
}

TEST(TaskPool, PoolIsUsableAfterException) {
    crayon::TaskPool pool(2);

    EXPECT_THROW(pool.submit([] { throw TaskError{1}; }).get(), TaskError);
    EXPECT_EQ(pool.submit([] { return 5; }).get(), 5);
}

// If nobody reads a failed task's future, the exception should just be dropped.
TEST(TaskPool, UnreadExceptionIsHarmless) {
    crayon::TaskPool pool(2);

    { auto ignored = pool.submit([] { throw TaskError{2}; }); }

    EXPECT_EQ(pool.submit([] { return 6; }).get(), 6);
}

/*
-------------------------------------------------
* Concurrency
-------------------------------------------------
*/

TEST(TaskPool, ManyTasksEachRunOnce) {
    constexpr std::size_t n_tasks = 10'000;
    crayon::TaskPool pool(4);
    RunCounts runs(n_tasks);

    std::vector<std::future<void>> futures;
    futures.reserve(n_tasks);
    for (std::size_t i = 0; i < n_tasks; ++i) {
        futures.push_back(pool.submit([&runs, i] { ++runs[i]; }));
    }
    for (auto &fut : futures) {
        fut.get();
    }

    EXPECT_EQ(count_wrong(runs), 0);
}

TEST(TaskPool, ConcurrentSubmitters) {
    constexpr std::size_t n_submitters = 4;
    constexpr std::size_t per_submitter = 2'500;
    crayon::TaskPool pool(4);
    RunCounts runs(n_submitters * per_submitter);

    std::vector<std::thread> submitters;
    for (std::size_t s = 0; s < n_submitters; ++s) {
        submitters.emplace_back([&pool, &runs, s] {
            std::vector<std::future<void>> futures;
            futures.reserve(per_submitter);
            for (std::size_t i = s * per_submitter; i < (s + 1) * per_submitter; ++i) {
                futures.push_back(pool.submit([&runs, i] { ++runs[i]; }));
            }
            for (auto &fut : futures) {
                fut.get();
            }
        });
    }
    for (auto &submitter : submitters) {
        submitter.join();
    }

    EXPECT_EQ(count_wrong(runs), 0);
}

// With two threads, two tasks should be able to run at the same time. Each
// task waits (up to `timeout`) until it sees the other one running.
TEST(TaskPool, TasksRunInParallel) {
    crayon::TaskPool pool(2);
    std::atomic<int> running{0};

    auto meet = [&running] {
        ++running;
        auto deadline = std::chrono::steady_clock::now() + timeout;
        while (running.load() < 2) {
            if (std::chrono::steady_clock::now() > deadline) {
                return false;
            }
            std::this_thread::yield();
        }
        return true;
    };

    auto first = pool.submit(meet);
    auto second = pool.submit(meet);

    EXPECT_TRUE(first.get());
    EXPECT_TRUE(second.get());
}

// A task may submit more work, as long as it does not block on that work.
TEST(TaskPool, TaskCanSubmitTask) {
    crayon::TaskPool pool(2);

    auto outer = pool.submit([&pool] { return pool.submit([] { return 11; }); });

    EXPECT_EQ(outer.get().get(), 11);
}

/*
-------------------------------------------------
* Lifetime and shutdown
-------------------------------------------------
*/

// When the last pool using an executor is destroyed, every queued task should
// still run, so every future is ready afterwards.
TEST(TaskPool, DestroyingLastPoolRunsQueuedTasks) {
    constexpr std::size_t n_tasks = 100;
    RunCounts runs(n_tasks);
    std::vector<std::future<void>> futures;
    Gate gate;

    {
        crayon::TaskPool pool(1);
        // Hold the only worker so that the other tasks are still queued when
        // the pool is destroyed.
        futures.push_back(pool.submit([opened = gate.handle()] { opened.wait(); }));
        for (std::size_t i = 0; i < n_tasks; ++i) {
            futures.push_back(pool.submit([&runs, i] { ++runs[i]; }));
        }
        gate.open();
    }

    for (auto &fut : futures) {
        EXPECT_TRUE(is_ready(fut));
    }
    EXPECT_EQ(count_wrong(runs), 0);
}

TEST(TaskPool, FutureOutlivesPool) {
    std::future<int> fut;

    {
        crayon::TaskPool pool(2);
        fut = pool.submit([] { return 3; });
    }

    EXPECT_EQ(fut.get(), 3);
}

// Destroying a pool that shares its executor should neither wait for nor
// cancel its tasks. If the destructor did wait here, this test would hang,
// because the task cannot finish until the gate opens afterwards.
TEST(TaskPool, SharedExecutorKeepsRunningAfterPoolDestroyed) {
    crayon::TaskPool owner(1);
    Gate gate;
    std::future<int> fut;

    {
        crayon::TaskPool sharer(owner.executor());
        fut = sharer.submit([opened = gate.handle()] {
            opened.wait();
            return 7;
        });
    }
    gate.open();

    ASSERT_EQ(fut.wait_for(timeout), std::future_status::ready);
    EXPECT_EQ(fut.get(), 7);
}

// Once a task has finished, anything it captured should be destroyed, not kept
// alive by an idle worker.
TEST(TaskPool, CapturesReleasedAfterTaskFinishes) {
    crayon::TaskPool pool(2);
    auto shared = std::make_shared<int>(1);
    std::weak_ptr<int> watcher = shared;

    pool.submit([held = std::move(shared)] { return *held; }).get();
    pool.executor()->wait_idle();

    EXPECT_TRUE(watcher.expired());
}

TEST(TaskPool, ArgumentsReleasedAfterTaskFinishes) {
    crayon::TaskPool pool(2);
    auto shared = std::make_shared<int>(1);
    std::weak_ptr<int> watcher = shared;

    pool.submit([](std::shared_ptr<int> held) { return *held; }, std::move(shared)).get();
    pool.executor()->wait_idle();

    EXPECT_TRUE(watcher.expired());
}

/*
-------------------------------------------------
* Moving
-------------------------------------------------
*/

TEST(TaskPool, MoveConstructedPoolWorks) {
    crayon::TaskPool original(2);
    crayon::TaskPool moved(std::move(original));

    EXPECT_EQ(moved.submit([] { return 1; }).get(), 1);
}

TEST(TaskPool, MoveAssignedPoolWorks) {
    crayon::TaskPool original(2);
    crayon::TaskPool target(1);
    target = std::move(original);

    EXPECT_EQ(target.submit([] { return 2; }).get(), 2);
}

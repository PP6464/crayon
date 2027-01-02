#include <crayon/batch_pool.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <deque>
#include <initializer_list>
#include <list>
#include <memory>
#include <numeric>
#include <ranges>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

// These tests only use the batch pool's public interface. Most of them run a
// job and then check what `fn` saw or returned, because `parallel_for_each`
// and `parallel_transform` block until every chunk has finished.

namespace {
    /// Counts how many times each index was visited. `visits[i]` is bumped
    /// once for every call of `fn` on element `i`.
    using VisitCounts = std::vector<std::atomic<int>>;

    /// Returns how many elements were not visited exactly once.
    int count_wrong(const VisitCounts &visits) {
        int wrong = 0;
        for (const auto &count : visits) {
            if (count.load() != 1) {
                ++wrong;
            }
        }
        return wrong;
    }

    /// Returns the indices 0, 1, ..., n - 1.
    std::vector<std::size_t> indices(std::size_t n) {
        std::vector<std::size_t> v(n);
        std::iota(v.begin(), v.end(), std::size_t{0});
        return v;
    }

    /// Thrown by `fn` to say which element threw.
    struct IndexError {
        std::size_t index;
    };

    /// A result type with no default constructor that counts how many
    /// instances are alive, so tests can check that nothing leaks or is
    /// destroyed twice.
    class Tracked {
    public:
        static inline std::atomic<int> live{0};

        explicit Tracked(int v) : value(v) { ++live; }
        Tracked(const Tracked &other) : value(other.value) { ++live; }
        Tracked(Tracked &&other) noexcept : value(other.value) { ++live; }
        Tracked &operator=(const Tracked &) = default;
        Tracked &operator=(Tracked &&) noexcept = default;
        ~Tracked() { --live; }

        int value;
    };

    /// A result type that can be neither copied nor moved.
    struct Pinned {
        explicit Pinned(int) {}
        Pinned(const Pinned &) = delete;
        Pinned(Pinned &&) = delete;
    };

    // Named function objects for the compile-time checks below. Lambdas in
    // unevaluated contexts are fine in C++20, but these read more clearly.
    struct TakesInt {
        void operator()(int) const {}
    };
    struct ReturnsInt {
        int operator()(int x) const { return x; }
    };
    struct ReturnsPinned {
        Pinned operator()(int x) const { return Pinned(x); }
    };

    /// True if `parallel_for_each(F, R)` is accepted by the constraints.
    template <typename F, typename R>
    concept CanForEach = requires(crayon::BatchPool &pool, F fn, R range) { pool.parallel_for_each(fn, range); };

    /// True if `parallel_transform(F, R)` is accepted by the constraints.
    template <typename F, typename R>
    concept CanTransform = requires(crayon::BatchPool &pool, F fn, R range) { pool.parallel_transform(fn, range); };
} // namespace

/*
-------------------------------------------------
* Constructors
-------------------------------------------------
*/

// The constructor should throw when given 0 threads, but not when given a
// positive number. The default constructor should always pick a positive
// number.

TEST(BatchPool, ZeroThreadsThrows) {
    EXPECT_THROW({ crayon::BatchPool(0); }, std::invalid_argument);
}

TEST(BatchPool, PositiveThreadsDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::BatchPool(4); });
}

TEST(BatchPool, DefaultConstructorDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::BatchPool(); });
}

/*
-------------------------------------------------
* parallel_for_each: normal use
-------------------------------------------------
*/

TEST(BatchPool, ForEachMutatesThroughReferences) {
    crayon::BatchPool pool(4);
    std::vector<int> v(1000, 1);

    pool.parallel_for_each([](int &x) { x *= 2; }, v);

    EXPECT_TRUE(std::ranges::all_of(v, [](int x) { return x == 2; }));
}

// Every element must be visited exactly once, whatever the split between
// chunks and threads. These cases cover a size that doesn't divide evenly,
// chunk size 1, a chunk bigger than the range, a single element, fewer
// elements than threads, and the automatic chunk size (0).
TEST(BatchPool, ForEachVisitsEveryElementExactlyOnce) {
    struct Case {
        unsigned int threads;
        std::size_t n;
        std::size_t chunk_size;
    };
    const Case cases[] = {
        {4, 1000, 0}, {4, 1001, 7}, {4, 100, 1}, {4, 10, 1000}, {4, 1, 0}, {8, 3, 0}, {1, 100, 0}, {3, 97, 5},
    };

    for (const auto &c : cases) {
        SCOPED_TRACE("threads=" + std::to_string(c.threads) + " n=" + std::to_string(c.n) +
                     " chunk_size=" + std::to_string(c.chunk_size));
        crayon::BatchPool pool(c.threads);
        VisitCounts visits(c.n);

        pool.parallel_for_each([&visits](std::size_t i) { ++visits[i]; }, indices(c.n), c.chunk_size);

        EXPECT_EQ(count_wrong(visits), 0);
    }
}

// A temporary range lives until the end of the full expression, which is
// after the blocking call returns, so this is safe.
TEST(BatchPool, ForEachAcceptsTemporaryRange) {
    crayon::BatchPool pool(4);
    std::atomic<int> sum{0};

    pool.parallel_for_each([&sum](int x) { sum += x; }, std::vector<int>(100, 1));

    EXPECT_EQ(sum.load(), 100);
}

/*
-------------------------------------------------
* parallel_for_each: edge cases
-------------------------------------------------
*/

TEST(BatchPool, ForEachOnEmptyRangeNeverCallsFn) {
    crayon::BatchPool pool(4);
    std::vector<int> empty;
    std::atomic<int> calls{0};

    pool.parallel_for_each([&calls](int) { ++calls; }, empty);

    EXPECT_EQ(calls.load(), 0);
}

TEST(BatchPool, ForEachOnEmptyRangeWithChunkSizeNeverCallsFn) {
    crayon::BatchPool pool(4);
    std::vector<int> empty;
    std::atomic<int> calls{0};

    pool.parallel_for_each([&calls](int) { ++calls; }, empty, 16);

    EXPECT_EQ(calls.load(), 0);
}

/*
-------------------------------------------------
* parallel_for_each: exceptions
-------------------------------------------------
*/

TEST(BatchPool, ForEachPropagatesException) {
    crayon::BatchPool pool(4);
    std::vector<int> v(100);

    EXPECT_THROW(pool.parallel_for_each(
                     [](int) {
                         throw std::runtime_error("boom");
                     },
                     v),
                 std::runtime_error);
}

// Chunks run in parallel, so which chunk's exception wins isn't fixed. But
// each chunk stops at its first throw, so when every element throws, the
// winning exception must come from the first element of some chunk.
TEST(BatchPool, ForEachExceptionComesFromStartOfAChunk) {
    constexpr std::size_t chunk_size = 4;
    crayon::BatchPool pool(chunk_size);

    try {
        pool.parallel_for_each([](std::size_t i) { throw IndexError{i}; }, indices(64), chunk_size);
        FAIL() << "Expected an IndexError";
    } catch (const IndexError &e) {
        EXPECT_EQ(e.index % chunk_size, 0u);
    }
}

// With one worker, chunks run one after another. The first chunk to run
// throws, so every later chunk must see the failure and skip its work.
TEST(BatchPool, ForEachSkipsRemainingChunksAfterException) {
    crayon::BatchPool pool(1);
    std::atomic<int> calls{0};

    EXPECT_THROW(pool.parallel_for_each(
                     [&calls](std::size_t) {
                         ++calls;
                         throw std::runtime_error("boom");
                     },
                     indices(100), 1),
                 std::runtime_error);

    EXPECT_EQ(calls.load(), 1);
}

// The caller must not get the exception until every running chunk has
// finished. After the catch, nothing should still be touching `count`.
// This can only miss a bug, never report one that isn't there.
TEST(BatchPool, ForEachNoWorkAfterExceptionReturns) {
    crayon::BatchPool pool(4);
    std::atomic<int> count{0};

    EXPECT_THROW(pool.parallel_for_each(
                     [&count](std::size_t i) {
                         if (i == 0) {
                             throw std::runtime_error("boom");
                         }
                         std::this_thread::sleep_for(std::chrono::microseconds(200));
                         ++count;
                     },
                     indices(200), 1),
                 std::runtime_error);

    const int seen = count.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    EXPECT_EQ(count.load(), seen);
}

TEST(BatchPool, PoolIsUsableAfterException) {
    crayon::BatchPool pool(4);
    std::vector<int> v(100, 1);

    EXPECT_THROW(pool.parallel_for_each([](int) { throw std::runtime_error("boom"); }, v), std::runtime_error);

    std::atomic<int> sum{0};
    pool.parallel_for_each([&sum](int x) { sum += x; }, v);
    EXPECT_EQ(sum.load(), 100);
}

/*
-------------------------------------------------
* parallel_for_each: range types
-------------------------------------------------
*/

// Each of these is a sized random-access range, so each must compile and
// visit every element. Some have no operator[] (initializer_list) or produce
// values rather than references (iota, views::transform).

TEST(BatchPool, ForEachAcceptsManyRangeTypes) {
    crayon::BatchPool pool(4);
    std::atomic<int> sum{0};
    auto add = [&sum](int x) { sum += x; };

    std::vector<int> vec(10, 1);
    std::array<int, 10> arr{};
    arr.fill(1);
    int c_array[10] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    std::deque<int> deq(10, 1);
    std::initializer_list<int> il = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1};

    pool.parallel_for_each(add, vec);
    pool.parallel_for_each(add, arr);
    pool.parallel_for_each(add, c_array);
    pool.parallel_for_each(add, std::span<int>(vec));
    pool.parallel_for_each(add, deq);
    pool.parallel_for_each(add, il);
    pool.parallel_for_each(add, std::views::iota(0, 10) | std::views::transform([](int) { return 1; }));

    EXPECT_EQ(sum.load(), 70);
}

TEST(BatchPool, ForEachOverIotaVisitsEveryValue) {
    crayon::BatchPool pool(4);
    VisitCounts visits(500);

    pool.parallel_for_each([&visits](int i) { ++visits[static_cast<std::size_t>(i)]; }, std::views::iota(0, 500));

    EXPECT_EQ(count_wrong(visits), 0);
}

// Ranges that aren't random access, or functions that can't take the
// element type, must be rejected by the constraints rather than failing
// deep inside the implementation.
static_assert(CanForEach<TakesInt, std::vector<int> &>);
static_assert(CanForEach<TakesInt, const std::vector<int> &>);
static_assert(CanForEach<TakesInt, std::deque<int> &>);
static_assert(!CanForEach<TakesInt, std::list<int> &>);
static_assert(!CanForEach<TakesInt, std::vector<std::string> &>);

/*
-------------------------------------------------
* parallel_transform
-------------------------------------------------
*/

TEST(BatchPool, TransformPreservesOrder) {
    const std::size_t chunk_sizes[] = {0, 1, 7, 10000};

    for (std::size_t chunk_size : chunk_sizes) {
        SCOPED_TRACE("chunk_size=" + std::to_string(chunk_size));
        crayon::BatchPool pool(4);

        auto out = pool.parallel_transform([](std::size_t i) { return i * i; }, indices(1001), chunk_size);

        ASSERT_EQ(out.size(), 1001u);
        for (std::size_t i = 0; i < out.size(); ++i) {
            EXPECT_EQ(out[i], i * i);
        }
    }
}

TEST(BatchPool, TransformOnEmptyRangeReturnsEmptyVector) {
    crayon::BatchPool pool(4);
    std::vector<int> empty;

    auto out = pool.parallel_transform([](int x) { return x; }, empty);

    EXPECT_TRUE(out.empty());
}

// initializer_list is random access but has no operator[], so this only
// compiles if the implementation indexes through the iterator.
TEST(BatchPool, TransformOverInitializerList) {
    crayon::BatchPool pool(4);
    std::initializer_list<int> il = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};

    auto out = pool.parallel_transform([](int x) { return x * 10; }, il, 3);

    EXPECT_EQ(out, (std::vector<int>{10, 20, 30, 40, 50, 60, 70, 80, 90, 100}));
}

// std::vector<bool> packs bits, so writing neighbouring results straight into
// one from different threads would race. The raw buffer avoids that.
TEST(BatchPool, TransformToBool) {
    crayon::BatchPool pool(4);

    auto out = pool.parallel_transform([](std::size_t i) { return i % 3 == 0; }, indices(1000), 1);

    ASSERT_EQ(out.size(), 1000u);
    for (std::size_t i = 0; i < out.size(); ++i) {
        EXPECT_EQ(out[i], i % 3 == 0);
    }
}

TEST(BatchPool, TransformToMoveOnlyType) {
    crayon::BatchPool pool(4);

    auto out = pool.parallel_transform([](int i) { return std::make_unique<int>(i); }, std::views::iota(0, 100));

    ASSERT_EQ(out.size(), 100u);
    for (std::size_t i = 0; i < out.size(); ++i) {
        ASSERT_NE(out[i], nullptr);
        EXPECT_EQ(*out[i], static_cast<int>(i));
    }
}

TEST(BatchPool, TransformToNonDefaultConstructibleType) {
    Tracked::live = 0;
    {
        crayon::BatchPool pool(4);

        auto out = pool.parallel_transform([](int i) { return Tracked(i); }, std::views::iota(0, 100));

        ASSERT_EQ(out.size(), 100u);
        for (std::size_t i = 0; i < out.size(); ++i) {
            EXPECT_EQ(out[i].value, static_cast<int>(i));
        }
        // Only the results in `out` should still be alive.
        EXPECT_EQ(Tracked::live.load(), 100);
    }
    EXPECT_EQ(Tracked::live.load(), 0);
}

// When `fn` returns a reference into the input, the result must be a copy.
// Moving from it would empty the caller's strings.
TEST(BatchPool, TransformCopiesReferenceResults) {
    crayon::BatchPool pool(4);
    std::vector<std::string> input(100, std::string(64, 'x'));

    auto out = pool.parallel_transform([](const std::string &s) -> const std::string & { return s; }, input);

    ASSERT_EQ(out.size(), input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        EXPECT_EQ(input[i], std::string(64, 'x'));
        EXPECT_EQ(out[i], input[i]);
    }
}

// After a throw, every result already built must be destroyed exactly once,
// and the buffer freed. Tracked counts instances, so any leak or double
// destroy shows up as a non-zero count.
TEST(BatchPool, TransformCleansUpAfterException) {
    Tracked::live = 0;
    crayon::BatchPool pool(4);

    EXPECT_THROW(
        {
            auto out = pool.parallel_transform(
                [](int i) {
                    if (i == 500) {
                        throw std::runtime_error("boom");
                    }
                    return Tracked(i);
                },
                std::views::iota(0, 1000), 1);
        },
        std::runtime_error);

    EXPECT_EQ(Tracked::live.load(), 0);
}

static_assert(CanTransform<ReturnsInt, std::vector<int> &>);
static_assert(!CanTransform<TakesInt, std::vector<int> &>);      // returns void
static_assert(!CanTransform<ReturnsPinned, std::vector<int> &>); // result can't be moved
static_assert(!CanTransform<ReturnsInt, std::list<int> &>);      // not random access

/*
-------------------------------------------------
* Sharing and concurrent use
-------------------------------------------------
*/

// Only nested calls can deadlock. Separate threads calling the same pool
// at once must each get their own job done correctly.
TEST(BatchPool, ConcurrentCallersOnOnePool) {
    crayon::BatchPool pool(4);
    constexpr int callers = 4;
    constexpr int rounds = 200;
    std::vector<std::vector<int>> data(callers, std::vector<int>(64, 0));

    std::vector<std::thread> threads;
    for (int t = 0; t < callers; ++t) {
        threads.emplace_back([&pool, &data, t] {
            for (int r = 0; r < rounds; ++r) {
                pool.parallel_for_each([](int &x) { ++x; }, data[static_cast<std::size_t>(t)], 4);
            }
        });
    }
    for (auto &thread : threads) {
        thread.join();
    }

    for (const auto &v : data) {
        EXPECT_TRUE(std::ranges::all_of(v, [](int x) { return x == rounds; }));
    }
}

TEST(BatchPool, TwoPoolsCanShareAnExecutor) {
    crayon::BatchPool a(4);
    crayon::BatchPool b(a.executor());
    EXPECT_EQ(a.executor(), b.executor());

    std::vector<int> va(100, 0);
    std::vector<int> vb(100, 0);
    std::thread other([&b, &vb] { b.parallel_for_each([](int &x) { ++x; }, vb); });
    a.parallel_for_each([](int &x) { ++x; }, va);
    other.join();

    EXPECT_TRUE(std::ranges::all_of(va, [](int x) { return x == 1; }));
    EXPECT_TRUE(std::ranges::all_of(vb, [](int x) { return x == 1; }));
}

/*
-------------------------------------------------
* Stress
-------------------------------------------------
*/

// Many tiny jobs back to back make the caller start waiting at about the
// moment the last chunk finishes, and make workers fall asleep just as the
// next job is posted. That is where a lost wake-up would hide. A bug here
// usually shows up as a hang, which the CTest timeout turns into a failure.
TEST(BatchPool, StressManyTinyJobs) {
    constexpr int rounds = 5000;
    const unsigned int thread_counts[] = {1, 2, std::max(2u, std::thread::hardware_concurrency())};

    for (unsigned int threads : thread_counts) {
        SCOPED_TRACE("threads=" + std::to_string(threads));
        crayon::BatchPool pool(threads);
        std::vector<int> v(8, 0);

        for (int r = 0; r < rounds; ++r) {
            pool.parallel_for_each([](int &x) { ++x; }, v, 1);
        }

        EXPECT_TRUE(std::ranges::all_of(v, [](int x) { return x == rounds; }));
    }
}

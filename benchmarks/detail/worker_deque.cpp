#include <crayon/detail/task.hpp>
#include <crayon/detail/worker_deque.hpp>

#include <benchmark/benchmark.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <vector>

using crayon::detail::Task;
using crayon::detail::WorkerDeque;

namespace {
    // Every benchmark builds a fresh Task per push, since a Task can only be
    // moved into the deque once. That puts one small heap allocation in each
    // timed iteration; BM_TaskConstruction in task.cpp measures it on its own
    // so it can be subtracted from these.
    Task make_task() {
        return Task([] {});
    }
} // namespace

/*
-------------------------------------------------
* One thread
-------------------------------------------------
*/

// Owner's fast path, uncontended: push one task and pop it straight back.
static void BM_WorkerDeque_PushPop(benchmark::State &state) {
    WorkerDeque deque;
    for (auto _ : state) {
        deque.push(make_task());
        std::optional<Task> t = deque.pop();
        benchmark::DoNotOptimize(t);
    }
}
BENCHMARK(BM_WorkerDeque_PushPop);

// Same as above, but taking the task from the front as a thief would.
static void BM_WorkerDeque_PushSteal(benchmark::State &state) {
    WorkerDeque deque;
    for (auto _ : state) {
        deque.push(make_task());
        std::optional<Task> t = deque.steal();
        benchmark::DoNotOptimize(t);
    }
}
BENCHMARK(BM_WorkerDeque_PushSteal);

// A thief probing a deque that has nothing in it: the cost of a failed steal.
static void BM_WorkerDeque_StealEmpty(benchmark::State &state) {
    WorkerDeque deque;
    for (auto _ : state) {
        std::optional<Task> t = deque.steal();
        benchmark::DoNotOptimize(t);
    }
}
BENCHMARK(BM_WorkerDeque_StealEmpty);

// Push `n` tasks one at a time, then pop them all. Compare with
// BM_WorkerDeque_PushBatch at the same `n` to see what batching saves.
static void BM_WorkerDeque_PushEach(benchmark::State &state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    WorkerDeque deque;
    std::vector<Task> tasks(n);
    for (auto _ : state) {
        for (auto &t : tasks) {
            t = make_task();
        }
        for (auto &t : tasks) {
            deque.push(std::move(t));
        }
        while (std::optional<Task> t = deque.pop()) {
            benchmark::DoNotOptimize(t);
        }
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
}
BENCHMARK(BM_WorkerDeque_PushEach)->RangeMultiplier(8)->Range(8, 4096);

// Push `n` tasks with one push_batch call, then pop them all.
static void BM_WorkerDeque_PushBatch(benchmark::State &state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    WorkerDeque deque;
    std::vector<Task> tasks(n);
    for (auto _ : state) {
        for (auto &t : tasks) {
            t = make_task();
        }
        deque.push_batch(tasks);
        while (std::optional<Task> t = deque.pop()) {
            benchmark::DoNotOptimize(t);
        }
    }
    state.SetItemsProcessed(state.iterations() * state.range(0));
}
BENCHMARK(BM_WorkerDeque_PushBatch)->RangeMultiplier(8)->Range(8, 4096);

/*
-------------------------------------------------
* One deque shared by every thread
-------------------------------------------------
*/

// One deque shared by every benchmark thread. Thread 0 plays the owner and
// pushes then pops; the other threads are thieves that push then steal. Each
// thread adds one task and removes at most one per iteration, so the deque
// stays small. The reported time is per thread, so a rising time as threads
// are added shows how much lock contention costs each of them.
static void BM_WorkerDeque_Contended(benchmark::State &state) {
    static WorkerDeque deque;
    const bool owner = state.thread_index() == 0;
    for (auto _ : state) {
        deque.push(make_task());
        std::optional<Task> t = owner ? deque.pop() : deque.steal();
        benchmark::DoNotOptimize(t);
    }
    state.SetItemsProcessed(state.iterations());
    // A steal or pop can come up empty when another thread got there first,
    // leaving tasks behind; clear them so the next run starts empty. Every
    // thread has left the timed loop by now (the library waits for all of
    // them), so this is untimed and races with nothing.
    if (owner) {
        while (deque.pop()) {
        }
    }
}
BENCHMARK(BM_WorkerDeque_Contended)->ThreadRange(1, 8)->UseRealTime();

/*
-------------------------------------------------
* One deque per thread, as in the executor
-------------------------------------------------
*/

// BM_WorkerDeque_Contended above is the worst case: every thread fights over
// one mutex. In a work-stealing pool each worker owns its own deque, so the
// benchmarks below give each benchmark thread one deque and measure how much
// of that contention is spread out. Each reports items_per_second summed over
// all threads, so it can be compared with BM_WorkerDeque_Contended at the same
// thread count to see whether total throughput grows as threads are added.

namespace {
    constexpr std::size_t max_threads = 8;

    /// One deque per benchmark thread, shared between the threads of a run.
    std::array<WorkerDeque, max_threads> &per_thread_deques() {
        static std::array<WorkerDeque, max_threads> deques;
        return deques;
    }

    /// Picks a deque other than `self` at random, the way a thief picks a
    /// victim. With only one thread there is no other, so it returns `self`.
    std::size_t random_victim(std::size_t self, std::size_t n_threads,
                              std::minstd_rand &rng) {
        if (n_threads == 1) {
            return self;
        }
        std::uniform_int_distribution<std::size_t> pick(1, n_threads - 1);
        return (self + pick(rng)) % n_threads;
    }

    /// Empties the deques a run used. Called by thread 0 after the timed
    /// loop: every thread has left it by then, so this races with nothing.
    void drain_deques(std::size_t n_threads) {
        for (std::size_t i = 0; i < n_threads; ++i) {
            while (per_thread_deques()[i].pop()) {
            }
        }
    }
} // namespace

// Many thieves stealing from many deques: every thread pushes to its own
// deque, then steals from a random other thread's. Every removal crosses
// threads, but each deque is shared by its owner and, on average, one thief
// rather than by everyone.
static void BM_WorkerDeques_StealOnly(benchmark::State &state) {
    const auto n_threads = static_cast<std::size_t>(state.threads());
    const auto self = static_cast<std::size_t>(state.thread_index());
    auto &deques = per_thread_deques();
    std::minstd_rand rng(static_cast<unsigned>(self) + 1);

    for (auto _ : state) {
        deques[self].push(make_task());
        std::optional<Task> t =
            deques[random_victim(self, n_threads, rng)].steal();
        benchmark::DoNotOptimize(t);
    }
    state.SetItemsProcessed(state.iterations());

    if (self == 0) {
        drain_deques(n_threads);
    }
}
BENCHMARK(BM_WorkerDeques_StealOnly)
    ->ThreadRange(1, max_threads)
    ->UseRealTime();

// The usual worker loop, with uneven work: even-numbered threads produce two
// tasks per iteration and odd-numbered ones produce none. Every thread then
// takes one task, popping its own deque first and stealing from a random
// victim only when its own is empty. So producers mostly pop uncontended,
// while consumers live on stealing. ThreadRange doubles from 1, so thread
// counts above 1 are even and tasks come in as fast as they go out.
static void BM_WorkerDeques_PopOrSteal(benchmark::State &state) {
    const auto n_threads = static_cast<std::size_t>(state.threads());
    const auto self = static_cast<std::size_t>(state.thread_index());
    auto &deques = per_thread_deques();
    std::minstd_rand rng(static_cast<unsigned>(self) + 1);
    const int pushes = n_threads == 1 ? 1 : (self % 2 == 0 ? 2 : 0);

    std::int64_t steals = 0;
    for (auto _ : state) {
        for (int i = 0; i < pushes; ++i) {
            deques[self].push(make_task());
        }
        std::optional<Task> t = deques[self].pop();
        if (!t) {
            t = deques[random_victim(self, n_threads, rng)].steal();
            ++steals;
        }
        benchmark::DoNotOptimize(t);
    }
    state.SetItemsProcessed(state.iterations());
    // Summed over threads, then divided by total iterations: the share of
    // iterations that had to steal.
    state.counters["steal_ratio"] = benchmark::Counter(
        static_cast<double>(steals), benchmark::Counter::kAvgIterations);

    if (self == 0) {
        drain_deques(n_threads);
    }
}
BENCHMARK(BM_WorkerDeques_PopOrSteal)
    ->ThreadRange(1, max_threads)
    ->UseRealTime();

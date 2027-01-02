// A TaskPool and a BatchPool sharing one set of worker threads.
//
// Each pool owns an executor: the threads that actually run the work. Two
// pools built separately have two executors, so a program using both would
// run twice as many threads as it has cores, and they would compete for them.
// Building the second pool from the first pool's executor() makes both pools
// submit to the same threads instead.

#include <crayon/batch_pool.hpp>
#include <crayon/task_pool.hpp>

#include <future>
#include <iostream>
#include <numeric>
#include <vector>

int main() {
    // The first pool creates the executor (with one thread per hardware
    // thread here)...
    crayon::TaskPool tasks;

    // ...and the second pool shares it. Any number of TaskPools and
    // BatchPools can share an executor, in any combination.
    crayon::BatchPool batches(tasks.executor());

    auto executor = tasks.executor();
    std::cout << "both pools share " << executor->thread_count()
              << " threads: " << (executor == batches.executor() ? "yes" : "no") << '\n';

    // Both pools are used as usual. Here a background task is running while
    // the batch work goes on, and both are spread over the same threads.
    std::future<long long> background = tasks.submit([] {
        long long total = 0;
        for (long long i = 1; i <= 1'000'000; ++i) {
            total += i;
        }
        return total;
    });

    std::vector<int> values(10'000);
    std::iota(values.begin(), values.end(), 1);
    std::vector<int> doubled = batches.parallel_transform([](int x) { return 2 * x; }, values);

    long long sum = background.get();
    std::cout << "background sum = " << sum << ", doubled.back() = " << doubled.back() << '\n';

    // executor() returns a std::shared_ptr, so the executor lives until the
    // last pool (or pointer) holding it is gone. Pools sharing one can be
    // created and destroyed in any order: here a short-lived pool joins and
    // leaves while `tasks` and `batches` carry on using the same threads.
    int later_result = 0;
    {
        crayon::TaskPool short_lived(executor);
        later_result = short_lived.submit([] { return 42; }).get();
    }
    std::cout << "short-lived pool result = " << later_result << '\n';
    std::cout << "tasks still works: " << tasks.submit([] { return 1 + 1; }).get() << '\n';

    // The nesting rules of each pool now apply across both, because the
    // worker running a task is one of the threads the awaited work needs. A
    // task must not call parallel_for_each / parallel_transform on a
    // BatchPool sharing its executor, nor wait on another task's future.

    // Check the results, so the example also works as a test.
    return sum == 500'000'500'000LL && doubled.back() == 20'000 && later_result == 42 ? 0 : 1;
}

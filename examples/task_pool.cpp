// Basic use of crayon::TaskPool: submit independent tasks, get their results
// back through futures, and see how arguments and exceptions are handled.

#include <crayon/task_pool.hpp>

#include <functional>
#include <future>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
    int fib(int n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }
} // namespace

int main() {
    // With no argument the pool uses one thread per hardware thread.
    // TaskPool(4) would use exactly 4 threads.
    crayon::TaskPool pool;

    // 1. submit() takes a callable plus its arguments and returns a
    //    std::future holding the result. The task starts as soon as a worker
    //    is free; get() blocks until it has finished.
    std::future<int> answer = pool.submit([](int a, int b) { return a * b; }, 6, 7);
    std::cout << "6 * 7 = " << answer.get() << '\n';

    // 2. Submitting many tasks first and collecting the futures afterwards lets
    //    them all run at the same time.
    std::vector<std::future<int>> fibs;
    for (int n = 20; n < 30; ++n) {
        fibs.push_back(pool.submit(fib, n));
    }
    for (int i = 0; i < static_cast<int>(fibs.size()); ++i) {
        std::cout << "fib(" << 20 + i << ") = " << fibs[i].get() << '\n';
    }

    // 3. Arguments are copied (or moved) into the task, like std::thread.
    //    Wrap an argument in std::ref to pass a reference instead. The
    //    referenced object must then outlive the task.
    std::string log = "log:";
    pool.submit([](std::string &s) { s += " written by a task"; }, std::ref(log)).get();
    std::cout << log << '\n';

    // 4. An exception thrown inside a task is stored in its future and
    //    rethrown by get(), so it can be handled by whoever reads the result.
    std::future<int> failing = pool.submit([]() -> int { throw std::runtime_error("something went wrong"); });
    try {
        failing.get();
        std::cerr << "expected an exception\n";
        return 1;
    } catch (const std::runtime_error &e) {
        std::cout << "caught: " << e.what() << '\n';
    }

    // A task must never wait on the future of another task in the same pool:
    // if every worker is waiting, nothing is left to run the awaited tasks.
    // Wait on futures from outside the pool, as main() does here.

    // Check the results, so the example also works as a test.
    return fib(25) == 75025 && log == "log: written by a task" ? 0 : 1;
}

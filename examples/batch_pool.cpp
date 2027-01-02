// Basic use of crayon::BatchPool: run one function over every element of a
// range in parallel, either in place or producing a new vector of results.

#include <crayon/batch_pool.hpp>

#include <cmath>
#include <cstddef>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <vector>

int main() {
    // With no argument the pool uses one thread per hardware thread.
    // BatchPool(4) would use exactly 4 threads.
    crayon::BatchPool pool;

    std::vector<double> values(100'000);
    std::iota(values.begin(), values.end(), 0.0);

    // 1. parallel_transform calls the function on every element and returns
    //    the results in a std::vector, in the same order as the input. It
    //    blocks until every element is done. Any random-access range with a
    //    known size works as input, such as std::vector, std::array or a
    //    std::span.
    std::vector<double> roots = pool.parallel_transform([](double x) { return std::sqrt(x); }, values);
    std::cout << "sqrt(" << values[144] << ") = " << roots[144] << '\n';

    // 2. parallel_for_each calls the function on every element and returns
    //    nothing. The function receives each element by reference, so it can
    //    change the range in place.
    pool.parallel_for_each([](double &x) { x *= 2; }, values);
    std::cout << "values[10] after doubling = " << values[10] << '\n';

    // The function runs on many threads at once, so anything it shares must
    // be safe to use that way. Here each call writes only to its own element,
    // which needs no locking.

    // 3. The work is split into chunks of consecutive elements, one chunk per
    //    task. The pool picks a chunk size by default. Passing one is useful
    //    when each element is very cheap (use bigger chunks) or when costs
    //    vary a lot between elements (use smaller chunks).
    std::vector<double> squares = pool.parallel_transform([](double x) { return x * x; }, values, 4096);
    std::cout << "squares[3] = " << squares[3] << '\n';

    // 4. If the function throws, the first exception is rethrown by the call,
    //    after the chunks already running have finished. Chunks that have not
    //    started are skipped.
    try {
        pool.parallel_for_each(
            [](double x) {
                if (x > 1000) {
                    throw std::out_of_range("value too large");
                }
            },
            values);
        std::cerr << "expected an exception\n";
        return 1;
    } catch (const std::out_of_range &e) {
        std::cout << "caught: " << e.what() << '\n';
    }

    // Don't call parallel_for_each or parallel_transform from inside a
    // function that the same pool is already running: the outer call holds
    // workers while waiting for the inner one, which can deadlock.

    // Check the results, so the example also works as a test.
    return roots[144] == 12.0 && values[10] == 20.0 && squares[3] == 36.0 ? 0 : 1;
}

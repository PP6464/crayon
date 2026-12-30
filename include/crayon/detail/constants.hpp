#ifndef CRAYON_CONSTANTS_H
#define CRAYON_CONSTANTS_H

#include <thread>

namespace crayon::detail {
    /// The number of threads to use if `std::thread::hardware_concurrency()` returns 0.
    constexpr unsigned int FALLBACK_THREADS = 4;

    /// The default number of threads for a task or batch pool.
    inline unsigned int default_threads() {
        unsigned int n = std::thread::hardware_concurrency();
        return n == 0 ? FALLBACK_THREADS : n;
    }
} // namespace crayon::detail

#endif // CRAYON_CONSTANTS_H

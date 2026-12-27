#include <crayon/detail/executor.hpp>
#include <stdexcept>
#include <iostream>

namespace crayon::detail {
    Executor::Executor(unsigned int n) : n_threads(n) {
        if (n == 0) {
            throw std::invalid_argument(
                "Number of threads must be greater than 0");
        }

        threads.reserve(n_threads);
        for (size_t i = 0; i < n_threads; i++) {
            threads.emplace_back(&Executor::worker_loop, this, i);
        }
    }

    void Executor::worker_loop(std::size_t index) {
        std::cout << index << "\n";
    }

    Executor::~Executor() = default;
} // namespace crayon::detail

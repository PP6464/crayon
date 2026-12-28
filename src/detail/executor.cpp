#include <crayon/detail/executor.hpp>
#include <iostream>
#include <stdexcept>

namespace crayon::detail {
    Executor::Executor(unsigned int n) : n_threads(n), worker_deques(n) {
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

    Executor::~Executor() {
        for (auto &thread : threads) {
            thread.join();
        }
    };
} // namespace crayon::detail

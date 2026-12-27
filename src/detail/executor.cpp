#include <crayon/detail/executor.hpp>
#include <stdexcept>

namespace crayon::detail {
    Executor::Executor(unsigned int n) : n_threads(n) {
        if (n == 0) {
            throw std::invalid_argument(
                "Number of threads must be greater than 0");
        }
    }

    Executor::~Executor() = default;
} // namespace crayon::detail

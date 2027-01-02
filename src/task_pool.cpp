#include <crayon/detail/executor.hpp>
#include <crayon/task_pool.hpp>
#include <memory>

namespace crayon {
    std::shared_ptr<detail::Executor> TaskPool::executor() const noexcept { return this->executor_ptr; }

    TaskPool::~TaskPool() = default;
} // namespace crayon

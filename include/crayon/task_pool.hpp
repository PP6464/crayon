#ifndef CRAYON_TASK_POOL_H
#define CRAYON_TASK_POOL_H

#include <concepts>
#include <crayon/detail/constants.hpp>
#include <crayon/detail/executor.hpp>
#include <future>
#include <memory>
#include <type_traits>

namespace crayon {
    /// Represents a thread pool that completes different tasks simultaneously.
    class TaskPool {
    private:
        std::shared_ptr<detail::Executor> executor_ptr;

    public:
        /// Constructs a new task pool with `n` threads.
        /// Requires `n` > 0, otherwise throws `std::invalid_argument`.
        explicit TaskPool(unsigned int n) : executor_ptr(std::make_shared<detail::Executor>(n)) {};

        /// Constructs a new task pool that shares the given executor.
        explicit TaskPool(std::shared_ptr<detail::Executor> executor) : executor_ptr(std::move(executor)) {};

        /// Returns a shared pointer to the underlying executor, so that it can be shared with another pool.
        std::shared_ptr<detail::Executor> executor() const noexcept;

        /// Constructs a new task pool
        /// with `std::thread::hardware_concurrency()` threads,
        /// defaulting to `crayon::detail::FALLBACK_THREADS` otherwise.
        TaskPool() : TaskPool(detail::default_threads()) {};

        /// Submits a new task `fn` to the pool, and calls it with `args`.
        /// This returns a future which will contain the result of `fn(args)`.
        /// This will propagate any exceptions produced by `fn`.
        /// A task must not block on the future of another task in the
        /// same pool, as this can deadlock when every worker is waiting.
        /// The arguments to `fn` are decayed, so use `std::ref` to pass in a
        /// reference.
        template <typename F, typename... Args>
            requires std::invocable<std::decay_t<F>, std::decay_t<Args>...>
        [[nodiscard]] auto submit(F &&fn, Args &&...args)
            -> std::future<std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>>;

        /// Destroys the task pool. Blocks until all remaining tasks are
        /// complete.
        ~TaskPool();

        /// This cannot be copied as copying is ambiguous. 
        TaskPool(const TaskPool &) = delete;
        /// This cannot be copied as copying is ambiguous.
        TaskPool &operator=(const TaskPool &) = delete;

        TaskPool(TaskPool &&) noexcept = default;
        TaskPool &operator=(TaskPool &&) noexcept = default;
    };
} // namespace crayon

#endif // CRAYON_TASK_POOL_H

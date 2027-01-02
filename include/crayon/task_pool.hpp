#ifndef CRAYON_TASK_POOL_H
#define CRAYON_TASK_POOL_H

#include <concepts>
#include <crayon/detail/constants.hpp>
#include <crayon/detail/executor.hpp>
#include <future>
#include <memory>
#include <tuple>
#include <type_traits>
#include <utility>

namespace crayon {
    /// Represents a thread pool that completes different tasks simultaneously.
    /// Destroying a `TaskPool` does not wait for its submitted tasks.
    /// If it is the last owner of its executor, the executor finishes all queued
    /// tasks before its threads exit. Otherwise the tasks keep running on the
    /// shared executor. Either way, results and exceptions still reach the futures.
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
            -> std::future<std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>> {
            using RT = std::invoke_result_t<std::decay_t<F>, std::decay_t<Args>...>;

            // Perfect-forward so rvalues (temporaries, move-only args) are moved into the task and lvalues are copied.
            // The tuple type is spelled out as `std::decay_t<Args>...` rather than using `std::make_tuple`, because
            // `make_tuple` unwraps `std::reference_wrapper` into a plain reference. Keeping the decayed types means the
            // call made here is exactly the one checked by the `requires` clause and used to compute `RT`.
            // mutable is used as captures are const otherwise, and we need to move them out when the task runs.
            std::packaged_task<RT()> pt([f = std::forward<F>(fn), tup = std::tuple<std::decay_t<Args>...>(
                                                                      std::forward<Args>(args)...)]() mutable -> RT {
                return std::apply(std::move(f), std::move(tup));
            });
            std::future<RT> fut = pt.get_future();
            executor_ptr->post([pt = std::move(pt)]() mutable { pt(); });
            return fut;
        }

        /// This cannot be copied as copying is ambiguous.
        TaskPool(const TaskPool &) = delete;
        /// This cannot be copied as copying is ambiguous.
        TaskPool &operator=(const TaskPool &) = delete;

        TaskPool(TaskPool &&) noexcept = default;
        TaskPool &operator=(TaskPool &&) noexcept = default;
    };
} // namespace crayon

#endif // CRAYON_TASK_POOL_H

#ifndef CRAYON_BATCH_POOL_H
#define CRAYON_BATCH_POOL_H

#include <crayon/detail/concepts.hpp>
#include <crayon/detail/constants.hpp>
#include <crayon/detail/executor.hpp>
#include <cstddef>
#include <ranges>
#include <type_traits>
#include <vector>

namespace crayon {
    /// Represents a thread pool that executes functions across batches of
    /// arguments.
    class BatchPool {
    private:
        detail::Executor executor;

    public:
        /// Constructs a new batch pool with `n` threads.
        /// Requires `n` > 0, otherwise throws `std::invalid_argument`.
        explicit BatchPool(unsigned int n) : executor(n) {};

        /// Constructs a new batch pool
        /// with `std::thread::hardware_concurrency()` threads,
        /// defaulting to `crayon::detail::FALLBACK_THREADS` otherwise.
        BatchPool() : BatchPool(detail::default_threads()) {};

        /// Iterates through `args` and calls `fn` on each argument in args.
        /// The `chunk_size` parameter lets you control the number of elements
        /// in a chunk. Setting this to 0, (the default) chooses automatically.
        /// This is a blocking function, and will propagate the first exception
        /// thrown by a call to `fn`, if there is one. Nested calls of this
        /// method may lead to deadlocking. `fn` must be safe to call
        /// simultaneously from many threads.
        template <typename F, typename R>
            requires detail::ElementwiseFn<F, R>
        void parallel_for_each(R &&args, F &&fn, std::size_t chunk_size = 0);

        /// Iterates through `args` and calls `fn` on each argument in args.
        /// The `chunk_size` parameter lets you control the number of elements
        /// in a chunk. Setting this to 0, (the default) chooses automatically.
        /// Returns a vector of the results provided by the function, so `fn`
        /// should not return void. Use `BatchPool::parallel_for_each` instead,
        /// if `fn` returns void. This is a blocking function, and will
        /// propagate any exceptions thrown by `fn`. `fn` must be safe to call
        /// simultaneously from many threads.
        template <typename R, typename F>
            requires detail::ElementwiseFn<F, R> &&
                     (!std::is_void_v<std::invoke_result_t<
                          F &, std::ranges::range_reference_t<R>>>)
        [[nodiscard]] auto parallel_transform(R &&args, F &&fn,
                                              std::size_t chunk_size = 0)
            -> std::vector<std::remove_cvref_t<
                std::invoke_result_t<F &, std::ranges::range_reference_t<R>>>>;

        /// Destroys the batch pool. Should not be called whilst the pool is
        /// executing a job.
        ~BatchPool();

        // This holds an executor which cannot be moved or copied.
        BatchPool(const BatchPool &) = delete;
        BatchPool &operator=(const BatchPool &) = delete;
        BatchPool(BatchPool &&) = delete;
        BatchPool &operator=(BatchPool &&) = delete;
    };
} // namespace crayon

#endif // CRAYON_BATCH_POOL_H

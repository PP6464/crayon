#ifndef CRAYON_BATCH_POOL_H
#define CRAYON_BATCH_POOL_H

#include <concepts>
#include <crayon/detail/concepts.hpp>
#include <crayon/detail/constants.hpp>
#include <crayon/detail/executor.hpp>
#include <cstddef>
#include <functional>
#include <memory>
#include <ranges>
#include <type_traits>
#include <vector>

namespace crayon {
    /// Represents a thread pool that executes functions across batches of
    /// arguments.
    class BatchPool {
    private:
        std::shared_ptr<detail::Executor> executor_ptr;

        /// Runs the chunks given the number of elements, the chunk size and
        /// a function that handles how to run each chunk given a start and end.
        void run_chunks(std::size_t n_elems, std::size_t chunk_size,
                        const std::function<void(std::size_t, std::size_t)> &handler);

    public:
        /// Constructs a new batch pool with `n` threads.
        /// Requires `n` > 0, otherwise throws `std::invalid_argument`.
        explicit BatchPool(unsigned int n) : executor_ptr(std::make_shared<detail::Executor>(n)) {};

        /// Constructs a new batch pool that shares the given executor.
        explicit BatchPool(std::shared_ptr<detail::Executor> executor) : executor_ptr(std::move(executor)) {};

        /// Returns a shared pointer to the underlying executor, so that it can be shared with another pool.
        std::shared_ptr<detail::Executor> executor() const noexcept;

        /// Constructs a new batch pool
        /// with `std::thread::hardware_concurrency()` threads,
        /// defaulting to `crayon::detail::FALLBACK_THREADS` otherwise.
        BatchPool() : BatchPool(detail::default_threads()) {};

        /// Iterates through `args` and calls `fn` on each argument in args.
        /// The `chunk_size` parameter lets you control the number of elements
        /// in a chunk. Setting this to 0, (the default) chooses automatically.
        /// This is a blocking function, and will propagate the first exception
        /// thrown by a call to `fn`, after completing already running chunks
        /// and skipping the other chunks. Nested calls of this method may lead
        /// to deadlocking. `fn` must be safe to call simultaneously from many threads.
        template <typename F, typename R>
            requires detail::ElementwiseFn<F, R>
        void parallel_for_each(F &&fn, R &&args, std::size_t chunk_size = 0) {
            auto args_start = std::ranges::begin(args);

            run_chunks(std::ranges::size(args), chunk_size, [&, args_start](std::size_t start, std::size_t end) {
                for (std::size_t j = start; j < end; j++) {
                    fn(args_start[j]);
                }
            });
        }

        /// Iterates through `args` and calls `fn` on each argument in args.
        /// The `chunk_size` parameter lets you control the number of elements
        /// in a chunk. Setting this to 0, (the default) chooses automatically.
        /// Returns a vector of the results provided by the function,
        /// so `fn` should not return void. Use `BatchPool::parallel_for_each`
        /// instead, if `fn` returns void. This is a blocking function, and will
        /// propagate the first exception thrown by `fn`, after completing already
        /// running chunks and skipping the other chunks. Nested calls of this
        /// method may lead to deadlocking. `fn` must be safe to call
        /// simultaneously from many threads.
        template <typename F, typename R>
            requires detail::TransformFn<F, R>
        [[nodiscard]] auto parallel_transform(F &&fn, R &&args, std::size_t chunk_size = 0)
            -> std::vector<std::remove_cvref_t<detail::ElementRetType<F, R>>> {
            using RT = std::remove_cvref_t<detail::ElementRetType<F, R>>;

            auto n_elems = std::ranges::size(args);
            auto args_start = std::ranges::begin(args);

            if constexpr (std::default_initializable<RT> && std::assignable_from<RT &, detail::ElementRetType<F, R>> &&
                          (!std::same_as<RT, bool>)) {
                // We do not need to construct a temporary buffer, instead
                // we can just directly build in the return vector. Note that
                // bool cannot be used due to vector<bool> racing even on
                // different indices due to bitpacking in vector<bool>.
                std::vector<RT> out(n_elems);

                run_chunks(n_elems, chunk_size, [&](std::size_t start, std::size_t end) {
                    for (std::size_t i = start; i < end; i++) {
                        out[i] = fn(args_start[i]);
                    }
                });

                return out;
            } else {
                // Cannot use std::vector<bool> because you can potentially race
                // even whilst updating different indices due to bitpacking.
                std::vector<unsigned char> constructed(n_elems);
                std::allocator<RT> alloc;
                RT *buf = alloc.allocate(n_elems);

                // Declare the struct here because this is the only place it will be needed.
                // This struct has a custom destructor to clean up `buf` in all cases.
                struct BufferGuard {
                    RT *buf;
                    std::allocator<RT> alloc;
                    unsigned char *constructed;
                    std::size_t n;

                    ~BufferGuard() {
                        for (std::size_t i = 0; i < n; i++) {
                            if (constructed[i]) {
                                // There is an item here that needs destroying.
                                std::destroy_at(buf + i);
                            }
                        }
                        alloc.deallocate(buf, n);
                    }
                } guard{buf, alloc, constructed.data(), n_elems};

                run_chunks(n_elems, chunk_size, [&, args_start](std::size_t start, std::size_t end) {
                    for (std::size_t j = start; j < end; j++) {
                        std::construct_at(buf + j, fn(args_start[j]));
                        constructed[j] = 1;
                    }
                });

                std::vector<RT> out;
                out.reserve(n_elems);

                for (std::size_t j = 0; j < n_elems; j++) {
                    out.push_back(std::move(buf[j]));
                }

                return out;
            }
        }

        /// Destroys the batch pool. Should not be called whilst the pool is
        /// executing a job.
        ~BatchPool();

        /// This cannot be copied as copying is ambiguous.
        BatchPool(const BatchPool &) = delete;
        /// This cannot be copied as copying is ambiguous.
        BatchPool &operator=(const BatchPool &) = delete;

        BatchPool(BatchPool &&) noexcept = default;
        BatchPool &operator=(BatchPool &&) noexcept = default;
    };
} // namespace crayon

#endif // CRAYON_BATCH_POOL_H

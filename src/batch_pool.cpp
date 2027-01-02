#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <crayon/batch_pool.hpp>
#include <crayon/detail/concepts.hpp>
#include <crayon/detail/executor.hpp>
#include <cstddef>
#include <exception>
#include <functional>
#include <mutex>

namespace {
    struct BatchState {
        std::size_t remaining;
        std::mutex mutex;
        std::atomic<bool> failed{false};
        std::exception_ptr first_exception;
        std::condition_variable done;
    };

    inline constexpr std::size_t TASKS_PER_THREAD = 4;

    /// Returns the ceiling of a / b.
    inline std::size_t ceil_div(std::size_t a, std::size_t b) { return (a / b) + (a % b != 0); };

    /// Returns the default chunk size given the number of elements and threads.
    inline std::size_t default_chunk_size(std::size_t elements, std::size_t threads) {
        return std::max(static_cast<std::size_t>(1), ceil_div(elements, (TASKS_PER_THREAD * threads)));
    }
} // namespace

namespace crayon {
    std::shared_ptr<detail::Executor> BatchPool::executor() const noexcept { return this->executor_ptr; }

    void BatchPool::run_chunks(std::size_t n_elems, std::size_t chunk_size,
                               const std::function<void(std::size_t, std::size_t)> &handler) {
        chunk_size = chunk_size ? chunk_size : default_chunk_size(n_elems, executor_ptr->thread_count());
        std::size_t n_chunks = ceil_div(n_elems, chunk_size);

        BatchState state{};
        state.remaining = n_elems;
        std::vector<detail::Task> tasks;
        tasks.reserve(n_chunks);

        for (std::size_t i = 0; i < n_chunks; i++) {
            tasks.emplace_back([&, i]() {
                std::size_t start = i * chunk_size;
                std::size_t end = std::min(start + chunk_size, n_elems);

                if (!state.failed.load(std::memory_order_relaxed)) {
                    try {
                        handler(start, end);
                    } catch (...) {
                        std::lock_guard<std::mutex> lock(state.mutex);

                        if (!state.failed.load(std::memory_order_relaxed)) {
                            state.failed.store(true, std::memory_order_relaxed);
                            state.first_exception = std::current_exception();
                        }
                    }
                }

                std::lock_guard<std::mutex> lock(state.mutex);

                state.remaining -= end - start;
                if (state.remaining == 0) {
                    state.done.notify_one();
                }
            });
        }

        executor_ptr->post_batch(tasks);
        std::unique_lock<std::mutex> lock(state.mutex);
        state.done.wait(lock, [&]() { return state.remaining == 0; });
        if (state.first_exception) {
            std::rethrow_exception(state.first_exception);
        }
    }

    BatchPool::~BatchPool() = default;
} // namespace crayon

#ifndef CRAYON_EXECUTOR_H
#define CRAYON_EXECUTOR_H

#include <atomic>
#include <condition_variable>
#include <crayon/detail/constants.hpp>
#include <crayon/detail/task.hpp>
#include <crayon/detail/worker_deque.hpp>
#include <cstddef>
#include <span>
#include <thread>
#include <vector>

namespace crayon::detail {
    class Executor {
    private:
        unsigned int n_threads;
        std::vector<std::thread> threads;
        std::vector<WorkerDeque> worker_deques;
        std::atomic<bool> stopping{false};

        /// Represents if there is any work left.
        std::condition_variable work_cv;
        /// Represents if the executor has no remaining work.
        std::condition_variable done_cv;

        /// This must be acquired before reading/writing to the executor's state.
        std::mutex state_mutex;

        // Currently using round-robin to decide the next queue to post to.

        /// Stores which index to post the next task to.
        std::atomic<std::size_t> deque_idx{0};

        /// Advances the deque index and returns the old value.
        unsigned int advance_deque_idx();

        /// Does the work of the worker `index`.
        void worker_loop(std::size_t index);

        /// Stores the remaining number of tasks across all workers.
        std::size_t remaining = 0;
        /// Stores the number of queued tasks across all workers.
        /// Note `remaining` - `queued` == #tasks in progress.
        std::atomic<std::size_t> queued{0};
        /// Stores the number of sleeping threads.
        std::size_t sleeping = 0;

        /// Spins briefly and returns a hint of if there is work available.
        /// This helps avoiding repeated sleeping if work is being posted repeatedly.
        bool spin_for_work() const;

    public:
        /// Constructs a new executor with `n` threads.
        /// Requires `n` > 0, otherwise throws `std::invalid_argument`.
        explicit Executor(unsigned int n);

        /// Constructs a new executor
        /// with `std::thread::hardware_concurrency()` threads,
        /// defaulting to `crayon::detail::FALLBACK_THREADS` otherwise.
        Executor() : Executor(default_threads()) {};

        /// Posts a single task to the executor.
        /// Requires `task` to not be empty and not to let exceptions escape,
        /// as otherwise `std::terminate` is called. Must
        /// not be called whilst the executor is being destroyed.
        void post(Task task);

        /// Posts a batch of tasks to the executor.
        /// Each task must satisfy the rules of `post`. It does not wait
        /// for any of the tasks, and an empty span corresponds to a no-op.
        /// Elements are moved out of `tasks`, so are left empty in `tasks`.
        void post_batch(std::span<Task> tasks);

        /// Waits for the executor to complete all its tasks.
        /// This should not be called whilst the executor is being destroyed.
        void wait_idle();

        /// Returns the number of threads this executor uses.
        std::size_t thread_count() const noexcept;

        // The workers point back to the executor so it must never change address.
        Executor(const Executor &) = delete;
        Executor &operator=(const Executor &) = delete;
        Executor(Executor &&) = delete;
        Executor &operator=(Executor &&) = delete;

        /// Blocks whilst all the remaining tasks complete.
        ~Executor();
    };

} // namespace crayon::detail

#endif // CRAYON_EXECUTOR_H

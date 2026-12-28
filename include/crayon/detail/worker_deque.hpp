#ifndef CRAYON_WORKER_DEQUE_H
#define CRAYON_WORKER_DEQUE_H

#include <crayon/detail/task.hpp>
#include <cstddef>
#include <deque>
#include <mutex>
#include <optional>
#include <span>

namespace crayon::detail {
    class WorkerDeque {
    private:
        mutable std::mutex mutex;
        std::deque<Task> tasks;

    public:
        WorkerDeque() = default;

        /// Pushes a new task on the back of this queue.
        void push(Task new_task);

        /// Pushes a batch of tasks at once on the back of this queue.
        void push_batch(std::span<Task> new_tasks);

        /// Attempts to steal a task from the front of the queue,
        /// returning nullopt if there is no remaining tasks.
        /// This is called by other threads.
        std::optional<Task> steal();

        /// Attempts to take a task from the back of the queue,
        /// returning nullopt if there is no remaining tasks.
        std::optional<Task> pop();

        /// Returns whether the queue is empty.
        bool empty() const;

        /// Returns the size of the queue.
        std::size_t size() const;
    };
} // namespace crayon::detail

#endif // CRAYON_WORKER_DEQUE_H

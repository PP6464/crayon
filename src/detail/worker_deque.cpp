#include <crayon/detail/worker_deque.hpp>
#include <deque>
#include <mutex>
#include <cstddef>

namespace crayon::detail {
    void WorkerDeque::push(Task new_task) {
        std::lock_guard<std::mutex> lock(mutex);
        tasks.push_back(std::move(new_task));
    }

    void WorkerDeque::push_batch(std::span<Task> new_tasks) {
        std::lock_guard<std::mutex> lock(mutex);

        for (auto &t: new_tasks) {
            tasks.push_back(std::move(t));
        } 
    }

    std::optional<Task> WorkerDeque::steal() {
        std::lock_guard<std::mutex> lock(mutex);

        if (tasks.empty()) {
            return {};
        } else {
            Task front = std::move(tasks.front());
            tasks.pop_front();
            return {std::move(front)};
        }
    }

    std::optional<Task> WorkerDeque::pop() {
        std::lock_guard<std::mutex> lock(mutex);

        if (tasks.empty()) {
            return {};
        } else {
            Task back = std::move(tasks.back());
            tasks.pop_back();
            return {std::move(back)};
        }
    }

    bool WorkerDeque::empty() const {
        std::lock_guard<std::mutex> lock(mutex);

        return tasks.empty();
    }

    std::size_t WorkerDeque::size() const {
        std::lock_guard<std::mutex> lock(mutex);

        return tasks.size();
    }
} // namespace crayon::detail

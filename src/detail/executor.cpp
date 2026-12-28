#include <atomic>
#include <cassert>
#include <crayon/detail/executor.hpp>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace crayon::detail {
    Executor::Executor(unsigned int n) : n_threads(n), worker_deques(n) {
        if (n == 0) {
            throw std::invalid_argument(
                "Number of threads must be greater than 0");
        }

        threads.reserve(n_threads);
        for (size_t i = 0; i < n_threads; i++) {
            threads.emplace_back(&Executor::worker_loop, this, i);
        }
    }

    unsigned int Executor::advance_deque_idx() {
        unsigned int cur = deque_idx.load();

        while (true) {
            unsigned int next = cur + 1 == n_threads ? 0 : cur + 1;

            if (deque_idx.compare_exchange_weak(cur, next,
                                                std::memory_order_relaxed,
                                                std::memory_order_relaxed)) {
                return cur;
            }
        }
    }

    void Executor::post(Task task) {
        assert(task && "Task must not be empty");
        worker_deques[advance_deque_idx()].push(std::move(task));
    }

    void Executor::post_batch(std::span<Task> tasks) {
// Only assert each task is not empty in debug mode
#ifndef NDEBUG
        for (const auto &task : tasks) {
            assert(task && "One of the provided tasks is empty");
        }
#endif // NDEBUG

        std::size_t tasks_for_each = tasks.size() / n_threads;

        // Push `tasks_for_each` tasks onto every thread
        for (std::size_t i = 0; i < n_threads; i++) {
            worker_deques[i].push_batch(
                tasks.subspan(i * tasks_for_each, tasks_for_each));
        }

        // Post each of the remaining tasks.
        for (std::size_t i = n_threads * tasks_for_each; i < tasks.size();
             i++) {
            worker_deques[advance_deque_idx()].push(std::move(tasks[i]));
        }
    }

    void Executor::worker_loop(std::size_t index) {
        std::cout << index << "\n";
    }

    Executor::~Executor() {
        for (auto &thread : threads) {
            thread.join();
        }
    };
} // namespace crayon::detail

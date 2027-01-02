#include <algorithm>
#include <atomic>
#include <cassert>
#include <crayon/detail/executor.hpp>
#include <cstddef>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <utility>

namespace {
    constexpr int SPIN_ITERATIONS = 64; // Number of iterations on which to only relax the CPU.
    constexpr int YIELD_ITERATIONS = 64; // Number of iterations on which to yield the CPU.

    inline void cpu_relax() noexcept {
#if defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#elif defined(__aarch64__)
        __asm__ __volatile__("yield");
#endif
    }
} // namespace

namespace crayon::detail {
    Executor::Executor(unsigned int n) : n_threads(n), worker_deques(n) {
        if (n == 0) {
            throw std::invalid_argument("Number of threads must be greater than 0");
        }

        threads.reserve(n_threads);
        for (size_t i = 0; i < n_threads; i++) {
            threads.emplace_back(&Executor::worker_loop, this, i);
        }
    }

    unsigned int Executor::advance_deque_idx() {
        std::size_t cur = deque_idx.load(std::memory_order_relaxed);

        while (true) {
            std::size_t next = cur + 1 == n_threads ? 0 : cur + 1;

            if (deque_idx.compare_exchange_weak(cur, next, std::memory_order_relaxed, std::memory_order_relaxed)) {
                return cur;
            }
        }
    }

    bool Executor::spin_for_work() const {
        for (int i = 0; i < SPIN_ITERATIONS + YIELD_ITERATIONS; ++i) {
            if (stopping.load(std::memory_order_acquire)) {
                return false; // let the normal path handle shutdown
            }
            if (queued.load(std::memory_order_acquire) > 0) {
                return true;
            }
            if (i < SPIN_ITERATIONS) {
                cpu_relax();
            } else {
                std::this_thread::yield();
            }
        }
        return false;
    }

    void Executor::post(Task task) {
        {
            std::lock_guard<std::mutex> lock(state_mutex);

            // Assert that we are not stopping
            assert(!stopping.load(std::memory_order_acquire) &&
                   "Posting a task whilst the executor is being destroyed is not allowed");

            assert(task && "Task must not be empty");
            worker_deques[advance_deque_idx()].push(std::move(task));

            // Increment `remaining` and `queued` as one new task has been added.
            remaining++;
            queued++;
        }

        // After this point the lock is dropped, so a waking thread isn't
        // immediately blocked whilst contending for `state_mutex`.

        // Notify only one sleeping worker
        work_cv.notify_one();
    }

    void Executor::post_batch(std::span<Task> tasks) {
        std::size_t to_wake = 0; // #threads to wake up

        {
            std::lock_guard<std::mutex> lock(state_mutex);

            // Assert that we are not stopping
            assert(!stopping.load(std::memory_order_acquire) &&
                   "Posting a batch task whilst the executor is being destroyed is not allowed");

            // The `task` variable may be unused because asserts are removed if NDEBUG
            // is true. This annotation ensures that builds with -Werror do not fail
            // due to the above, so that the entire loop can eventually be removed.
            for ([[maybe_unused]] const auto &task : tasks) {
                // Whilst asserts are only added in debug mode, as this
                // body will be empty otherwise, the entire loop will be
                // removed, so we do not need to check NDEBUG.
                assert(task && "One of the provided tasks is empty");
            }

            std::size_t tasks_for_each = tasks.size() / n_threads;

            // Push `tasks_for_each` tasks onto every thread
            for (std::size_t i = 0; i < n_threads; i++) {
                worker_deques[i].push_batch(tasks.subspan(i * tasks_for_each, tasks_for_each));
            }

            // Post each of the remaining tasks.
            for (std::size_t i = n_threads * tasks_for_each; i < tasks.size(); i++) {
                worker_deques[advance_deque_idx()].push(std::move(tasks[i]));
            }

            // Add to `remaining` and `queued`
            remaining += tasks.size();
            queued += tasks.size();

            to_wake = std::min(sleeping, tasks.size());
        }

        // After this point the lock is dropped so there is less immediate
        // contention for `state_mutex` among the newly woken workers.

        // Notify sleeping workers
        for (unsigned int i = 0; i < to_wake; i++) {
            work_cv.notify_one();
        }
    }

    void Executor::wait_idle() {
        std::unique_lock<std::mutex> lock(state_mutex);

        done_cv.wait(lock, [&] { return remaining == 0; });
    }

    void Executor::worker_loop(std::size_t index) {
        // Throughout this code, we assume the tasks in the deques
        // are callable, and this is enforced by `post`/`post_batch`.

        while (true) {
            std::optional<Task> task;

            // Check if we have a task to do;
            task = worker_deques[index].pop();

            if (!task.has_value()) {
                // Try stealing from another worker.
                for (unsigned int c = 1; c < n_threads; c++) {
                    // Check at `(index + c) % n_threads` so that not all threads
                    // try to start stealing from index 0, reducing contention.
                    unsigned int check_at = (index + c) % n_threads;

                    task = worker_deques[check_at].steal();

                    if (task.has_value() && task.value()) {
                        // Successfully stole a task.
                        break;
                    }
                }
            }

            if (task.has_value()) {
                // Decrement `queued` before doing the task.
                {
                    std::lock_guard<std::mutex> lock(state_mutex);
                    queued--;
                }

                task.value()();
                // Destroy the task now, so its captures are released straight away rather than
                // when this worker next wakes. Doing this before decrementing `remaining` also
                // means that `wait_idle()` only returns once every task's captures are gone.
                task.reset();

                // Now decrement `remaining` and notify `done_cv` if we are done.
                bool done = false;
                {
                    std::lock_guard<std::mutex> lock(state_mutex);
                    done = --remaining == 0;
                }

                if (done) {
                    // All tasks have been completed - also, we notify here, outside of the
                    // `state_mutex` lock guard to reduce immediate contention for it.
                    done_cv.notify_all();
                }
            }

            // Wait for some work
            if (spin_for_work()) {
                continue; // There is most likely some work, so we can avoid waiting.
            }

            std::unique_lock<std::mutex> lock(state_mutex);
            sleeping++; // This thread is about to sleep
            work_cv.wait(lock, [&] { return stopping || queued > 0; });
            sleeping--; // The thread has woken up

            if (queued > 0) {
                // There is some work available to do/steal.
                continue;
            }

            if (stopping) {
                // Terminate as there is no more work left and we are stopping.
                break;
            }
        }
    }

    Executor::~Executor() {
        // Set `stopping` to true, so that no new tasks can be posted.
        {
            std::lock_guard<std::mutex> lock(state_mutex);
            stopping.store(true, std::memory_order_release);
            // `lock` is now dropped, so `state_mutex` is released.
        }

        // Notify all sleeping workers so that they can terminate.
        work_cv.notify_all();

        // Join all threads
        for (auto &thread : threads) {
            thread.join();
        }
    };

    std::size_t Executor::thread_count() const noexcept { return static_cast<std::size_t>(n_threads); }
} // namespace crayon::detail

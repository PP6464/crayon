#ifndef CRAYON_TASK_H
#define CRAYON_TASK_H

#include <cassert>
#include <concepts>
#include <memory>
#include <type_traits>
#include <utility>

namespace crayon::detail {
    // Represents a task that can be posted to an executor.
    class Task {
    private:
        class Callable {
        public:
            virtual void call() = 0;
            virtual ~Callable() = default;
        };

        /// This class holds the function to call.
        /// The template type for the function is here
        /// so that `Task` does not take any type parameters,
        /// which allows us to have data structures with
        /// just `Tasks` in them, as opposed to needing to be
        /// generic which would violate the uniform type
        /// requirement for elements in a data structure.
        template <typename F> class Model final : public Callable {
            F fn;

        public:
            explicit Model(F f) : fn(std::move(f)) {};

            void call() override { static_cast<void>(fn()); }
        };

        std::unique_ptr<Callable> callable;

    public:
        /// Instantiates an empty task.
        Task() = default;

        template <typename F>
            requires(!std::same_as<std::decay_t<F>, Task>) &&
                    std::invocable<std::decay_t<F> &> &&
                    std::constructible_from<std::decay_t<F>, F>
        Task(F &&f)
            : callable(std::make_unique<Model<std::decay_t<F>>>(
                  std::forward<F>(f))) {}

        // The task should be movable
        Task(Task &&) noexcept = default;
        Task &operator=(Task &&) noexcept = default;

        // Tasks should not be copied.
        Task(const Task &) = delete;
        Task &operator=(const Task &) = delete;

        // Check if the task holds anything
        explicit operator bool() const noexcept { return callable != nullptr; }

        // Call the task
        void operator()() {
            assert(callable != nullptr &&
                   "The task called should not be empty");
            callable->call();
        }
    };
} // namespace crayon::detail

#endif // CRAYON_TASK_H

#include <crayon/crayon.hpp>
#include <crayon/detail/task.hpp>

#include <gtest/gtest.h>

TEST(Task, DefaultConstructedIsEmpty) {
    crayon::detail::Task t;

    EXPECT_FALSE(t);
}

TEST(Task, MovedFromIsEmpty) {
    crayon::detail::Task a([]() {});
    crayon::detail::Task b = std::move(a);

    EXPECT_FALSE(a); // NOLINT(bugprone-use-after-move): checking the moved-from
                     // state on purpose
    EXPECT_TRUE(b);
}

TEST(TaskDeathTest, CallingEmptyTaskFails) {
#ifdef NDEBUG
    GTEST_SKIP() << "Task's emptiness check is an assert so compiled out by NDEBUG\n";
#else
    crayon::detail::Task t;
    EXPECT_DEATH({ t(); }, "should not be empty");
#endif
}

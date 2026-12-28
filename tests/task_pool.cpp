#include <crayon/task_pool.hpp>

#include <gtest/gtest.h>

#include <stdexcept>

// The constructor should throw when given 0 threads, but not when given a
// positive number. The default constructor should always pick a positive
// number.

TEST(TaskPool, ZeroThreadsThrows) {
    EXPECT_THROW({ crayon::TaskPool(0); }, std::invalid_argument);
}

TEST(TaskPool, PositiveThreadsDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::TaskPool(4); });
}

TEST(TaskPool, DefaultConstructorDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::TaskPool(); });
}

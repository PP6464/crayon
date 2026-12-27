#include <crayon/crayon.hpp>
#include <crayon/detail/executor.hpp>

#include <gtest/gtest.h>
#include <stdexcept>

// Test the constructors of the pools and executor to ensure
// they throw an error when 0 threads are given but not for a 
// positive number of threads, and for the default constructors,
// which should pass in a positive number of threads.

/*
-------------------------------------------------
* Executor
-------------------------------------------------
*/

TEST(Executor, ZeroThreadsThrows) {
    EXPECT_THROW({ crayon::detail::Executor(0); }, std::invalid_argument);
}

TEST(Executor, PositiveThreadsDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::detail::Executor(4); });
}

TEST(Executor, DefaultConstructorDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::detail::Executor(); });
}

/*
-------------------------------------------------
* Batch pool
-------------------------------------------------
*/

TEST(BatchPool, ZeroThreadsThrows) {
    EXPECT_THROW({ crayon::BatchPool(0); }, std::invalid_argument);
}

TEST(BatchPool, PositiveThreadsDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::BatchPool(4); });
}

TEST(BatchPool, DefaultConstructorDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::BatchPool(); });
}

/*
-------------------------------------------------
* Task pool
-------------------------------------------------
*/

TEST(TaskPool, ZeroThreadsThrows) {
    EXPECT_THROW({ crayon::TaskPool(0); }, std::invalid_argument);
}

TEST(TaskPool, PositiveThreadsDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::TaskPool(4); });
}

TEST(TaskPool, DefaultConstructorDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::TaskPool(); });
}


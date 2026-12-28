#include <crayon/batch_pool.hpp>

#include <gtest/gtest.h>

#include <stdexcept>

// The constructor should throw when given 0 threads, but not when given a
// positive number. The default constructor should always pick a positive
// number.

TEST(BatchPool, ZeroThreadsThrows) {
    EXPECT_THROW({ crayon::BatchPool(0); }, std::invalid_argument);
}

TEST(BatchPool, PositiveThreadsDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::BatchPool(4); });
}

TEST(BatchPool, DefaultConstructorDoesNotThrow) {
    EXPECT_NO_THROW({ crayon::BatchPool(); });
}

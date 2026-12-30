include(FetchContent)

FetchContent_Declare(
    googletest
    GIT_REPOSITORY https://github.com/google/googletest.git
    GIT_TAG        v1.18.0
    GIT_SHALLOW    TRUE
)
# Use the same C runtime as the rest of the project on MSVC.
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
# Don't install GoogleTest along with crayon.
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

add_executable(crayon_tests
    batch_pool.cpp
    task_pool.cpp
    detail/executor.cpp
    detail/task.cpp
    detail/worker_deque.cpp
)
target_link_libraries(crayon_tests PRIVATE crayon::crayon GTest::gtest_main)
crayon_set_warnings(crayon_tests)

# Registers each TEST() with CTest individually, by asking the built
# executable for its test list. Each test fails after 60 seconds, so that a
# deadlock or lost wake-up shows up as a failure instead of a hang.
include(GoogleTest)
gtest_discover_tests(crayon_tests PROPERTIES TIMEOUT 60)

cmake_minimum_required(VERSION 3.21)
project(crayon VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(CRAYON_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)
option(CRAYON_BUILD_TESTS "Build crayon's tests" ${PROJECT_IS_TOP_LEVEL})
option(CRAYON_BUILD_BENCHMARKS "Build crayon's benchmarks" ${PROJECT_IS_TOP_LEVEL})
option(CRAYON_BUILD_EXAMPLES "Build crayon's examples" ${PROJECT_IS_TOP_LEVEL})

# Applies crayon's warning policy to one of its own targets (library, tests,
# benchmarks, examples). PRIVATE, so it never reaches targets that link against crayon.
function(crayon_set_warnings target)
    target_compile_options(${target} PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic>
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
    )
    if(CRAYON_WARNINGS_AS_ERRORS)
        target_compile_options(${target} PRIVATE
            $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Werror>
            $<$<CXX_COMPILER_ID:MSVC>:/WX>
        )
    endif()
endfunction()

add_library(crayon src/batch_pool.cpp src/task_pool.cpp src/detail/executor.cpp src/detail/worker_deque.cpp)
add_library(crayon::crayon ALIAS crayon)

crayon_set_warnings(crayon)

target_include_directories(crayon
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_features(crayon PUBLIC cxx_std_20)

if(CRAYON_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(CRAYON_BUILD_BENCHMARKS)
    add_subdirectory(benchmarks)
endif()

# After the tests, so that enable_testing() has run and the examples can be
# registered with CTest.
if(CRAYON_BUILD_EXAMPLES)
    add_subdirectory(examples)
endif()

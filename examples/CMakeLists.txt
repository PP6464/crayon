# Each example is its own small program, built against crayon's public API
# only, so that it can be read and copied on its own.
set(CRAYON_EXAMPLES
    task_pool
    batch_pool
    shared_executor
)

foreach(name IN LISTS CRAYON_EXAMPLES)
    add_executable(crayon_example_${name} ${name}.cpp)
    target_link_libraries(crayon_example_${name} PRIVATE crayon::crayon)
    crayon_set_warnings(crayon_example_${name})

    # Run every example as a test when the tests are built, so that the
    # examples keep compiling and working as the library changes. Each one
    # exits with a non-zero code if its results are wrong.
    # `ctest -L example` (or `just test -L example`) runs only these.
    if(CRAYON_BUILD_TESTS)
        add_test(NAME example.${name} COMMAND crayon_example_${name})
        set_tests_properties(example.${name} PROPERTIES LABELS example TIMEOUT 60)
    endif()
endforeach()

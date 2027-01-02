# Short commands on top of CMakePresets.json. The presets stay the source of
# truth; every recipe here is a thin call to cmake or ctest.
#
# Extra arguments are passed straight through, e.g.
#   just test -R Crayon
#   just bench --benchmark_filter=BM_Executor

# Pass recipe arguments to the shell as "$@", so quoting is preserved.
set positional-arguments

# List the available recipes
default:
    @just --list

# Configure a preset's build directory (debug or release)
configure preset="debug":
    cmake --preset "$1"

# Build a preset, configuring it first if it never was (debug or release)
build preset="debug":
    test -f "build-$1/CMakeCache.txt" || cmake --preset "$1"
    cmake --build --preset "$1"

# Build and run the tests in the debug build; arguments go to ctest
test *args: (build "debug")
    ctest --preset debug "$@"

# Build and run the tests in the release build; arguments go to ctest
test-release *args: (build "release")
    ctest --preset release "$@"

# Build and run the benchmarks in the release build; arguments go to Google Benchmark
bench *args: (build "release")
    ./build-release/benchmarks/crayon_benchmarks "$@"

# Build and run one example in the debug build, e.g. `just example task_pool`
example name *args: (build "debug")
    name="$1"; shift; ./build-debug/examples/crayon_example_"$name" "$@"

# Delete a preset's build outputs, keeping its configuration (debug or release)
clean preset="debug":
    cmake --build --preset "$1" --target clean

# Reconfigure a preset from scratch, e.g. after removing a cache variable
fresh preset="debug":
    cmake --preset "$1" --fresh

# Format every .cpp/.hpp file in the source folders in place, using .clang-format
format:
    find include src tests benchmarks examples -type f \( -name '*.cpp' -o -name '*.hpp' \) -print0 | xargs -0 -r clang-format -i

# Delete all build directories, including downloaded dependencies
distclean:
    rm -rf build-debug build-release

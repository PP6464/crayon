cmake_minimum_required(VERSION 3.21)
project(crayon LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(crayon src/crayon.cpp)
add_library(crayon::crayon ALIAS crayon)

option(CRAYON_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" ON)

target_compile_options(crayon PRIVATE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic>
    $<$<CXX_COMPILER_ID:MSVC>:/W4>
)

if(CRAYON_WARNINGS_AS_ERRORS)
    target_compile_options(crayon PRIVATE
        $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Werror>
        $<$<CXX_COMPILER_ID:MSVC>:/WX>
    )
endif()

target_include_directories(crayon
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_features(crayon PUBLIC cxx_std_20)

cmake_minimum_required(VERSION 3.21)
project(crayon LANGUAGES CXX)

add_library(crayon src/crayon.cpp)

target_include_directories(crayon
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/src>
)
target_compile_features(crayon PUBLIC cxx_std_17)


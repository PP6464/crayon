cmake_minimum_required(VERSION 3.21)
project(crayon LANGUAGES CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_library(crayon src/crayon.cpp)
add_library(crayon::crayon ALIAS crayon)

target_include_directories(crayon
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_compile_features(crayon PUBLIC cxx_std_20)

cmake_minimum_required(VERSION 3.20)
project(mk2jni LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Núcleo C++ compartido con Windows (core/), sin pruebas ni demo.
set(MK2_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(MK2_BUILD_DEMO OFF CACHE BOOL "" FORCE)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../../../core ${CMAKE_BINARY_DIR}/mk2core)

add_library(mk2jni SHARED jni_bridge.cpp jni_library.cpp)
target_compile_options(mk2jni PRIVATE -Wall -Wextra)
target_link_libraries(mk2jni PRIVATE mk2_amidi mk2_aaudio mk2 log android)

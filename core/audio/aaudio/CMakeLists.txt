cmake_minimum_required(VERSION 3.16)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(mk2_aaudio_standalone CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

if(ANDROID)
    # AAudio existe desde Android 8.0 (API 26).
    if(ANDROID_PLATFORM_LEVEL AND ANDROID_PLATFORM_LEVEL LESS 26)
        message(STATUS "mk2_aaudio omitido: AAudio requiere ANDROID_PLATFORM >= android-26 (actual ${ANDROID_PLATFORM_LEVEL})")
    else()
        add_library(mk2_aaudio STATIC
            aaudio_device.cpp aaudio_device.hpp
            aaudio_input.cpp aaudio_input.hpp
            ../input_convert.hpp)
        target_include_directories(mk2_aaudio PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/..
            ${CMAKE_CURRENT_SOURCE_DIR}/../../include)
        target_compile_features(mk2_aaudio PUBLIC cxx_std_17)
        target_compile_options(mk2_aaudio PRIVATE -Wall -Wextra -Wpedantic)
        target_link_libraries(mk2_aaudio PUBLIC aaudio log)
    endif()
endif()

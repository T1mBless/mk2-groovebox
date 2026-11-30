cmake_minimum_required(VERSION 3.16)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(mk2_wasapi_standalone CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    if(MSVC)
        add_compile_options(/W4 /permissive- /utf-8)
    endif()
endif()

if(WIN32)
    add_library(mk2_wasapi STATIC
        wasapi_device.cpp wasapi_device.hpp
        wasapi_input.cpp wasapi_input.hpp
        ../input_convert.hpp)
    target_include_directories(mk2_wasapi PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/..
        ${CMAKE_CURRENT_SOURCE_DIR}/../../include)
    target_compile_features(mk2_wasapi PUBLIC cxx_std_17)
    target_link_libraries(mk2_wasapi PUBLIC ole32 avrt uuid)

    add_executable(wasapi_tone wasapi_tone.cpp)
    target_link_libraries(wasapi_tone PRIVATE mk2_wasapi)

    add_executable(wasapi_selftest wasapi_selftest.cpp)
    target_link_libraries(wasapi_selftest PRIVATE mk2_wasapi)

    # Captura: --list solo enumera; --run abre el microfono (explicito).
    add_executable(wasapi_input_selftest wasapi_input_selftest.cpp)
    target_link_libraries(wasapi_input_selftest PRIVATE mk2_wasapi)

    # Conversion de formatos de captura (logica pura, sin dispositivos).
    add_executable(test_input_convert ../test_input_convert.cpp ../input_convert.hpp)
    target_include_directories(test_input_convert PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
    if(NOT MSVC)
        target_compile_options(test_input_convert PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

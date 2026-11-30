# Transporte AMidi (Android, API 29+) y prueba portable del troceador MIDI.
#
# Prueba en Windows (sin Android), desde D:\Software Solutions\Midi:
#   cmake -S core/transport/amidi -B core/build-midisplit
#   cmake --build core/build-midisplit --config Release
#   core\build-midisplit\Release\test_midi_split.exe
cmake_minimum_required(VERSION 3.16)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(mk2_amidi_standalone CXX)
    set(CMAKE_CXX_STANDARD 17)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
    if(MSVC)
        add_compile_options(/W4 /permissive- /utf-8)
    endif()
endif()

if(ANDROID)
    # AMidi existe desde Android 10 (API 29): por debajo no se crea el target.
    if(ANDROID_PLATFORM_LEVEL AND ANDROID_PLATFORM_LEVEL LESS 29)
        message(STATUS "mk2_amidi omitido: AMidi requiere ANDROID_PLATFORM >= android-29 (actual ${ANDROID_PLATFORM_LEVEL})")
    else()
        add_library(mk2_amidi STATIC amidi_transport.cpp amidi_transport.hpp midi_split.hpp)
        target_include_directories(mk2_amidi PUBLIC
            ${CMAKE_CURRENT_SOURCE_DIR}
            ${CMAKE_CURRENT_SOURCE_DIR}/../../include)
        target_compile_features(mk2_amidi PUBLIC cxx_std_17)
        target_compile_options(mk2_amidi PRIVATE -Wall -Wextra -Wpedantic)
        target_link_libraries(mk2_amidi PUBLIC amidi log)
        if(TARGET mk2)
            target_link_libraries(mk2_amidi PUBLIC mk2)
        endif()
    endif()
else()
    add_executable(test_midi_split test_midi_split.cpp midi_split.hpp)
    target_include_directories(test_midi_split PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    if(NOT MSVC)
        target_compile_options(test_midi_split PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME mk2_midi_split COMMAND test_midi_split)
endif()

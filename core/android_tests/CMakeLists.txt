# Proyecto standalone para compilar en cruzado los backends Android (AMidi y AAudio)
# y el ejecutable de prueba aaudio_selftest. No necesita el CMakeLists raíz de core.
cmake_minimum_required(VERSION 3.16)
project(mk2_android_tests CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_subdirectory(../transport/amidi amidi)
add_subdirectory(../audio/aaudio aaudio)

if(TARGET mk2_aaudio)
    add_executable(aaudio_selftest aaudio_selftest.cpp)
    target_link_libraries(aaudio_selftest PRIVATE mk2_aaudio)
    target_compile_options(aaudio_selftest PRIVATE -Wall -Wextra -Wpedantic)

    # Captura: sin --run no abre el microfono.
    add_executable(aaudio_input_selftest aaudio_input_selftest.cpp)
    target_link_libraries(aaudio_input_selftest PRIVATE mk2_aaudio)
    target_compile_options(aaudio_input_selftest PRIVATE -Wall -Wextra -Wpedantic)
endif()

# Conversion de formatos de captura (logica pura; se puede ejecutar en el dispositivo).
add_executable(test_input_convert ../audio/test_input_convert.cpp)
target_include_directories(test_input_convert PRIVATE ../audio)
target_compile_options(test_input_convert PRIVATE -Wall -Wextra -Wpedantic)

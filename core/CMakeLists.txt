cmake_minimum_required(VERSION 3.20)
project(mk2 VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(MK2_BUILD_TESTS "Compilar las pruebas" ON)
option(MK2_BUILD_DEMO "Compilar la demo (solo Windows)" ON)
option(MK2_BUILD_LCD_SHOTS "Compilar la herramienta que genera las capturas del LCD para el manual" OFF)

function(mk2_set_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic)
  endif()
endfunction()

# --- Librería portable (sin dependencias de plataforma) ---
add_library(mk2 STATIC
  src/protocol.cpp
  src/png.cpp
  src/framebuffer.cpp
  src/device.cpp
  src/engine/sample.cpp
  src/engine/sampler.cpp
  src/engine/bake.cpp
  src/engine/sample_edit.cpp
  src/engine/stretch.cpp
  src/engine/sequence.cpp
  src/engine/engine.cpp
  src/engine/fx.cpp
  src/engine/beatfx.cpp
  src/engine/test_kit.cpp
  src/engine/kit_loader.cpp
  app/groovebox.cpp
  app/sample_recorder.cpp
  app/sample_recorder.hpp
  app/json_mini.cpp
  app/project_io.cpp
  app/fs_media_library.cpp
  app/json_mini.hpp
  app/project_io.hpp
  app/fs_media_library.hpp
  include/mk2/app/media_library.hpp
  include/mk2/engine/sample.hpp
  include/mk2/engine/spsc_queue.hpp
  include/mk2/engine/audio_ring.hpp
  include/mk2/engine/svf.hpp
  include/mk2/engine/sampler.hpp
  include/mk2/engine/bake.hpp
  include/mk2/engine/sample_edit.hpp
  include/mk2/engine/stretch.hpp
  include/mk2/engine/sequence.hpp
  include/mk2/engine/engine.hpp
  include/mk2/engine/fx.hpp
  include/mk2/engine/beatfx.hpp
  include/mk2/engine/test_kit.hpp
  include/mk2/engine/kit_loader.hpp
  include/mk2/app/groovebox.hpp
  include/mk2/app/mk2play_ui.hpp
  include/mk2/app/lcd_c.hpp
  include/mk2/protocol.hpp
  include/mk2/png.hpp
  include/mk2/framebuffer.hpp
  include/mk2/transport.hpp
  include/mk2/device.hpp)
target_include_directories(mk2 PUBLIC include app)
mk2_set_warnings(mk2)

# --- Transporte WinMM (solo Windows) ---
if(WIN32)
  add_library(mk2_winmm STATIC
    transport/winmm/winmm_transport.cpp
    transport/winmm/winmm_transport.hpp)
  target_include_directories(mk2_winmm PUBLIC transport/winmm)
  target_link_libraries(mk2_winmm PUBLIC mk2 winmm)
  mk2_set_warnings(mk2_winmm)

  # --- Backend de audio WASAPI (mk2_wasapi, wasapi_tone, wasapi_selftest) ---
  add_subdirectory(audio/wasapi)
endif()

# --- Backends Android (AMidi requiere API 29, AAudio API 26; cada uno se omite si no aplica) ---
if(ANDROID)
  add_subdirectory(transport/amidi)
  add_subdirectory(audio/aaudio)
endif()

if(MK2_BUILD_TESTS)
  enable_testing()
  add_executable(mk2_tests tests/test_main.cpp)
  target_link_libraries(mk2_tests PRIVATE mk2)
  target_include_directories(mk2_tests PRIVATE demo)
  target_compile_definitions(mk2_tests PRIVATE
    MK2_TEST_OUT_DIR="${CMAKE_BINARY_DIR}")
  mk2_set_warnings(mk2_tests)
  add_test(NAME mk2_tests COMMAND mk2_tests)

  add_executable(mk2_engine_tests tests/test_engine.cpp)
  target_link_libraries(mk2_engine_tests PRIVATE mk2)
  if(NOT MSVC)
    find_package(Threads REQUIRED)
    target_link_libraries(mk2_engine_tests PRIVATE Threads::Threads)
  endif()
  target_compile_definitions(mk2_engine_tests PRIVATE
    MK2_TEST_OUT_DIR="${CMAKE_BINARY_DIR}")
  mk2_set_warnings(mk2_engine_tests)
  add_test(NAME mk2_engine_tests COMMAND mk2_engine_tests)

  add_executable(mk2_fx_tests tests/test_fx.cpp)
  target_link_libraries(mk2_fx_tests PRIVATE mk2)
  if(NOT MSVC)
    find_package(Threads REQUIRED)
    target_link_libraries(mk2_fx_tests PRIVATE Threads::Threads)
  endif()
  mk2_set_warnings(mk2_fx_tests)
  add_test(NAME mk2_fx_tests COMMAND mk2_fx_tests)

  add_executable(mk2_beatfx_tests tests/test_beatfx.cpp)
  target_link_libraries(mk2_beatfx_tests PRIVATE mk2)
  if(NOT MSVC)
    find_package(Threads REQUIRED)
    target_link_libraries(mk2_beatfx_tests PRIVATE Threads::Threads)
  endif()
  mk2_set_warnings(mk2_beatfx_tests)
  add_test(NAME mk2_beatfx_tests COMMAND mk2_beatfx_tests)

  add_executable(mk2_sequencer_tests tests/test_sequencer.cpp)
  target_link_libraries(mk2_sequencer_tests PRIVATE mk2)
  if(NOT MSVC)
    find_package(Threads REQUIRED)
    target_link_libraries(mk2_sequencer_tests PRIVATE Threads::Threads)
  endif()
  mk2_set_warnings(mk2_sequencer_tests)
  add_test(NAME mk2_sequencer_tests COMMAND mk2_sequencer_tests)

  add_executable(mk2_groovebox_tests tests/test_groovebox.cpp)
  target_link_libraries(mk2_groovebox_tests PRIVATE mk2)
  if(NOT MSVC)
    find_package(Threads REQUIRED)
    target_link_libraries(mk2_groovebox_tests PRIVATE Threads::Threads)
  endif()
  target_compile_definitions(mk2_groovebox_tests PRIVATE
    MK2_TEST_OUT_DIR="${CMAKE_BINARY_DIR}")
  mk2_set_warnings(mk2_groovebox_tests)
  add_test(NAME mk2_groovebox_tests COMMAND mk2_groovebox_tests)

  add_executable(mk2_recin_tests tests/test_recin.cpp)
  target_link_libraries(mk2_recin_tests PRIVATE mk2)
  if(NOT MSVC)
    find_package(Threads REQUIRED)
    target_link_libraries(mk2_recin_tests PRIVATE Threads::Threads)
  endif()
  mk2_set_warnings(mk2_recin_tests)
  add_test(NAME mk2_recin_tests COMMAND mk2_recin_tests)

  add_executable(mk2_library_tests tests/test_library.cpp)
  target_link_libraries(mk2_library_tests PRIVATE mk2)
  target_compile_definitions(mk2_library_tests PRIVATE
    MK2_TEST_OUT_DIR="${CMAKE_BINARY_DIR}")
  mk2_set_warnings(mk2_library_tests)
  add_test(NAME mk2_library_tests COMMAND mk2_library_tests)
endif()

if(MK2_BUILD_DEMO AND WIN32)
  add_executable(mk2demo demo/mk2demo.cpp)
  target_link_libraries(mk2demo PRIVATE mk2_winmm mk2)
  mk2_set_warnings(mk2demo)

  add_executable(mk2play demo/mk2play.cpp)
  target_link_libraries(mk2play PRIVATE mk2_winmm mk2_wasapi mk2)
  target_include_directories(mk2play PRIVATE demo)
  mk2_set_warnings(mk2play)
endif()

# Herramienta de desarrollo: capturas PNG del LCD del MK2 para docs/manual/img (ver demo/lcd_shots.cpp).
if(MK2_BUILD_LCD_SHOTS)
  add_executable(mk2_lcd_shots demo/lcd_shots.cpp)
  target_link_libraries(mk2_lcd_shots PRIVATE mk2)
  mk2_set_warnings(mk2_lcd_shots)
endif()

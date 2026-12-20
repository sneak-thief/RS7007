cmake_minimum_required(VERSION 3.16)
# macOS: 11.0 or newer (the SH-3 JIT's pthread_jit_write_protect_np); set before project() so every target gets it.
# Not for iOS (ios/ passes its own) and not when another project includes this one.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR AND NOT CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Oldest macOS the builds run on")
endif()
project(rs7007 CXX)

# The VST3 plug-in (plugin/, JUCE; README_VST3.md).  Off by default: it downloads JUCE unless RS7007_JUCE_DIR is set.
option(RS7007_PLUGIN "Build the plug-in (plugin/, JUCE): VST3, and on macOS also AU" OFF)
if(RS7007_PLUGIN AND APPLE)
  enable_language(C OBJC OBJCXX)                     # JUCE's macOS code is Objective-C++ (languages: top level only)
endif()
if(RS7007_PLUGIN)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)                        # the libraries go into a shared module
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

add_library(rs7000lcd
  src/sed1335.cpp src/virtual_lcd.cpp src/png_writer.cpp src/rs7000_lcd.cpp src/trace.cpp
  src/sh3_bus.cpp src/rs7000_lcd_port.cpp src/sh3_cpu.cpp src/sh3_sys.cpp src/sh3_intc.cpp src/sh3_scif.cpp src/sh3_sci.cpp src/flash.cpp src/panel.cpp src/ws_server.cpp src/panel_bridge.cpp src/knob_sync.cpp src/midi_pickup.cpp src/midi_ports.cpp src/sh3_periph.cpp src/sh3_jit.cpp src/scsi.cpp src/fast_io.cpp src/piano_roll.cpp src/emu_setup.cpp src/machine_state.cpp)
target_include_directories(rs7000lcd PUBLIC include)
if(WIN32)
  target_link_libraries(rs7000lcd PUBLIC ws2_32 winmm)           # Winsock (panel WebSocket server), WinMM (MIDI ports)
  target_compile_definitions(rs7000lcd PUBLIC _WIN32_WINNT=0x0A00 NOMINMAX WIN32_LEAN_AND_MEAN)
endif()
# the SH-3 JIT uses S-MU2000's x86-64 assembler and executable-memory helpers
set_source_files_properties(src/sh3_jit.cpp PROPERTIES INCLUDE_DIRECTORIES ${CMAKE_CURRENT_SOURCE_DIR}/third_party/s-mu2000/src/compat)
if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(rs7000lcd PUBLIC -Wall -Wextra -Wpedantic)
endif()

add_library(rs7000sm src/ssfdc.cpp src/fat.cpp src/host_card.cpp src/nand_chip.cpp)
target_include_directories(rs7000sm PUBLIC include)
target_link_libraries(rs7000sm PUBLIC rs7000lcd)

add_executable(smcard tools/smcard.cpp)
target_link_libraries(smcard rs7000sm)
add_executable(scsidisk tools/scsidisk.cpp)
target_link_libraries(scsidisk rs7000sm)

add_executable(lcd_demo tools/lcd_demo.cpp)
target_link_libraries(lcd_demo rs7000lcd)
add_executable(lcd_replay tools/lcd_replay.cpp)
target_link_libraries(lcd_replay rs7000lcd)

enable_testing()
add_executable(lcd_tests tests/lcd_tests.cpp)
target_link_libraries(lcd_tests rs7000lcd)
target_compile_definitions(lcd_tests PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
add_test(NAME lcd_tests COMMAND lcd_tests)

add_executable(bus_tests tests/bus_tests.cpp)
target_link_libraries(bus_tests rs7000lcd)
target_compile_definitions(bus_tests PRIVATE DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
add_test(NAME bus_tests COMMAND bus_tests)

add_executable(cpu_tests tests/cpu_tests.cpp)
target_link_libraries(cpu_tests rs7000lcd)
add_test(NAME cpu_tests COMMAND cpu_tests)

add_executable(jit_tests tests/jit_tests.cpp)
target_link_libraries(jit_tests rs7000lcd)
add_test(NAME jit_tests COMMAND jit_tests)

add_executable(rs7000_boot tools/rs7000_boot.cpp)

add_executable(sm_tests tests/sm_tests.cpp)
target_link_libraries(sm_tests rs7000sm)
add_test(NAME sm_tests COMMAND sm_tests)

# ---- SWP30B tone generator: S-MU2000's MAME-derived core (BSD-3-Clause), see third_party/s-mu2000/NOTICE.md
add_library(swp30core
  third_party/s-mu2000/src/mame/sound/swp30.cpp
  third_party/s-mu2000/src/mame/sound/swp30_jit.cpp
  third_party/s-mu2000/src/compat_globals.cpp)
target_compile_features(swp30core PUBLIC cxx_std_20)
target_include_directories(swp30core PUBLIC third_party/s-mu2000/src PRIVATE third_party/s-mu2000/src/compat third_party/s-mu2000/src/mame/sound)

find_package(Threads REQUIRED)
add_library(rs7000swp src/swp30_port.cpp src/audio_out.cpp src/audio_in.cpp src/aieb2.cpp src/ssi.cpp)
if(CMAKE_SYSTEM_NAME STREQUAL "Darwin")      # macOS (not iOS): the coreaudio output (src/audio_out.cpp)
  target_link_libraries(rs7000swp PUBLIC "-framework AudioToolbox" "-framework CoreAudio" "-framework CoreFoundation")
endif()
target_include_directories(rs7000swp PUBLIC include)
target_link_libraries(rs7000swp PUBLIC rs7000lcd Threads::Threads ${CMAKE_DL_LIBS} PRIVATE swp30core)
if(WIN32)
  target_link_libraries(rs7000swp PUBLIC ole32 uuid winmm)      # WASAPI (--audio wasapi), timeBeginPeriod
endif()
target_include_directories(rs7000swp PRIVATE third_party/s-mu2000/src/mame/sound)
target_compile_features(rs7000swp PRIVATE cxx_std_20)

add_executable(swp_tests tests/swp_tests.cpp)
target_link_libraries(swp_tests rs7000swp)
target_compile_features(swp_tests PRIVATE cxx_std_17)
add_test(NAME swp_tests COMMAND swp_tests)

add_executable(audio_tests tests/audio_tests.cpp)
target_link_libraries(audio_tests rs7000swp)
target_compile_features(audio_tests PRIVATE cxx_std_17)
add_test(NAME audio_tests COMMAND audio_tests)

target_link_libraries(rs7000_boot rs7000sm rs7000swp)

# ---- the RS7000 as a library a host drives block by block (include/rs7000lcd/machine.hpp)
add_library(rs7000machine src/machine.cpp)
target_include_directories(rs7000machine PUBLIC include)
target_link_libraries(rs7000machine PUBLIC rs7000lcd rs7000sm rs7000swp)
add_executable(machine_render tools/machine_render.cpp)
target_link_libraries(machine_render rs7000machine)
add_executable(machine_audio_in tools/machine_audio_in.cpp)             # (the sampling input through Machine; needs ROM dumps: run by hand)
target_link_libraries(machine_audio_in rs7000machine)
add_executable(machine_state_test tests/machine_state_test.cpp)     # (needs ROM dumps: run by hand, see the file)
target_link_libraries(machine_state_test rs7000machine)

# lunasvg + plutovg (MIT, third_party/lunasvg): draws the panel's SVG at the window's size (the SDL window and the
# plug-in).  Built only when something links it.
enable_language(C)                                               # (plutovg is C)
file(GLOB PLUTOVG_SRC third_party/lunasvg/plutovg/source/*.c)
file(GLOB LUNASVG_SRC third_party/lunasvg/source/*.cpp)
add_library(rs7000svg STATIC EXCLUDE_FROM_ALL ${PLUTOVG_SRC} ${LUNASVG_SRC})
target_compile_definitions(rs7000svg PUBLIC LUNASVG_BUILD_STATIC PLUTOVG_BUILD_STATIC)
target_include_directories(rs7000svg PUBLIC third_party/lunasvg/include third_party/lunasvg/plutovg/include
                           PRIVATE third_party/lunasvg/source third_party/lunasvg/plutovg/source)
set_target_properties(rs7000svg PROPERTIES C_STANDARD 11 CXX_STANDARD 17 POSITION_INDEPENDENT_CODE ON)
if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(rs7000svg PRIVATE -w)                   # third-party code: no warnings of ours
endif()
if(NOT WIN32)
  target_link_libraries(rs7000svg PRIVATE m)
endif()

# ---- native front panel (SDL2): rs7000_boot --panel-native.  Built when SDL2 is found (Linux: libsdl2-dev; Windows
# cross build: -DSDL2_DIR=<SDL2-devel-mingw>/x86_64-w64-mingw32/lib/cmake/SDL2, linked statically).
option(RS7000_NATIVE_PANEL "Build the SDL2 front panel window (--panel-native)" ON)
if(RS7000_NATIVE_PANEL)
  find_package(SDL2 CONFIG QUIET)
  if(SDL2_FOUND)
    add_library(rs7000native src/native_panel.cpp src/native_panel_assets.cpp src/file_dialog.cpp)
    target_include_directories(rs7000native PRIVATE third_party/stb)
    target_link_libraries(rs7000native PRIVATE rs7000svg)
    target_link_libraries(rs7000native PUBLIC rs7000lcd)
    if(WIN32)
      target_link_libraries(rs7000native PRIVATE comdlg32)               # the emulator setup's file dialog
    endif()
    if(WIN32 AND TARGET SDL2::SDL2-static)
      target_link_libraries(rs7000native PRIVATE SDL2::SDL2-static)
    else()
      target_link_libraries(rs7000native PRIVATE SDL2::SDL2)
    endif()
    message(STATUS "native front panel (--panel-native): SDL2 ${SDL2_VERSION}")
  else()
    message(STATUS "native front panel (--panel-native): SDL2 not found, not built (Linux: sudo apt install libsdl2-dev)")
  endif()
endif()
if(NOT TARGET rs7000native)                                       # --panel-native then explains why it is missing
  add_library(rs7000native src/native_panel_stub.cpp)
  target_link_libraries(rs7000native PUBLIC rs7000lcd)
endif()
target_link_libraries(rs7000_boot rs7000native)

add_executable(swp_probe tools/swp_probe.cpp)
target_link_libraries(swp_probe rs7000swp)
add_executable(swp30_replay tools/swp30_replay.cpp)
target_link_libraries(swp30_replay rs7000swp)

add_executable(scif_tests tests/scif_tests.cpp)
target_link_libraries(scif_tests rs7000lcd)
add_test(NAME scif_tests COMMAND scif_tests)

add_executable(sci_tests tests/sci_tests.cpp)
target_link_libraries(sci_tests rs7000lcd)
add_test(NAME sci_tests COMMAND sci_tests)

add_executable(spc_tests tests/spc_tests.cpp)
target_link_libraries(spc_tests rs7000lcd)
add_test(NAME spc_tests COMMAND spc_tests)
add_executable(scsi_tests tests/scsi_tests.cpp)
target_link_libraries(scsi_tests rs7000lcd)
add_test(NAME scsi_tests COMMAND scsi_tests)

add_executable(flash_tests tests/flash_tests.cpp)
target_link_libraries(flash_tests rs7000lcd)
add_test(NAME flash_tests COMMAND flash_tests)

add_executable(flash_probe tools/flash_probe.cpp)
target_link_libraries(flash_probe rs7000lcd)

add_executable(panel_probe tools/panel_probe.cpp)
target_link_libraries(panel_probe rs7000lcd)

add_executable(panel_tests tests/panel_tests.cpp)
target_link_libraries(panel_tests rs7000lcd)
add_test(NAME panel_tests COMMAND panel_tests)

add_executable(periph_tests tests/periph_tests.cpp)
target_link_libraries(periph_tests rs7000lcd)
add_test(NAME periph_tests COMMAND periph_tests)

add_executable(ecc_probe tools/ecc_probe.cpp)
target_link_libraries(ecc_probe rs7000lcd rs7000sm)
add_executable(fast_io_probe tools/fast_io_probe.cpp)
target_link_libraries(fast_io_probe rs7000lcd)

add_executable(knob_sync_tests tests/knob_sync_tests.cpp)
target_link_libraries(knob_sync_tests rs7000lcd)
add_test(NAME knob_sync_tests COMMAND knob_sync_tests)
add_executable(mfx_restore_tests tests/mfx_restore_tests.cpp)
target_link_libraries(mfx_restore_tests rs7000lcd)
add_test(NAME mfx_restore_tests COMMAND mfx_restore_tests)
add_executable(led_beat_sync_tests tests/led_beat_sync_tests.cpp)
target_link_libraries(led_beat_sync_tests rs7000lcd)
add_test(NAME led_beat_sync_tests COMMAND led_beat_sync_tests)
add_executable(midi_scheduler_tests tests/midi_scheduler_tests.cpp)
target_link_libraries(midi_scheduler_tests rs7000lcd Threads::Threads)
add_test(NAME midi_scheduler_tests COMMAND midi_scheduler_tests)
add_executable(piano_roll_tests tests/piano_roll_tests.cpp)
target_link_libraries(piano_roll_tests rs7000lcd)
add_test(NAME piano_roll_tests COMMAND piano_roll_tests)
add_executable(midi_pickup_tests tests/midi_pickup_tests.cpp)
target_link_libraries(midi_pickup_tests rs7000lcd)
add_test(NAME midi_pickup_tests COMMAND midi_pickup_tests)
add_executable(midi_ports_tests tests/midi_ports_tests.cpp)
target_link_libraries(midi_ports_tests rs7000lcd)
add_test(NAME midi_ports_tests COMMAND midi_ports_tests)

if(RS7007_PLUGIN)
  add_subdirectory(plugin)
endif()

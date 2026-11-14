# RS7007 as a plug-in (JUCE): VST3 on Windows, VST3 and Audio Unit on macOS, CLAP and VST3 on Linux.  Built when the top-level
# CMakeLists.txt is configured with -DRS7007_PLUGIN=ON:
#
#   Windows (from Linux / WSL):
#   cmake -S . -B build-vst3 -DRS7007_PLUGIN=ON -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-vst3 --target RS7007_VST3
#
#   Linux (CLAP and VST3; -DRS7007_CLAP=ON fetches clap-juce-extensions):
#   cmake -S . -B build-linux -DRS7007_PLUGIN=ON -DRS7007_CLAP=ON -DCMAKE_BUILD_TYPE=Release
#   cmake --build build-linux --target RS7007_CLAP RS7007_VST3
#
#   macOS (Xcode; one universal binary for Apple silicon and Intel; .github/workflows/plugins.yml does the same):
#   cmake -S . -B build-mac -G Xcode -DRS7007_PLUGIN=ON -DRS7007_CLAP=ON "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"
#   cmake --build build-mac --config Release --target RS7007_VST3 RS7007_AU RS7007_CLAP
#
# JUCE: -DRS7007_JUCE_DIR=<a JUCE 7 checkout>, or it is downloaded (JUCE 7.0.12) at configure time.  JUCE is GPLv3 /
# commercial (README_VST3.md): the plug-in binary takes JUCE's licence; the emulator's code stays BSD-3-Clause.
#
# Windows from Linux / WSL with Ubuntu's MinGW-w64 (GCC): JUCE 7 (JUCE 8 needs the newer Windows headers of
# llvm-mingw or MSVC, d2d1_3.h).  Two MinGW details are handled here: <cstring> / <cstdlib> are included first
# (juce_core leaves them to the platform headers MinGW does not pull in), and the VST3 moduleinfo.json step is off
# (it runs a Windows program at build time).
cmake_minimum_required(VERSION 3.22)
if(APPLE)
  set(RS7007_FORMATS VST3 AU)                        # (C / OBJC / OBJCXX: enabled by the top-level CMakeLists.txt)
  # JUCE builds its helper tool juceaide at configure time in a CMake run of its own, which only sees the environment:
  # without this it targets the Mac's own macOS, and on macOS 15 SDKs JUCE 7's CGWindowListCreateImage call no longer
  # compiles for 15.0 or newer.
  if(NOT DEFINED ENV{MACOSX_DEPLOYMENT_TARGET} AND CMAKE_OSX_DEPLOYMENT_TARGET)
    set(ENV{MACOSX_DEPLOYMENT_TARGET} "${CMAKE_OSX_DEPLOYMENT_TARGET}")
  endif()
else()
  set(RS7007_FORMATS VST3)
endif()

set(RS7007_JUCE_DIR "" CACHE PATH "A JUCE 7 checkout (empty: download JUCE 7.0.12)")
if(RS7007_JUCE_DIR)
  add_subdirectory(${RS7007_JUCE_DIR} ${CMAKE_BINARY_DIR}/JUCE)
else()
  include(FetchContent)
  FetchContent_Declare(juce GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 7.0.12 GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(juce)
endif()

# The plug-in's version (shown in its menu, and what the host sees) and the project's page (the menu links to it)
set(RS7007_VERSION 0.9.1)
set(RS7007_HOMEPAGE "https://github.com/sneak-thief/RS7007" CACHE STRING "the page the plug-in's menu links to")

juce_add_plugin(RS7007
  PRODUCT_NAME "RS7007"
  VERSION ${RS7007_VERSION}
  COMPANY_NAME "RS7007"
  BUNDLE_ID "net.rs7007.plugin"
  PLUGIN_MANUFACTURER_CODE Rs77
  PLUGIN_CODE Rs7k
  FORMATS ${RS7007_FORMATS}
  AU_MAIN_TYPE kAudioUnitType_MusicDevice
  IS_SYNTH TRUE
  NEEDS_MIDI_INPUT TRUE
  NEEDS_MIDI_OUTPUT TRUE
  IS_MIDI_EFFECT FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS TRUE
  VST3_CATEGORIES Instrument Sampler
  COPY_PLUGIN_AFTER_BUILD FALSE
  VST3_AUTO_MANIFEST FALSE)

target_sources(RS7007 PRIVATE
  source/PluginProcessor.cpp
  source/PluginEditor.cpp
  source/PanelLink.cpp
  source/PanelView.cpp
  source/PianoRollView.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../src/native_panel_assets.cpp)
target_include_directories(RS7007 PRIVATE source ${CMAKE_CURRENT_SOURCE_DIR}/../third_party/stb)
target_compile_features(RS7007 PRIVATE cxx_std_17)
target_compile_definitions(RS7007 PUBLIC
  JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0
  JUCE_REPORT_APP_USAGE=0 JUCE_USE_FLAC=0 JUCE_USE_OGGVORBIS=0
  "RS7007_VERSION=\"${RS7007_VERSION}\"" "RS7007_HOMEPAGE=\"${RS7007_HOMEPAGE}\"")
# CLAP (https://cleveraudio.org): JUCE 7 has no CLAP format; free-audio's clap-juce-extensions adds an RS7007_CLAP
# target that wraps the same processor and editor.  -DRS7007_CLAP_EXT_DIR=<a checkout with its submodules>, or it is
# downloaded at configure time (pinned below).  MIT licence (THIRD_PARTY_NOTICES.md).
option(RS7007_CLAP "Also build the plug-in as CLAP (clap-juce-extensions)" OFF)
set(RS7007_CLAP_EXT_DIR "" CACHE PATH "A clap-juce-extensions checkout (empty: download it)")
if(RS7007_CLAP)
  if(RS7007_CLAP_EXT_DIR)
    add_subdirectory(${RS7007_CLAP_EXT_DIR} ${CMAKE_BINARY_DIR}/clap-juce-extensions EXCLUDE_FROM_ALL)
  else()
    include(FetchContent)
    FetchContent_Declare(clap_juce_extensions
      GIT_REPOSITORY https://github.com/free-audio/clap-juce-extensions.git
      GIT_TAG 7adee3a1bd4684d4caa5601100e364abccff4b4d   # 2026-10-06 (CLAP 1.2.7)
      GIT_SUBMODULES_RECURSE TRUE)
    FetchContent_MakeAvailable(clap_juce_extensions)
  endif()
  clap_juce_extensions_plugin(TARGET RS7007
    CLAP_ID "io.github.sneak-thief.rs7007"
    CLAP_FEATURES instrument synthesizer sampler stereo)
endif()

if(UNIX AND NOT APPLE)
  # Linux: libstdc++ and libgcc linked in, so the plug-in does not depend on the host's C++ runtime
  foreach(t RS7007_VST3 RS7007_CLAP)
    if(TARGET ${t})
      target_link_options(${t} PRIVATE -static-libgcc -static-libstdc++)
    endif()
  endforeach()
endif()

if(MINGW)
  target_compile_options(RS7007 PRIVATE "SHELL:-include cstring" "SHELL:-include cstdlib")
  # one DLL with nothing beside it: libstdc++, libgcc and winpthread linked in
  target_link_options(RS7007 PRIVATE -static -static-libgcc -static-libstdc++)
  foreach(t RS7007_VST3 RS7007_CLAP)
    if(TARGET ${t})
      target_link_options(${t} PRIVATE -static -static-libgcc -static-libstdc++)
    endif()
  endforeach()
endif()
target_link_libraries(RS7007
  PRIVATE rs7000machine rs7000svg juce::juce_audio_utils
  PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)

# Tests (README_VST3.md): a host that loads RS7007.vst3 and plays it into a WAV file, and the editor drawn to PNG files.
option(RS7007_PLUGIN_TESTS "Build the plug-in's test programs" OFF)
if(RS7007_PLUGIN_TESTS)
  juce_add_console_app(rs7007_vst3_host PRODUCT_NAME "rs7007_vst3_host" VERSION 0.1.0)
  target_sources(rs7007_vst3_host PRIVATE tests/vst3_host.cpp)
  target_compile_definitions(rs7007_vst3_host PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_MODAL_LOOPS_PERMITTED=1 JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(rs7007_vst3_host PRIVATE juce::juce_audio_processors juce::juce_audio_formats juce::juce_audio_utils
                        juce::juce_recommended_config_flags)
  juce_add_console_app(rs7007_editor_shot PRODUCT_NAME "rs7007_editor_shot" VERSION 0.1.0)
  target_sources(rs7007_editor_shot PRIVATE tests/editor_shot.cpp)
  target_include_directories(rs7007_editor_shot PRIVATE source $<TARGET_PROPERTY:RS7007,INCLUDE_DIRECTORIES>)
  target_compile_definitions(rs7007_editor_shot PRIVATE $<TARGET_PROPERTY:RS7007,COMPILE_DEFINITIONS>)
  target_compile_definitions(rs7007_editor_shot PRIVATE JUCE_MODAL_LOOPS_PERMITTED=1)
  target_link_libraries(rs7007_editor_shot PRIVATE RS7007)
  if(RS7007_CLAP AND UNIX AND NOT APPLE)
    # a CLAP host with only the CLAP headers: loads RS7007.clap and checks it (tests/clap_host.cpp)
    add_executable(rs7007_clap_host tests/clap_host.cpp)
    target_include_directories(rs7007_clap_host PRIVATE ${clap_juce_extensions_SOURCE_DIR}/clap-libs/clap/include
                               ${RS7007_CLAP_EXT_DIR}/clap-libs/clap/include)
    target_compile_features(rs7007_clap_host PRIVATE cxx_std_17)
    find_package(X11 REQUIRED)
    target_link_libraries(rs7007_clap_host PRIVATE ${CMAKE_DL_LIBS} X11::X11)
  endif()
  if(MINGW)
    foreach(t rs7007_vst3_host rs7007_editor_shot)
      target_compile_options(${t} PRIVATE "SHELL:-include cstring" "SHELL:-include cstdlib")
      target_link_options(${t} PRIVATE -static -static-libgcc -static-libstdc++)
    endforeach()
  endif()
endif()

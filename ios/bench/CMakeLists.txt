# Headless speed test for iPad / iPhone: renders the sessions in the app's Documents folder through rs7000lcd::Machine
# (interpreted: iOS has no JIT) and writes the timings to Documents/rs7k_bench.txt.  ROMs are copied in by the
# developer (devicectl / Files), never bundled.
#
#   cmake -S ios/bench -B build-ios-bench -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_ARCHITECTURES=arm64 \
#         -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 -DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM=<team>
#   cmake --build build-ios-bench --config Release --target rs7k_bench
cmake_minimum_required(VERSION 3.16)
project(rs7k_bench C CXX OBJCXX)
set(RS7000_NATIVE_PANEL OFF CACHE BOOL "" FORCE)
add_subdirectory(../.. rs7007 EXCLUDE_FROM_ALL)

add_executable(rs7k_bench MACOSX_BUNDLE main.mm ../../tools/machine_render.cpp)
set_source_files_properties(../../tools/machine_render.cpp PROPERTIES COMPILE_DEFINITIONS main=machine_render_main)
target_link_libraries(rs7k_bench rs7000machine "-framework UIKit" "-framework Foundation" "-framework CoreGraphics")
set_target_properties(rs7k_bench PROPERTIES
  MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in
  MACOSX_BUNDLE_GUI_IDENTIFIER com.charlesvestal.rs7k-bench
  XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER com.charlesvestal.rs7k-bench
  XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
  XCODE_ATTRIBUTE_CODE_SIGN_STYLE Automatic)

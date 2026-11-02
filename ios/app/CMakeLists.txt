# RS7000 for iPad: the standalone app (main.mm) on rs7k::Engine (rs7k_engine.cpp, shared with the AUv3 to come).
#
#   cmake -S ios/app -B build-ios-app -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_ARCHITECTURES=arm64 \
#         -DCMAKE_OSX_DEPLOYMENT_TARGET=16.0 -DCMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM=<team>
#   cmake --build build-ios-app --config Release --target rs7000 -- -allowProvisioningUpdates
cmake_minimum_required(VERSION 3.16)
project(rs7000_ios C CXX OBJCXX)
set(CMAKE_CXX_STANDARD 17)
set(RS7000_NATIVE_PANEL OFF CACHE BOOL "" FORCE)
add_subdirectory(../.. rs7007 EXCLUDE_FROM_ALL)

add_library(rs7kengine STATIC rs7k_engine.cpp)
target_link_libraries(rs7kengine PUBLIC rs7000machine)
target_include_directories(rs7kengine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

set(PANEL_HTML ${CMAKE_CURRENT_SOURCE_DIR}/../../ui/dist/rs7000_panel.html)
add_executable(rs7000 MACOSX_BUNDLE main.mm ${PANEL_HTML})
set_source_files_properties(${PANEL_HTML} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
target_link_libraries(rs7000 rs7kengine "-framework UIKit" "-framework Foundation" "-framework CoreGraphics"
  "-framework AVFoundation" "-framework CoreMIDI" "-framework WebKit" "-framework UniformTypeIdentifiers")
set_target_properties(rs7000 PROPERTIES
  MACOSX_BUNDLE_INFO_PLIST ${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in
  MACOSX_BUNDLE_GUI_IDENTIFIER com.charlesvestal.rs7000
  XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER com.charlesvestal.rs7000
  XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "2"
  XCODE_ATTRIBUTE_CODE_SIGN_STYLE Automatic
  XCODE_ATTRIBUTE_CLANG_ENABLE_OBJC_ARC YES)

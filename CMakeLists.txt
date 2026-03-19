cmake_minimum_required(VERSION 3.20)

project(ppcFanControl LANGUAGES C OBJC)

add_library(ppcFanControlCore STATIC ppcFanControlCore.c)
target_link_libraries(ppcFanControlCore
  "-framework CoreFoundation"
  "-framework IOKit"
)

add_executable(ppcFanControl ppcFanControl.c)
target_link_libraries(ppcFanControl
  ppcFanControlCore
)

add_executable(ppcFanControlProbe ppcFanControlProbe.c)
target_link_libraries(ppcFanControlProbe
  ppcFanControlCore
)

add_executable(ppcFanControlGUI MACOSX_BUNDLE ppcFanControl.m)
set_target_properties(ppcFanControlGUI PROPERTIES
  MACOSX_BUNDLE_BUNDLE_NAME "ppcFanControl"
  MACOSX_BUNDLE_GUI_IDENTIFIER "com.doctashay.ppcFanControl"
  MACOSX_BUNDLE_BUNDLE_VERSION "0.2.0"
  MACOSX_BUNDLE_SHORT_VERSION_STRING "0.2.0"
  MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist.in"
)
target_link_libraries(ppcFanControlGUI
  ppcFanControlCore
  "-framework Cocoa"
)

add_custom_command(TARGET ppcFanControlGUI POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    $<TARGET_FILE:ppcFanControl>
    $<TARGET_BUNDLE_CONTENT_DIR:ppcFanControlGUI>/MacOS/ppcFanControl
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    $<TARGET_FILE:ppcFanControlProbe>
    $<TARGET_BUNDLE_CONTENT_DIR:ppcFanControlGUI>/MacOS/ppcFanControlProbe
)

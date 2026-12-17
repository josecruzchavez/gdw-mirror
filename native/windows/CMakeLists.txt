cmake_minimum_required(VERSION 3.20)
project(gdw-ndi-helper LANGUAGES CXX RC)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(DEFINED ENV{NDI_SDK_DIR} AND NOT "$ENV{NDI_SDK_DIR}" STREQUAL "")
  set(_NDI_SDK_DEFAULT "$ENV{NDI_SDK_DIR}")
else()
  set(_NDI_SDK_DEFAULT "C:/Program Files/NewTek/NDI SDK for Windows")
endif()
set(NDI_SDK_DIR "${_NDI_SDK_DEFAULT}" CACHE PATH "NDI SDK for Windows directory")

set(GDW_MIRROR_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../../tauri-shell/src-tauri/icons/icon.ico")
configure_file(src/ndi_helper.rc.in "${CMAKE_CURRENT_BINARY_DIR}/ndi_helper.rc" @ONLY)

add_executable(gdw-ndi-helper src/ndi_helper.cpp "${CMAKE_CURRENT_BINARY_DIR}/ndi_helper.rc")
target_include_directories(gdw-ndi-helper PRIVATE "${NDI_SDK_DIR}/Include")
target_link_directories(gdw-ndi-helper PRIVATE "${NDI_SDK_DIR}/Lib/x64")
target_link_libraries(gdw-ndi-helper PRIVATE Processing.NDI.Lib.x64 d3d11 dxgi d3dcompiler ole32 winmm iphlpapi)
target_compile_options(gdw-ndi-helper PRIVATE /utf-8 /W3)
set_target_properties(gdw-ndi-helper PROPERTIES
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/../bin/windows"
  RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_CURRENT_SOURCE_DIR}/../bin/windows"
  RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_CURRENT_SOURCE_DIR}/../bin/windows"
  OUTPUT_NAME "gdw-ndi-helper"
)

add_custom_command(TARGET gdw-ndi-helper POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${NDI_SDK_DIR}/Bin/x64/Processing.NDI.Lib.x64.dll"
    "$<TARGET_FILE_DIR:gdw-ndi-helper>/Processing.NDI.Lib.x64.dll"
)

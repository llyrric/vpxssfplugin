cmake_minimum_required(VERSION 3.20)
project(SSFImpactPlugin CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(VPX_SRC "${CMAKE_CURRENT_SOURCE_DIR}/vpinball-src")

add_library(SSFImpactPlugin MODULE
   src/SSFImpactPlugin.cpp
   ${VPX_SRC}/plugins/plugins/B2SPluginEventStream.cpp
)

target_include_directories(SSFImpactPlugin PRIVATE
   ${VPX_SRC}/plugins
   ${CMAKE_CURRENT_SOURCE_DIR}/third-party/include
)

target_compile_definitions(SSFImpactPlugin PRIVATE _CRT_SECURE_NO_WARNINGS UNICODE _UNICODE)
target_compile_options(SSFImpactPlugin PRIVATE /O2 /utf-8 /Zc:__cplusplus /EHsc /W3)
set_target_properties(SSFImpactPlugin PROPERTIES
   PREFIX ""
   OUTPUT_NAME "plugin-ssfimpact64"
   MSVC_RUNTIME_LIBRARY "MultiThreaded"
)
target_link_libraries(SSFImpactPlugin PRIVATE ole32 avrt advapi32)

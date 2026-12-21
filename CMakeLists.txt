cmake_minimum_required(VERSION 3.24)
# macOS: one universal plugin for Apple Silicon and Intel; X-Plane 12 needs macOS 12 or later anyway.
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "")
project(LumenGrid VERSION 0.1.0 LANGUAGES CXX)

# LumenGrid: full-range street lights for X-Plane 12. Built and optimized by Claude.

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # static CRT: no redistributables

set(XPLANE_SDK "C:/XPlaneSDK" CACHE PATH "X-Plane SDK root (CHeaders, Libraries)")
set(XPLANE_ROOT "C:/X-Plane 12" CACHE PATH "X-Plane 12 install (used only by the deploy target)")

if(NOT EXISTS "${XPLANE_SDK}/CHeaders/XPLM/XPLMDefs.h")
  message(FATAL_ERROR "X-Plane SDK not found at ${XPLANE_SDK}")
endif()

# Platform folder X-Plane looks in, inside the plugin folder.
if(WIN32)
  set(LG_PLATFORM_DIR win_x64)
elseif(APPLE)
  set(LG_PLATFORM_DIR mac_x64)   # holds the universal (arm64 + x86_64) binary
else()
  set(LG_PLATFORM_DIR lin_x64)
endif()

add_library(xplm INTERFACE)
target_include_directories(xplm INTERFACE "${XPLANE_SDK}/CHeaders/XPLM" "${XPLANE_SDK}/CHeaders/Widgets")
target_compile_definitions(xplm INTERFACE XPLM200=1 XPLM210=1 XPLM300=1 XPLM301=1 XPLM302=1 XPLM303=1 XPLM400=1 XPLM410=1 XPLM420=1)
if(WIN32)
  target_compile_definitions(xplm INTERFACE IBM=1)
  target_link_libraries(xplm INTERFACE "${XPLANE_SDK}/Libraries/Win/XPLM_64.lib" "${XPLANE_SDK}/Libraries/Win/XPWidgets_64.lib")
elseif(APPLE)
  target_compile_definitions(xplm INTERFACE APL=1)
  target_link_options(xplm INTERFACE "-F${XPLANE_SDK}/Libraries/Mac" "SHELL:-framework XPLM" "SHELL:-framework XPWidgets")
else()
  target_compile_definitions(xplm INTERFACE LIN=1)  # X-Plane provides the XPLM symbols at load time
endif()

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus /EHsc)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wno-unused-function -Wno-sign-compare -fvisibility=hidden -fPIC)
endif()
if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)  # LTO
endif()
find_package(Threads REQUIRED)

# Host-testable code (no X-Plane calls).
add_library(lg_core STATIC
  src/common/png_write.cpp
  src/spike/lamp_obj.cpp
  src/spike/stream_logic.cpp
  src/spike/tile_cache.cpp
  src/scenery/dsf.cpp
  src/scenery/unlzma.cpp
  src/scenery/netdef.cpp
  src/scenery/scenery.cpp
  src/scenery/airports.cpp
  src/lamps/placer.cpp
)
target_include_directories(lg_core PUBLIC src)
target_link_libraries(lg_core PUBLIC Threads::Threads)

# Code that calls the XPLM SDK.
add_library(lg_common STATIC
  src/common/log.cpp
  src/common/platform.cpp
)
target_include_directories(lg_common PUBLIC src)
target_link_libraries(lg_common PUBLIC xplm lg_core Threads::Threads)

# ---- Checkpoint 3 test: lamps on the real roads (path B1, X-Plane photometric lights via XPLMInstance) ----
add_library(LumenGrid SHARED src/spike/spike_stream.cpp)
target_link_libraries(LumenGrid PRIVATE lg_common)
if(WIN32)  # OpenGL 1.1 for the settings window's round (i) icons
  target_link_libraries(LumenGrid PRIVATE opengl32)
elseif(APPLE)
  target_link_options(LumenGrid PRIVATE "SHELL:-framework OpenGL")
endif()  # Linux: X-Plane's libGL provides the symbols at load time
set_target_properties(LumenGrid PROPERTIES
  OUTPUT_NAME "LumenGrid" SUFFIX ".xpl" PREFIX ""   # <folder>/<win|mac|lin>_x64/<folder>.xpl
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/LumenGrid/${LG_PLATFORM_DIR}"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/LumenGrid/${LG_PLATFORM_DIR}")
if(MSVC)
  target_link_options(LumenGrid PRIVATE /DEBUG /OPT:REF /OPT:ICF)
elseif(APPLE)
  target_link_options(LumenGrid PRIVATE -dead_strip)
else()
  # Runs on older distros too: C++ runtime built in, symbols kept private.
  target_link_options(LumenGrid PRIVATE -static-libstdc++ -static-libgcc -Wl,--gc-sections -Wl,--exclude-libs,ALL)
endif()

# Copies the built plugin folder into X-Plane's plugins folder (X-Plane must be closed).
add_custom_target(deploy
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_BINARY_DIR}/plugins/LumenGrid" "${XPLANE_ROOT}/Resources/plugins/LumenGrid"
  DEPENDS LumenGrid
  COMMENT "Deploying LumenGrid to ${XPLANE_ROOT}/Resources/plugins")

# ---- Tests (host-only, no X-Plane needed) ----
enable_testing()
add_executable(test_geo tests/test_geo.cpp)
target_include_directories(test_geo PRIVATE src)
add_test(NAME geo COMMAND test_geo)
add_executable(test_spike_b tests/test_spike_b.cpp)
target_link_libraries(test_spike_b PRIVATE lg_core)
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/test_tmp")
add_test(NAME spike_b COMMAND test_spike_b "${CMAKE_BINARY_DIR}/test_tmp")
add_executable(test_stream tests/test_stream.cpp)
target_link_libraries(test_stream PRIVATE lg_core)
add_test(NAME stream COMMAND test_stream)
add_executable(test_scenery tests/test_scenery.cpp)
target_link_libraries(test_scenery PRIVATE lg_core)
add_test(NAME scenery COMMAND test_scenery)
# Real Global Scenery tile (7-Zip + LZMA), when X-Plane is installed here: roads and terrain must decode.
set(LG_GLOBAL_DSF "${XPLANE_ROOT}/Global Scenery/X-Plane 12 Global Scenery/Earth nav data/+30-120/+34-118.dsf")
if(EXISTS "${LG_GLOBAL_DSF}")
  add_test(NAME scenery_global_dsf COMMAND test_scenery "${LG_GLOBAL_DSF}")
endif()
# Host tool, runs on the real X-Plane install (read-only): roads -> lamps -> top-down PNG.
add_executable(roads_tool tests/roads_tool.cpp)
target_link_libraries(roads_tool PRIVATE lg_core)
add_executable(view_tool tests/view_tool.cpp)
target_link_libraries(view_tool PRIVATE lg_core)

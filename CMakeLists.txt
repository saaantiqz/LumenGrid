cmake_minimum_required(VERSION 3.24)
project(LumenGrid VERSION 0.1.0 LANGUAGES CXX)

# LumenGrid: full-range street lights for X-Plane 12. Built and optimized by Claude.

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")  # static CRT: no redistributables

set(XPLANE_SDK "C:/XPlaneSDK" CACHE PATH "X-Plane SDK root (CHeaders, Libraries)")
set(XPLANE_ROOT "D:/SteamLibrary/steamapps/common/X-Plane 12" CACHE PATH "X-Plane 12 install (used only by the deploy target)")

if(NOT EXISTS "${XPLANE_SDK}/CHeaders/XPLM/XPLMDefs.h")
  message(FATAL_ERROR "X-Plane SDK not found at ${XPLANE_SDK}")
endif()

add_library(xplm INTERFACE)
target_include_directories(xplm INTERFACE "${XPLANE_SDK}/CHeaders/XPLM" "${XPLANE_SDK}/CHeaders/Widgets")
target_compile_definitions(xplm INTERFACE IBM=1 XPLM200=1 XPLM210=1 XPLM300=1 XPLM301=1 XPLM302=1 XPLM303=1 XPLM400=1 XPLM410=1 XPLM420=1)
target_link_libraries(xplm INTERFACE "${XPLANE_SDK}/Libraries/Win/XPLM_64.lib" "${XPLANE_SDK}/Libraries/Win/XPWidgets_64.lib" opengl32)

add_compile_options(/W4 /permissive- /utf-8 /Zc:__cplusplus /arch:AVX2 /EHsc)
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
if(CMAKE_BUILD_TYPE STREQUAL "Release" OR CMAKE_BUILD_TYPE STREQUAL "RelWithDebInfo")
  set(CMAKE_INTERPROCEDURAL_OPTIMIZATION ON)  # LTO (/GL + /LTCG)
endif()

# Host-testable code (no X-Plane calls).
add_library(lg_core STATIC
  src/common/png_write.cpp
  src/spike/lamp_obj.cpp
  src/scenery/dsf.cpp
  src/scenery/unlzma.cpp
  src/scenery/netdef.cpp
  src/scenery/scenery.cpp
  src/lamps/placer.cpp
)
target_include_directories(lg_core PUBLIC src)

# Code that calls the XPLM SDK.
add_library(lg_common STATIC
  src/common/gl_loader.cpp
  src/common/log.cpp
)
target_include_directories(lg_common PUBLIC src)
target_link_libraries(lg_common PUBLIC xplm lg_core)

# ---- Checkpoint 3 test: lamps on the real roads (path B1, X-Plane photometric lights via XPLMInstance) ----
# (src/spike/spike_b.cpp = the path-B B1/B2 comparison, kept for the record.)
# (path A, src/spike/spike_a_modern3d.cpp, is kept for the record: X-Plane 12.4.4 never calls Modern3D.)
# (src/spike/spike_roads.cpp = fixed-area LA test with modes G/H, kept for the record.)
add_library(LumenGridSpike SHARED src/spike/spike_stream.cpp)
target_link_libraries(LumenGridSpike PRIVATE lg_common)
set_target_properties(LumenGridSpike PROPERTIES
  OUTPUT_NAME "LumenGridSpike" SUFFIX ".xpl" PREFIX ""   # win_x64 layout: <folder>/win_x64/<folder>.xpl
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/LumenGridSpike/win_x64"
  LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/plugins/LumenGridSpike/win_x64")
target_link_options(LumenGridSpike PRIVATE /DEBUG /OPT:REF /OPT:ICF)

# Copies the built plugin folder into X-Plane's plugins folder (X-Plane must be closed).
add_custom_target(deploy_spike
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_BINARY_DIR}/plugins/LumenGridSpike" "${XPLANE_ROOT}/Resources/plugins/LumenGridSpike"
  DEPENDS LumenGridSpike
  COMMENT "Deploying LumenGridSpike to ${XPLANE_ROOT}/Resources/plugins")

# ---- Tests (host-only, no X-Plane needed) ----
enable_testing()
add_executable(test_geo tests/test_geo.cpp)
target_include_directories(test_geo PRIVATE src)
add_test(NAME geo COMMAND test_geo)
add_executable(test_spike_b tests/test_spike_b.cpp)
target_link_libraries(test_spike_b PRIVATE lg_core)
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/test_tmp")
add_test(NAME spike_b COMMAND test_spike_b "${CMAKE_BINARY_DIR}/test_tmp")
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

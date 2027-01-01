cmake_minimum_required(VERSION 3.24)
# macOS: one universal plugin for Apple Silicon and Intel; X-Plane 12 needs macOS 12 or later anyway.
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "")
set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "")
project(LumenGrid VERSION 2.1.0 LANGUAGES CXX)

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
  src/spike/far_look.cpp
  src/spike/hills.cpp
  src/spike/stream_logic.cpp
  src/spike/tile_cache.cpp
  src/scenery/dsf.cpp
  src/scenery/unlzma.cpp
  src/scenery/netdef.cpp
  src/scenery/scenery.cpp
  src/scenery/airports.cpp
  src/lamps/placer.cpp
  src/lamps/streets.cpp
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
if(APPLE)
  target_link_libraries(lg_common PUBLIC "-framework CoreGraphics")  # how many real pixels the screen has
endif()

# ---- Checkpoint 3 test: lamps on the real roads (path B1, X-Plane photometric lights via XPLMInstance) ----
add_library(LumenGrid SHARED src/spike/spike_stream.cpp src/ui/xp_window.cpp src/ui/gl_min.cpp)
target_link_libraries(LumenGrid PRIVATE lg_common lg_ui)
add_custom_command(TARGET LumenGrid POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts" "${CMAKE_BINARY_DIR}/plugins/LumenGrid/fonts")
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

# ---- LumenGrid's windows: Dear ImGui (third_party) plus our own look; no X-Plane calls in this library ----
add_library(lg_ui STATIC
  src/ui/ui_core.cpp
  src/ui/kit.cpp
  src/ui/settings_view.cpp
  src/ui/small_views.cpp
  third_party/imgui/imgui.cpp
  third_party/imgui/imgui_draw.cpp
  third_party/imgui/imgui_tables.cpp
  third_party/imgui/imgui_widgets.cpp
)
target_include_directories(lg_ui PUBLIC src)
target_include_directories(lg_ui SYSTEM PUBLIC third_party/imgui)
target_compile_definitions(lg_ui PUBLIC IMGUI_USER_CONFIG="ui/lg_imconfig.h")

# Tiny test plugin for the new look; not part of the release.
add_library(LumenGridUITest SHARED src/uitest/ui_test.cpp src/ui/xp_window.cpp src/ui/gl_min.cpp)
target_link_libraries(LumenGridUITest PRIVATE lg_ui xplm)
set(LG_UITEST_DIR "${CMAKE_BINARY_DIR}/plugins/LumenGridUITest")
set_target_properties(LumenGridUITest PROPERTIES
  OUTPUT_NAME "LumenGridUITest" SUFFIX ".xpl" PREFIX ""
  RUNTIME_OUTPUT_DIRECTORY "${LG_UITEST_DIR}/${LG_PLATFORM_DIR}"
  LIBRARY_OUTPUT_DIRECTORY "${LG_UITEST_DIR}/${LG_PLATFORM_DIR}")
if(NOT MSVC AND NOT APPLE)
  target_link_options(LumenGridUITest PRIVATE -static-libstdc++ -static-libgcc -Wl,--gc-sections -Wl,--exclude-libs,ALL)
endif()
add_custom_command(TARGET LumenGridUITest POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts" "${LG_UITEST_DIR}/fonts")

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
add_executable(test_lean tests/test_lean.cpp)
target_link_libraries(test_lean PRIVATE lg_core)
add_test(NAME lean COMMAND test_lean)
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
# The windows, in a stand-in for X-Plane (tests/fake_xp): X-Plane's own drawing at three UI sizes, OpenGL, no font files.
add_library(fake_xp STATIC tests/fake_xp/fake_xplm.cpp src/ui/xp_window.cpp src/ui/gl_min.cpp)
target_include_directories(fake_xp PUBLIC src tests "${XPLANE_SDK}/CHeaders/XPLM" "${XPLANE_SDK}/CHeaders/Widgets")
target_compile_definitions(fake_xp PUBLIC XPLM=1 XPWIDGETS=1 XPLM200=1 XPLM210=1 XPLM300=1 XPLM301=1 XPLM302=1 XPLM303=1 XPLM400=1 XPLM410=1 XPLM420=1
  $<$<BOOL:${WIN32}>:IBM=1> $<$<BOOL:${APPLE}>:APL=1> $<$<NOT:$<OR:$<BOOL:${WIN32}>,$<BOOL:${APPLE}>>>:LIN=1>)
target_link_libraries(fake_xp PUBLIC lg_ui lg_core ${CMAKE_DL_LIBS})
add_executable(test_ui tests/test_ui.cpp src/uitest/ui_test.cpp)
target_link_libraries(test_ui PRIVATE fake_xp)
add_executable(ui_pictures tests/ui_pictures.cpp)
target_link_libraries(ui_pictures PRIVATE fake_xp)
add_dependencies(test_ui LumenGridUITest)
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/ui_pics")
# The whole plugin in the stand-in: every control of the settings window against the settings file.
add_executable(test_settings tests/test_settings.cpp src/spike/spike_stream.cpp src/common/log.cpp src/common/platform.cpp)
target_link_libraries(test_settings PRIVATE fake_xp)
foreach(v "values;1.0" "values;1.5" "roads;1.0" "presets;1.0" "menus;1.0" "window;1.0" "window;2.0" "fresh;1.0" "refused;1.0" "undrawn;1.0" "invite;1.0" "invite;1.5")
  list(GET v 0 part)
  list(GET v 1 sc)
  add_test(NAME settings_${part}_${sc} COMMAND test_settings "${CMAKE_BINARY_DIR}/test_tmp" "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts" ${part} ${sc})
  set_tests_properties(settings_${part}_${sc} PROPERTIES TIMEOUT 90)
endforeach()
if(WIN32)
  add_test(NAME settings_old_1.0 COMMAND test_settings "${CMAKE_BINARY_DIR}/test_tmp" "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts" old 1.0)
endif()
# The whole plugin flown over a made-up town with a camera as fast as an outside view (or over a real city: see the file).
add_executable(test_flight tests/test_flight.cpp src/common/log.cpp src/common/platform.cpp)
target_link_libraries(test_flight PRIVATE fake_xp)
foreach(half 0123567 98 01234 01a7 01b7 c d e f g h i j k r)  # split to run side by side; the parts keep their order (8 and 9: over hills, a and b: X-Plane loads scenery, d to h: the guard, what may be drawn and done at most: in flight, while the camera swings, low towards a town, camera 30 km away, camera over 50 km away; i: as far as X-Plane draws, j: every light of every frame, twice, k: daylight, r: the slider of a replay)
  add_test(NAME flight_${half} COMMAND test_flight "${CMAKE_BINARY_DIR}/test_tmp/flight_${half}")
  set_tests_properties(flight_${half} PROPERTIES TIMEOUT 120 PROCESSORS 2 ENVIRONMENT "LG_PARTS=${half}")
endforeach()
# The same flight again with every piece looked at in every frame: exactly the same lights?
add_test(NAME flight_j_all COMMAND test_flight "${CMAKE_BINARY_DIR}/test_tmp/flight_j_all")
set_tests_properties(flight_j_all PROPERTIES TIMEOUT 120 PROCESSORS 2 FIXTURES_REQUIRED frames
  ENVIRONMENT "LG_PARTS=j;LG_NEVER_REST=1;LG_SAME_AS=${CMAKE_BINARY_DIR}/test_tmp/flight_j/frames.txt")
set_tests_properties(flight_j PROPERTIES FIXTURES_SETUP frames)
# Host tool: what X-Plane would draw at given cameras, from the object files the plugin loads (see the top of the file).
add_executable(look_tool tests/look_tool.cpp src/spike/spike_stream.cpp src/common/log.cpp src/common/platform.cpp)
target_link_libraries(look_tool PRIVATE fake_xp)
# Host tool: what the plugin costs, and a sum over every light of every frame to prove that a change left the look alone.
add_executable(bench_tool tests/bench_tool.cpp src/common/log.cpp src/common/platform.cpp)
target_link_libraries(bench_tool PRIVATE fake_xp)
add_executable(look_cmp tests/look_cmp.cpp)
target_link_libraries(look_cmp PRIVATE lg_core)
# These have their own clipboard, web and folder opening: they must not touch the real ones.
set_source_files_properties(src/common/platform.cpp TARGET_DIRECTORY test_settings PROPERTIES
  COMPILE_DEFINITIONS "$<$<OR:$<STREQUAL:$<TARGET_PROPERTY:NAME>,test_settings>,$<STREQUAL:$<TARGET_PROPERTY:NAME>,test_flight>,$<STREQUAL:$<TARGET_PROPERTY:NAME>,look_tool>,$<STREQUAL:$<TARGET_PROPERTY:NAME>,bench_tool>>:LG_TEST_SYSTEM>")
foreach(v "1.0;panel" "1.25;panel" "2.0;panel" "1.0;nofont")
  list(GET v 0 sc)
  list(GET v 1 mode)
  add_test(NAME ui_${mode}_${sc} COMMAND test_ui "${LG_UITEST_DIR}" "${CMAKE_BINARY_DIR}/ui_pics" ${sc} ${mode})
endforeach()
if(WIN32)  # needs a real OpenGL
  add_test(NAME ui_old_1.0 COMMAND test_ui "${LG_UITEST_DIR}" "${CMAKE_BINARY_DIR}/ui_pics" 1.0 old)
  add_test(NAME ui_old_1.5 COMMAND test_ui "${LG_UITEST_DIR}" "${CMAKE_BINARY_DIR}/ui_pics" 1.5 old)
endif()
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
target_compile_definitions(view_tool PRIVATE LG_SRC_DIR="${CMAKE_CURRENT_SOURCE_DIR}/src")

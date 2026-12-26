cmake_minimum_required(VERSION 3.28...3.30)

include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/common/bootstrap.cmake" NO_POLICY_SCOPE)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS buildspec.json)

project(${_name} VERSION ${_version} LANGUAGES C CXX RC)

if(NOT WIN32)
  message(FATAL_ERROR "OBS only has a hidden render GPU setting on Windows; other systems are not supported.")
endif()


include(compilerconfig)
include(defaults)
include(helpers)

find_package(libobs REQUIRED)
find_package(obs-frontend-api REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS Widgets Core)

# --- plugin -----------------------------------------------------------------
add_library(${CMAKE_PROJECT_NAME} MODULE)
target_sources(
  ${CMAKE_PROJECT_NAME}
  PRIVATE
    src/audio-balance.cpp
    src/audio-balance.hpp
    src/audio-page.cpp
    src/audio-page.hpp
    src/bitrate-control.cpp
    src/bitrate-control.hpp
    src/core.cpp
    src/core.hpp
    src/encoder-handover.cpp
    src/encoder-handover.hpp
    src/fast-capture.cpp
    src/fast-capture.hpp
    src/frame-bridge.cpp
    src/frame-bridge.hpp
    src/game-capture.cpp
    src/game-capture.hpp
    src/gpu-dialog.cpp
    src/gpu-dialog.hpp
    src/gpus.cpp
    src/gpus.hpp
    src/leveler.cpp
    src/leveler.hpp
    src/log.hpp
    src/plugin-main.cpp
    src/quality-control.cpp
    src/quality-control.hpp
    src/restart.cpp
    src/restart.hpp
    src/settings.cpp
    src/settings.hpp
    src/sha256.cpp
    src/sha256.hpp
    src/slow-capture-warning.cpp
    src/slow-capture-warning.hpp
    src/stream-header.cpp
    src/stream-header.hpp
    src/stream-tuner.cpp
    src/stream-tuner.hpp
    src/updater.cpp
    src/updater.hpp
)
target_link_libraries(
  ${CMAKE_PROJECT_NAME}
  PRIVATE OBS::libobs OBS::obs-frontend-api Qt6::Core Qt6::Widgets dxgi d3d11 d3d12 winhttp bcrypt shell32
)
target_compile_definitions(
  ${CMAKE_PROJECT_NAME}
  PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN "PLUGIN_VERSION=\"${PROJECT_VERSION}\"" "PLUGIN_VERSION_W=L\"${PROJECT_VERSION}\""
)
set_target_properties_plugin(${CMAKE_PROJECT_NAME} PROPERTIES OUTPUT_NAME ${_name})

# --- helper: restarts OBS, runs updates and resets the setting --------------
# A separate program because all three jobs need OBS to be closed.
add_executable(obs-gpu-select-helper WIN32 helper/main.cpp helper/helper.rc src/core.cpp src/sha256.cpp)
target_include_directories(obs-gpu-select-helper PRIVATE src helper)
target_link_libraries(obs-gpu-select-helper PRIVATE bcrypt shell32 ole32 user32 advapi32)
# It can run as administrator, so it must not load DLLs from its own folder.
target_link_options(obs-gpu-select-helper PRIVATE /DEPENDENTLOADFLAG:0x800)
target_compile_definitions(obs-gpu-select-helper PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
set_property(TARGET obs-gpu-select-helper PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
install(TARGETS obs-gpu-select-helper RUNTIME DESTINATION "${CMAKE_PROJECT_NAME}/bin/64bit")

# --- tests ------------------------------------------------------------------
enable_testing()
add_executable(core-test tests/core-test.cpp src/core.cpp src/sha256.cpp)
target_include_directories(core-test PRIVATE src)
target_link_libraries(core-test PRIVATE bcrypt)
target_compile_definitions(core-test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
add_test(NAME core COMMAND core-test)

add_executable(bitrate-test tests/bitrate-test.cpp src/bitrate-control.cpp)
target_include_directories(bitrate-test PRIVATE src)
add_test(NAME bitrate COMMAND bitrate-test)

add_executable(quality-test tests/quality-test.cpp src/quality-control.cpp)
target_include_directories(quality-test PRIVATE src)
add_test(NAME quality COMMAND quality-test)

add_executable(header-test tests/header-test.cpp src/stream-header.cpp)
target_include_directories(header-test PRIVATE src)
add_test(NAME header COMMAND header-test)

add_executable(leveler-test tests/leveler-test.cpp src/leveler.cpp)
target_include_directories(leveler-test PRIVATE src)
target_compile_definitions(leveler-test PRIVATE NOMINMAX)
add_test(NAME leveler COMMAND leveler-test)

# Needs two GPUs, so it is run by hand: see tests/bridge-bench.cpp
add_executable(bridge-bench EXCLUDE_FROM_ALL tests/bridge-bench.cpp src/frame-bridge.cpp)
target_include_directories(bridge-bench PRIVATE src)
target_link_libraries(bridge-bench PRIVATE dxgi d3d11 d3d12)
target_compile_definitions(bridge-bench PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)

# Sent to people with NVIDIA cards, see tools/nvidia-test/main.cpp
add_executable(nvidia-test EXCLUDE_FROM_ALL tools/nvidia-test/main.cpp)
target_link_libraries(nvidia-test PRIVATE d3d11 dxgi shell32)
target_compile_definitions(nvidia-test PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
set_property(TARGET nvidia-test PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

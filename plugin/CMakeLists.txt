# Tapedream Audio Unit (and Standalone app), Apple silicon only. Built on the Mac mini by
# .github/workflows/tapedream-au.yml:  cmake -S music/tapedream/plugin -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
#
# Targets
#   Tapedream (AU, Standalone)    the instrument; macOS only
#   tapedream-plugin-render       offline renderer that drives the real Processor (AU <-> native parity)
#   TapedreamPluginTests          Processor / ParamLayout / real-time tests
#   TapedreamPresetIOTests        PresetIO tests (juce_core only)
# Everything but the AU/Standalone wrappers also builds on Linux (the JUCE Linux dependencies: pkg-config, freetype,
# fontconfig, alsa, GL, X11, webkit2gtk-4.1, gtk3), which is how it is developed on the TrueNAS host.
#
# The editor serves the web UI from plugin/../web/dist-plugin (npm run build:plugin in music/tapedream/web), packed
# into one zip that is embedded as binary data.
cmake_minimum_required(VERSION 3.22)

# One version for the project (music/tapedream/VERSION): the binaries' CFBundleShortVersionString matches the release.
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/../VERSION TAPEDREAM_VERSION LIMIT_COUNT 1)

if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin")
  # arm64 only (owner decision); must be set before project().
  set(CMAKE_OSX_ARCHITECTURES arm64 CACHE STRING "" FORCE)
  set(CMAKE_OSX_DEPLOYMENT_TARGET 12.0 CACHE STRING "")
  project(TapedreamPlugin VERSION ${TAPEDREAM_VERSION} LANGUAGES C CXX OBJC OBJCXX)
else()
  project(TapedreamPlugin VERSION ${TAPEDREAM_VERSION} LANGUAGES C CXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Determinism: no fused multiply-add contraction, no fast-math (anywhere; core/ also sets it on its own target).
add_compile_options(-ffp-contract=off)

# No build-machine paths in the binaries (released assets are scanned for runner paths): the checkout becomes ".",
# the build directory (which holds the fetched JUCE sources) becomes "build".
get_filename_component(TAPEDREAM_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)
add_compile_options(
  "-ffile-prefix-map=${CMAKE_BINARY_DIR}=build"
  "-ffile-prefix-map=${TAPEDREAM_REPO_ROOT}=."
  "-fmacro-prefix-map=${CMAKE_BINARY_DIR}=build"
  "-fmacro-prefix-map=${TAPEDREAM_REPO_ROOT}=.")

# JUCE, pinned in plugin/JUCE_VERSION (newest 9.0.x tag at least 14 days old).
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/JUCE_VERSION TAPEDREAM_JUCE_VERSION LIMIT_COUNT 1)
include(FetchContent)
FetchContent_Declare(JUCE
  GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
  GIT_TAG ${TAPEDREAM_JUCE_VERSION}
  GIT_SHALLOW ON)
FetchContent_MakeAvailable(JUCE)

# The engine: the same target (and flags) as the native build.
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../core ${CMAKE_CURRENT_BINARY_DIR}/core)

enable_testing()

# JUCE console apps without the parts a headless tool never uses.
set(TAPEDREAM_CONSOLE_DEFS JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_DISPLAY_SPLASH_SCREEN=0 JUCE_STANDALONE_APPLICATION=1)

# ---- PresetIO tests: juce_core only, so they also build and run on the TrueNAS host ----
juce_add_console_app(TapedreamPresetIOTests PRODUCT_NAME "TapedreamPresetIOTests")
target_sources(TapedreamPresetIOTests PRIVATE tests/PresetIOMain.cpp tests/PresetIOTests.cpp Source/PresetIO.cpp)
target_include_directories(TapedreamPresetIOTests PRIVATE Source)
target_compile_definitions(TapedreamPresetIOTests PRIVATE ${TAPEDREAM_CONSOLE_DEFS})
target_link_libraries(TapedreamPresetIOTests PRIVATE tapedream_core juce::juce_core juce::juce_recommended_config_flags)
add_test(NAME tapedream_presetio_tests COMMAND TapedreamPresetIOTests)

# ---- the web UI bundle (same sources as the browser app), embedded as one zip ----
set(TAPEDREAM_WEB_DIST "${CMAKE_CURRENT_SOURCE_DIR}/../web/dist-plugin" CACHE PATH "Output of `npm run build:plugin` in music/tapedream/web")
if(NOT EXISTS "${TAPEDREAM_WEB_DIST}/index.html")
  message(FATAL_ERROR "No web UI bundle at ${TAPEDREAM_WEB_DIST}: run `npm ci && npm run build:plugin` in music/tapedream/web first.")
endif()
file(GLOB_RECURSE TAPEDREAM_WEB_FILES RELATIVE "${TAPEDREAM_WEB_DIST}" CONFIGURE_DEPENDS "${TAPEDREAM_WEB_DIST}/*")
list(SORT TAPEDREAM_WEB_FILES)
set(TAPEDREAM_WEB_DEPENDS "")
foreach(f IN LISTS TAPEDREAM_WEB_FILES)
  list(APPEND TAPEDREAM_WEB_DEPENDS "${TAPEDREAM_WEB_DIST}/${f}")
endforeach()
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(TAPEDREAM_WEB_ZIP "${CMAKE_CURRENT_BINARY_DIR}/tapedream_web.zip")
# A build-time step that depends on every file of the bundle (a rebuilt UI is repacked on the next build, never stale),
# and reproducible (pack_web_bundle.py fixes the entries' timestamps: the same bundle is the same bytes).
add_custom_command(
  OUTPUT "${TAPEDREAM_WEB_ZIP}"
  COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/pack_web_bundle.py" "${TAPEDREAM_WEB_DIST}" "${TAPEDREAM_WEB_ZIP}"
  DEPENDS ${TAPEDREAM_WEB_DEPENDS} "${CMAKE_CURRENT_SOURCE_DIR}/pack_web_bundle.py"
  COMMENT "Packing the web UI bundle"
  VERBATIM)
juce_add_binary_data(TapedreamWebBundle SOURCES "${TAPEDREAM_WEB_ZIP}")

set(TAPEDREAM_PLUGIN_SOURCES
  Source/Processor.cpp
  Source/ParamLayout.cpp
  Source/PresetIO.cpp
  Source/WebBundle.cpp
  Source/Editor.cpp)

set(TAPEDREAM_PLUGIN_DEFS JUCE_WEB_BROWSER=1 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0)

# ---- the instrument (Audio Unit and Standalone exist on macOS only) ----
if(APPLE)
juce_add_plugin(Tapedream
  FORMATS AU Standalone
  IS_SYNTH TRUE
  NEEDS_MIDI_INPUT TRUE
  PLUGIN_MANUFACTURER_CODE Gmye
  PLUGIN_CODE Tdrm
  COMPANY_NAME "Geoff Myers"
  PRODUCT_NAME "Tapedream"
  NEEDS_WEB_BROWSER TRUE)
target_sources(Tapedream PRIVATE ${TAPEDREAM_PLUGIN_SOURCES} Source/PluginEntry.cpp)
target_include_directories(Tapedream PRIVATE Source)
target_compile_definitions(Tapedream PUBLIC ${TAPEDREAM_PLUGIN_DEFS})
target_link_libraries(Tapedream
  PRIVATE
    tapedream_core
    TapedreamWebBundle
    juce::juce_audio_utils
    juce::juce_gui_extra
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags)
endif()

# ---- headless tools: they compile the same sources against their own copy of the JUCE modules ----
function(tapedream_console_tool target)
  juce_add_console_app(${target} PRODUCT_NAME "${target}" NEEDS_WEB_BROWSER TRUE)
  target_sources(${target} PRIVATE ${TAPEDREAM_PLUGIN_SOURCES} ${ARGN})
  target_include_directories(${target} PRIVATE Source)
  target_compile_definitions(${target} PRIVATE ${TAPEDREAM_PLUGIN_DEFS} JUCE_STANDALONE_APPLICATION=1)
  target_link_libraries(${target}
    PRIVATE
      tapedream_core
      TapedreamWebBundle
      juce::juce_audio_utils
      juce::juce_gui_extra
      juce::juce_recommended_config_flags)
endfunction()

# tapedream-plugin-render: drives the real Processor with a fake playhead (AU <-> native parity)
tapedream_console_tool(tapedream-plugin-render Source/OfflineRenderMain.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../native/render/midi_file.cpp ${CMAKE_CURRENT_SOURCE_DIR}/../native/render/wav.cpp)
target_include_directories(tapedream-plugin-render PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../native/render)

# TapedreamPluginTests: ParamLayout, Processor state/programs, real-time safety
tapedream_console_tool(TapedreamPluginTests tests/PluginTestsMain.cpp tests/PluginTests.cpp tests/PresetIOTests.cpp tests/AllocCounter.cpp)
add_test(NAME tapedream_plugin_tests COMMAND TapedreamPluginTests)

# The engine library, shared by the native build (tests, renderer) and the JUCE plugin (plugin/CMakeLists.txt).
# It depends on nothing but the standard library. WASM builds the same sources with web/build-wasm.sh.
# Sources are globbed like build-wasm.sh's `find core -name '*.cpp'`, so every build sees the same file set.
file(GLOB_RECURSE TAPEDREAM_CORE_SOURCES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)
add_library(tapedream_core STATIC ${TAPEDREAM_CORE_SOURCES})
target_include_directories(tapedream_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(tapedream_core PUBLIC cxx_std_20)
# Determinism: no fused multiply-add contraction, no fast-math (the same flag in every build of core/).
target_compile_options(tapedream_core PRIVATE -ffp-contract=off -Wall -Wextra -Werror)

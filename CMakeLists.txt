cmake_minimum_required(VERSION 3.20)
project(tapedream LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# Long audio tests need optimisation; keep debug info for failures.
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

# Determinism: no fused multiply-add contraction, no fast-math (anywhere).
add_compile_options(-ffp-contract=off)

# ---- core: the engine library (no dependencies beyond the standard library) ----
add_subdirectory(core)

# ---- tests ----
include(CTest)
include(FetchContent)
# doctest is header-only: fetch it without running its (old-policy) CMakeLists.
FetchContent_Declare(doctest
  GIT_REPOSITORY https://github.com/doctest/doctest.git
  GIT_TAG ae7a13539fb71f270b87eb2e874fbac80bc8dda2  # v2.4.11, pinned by commit (a tag can be moved)
  SOURCE_SUBDIR do-not-add-subdirectory)
FetchContent_MakeAvailable(doctest)
add_library(doctest_headers INTERFACE)
target_include_directories(doctest_headers SYSTEM INTERFACE ${doctest_SOURCE_DIR})

# ---- native tools: renderer, compare, I/O (nlohmann/json is linked only here, never by core) ----
FetchContent_Declare(nlohmann_json
  GIT_REPOSITORY https://github.com/nlohmann/json.git
  GIT_TAG 55f93686c01528224f448c19128836e7df245f72)  # v3.12.0 (released 2025-04-11), pinned by commit
FetchContent_MakeAvailable(nlohmann_json)
add_library(tapedream_io STATIC
  native/render/wav.cpp native/render/midi_file.cpp native/render/preset.cpp native/render/fingerprint.cpp)
target_include_directories(tapedream_io PUBLIC native/render)
target_link_libraries(tapedream_io PUBLIC tapedream_core PRIVATE nlohmann_json::nlohmann_json)
target_compile_options(tapedream_io PRIVATE -Wall -Wextra -Werror)
add_executable(tapedream-render native/render/main.cpp)
target_link_libraries(tapedream-render PRIVATE tapedream_io nlohmann_json::nlohmann_json)
target_compile_options(tapedream-render PRIVATE -Wall -Wextra -Werror)
add_executable(tapedream-compare native/tools/compare_main.cpp)
target_link_libraries(tapedream-compare PRIVATE tapedream_io)
target_compile_options(tapedream-compare PRIVATE -Wall -Wextra -Werror)

# The performance gate: 8 voices and every effect at maximum, as a fraction of one core (ctest -L slow; the AU
# workflow runs it on the M1 with the limit of 10 %).
add_executable(tapedream-bench native/bench/main.cpp)
target_link_libraries(tapedream-bench PRIVATE tapedream_core)
target_compile_options(tapedream-bench PRIVATE -Wall -Wextra -Werror)

add_executable(tapedream-dump-param-curves native/tools/dump_param_curves.cpp)
target_link_libraries(tapedream-dump-param-curves PRIVATE tapedream_core)
target_compile_options(tapedream-dump-param-curves PRIVATE -Wall -Wextra -Werror)

file(GLOB TAPEDREAM_TEST_SOURCES CONFIGURE_DEPENDS native/tests/*.cpp)
add_executable(tapedream_tests ${TAPEDREAM_TEST_SOURCES})
target_link_libraries(tapedream_tests PRIVATE tapedream_core tapedream_io doctest_headers)
target_compile_options(tapedream_tests PRIVATE -Wall -Wextra)
target_compile_definitions(tapedream_tests PRIVATE
  TD_LOCK_PATH="${CMAKE_CURRENT_SOURCE_DIR}/params/ids.lock"
  TD_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
  TD_BUILD_DIR="${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME tapedream_tests COMMAND tapedream_tests -tce=long_run_extremes)
# Ten minutes of extreme settings (about a minute of CPU): run on its own with `ctest -L slow`.
add_test(NAME tapedream_slow COMMAND tapedream_tests -tc=long_run_extremes)
set_tests_properties(tapedream_slow PROPERTIES LABELS slow TIMEOUT 900)

# Performance regression guards (ctest -L slow). The x86 host (i9-14900K, a busy TrueNAS) measured 11.4 to 11.9 % of
# one core for 8 voices with every effect at maximum; the guard is 20 % so only a real regression trips it. The
# 10 % gate that counts is the M1's, in tapedream-au.yml. The second test is the fresh-deck edge at block 32 and 96 kHz.
add_test(NAME tapedream_bench COMMAND tapedream-bench --seconds 60 --max-fraction 0.20)
add_test(NAME tapedream_bench_fresh_deck COMMAND tapedream-bench --fresh-deck --rate 96000 --block 32 --max-ratio 1.0)
set_tests_properties(tapedream_bench tapedream_bench_fresh_deck PROPERTIES LABELS slow TIMEOUT 300)

# Python tooling tests and the determinism lint (core/ must not call libm transcendentals).
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME check_no_libm COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_no_libm.py ${CMAKE_CURRENT_SOURCE_DIR}/core)
  add_test(NAME test_check_no_libm COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_check_no_libm.py)
  add_test(NAME check_presets COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/check_presets.py)
  add_test(NAME test_check_presets COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_check_presets.py)
  add_test(NAME test_chord_check COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_chord_check.py)
  add_test(NAME test_compare COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_compare.py $<TARGET_FILE:tapedream-compare>)
  add_test(NAME test_render_cli COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_render_cli.py $<TARGET_FILE:tapedream-render>)
  add_test(NAME test_jazz_midi COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_jazz_midi.py)
  add_test(NAME test_pack_web_bundle COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_pack_web_bundle.py)
  # The release tooling is mono-repo only (excluded from the public snapshot): its tests run only where it exists.
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tools/release.sh)
    add_test(NAME test_release_probes COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_release_probes.py)
    add_test(NAME test_release_scan COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/test_release_scan.py)
  endif()
endif()

if(Python3_FOUND)
  add_test(NAME golden_check COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/golden.py check
           --render $<TARGET_FILE:tapedream-render>)
endif()

# Native <-> WASM parity (skipped, exit 77, until `bash web/build-wasm.sh` has produced web/public/tapedream.wasm;
# the wasm build needs Docker, so it is never built at test time) and the JS unit tests.
find_program(NODE_EXECUTABLE node)
if(NODE_EXECUTABLE)
  add_test(NAME js_unit_tests COMMAND ${NODE_EXECUTABLE} --test WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}/web)
  add_test(NAME wasm_parity COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/tools/parity.sh --quick --skip-if-no-wasm)
  set_tests_properties(wasm_parity PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "BUILD_DIR=${CMAKE_CURRENT_BINARY_DIR}")
endif()

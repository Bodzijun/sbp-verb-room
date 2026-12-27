cmake_minimum_required(VERSION 3.16)
if(POLICY CMP0091)
  cmake_policy(SET CMP0091 NEW)
endif()
project(verb VERSION 0.8.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(MSVC)
  # Static CRT (/MT for Release, /MTd for Debug) so Windows binaries load without VC++ Redistributable.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
find_package(Threads REQUIRED)

add_library(verbcore STATIC
  src/render.cpp src/tail.cpp src/rt_engine.cpp src/energy.cpp
  src/motion_grid.cpp src/motion_grid.hpp src/motion_worker.inc src/motion_audio.inc src/motion_state_audio.inc)
set_target_properties(verbcore PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(verbcore PUBLIC Threads::Threads)
target_include_directories(verbcore PUBLIC src)
if(MSVC)
  target_compile_options(verbcore PRIVATE /utf-8)
endif()
set(VERB_X86_TARGET OFF)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|x64|i[3-6]86)$")
  set(VERB_X86_TARGET ON)
endif()
# A universal Apple build must use flags supported by every slice, including arm64.
if(APPLE AND CMAKE_OSX_ARCHITECTURES MATCHES "(^|;)arm64($|;)")
  set(VERB_X86_TARGET OFF)
endif()
option(VERB_AVX2 "Require AVX2/FMA for the engine (x86 targets only)" ${VERB_X86_TARGET})
if(VERB_AVX2 AND NOT VERB_X86_TARGET)
  message(FATAL_ERROR "VERB_AVX2 requires an x86-only target. Use -DVERB_AVX2=OFF for ARM or universal builds.")
endif()
target_compile_definitions(verbcore PUBLIC VERB_REQUIRE_AVX2=$<BOOL:${VERB_AVX2}>)
if(NOT MSVC)
  target_compile_options(verbcore PRIVATE -O3 -Wall -Wextra)
  if(VERB_AVX2)
    target_compile_options(verbcore PRIVATE -mavx2 -mfma)
  endif()
elseif(VERB_AVX2)
  target_compile_options(verbcore PRIVATE /arch:AVX2)
endif()
# R080-D5: the same engine with the audio-thread phase timers compiled in (src/phase_timers.hpp). Only
# motion_multiroom_test links it; the timers stay idle unless the environment variable VERB_PHASE_TIMERS is set.
# verbcore and the plug-in contain no timer code.
get_target_property(VERB_CORE_SOURCES verbcore SOURCES)
add_library(verbcore_phase STATIC ${VERB_CORE_SOURCES} src/phase_timers.cpp src/phase_timers.hpp)
set_target_properties(verbcore_phase PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(verbcore_phase PUBLIC Threads::Threads)
target_include_directories(verbcore_phase PUBLIC src)
target_compile_definitions(verbcore_phase PUBLIC $<TARGET_PROPERTY:verbcore,INTERFACE_COMPILE_DEFINITIONS> VERB_PHASE_TIMERS=1)
target_compile_options(verbcore_phase PRIVATE $<TARGET_PROPERTY:verbcore,COMPILE_OPTIONS>)

add_executable(verb src/main.cpp)
target_link_libraries(verb PRIVATE verbcore)

add_executable(verbdir_tool src/verbdir_tool.cpp)
target_link_libraries(verbdir_tool PRIVATE verbcore)

add_executable(rt_test src/rt_test.cpp)
target_link_libraries(rt_test PRIVATE verbcore)

add_executable(motion_test src/motion_test.cpp)
target_link_libraries(motion_test PRIVATE verbcore)

add_executable(tail_regression src/tail_regression.cpp)
target_link_libraries(tail_regression PRIVATE verbcore)
add_executable(engine_groups_test src/engine_groups_test.cpp)
target_link_libraries(engine_groups_test PRIVATE verbcore)
enable_testing()
add_test(NAME engine_groups COMMAND engine_groups_test)
set_tests_properties(engine_groups PROPERTIES TIMEOUT 900)
add_test(NAME motion_tail COMMAND motion_test)
set_tests_properties(motion_tail PROPERTIES TIMEOUT 900)
# 0.6.1 R061-D4: FX portal modules (Dispersion design, Echo off, order, Build-up, bit-identity, stability, live changes, allocations)
add_test(NAME fx_portal_modules COMMAND rt_test scenes)
set_tests_properties(fx_portal_modules PROPERTIES ENVIRONMENT "VERB_ONLY_R061_FX=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 900)
add_test(NAME tail_regression COMMAND tail_regression)
add_test(NAME cathedral_tail COMMAND tail_regression)
set_tests_properties(cathedral_tail PROPERTIES ENVIRONMENT "VERB_CATHEDRAL_ONLY=1")
add_test(NAME vsl_hall_tail COMMAND tail_regression)
set_tests_properties(vsl_hall_tail PROPERTIES ENVIRONMENT "VERB_VSL_TAIL_ONLY=1")
add_executable(quality_test src/quality_test.cpp)
target_link_libraries(quality_test PRIVATE verbcore)
add_test(NAME quality_test COMMAND quality_test)
add_executable(energy_test src/energy_test.cpp)
target_link_libraries(energy_test PRIVATE verbcore)
add_test(NAME energy_map COMMAND energy_test)
set_tests_properties(quality_test PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}")

# JUCE plugin (needs MSVC on Windows): cmake -DVERB_BUILD_PLUGIN=ON
option(VERB_BUILD_PLUGIN "Build the JUCE VST3 plugin" OFF)
if(VERB_BUILD_PLUGIN)
  find_package(Git REQUIRED)
  set(juce_source_dir "${CMAKE_CURRENT_SOURCE_DIR}/third_party/JUCE")
  set(juce_stem_patch "${CMAKE_CURRENT_SOURCE_DIR}/third_party/patches/juce-8.0.15-verb-stem-layouts.patch")
  if(NOT EXISTS "${juce_source_dir}/.git")
    message(FATAL_ERROR "JUCE checkout not found at ${juce_source_dir}. Initialise the JUCE submodule before configuring the plugin.")
  endif()

  set(juce_apply_patch "${GIT_EXECUTABLE}" apply --ignore-whitespace --whitespace=nowarn)
  execute_process(
    COMMAND ${juce_apply_patch} --reverse --check "${juce_stem_patch}"
    WORKING_DIRECTORY "${juce_source_dir}"
    RESULT_VARIABLE juce_patch_status
    OUTPUT_QUIET ERROR_QUIET)
  if(juce_patch_status STREQUAL "0")
    message(STATUS "JUCE 8.0.15 stem bus patch already applied")
  else()
    execute_process(
      COMMAND ${juce_apply_patch} --check "${juce_stem_patch}"
      WORKING_DIRECTORY "${juce_source_dir}"
      RESULT_VARIABLE juce_patch_status
      ERROR_VARIABLE juce_patch_error)
    if(NOT juce_patch_status STREQUAL "0")
      message(FATAL_ERROR
        "Cannot apply the Verb Room stem bus patch to ${juce_source_dir}. "
        "Expected JUCE 8.0.15 (91ad83a), either unmodified or with the complete patch applied.\n${juce_patch_error}")
    endif()
    execute_process(
      COMMAND ${juce_apply_patch} "${juce_stem_patch}"
      WORKING_DIRECTORY "${juce_source_dir}"
      RESULT_VARIABLE juce_patch_status
      ERROR_VARIABLE juce_patch_error)
    if(NOT juce_patch_status STREQUAL "0")
      message(FATAL_ERROR "Failed to apply ${juce_stem_patch} to ${juce_source_dir}.\n${juce_patch_error}")
    endif()
    message(STATUS "Applied JUCE 8.0.15 stem bus patch")
  endif()

  add_subdirectory(third_party/JUCE)
  add_subdirectory(plugin)
endif()

# E1 objective focused tests (not a long-suite invocation).
add_executable(e1_wet_test src/e1_wet_test.cpp)
target_link_libraries(e1_wet_test PRIVATE verbcore)
add_test(NAME e1_wet COMMAND e1_wet_test)
set_tests_properties(e1_wet PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 180)

# E2 listening renderer (tool only, not a test; renders out/E2/listen).
add_executable(e2_listen src/e2_listen.cpp)
target_link_libraries(e2_listen PRIVATE verbcore)
add_executable(e2_bench src/e2_bench.cpp)
target_link_libraries(e2_bench PRIVATE verbcore)
target_compile_definitions(e2_bench PRIVATE E2_NEW=1)
add_executable(e2_freeze_test src/e2_freeze_test.cpp)
target_link_libraries(e2_freeze_test PRIVATE verbcore)
add_test(NAME e2_freeze COMMAND e2_freeze_test)
set_tests_properties(e2_freeze PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)

# Unchanged 0.1.15 sources: focused forward-tolerance check, never installed.
if(VERB_BUILD_PLUGIN AND EXISTS "${CMAKE_SOURCE_DIR}/archive/pre-stage2-2026-11-10/src/render.cpp" AND EXISTS "${CMAKE_SOURCE_DIR}/out/E1/LegacyParser.cpp")
  set(E1_OLD "${CMAKE_SOURCE_DIR}/archive/pre-stage2-2026-11-10")
  add_library(e1_old_core STATIC EXCLUDE_FROM_ALL "${E1_OLD}/src/render.cpp" "${E1_OLD}/src/tail.cpp" "${E1_OLD}/src/rt_engine.cpp" "${E1_OLD}/src/energy.cpp")
  target_include_directories(e1_old_core PUBLIC "${E1_OLD}/src")
  target_link_libraries(e1_old_core PUBLIC Threads::Threads)
  if(MSVC)
    target_compile_options(e1_old_core PRIVATE /utf-8)
  endif()
  juce_add_console_app(E1LegacyParser PRODUCT_NAME "E1LegacyParser")
  set_target_properties(E1LegacyParser PROPERTIES EXCLUDE_FROM_ALL TRUE)
  target_sources(E1LegacyParser PRIVATE out/E1/LegacyParser.cpp "${E1_OLD}/plugin/PluginProcessor.cpp" "${E1_OLD}/plugin/PluginEditor.cpp" "${E1_OLD}/plugin/EnergyMapView.cpp")
  target_include_directories(E1LegacyParser PRIVATE "${E1_OLD}/plugin")
  target_compile_definitions(E1LegacyParser PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
  target_link_libraries(E1LegacyParser PRIVATE e1_old_core juce::juce_audio_utils juce::juce_recommended_config_flags)
endif()

# E13f profile ownership, live tails and normalization regressions.
add_executable(directivity_test src/directivity_test.cpp)
target_link_libraries(directivity_test PRIVATE verbcore)
add_test(NAME directivity_profiles COMMAND directivity_test)
set_tests_properties(directivity_profiles PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 180)

# R070-C0 Scene States (Preview) data model, v2 format, limits, compactMaterials, aperture rule, effective key scene.
add_executable(scene_states_test src/scene_states_test.cpp)
target_link_libraries(scene_states_test PRIVATE verbcore)
add_test(NAME scene_states COMMAND scene_states_test)
set_tests_properties(scene_states PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 180)

add_executable(state_bank_test src/state_bank_test.cpp)
target_link_libraries(state_bank_test PRIVATE verbcore)
add_test(NAME state_bank COMMAND state_bank_test)
set_tests_properties(state_bank PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 180)

add_executable(state_mix_test src/state_mix_test.cpp)
target_link_libraries(state_mix_test PRIVATE verbcore)
add_test(NAME state_mix COMMAND state_mix_test)
add_test(NAME state_mix_cpu COMMAND state_mix_test --cpu)
set_tests_properties(state_mix state_mix_cpu PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)

add_executable(state_early_test src/state_early_test.cpp)
target_link_libraries(state_early_test PRIVATE verbcore)
add_test(NAME state_early COMMAND state_early_test)
add_executable(state_listener_test src/state_listener_test.cpp)
target_link_libraries(state_listener_test PRIVATE verbcore)
add_test(NAME r070_d1_state_listener COMMAND state_listener_test)
set_tests_properties(r070_d1_state_listener PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)
add_executable(motion_state_test src/motion_state_test.cpp)
target_link_libraries(motion_state_test PRIVATE verbcore)
add_test(NAME r070_d3_motion_states COMMAND motion_state_test)
set_tests_properties(r070_d3_motion_states PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)

add_executable(motion_multiroom_test src/motion_multiroom_test.cpp)
target_include_directories(motion_multiroom_test PRIVATE "${CMAKE_SOURCE_DIR}/plugin")
target_link_libraries(motion_multiroom_test PRIVATE verbcore_phase)
if(WIN32)
  target_link_libraries(motion_multiroom_test PRIVATE psapi)
endif()
add_test(NAME r070_d5_motion_multiroom COMMAND motion_multiroom_test)
add_test(NAME r070_d5_motion_lifetime COMMAND motion_multiroom_test --lifetime)
set_tests_properties(r070_d5_motion_multiroom r070_d5_motion_lifetime PROPERTIES
  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
add_test(NAME r070_d6_ambix_keys COMMAND motion_multiroom_test --ambix-keys)
add_test(NAME r070_d6_ambix_rotation COMMAND motion_multiroom_test --ambix-stress)
add_test(NAME r070_d6_ambix_lifetime COMMAND motion_multiroom_test --ambix-lifetime)
set_tests_properties(r070_d6_ambix_keys r070_d6_ambix_rotation r070_d6_ambix_lifetime PROPERTIES
  WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
set_tests_properties(r070_d6_ambix_rotation PROPERTIES RUN_SERIAL TRUE)
add_test(NAME r070_d7_house_motion COMMAND motion_multiroom_test --house)
set_tests_properties(r070_d7_house_motion PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
# R080-F2: touching switching segments are one Motion opening (layouts bit for bit, double-leaf door vs Physics).
add_test(NAME r080_f2_motion_apertures COMMAND motion_multiroom_test --apertures)
set_tests_properties(r080_f2_motion_apertures PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)
# R080-F4: listener pose graph for several openings (geometry only; one opening = findMotionAnchors bit for bit).
add_test(NAME r080_f4_pose_graph COMMAND motion_multiroom_test --pose-graph)
set_tests_properties(r080_f4_pose_graph PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 120)
# R080-F5: Motion pose-graph bank under the internal switch EngineConfig::motionGraphBank (the long table: --graph-bank-full).
add_test(NAME r080_f5_graph_bank COMMAND motion_multiroom_test --graph-bank)
set_tests_properties(r080_f5_graph_bank PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 900)
add_test(NAME r080_f6_graph_audio COMMAND motion_multiroom_test --graph-audio)
set_tests_properties(r080_f6_graph_audio PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 900)
add_test(NAME r080_f7_graph_accuracy COMMAND motion_multiroom_test --graph-accuracy)
set_tests_properties(r080_f7_graph_accuracy PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
add_test(NAME r070_d8_street_motion COMMAND motion_multiroom_test --street)
set_tests_properties(r070_d8_street_motion PROPERTIES
  ENVIRONMENT "VERB_P7_PROFILE=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
set_tests_properties(state_early PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 240)

add_executable(tail_length_cache_test src/tail_length_cache_test.cpp)
target_link_libraries(tail_length_cache_test PRIVATE verbcore)
add_test(NAME r075_tail_length_cache COMMAND tail_length_cache_test)

add_executable(tail_chunk_test src/tail_chunk_test.cpp)
target_link_libraries(tail_chunk_test PRIVATE verbcore)
add_test(NAME r075_tail_chunks COMMAND tail_chunk_test)
# R081-F3: the work after the tail trace on the pool is byte-identical for any width.
add_executable(r081_post_parallel_test src/r081_post_parallel_test.cpp)
target_link_libraries(r081_post_parallel_test PRIVATE verbcore)
add_test(NAME r081_post_parallel COMMAND r081_post_parallel_test)
set_tests_properties(r081_post_parallel PROPERTIES TIMEOUT 300)

add_executable(eco_core_test src/eco_core_test.cpp)
target_link_libraries(eco_core_test PRIVATE verbcore)
add_test(NAME r080_eco_core COMMAND eco_core_test)
set_tests_properties(r080_eco_core PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)

# R080-D2: Freeze room-decay fit off the audio thread. Header-only (never links verbcore): the
# VERB_FREEZE_FIT_PROBE fitBank counter exists only in this target. Same code generation as verbcore.
add_executable(freeze_fit_offthread_test src/freeze_fit_offthread_test.cpp)
target_include_directories(freeze_fit_offthread_test PRIVATE src)
target_link_libraries(freeze_fit_offthread_test PRIVATE Threads::Threads)
if(MSVC)
  target_compile_options(freeze_fit_offthread_test PRIVATE /utf-8)
  if(VERB_AVX2)
    target_compile_options(freeze_fit_offthread_test PRIVATE /arch:AVX2)
  endif()
else()
  target_compile_options(freeze_fit_offthread_test PRIVATE -O3 -Wall -Wextra)
  if(VERB_AVX2)
    target_compile_options(freeze_fit_offthread_test PRIVATE -mavx2 -mfma)
  endif()
endif()
add_test(NAME r080_freeze_fit_offthread COMMAND freeze_fit_offthread_test)
set_tests_properties(r080_freeze_fit_offthread PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)

# R080-D3: deterministic output hash during a Motion keyed-generation handover (AmbiX1 door room of D6);
# the reference hashes are those of the sources before D3 (the zero-window EQ shortcut must stay bit-exact).
add_executable(motion_handover_hash_test src/motion_handover_hash_test.cpp)
target_include_directories(motion_handover_hash_test PRIVATE "${CMAKE_SOURCE_DIR}/plugin")
target_link_libraries(motion_handover_hash_test PRIVATE verbcore)
add_test(NAME r080_motion_handover_hash COMMAND motion_handover_hash_test)
set_tests_properties(r080_motion_handover_hash PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)

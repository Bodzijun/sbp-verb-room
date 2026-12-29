set(VERB_PLUGIN_SOURCES PluginProcessor.cpp PluginEditor.cpp EnergyMapView.cpp EditorSession.cpp SceneCommands.cpp WebParameterBindings.cpp EditorBridge.cpp UpdateChecker.cpp)

# ---- Opt-in WebView2 editor shell (task T1, docs/WebView_build_uk.md) -------------------------------------------------
# VERB_WEB_UI=ON builds the WebView editor code into the VST3 (Windows only). The native editor stays the default; the
# web editor is chosen at run time (env VERB_UI=web or the stored preference). VERB_WEB_UI=OFF builds exactly as before.
option(VERB_WEB_UI "Build the web editor into the plugin (Windows: WebView2, needs the SDK; macOS: system WKWebView)" ON)
set(VERB_WEBVIEW2_SDK_DIR "${CMAKE_SOURCE_DIR}/third_party/webview2" CACHE PATH
    "Directory that contains the unpacked Microsoft.Web.WebView2.<version> NuGet package")
set(VERB_WEB_DIR "${CMAKE_SOURCE_DIR}/web-ui" CACHE PATH
    "Directory embedded into the plugin as the web UI (T1: the shell page; later the built web-ui)")
set(VERB_WEB_UI_ACTIVE OFF)
set(VERB_WEB_UI_WIN OFF)   # web editor active on Windows (WebView2): the Windows-only test targets depend on it
if(VERB_WEB_UI AND APPLE)
  # macOS: JUCE uses the system WKWebView, no SDK and no extra dependency. Linux stays on the classic UI (no WebKitGTK).
  set(VERB_WEB_UI_ACTIVE ON)
  message(STATUS "Verb Room: web editor enabled (macOS WKWebView backend)")
elseif(VERB_WEB_UI AND WIN32)
  file(GLOB VERB_WEBVIEW2_HEADERS "${VERB_WEBVIEW2_SDK_DIR}/*Microsoft.Web.WebView2*/build/native/include/WebView2.h")
  if(VERB_WEBVIEW2_HEADERS)
    set(VERB_WEB_UI_ACTIVE ON)
    set(VERB_WEB_UI_WIN ON)
    set(JUCE_WEBVIEW2_PACKAGE_LOCATION "${VERB_WEBVIEW2_SDK_DIR}")
    message(STATUS "Verb Room: WebView2 editor shell enabled (SDK in ${VERB_WEBVIEW2_SDK_DIR})")
  else()
    message(WARNING "VERB_WEB_UI is ON but the WebView2 SDK was not found in ${VERB_WEBVIEW2_SDK_DIR} "
                    "(expected Microsoft.Web.WebView2.<version>/build/native/include/WebView2.h). The web editor is NOT built. "
                    "See docs/WebView_build_uk.md for how to obtain the NuGet package, or pass -DVERB_WEB_UI=OFF.")
  endif()
endif()

set(VERB_WEB_SOURCES "")
set(VERB_WEBVIEW_PLUGIN_ARGS "")
if(VERB_WEB_UI_ACTIVE)
  file(GLOB_RECURSE VERB_WEB_FILES CONFIGURE_DEPENDS "${VERB_WEB_DIR}/src/*" "${VERB_WEB_DIR}/assets/*" "${VERB_WEB_DIR}/schema/*" "${VERB_WEB_DIR}/fixtures/*")
  list(APPEND VERB_WEB_FILES "${VERB_WEB_DIR}/index.html")
  set(VERB_WEB_GENERATED "${CMAKE_CURRENT_BINARY_DIR}/generated/WebEmbeddedFiles.cpp")
  add_custom_command(
      OUTPUT "${VERB_WEB_GENERATED}"
      COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
      COMMAND "${CMAKE_COMMAND}" "-DWEB_ROOT=${VERB_WEB_DIR}" "-DOUT_CPP=${VERB_WEB_GENERATED}"
              -P "${CMAKE_CURRENT_SOURCE_DIR}/GenerateEmbedded.cmake"
      DEPENDS ${VERB_WEB_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/GenerateEmbedded.cmake"
      COMMENT "Embedding ${VERB_WEB_DIR} into the plugin")
  set(VERB_WEB_SOURCES VerbWebEditor.cpp WebResources.cpp "${VERB_WEB_GENERATED}")
  if(WIN32)
    list(APPEND VERB_WEB_SOURCES WebRuntimeProbe.cpp)   # WebView2 runtime probe: Windows only
    set(VERB_WEBVIEW_PLUGIN_ARGS NEEDS_WEBVIEW2 TRUE)
  endif()
endif()
# Definitions shared by every target that contains the web editor (JUCE modules must see one consistent setting).
set(VERB_WEB_DEFINITIONS JUCE_WEB_BROWSER=1 VERB_WEB_UI_ENABLED=1 "VERB_WEB_PLUGIN_VERSION=\"${PROJECT_VERSION}\"")
if(WIN32)
  list(APPEND VERB_WEB_DEFINITIONS JUCE_USE_WIN_WEBVIEW2_WITH_STATIC_LINKING=1)   # no WebView2 macros on Apple
endif()

juce_add_plugin(VerbPlugin
    COMPANY_NAME "SBP"
    PLUGIN_MANUFACTURER_CODE Ntsh
    PLUGIN_CODE Vrb1
    FORMATS VST3
    PRODUCT_NAME "Verb Room"
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT TRUE   # V04e: modulation routes may send notes/CC (event output bus); still an audio effect
    IS_MIDI_EFFECT FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE
    ${VERB_WEBVIEW_PLUGIN_ARGS}
    VST3_CATEGORIES Fx Reverb Spatial)

target_sources(VerbPlugin PRIVATE ${VERB_PLUGIN_SOURCES} ${VERB_WEB_SOURCES})
target_compile_definitions(VerbPlugin PUBLIC
    JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0
    VERB_ROOM_VST3_STEM_LAYOUTS=1)
if(VERB_WEB_UI_ACTIVE)
  target_compile_definitions(VerbPlugin PUBLIC ${VERB_WEB_DEFINITIONS})
  target_include_directories(VerbPlugin PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
else()
  target_compile_definitions(VerbPlugin PUBLIC JUCE_WEB_BROWSER=0)
endif()
target_link_libraries(VerbPlugin PRIVATE
    verbcore
    juce::juce_audio_utils
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags)

# Stress / robustness test (no plugin host needed)
juce_add_console_app(VerbPluginStress PRODUCT_NAME "VerbPluginStress")
target_sources(VerbPluginStress PRIVATE PluginStress.cpp ${VERB_PLUGIN_SOURCES})
target_compile_definitions(VerbPluginStress PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(VerbPluginStress PRIVATE verbcore juce::juce_audio_utils juce::juce_recommended_config_flags)

# Headless processor test (no plugin host needed)
juce_add_console_app(VerbPluginTest PRODUCT_NAME "VerbPluginTest")
target_sources(VerbPluginTest PRIVATE PluginTest.cpp ${VERB_PLUGIN_SOURCES})
target_compile_definitions(VerbPluginTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(VerbPluginTest PRIVATE
    verbcore
    juce::juce_audio_utils
    juce::juce_recommended_config_flags)

# The full processor harness holds several large VerbProcessor instances on the same test thread.
# Its combined fixture calls exceed the default 1 MiB stack on Windows.
if(MSVC)
  target_link_options(VerbPluginTest PRIVATE /STACK:4194304)
endif()

add_test(NAME r080_eco_plumbing COMMAND VerbPluginTest)
set_tests_properties(r080_eco_plumbing PROPERTIES
    ENVIRONMENT "VERB_ONLY_R080_C2=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)

add_test(NAME r080_defaults_message_thread COMMAND VerbPluginTest)
set_tests_properties(r080_defaults_message_thread PROPERTIES
    ENVIRONMENT "VERB_ONLY_R080_D4=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)

add_test(NAME source_stems COMMAND VerbPluginTest)
set_tests_properties(source_stems PROPERTIES
    ENVIRONMENT "VERB_ONLY_ST_S1=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 240)
add_test(NAME stem_buses COMMAND VerbPluginTest)
set_tests_properties(stem_buses PROPERTIES
    ENVIRONMENT "VERB_ONLY_ST_S4=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 900)
add_test(NAME r081_engine_lock COMMAND VerbPluginTest)
set_tests_properties(r081_engine_lock PROPERTIES
    ENVIRONMENT "VERB_ONLY_R081_F1=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)
add_test(NAME dry_fold_down COMMAND VerbPluginTest)
set_tests_properties(dry_fold_down PROPERTIES
    ENVIRONMENT "VERB_ONLY_ST_S5=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 240)
add_test(NAME portable_presets COMMAND VerbPluginTest)
add_test(NAME spatial_editor COMMAND VerbPluginTest)
add_test(NAME energy_editor COMMAND VerbPluginTest)
set_tests_properties(energy_editor PROPERTIES
    ENVIRONMENT "VERB_ENERGY_ONLY=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 360)
set_tests_properties(spatial_editor PROPERTIES
    ENVIRONMENT "VERB_SPATIAL_EDITOR_ONLY=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 360)
set_tests_properties(portable_presets PROPERTIES
    ENVIRONMENT "VERB_PRESETS_ONLY=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 240)
add_test(NAME wave2_052 COMMAND VerbPluginTest)
set_tests_properties(wave2_052 PROPERTIES
    ENVIRONMENT "VERB_ONLY_W2_052=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 360)
add_test(NAME fx_portal_modules_plugin COMMAND VerbPluginTest)
set_tests_properties(fx_portal_modules_plugin PROPERTIES
    ENVIRONMENT "VERB_ONLY_R061_FX=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
add_test(NAME r062_orientation_undo COMMAND VerbPluginTest)
set_tests_properties(r062_orientation_undo PROPERTIES
    ENVIRONMENT "VERB_ONLY_R062_UNDO=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 240)
add_test(NAME r062b_transitions COMMAND VerbPluginTest)
set_tests_properties(r062b_transitions PROPERTIES
    ENVIRONMENT "VERB_ONLY_R062B=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 360)
add_test(NAME r070_c3a_params COMMAND VerbPluginTest)
set_tests_properties(r070_c3a_params PROPERTIES
    ENVIRONMENT "VERB_ONLY_R070_C3A=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 240)
add_test(NAME r070_c1_state_tail COMMAND VerbPluginTest)
set_tests_properties(r070_c1_state_tail PROPERTIES
    ENVIRONMENT "VERB_ONLY_R070_C1=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)
add_test(NAME r070_c1b_state_mix COMMAND VerbPluginTest)
set_tests_properties(r070_c1b_state_mix PROPERTIES
    ENVIRONMENT "VERB_ONLY_R070_C1B=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)
add_test(NAME r070_c2_state_early COMMAND VerbPluginTest)
set_tests_properties(r070_c2_state_early PROPERTIES
    ENVIRONMENT "VERB_ONLY_R070_C2=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)
add_test(NAME r070_c5b_demo_room COMMAND VerbPluginTest)
set_tests_properties(r070_c5b_demo_room PROPERTIES
    ENVIRONMENT "VERB_ONLY_R070_C5B=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)
add_test(NAME r070_d1_listener_preset COMMAND VerbPluginTest)
set_tests_properties(r070_d1_listener_preset PROPERTIES
    ENVIRONMENT "VERB_ONLY_R070_D1=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)
add_test(NAME r070_d3_motion_preset COMMAND VerbPluginTest)
set_tests_properties(r070_d3_motion_preset PROPERTIES
    ENVIRONMENT "VERB_ONLY_R070_D3=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)
add_test(NAME r070_d5_motion_preset COMMAND VerbPluginTest)
set_tests_properties(r070_d5_motion_preset PROPERTIES
    ENVIRONMENT "VERB_ONLY_R070_D5=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
add_test(NAME r070_d7_house_preset COMMAND VerbPluginTest)
set_tests_properties(r070_d7_house_preset PROPERTIES
    ENVIRONMENT "VERB_ONLY_R070_D7=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
add_test(NAME r070_d8_street_preset COMMAND VerbPluginTest)
set_tests_properties(r070_d8_street_preset PROPERTIES
    ENVIRONMENT "VERB_ONLY_R070_D8=1;VERB_P7_PROFILE=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
add_test(NAME r080_f7_graph_preset COMMAND VerbPluginTest)
set_tests_properties(r080_f7_graph_preset PROPERTIES
    ENVIRONMENT "VERB_ONLY_R080_F7=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 1800)
# R081-F2: Scene States shows the pose graph build (not Ready) until the graph bank is complete.
add_test(NAME r081_graph_ready_status COMMAND VerbPluginTest)
set_tests_properties(r081_graph_ready_status PROPERTIES
    ENVIRONMENT "VERB_ONLY_R081_F2=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
add_test(NAME r081_g1_motion_stutter COMMAND VerbPluginTest)
set_tests_properties(r081_g1_motion_stutter PROPERTIES
    ENVIRONMENT "VERB_ONLY_R081_G1_STUTTER=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
add_test(NAME r075_l1_listener_links COMMAND VerbPluginTest)
set_tests_properties(r075_l1_listener_links PROPERTIES
    ENVIRONMENT "VERB_ONLY_R075_L1=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 300)
add_test(NAME vsl_hall_presets COMMAND VerbPluginTest)
set_tests_properties(vsl_hall_presets PROPERTIES
    ENVIRONMENT "VERB_VSL_HALL_ONLY=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 360)

# Command model / undo test (fast: tiny rooms, no long traces).
juce_add_console_app(VerbEditorCommandTest PRODUCT_NAME "VerbEditorCommandTest")
target_sources(VerbEditorCommandTest PRIVATE tests/EditorCommandTest.cpp ${VERB_PLUGIN_SOURCES})
target_compile_definitions(VerbEditorCommandTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(VerbEditorCommandTest PRIVATE
    verbcore
    juce::juce_audio_utils
    juce::juce_recommended_config_flags)
add_test(NAME editor_commands COMMAND VerbEditorCommandTest)
set_tests_properties(editor_commands PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 240)

# R070-C3b: WebView contract 1.6 Scene States headless contract test (Windows / macOS / Linux).
juce_add_console_app(VerbR070C3bContractTest PRODUCT_NAME "VerbR070C3bContractTest")
target_sources(VerbR070C3bContractTest PRIVATE tests/R070C3bContractTest.cpp ${VERB_PLUGIN_SOURCES})
target_compile_definitions(VerbR070C3bContractTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1 "VERB_WEB_PLUGIN_VERSION=\"${PROJECT_VERSION}\"")
target_link_libraries(VerbR070C3bContractTest PRIVATE
    verbcore
    juce::juce_audio_utils
    juce::juce_recommended_config_flags)
if(MSVC)
  target_link_options(VerbR070C3bContractTest PRIVATE /STACK:4194304)
endif()
add_test(NAME r070_c3b_contract COMMAND VerbR070C3bContractTest)
set_tests_properties(r070_c3b_contract PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 240)

# Stage 2 regression fixtures and DSP verification (all artifacts stay in the development tree).
add_executable(stage2_test ../src/stage2_test.cpp)
target_link_libraries(stage2_test PRIVATE verbcore)
add_executable(stage2_fixes_test ../src/stage2_fixes_test.cpp)
target_link_libraries(stage2_fixes_test PRIVATE verbcore)
add_test(NAME stage2_fixes COMMAND stage2_fixes_test)
set_tests_properties(stage2_fixes PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 2378)
# Explicit release-only suite: ctest --test-dir build-msvc -C Exhaustive -R ^stage2_fixes_full$ --output-on-failure
# CONFIGURATIONS keeps it out of ordinary Release/default ctest (a label alone would not).
add_test(NAME stage2_fixes_full COMMAND stage2_fixes_test CONFIGURATIONS Exhaustive)
set_tests_properties(stage2_fixes_full PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
    ENVIRONMENT "VERB_STAGE2_ROOMS=all" LABELS "long" TIMEOUT 2378)
add_executable(tail_transition_test ../src/tail_transition_test.cpp)
target_link_libraries(tail_transition_test PRIVATE verbcore)
add_test(NAME tail_transition COMMAND tail_transition_test)
set_tests_properties(tail_transition PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 900)
add_test(NAME stage2_engine COMMAND stage2_test)
add_test(NAME stage2_processor COMMAND VerbPluginTest)
set_tests_properties(stage2_processor PROPERTIES ENVIRONMENT "VERB_STAGE2_ONLY=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 900)
set_tests_properties(stage2_engine PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 900)

# WebView shell test (T1): resource provider, handshake, fallback, lifecycle. Built only with the Windows web editor.
if(VERB_WEB_UI_WIN)
  juce_add_console_app(VerbWebShellTest PRODUCT_NAME "VerbWebShellTest" NEEDS_WEBVIEW2 TRUE)
  # Preserve all T1 assertions against the original shell, independently of the production frontend.
  set(VERB_SHELL_GENERATED "${CMAKE_CURRENT_BINARY_DIR}/generated/ShellEmbeddedFiles.cpp")
  file(GLOB_RECURSE VERB_SHELL_FILES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/webshell/*")
  add_custom_command(OUTPUT "${VERB_SHELL_GENERATED}"
    COMMAND "${CMAKE_COMMAND}" "-DWEB_ROOT=${CMAKE_CURRENT_SOURCE_DIR}/webshell" "-DOUT_CPP=${VERB_SHELL_GENERATED}" -P "${CMAKE_CURRENT_SOURCE_DIR}/GenerateEmbedded.cmake"
    DEPENDS ${VERB_SHELL_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/GenerateEmbedded.cmake")
  target_sources(VerbWebShellTest PRIVATE tests/WebShellTest.cpp ${VERB_PLUGIN_SOURCES} VerbWebEditor.cpp WebResources.cpp WebRuntimeProbe.cpp "${VERB_SHELL_GENERATED}")
  target_compile_definitions(VerbWebShellTest PRIVATE ${VERB_WEB_DEFINITIONS} JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
  target_include_directories(VerbWebShellTest PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
  target_link_libraries(VerbWebShellTest PRIVATE
      verbcore
      juce::juce_audio_utils
      juce::juce_recommended_config_flags)
  add_test(NAME web_shell COMMAND VerbWebShellTest)
  set_tests_properties(web_shell PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 240)

  # Optional smoke test of the BUILT VST3 as a host (not in "all"; only the idle-restore mode is in CTest, below):
  #   cmake --build build-msvc --config Release --target VerbWebVst3Smoke
  #   build-msvc/plugin/VerbWebVst3Smoke_artefacts/Release/VerbWebVst3Smoke.exe "<path to Verb Room.vst3>" web
  juce_add_console_app(VerbWebVst3Smoke PRODUCT_NAME "VerbWebVst3Smoke")
  set_target_properties(VerbWebVst3Smoke PROPERTIES EXCLUDE_FROM_ALL TRUE)
  target_sources(VerbWebVst3Smoke PRIVATE tests/WebVst3Smoke.cpp)
  target_include_directories(VerbWebVst3Smoke PRIVATE "${CMAKE_SOURCE_DIR}/third_party/JUCE/modules/juce_audio_processors_headless/format_types/VST3_SDK")
  target_compile_definitions(VerbWebVst3Smoke PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_PLUGINHOST_VST3=1 JUCE_MODAL_LOOPS_PERMITTED=1)
  target_link_libraries(VerbWebVst3Smoke PRIVATE juce::juce_audio_utils juce::juce_recommended_config_flags)
  # R080-D4: a state restored after the host idled (no process()) must survive the first blocks. Local only: build
  # VerbWebVst3Smoke (outside "all" and the CI target list) and VerbPlugin_VST3 first. The first test dispatches messages
  # while idle (as the R080-E1 reproduction), the second sleeps (a host busy loading) and restores three states in a row.
  if(TARGET VerbPlugin_VST3)
    add_test(NAME r080_idle_restore
             COMMAND VerbWebVst3Smoke "$<TARGET_GENEX_EVAL:VerbPlugin_VST3,$<TARGET_PROPERTY:VerbPlugin_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>" idle-restore 1500)
    add_test(NAME r080_idle_restore_nopump
             COMMAND VerbWebVst3Smoke "$<TARGET_GENEX_EVAL:VerbPlugin_VST3,$<TARGET_PROPERTY:VerbPlugin_VST3,JUCE_PLUGIN_ARTEFACT_FILE>>" idle-restore 1500 sleep states=3)
    set_tests_properties(r080_idle_restore r080_idle_restore_nopump PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 240)
  endif()
endif()

# T4 JS-less bridge harness: same JSON entrypoint as the live WebView.
if(VERB_WEB_UI_WIN)
  juce_add_console_app(VerbWebBridgeTest PRODUCT_NAME "VerbWebBridgeTest" ${VERB_WEBVIEW_PLUGIN_ARGS})
  target_sources(VerbWebBridgeTest PRIVATE tests/WebBridgeTest.cpp ${VERB_PLUGIN_SOURCES} ${VERB_WEB_SOURCES})
else()
  juce_add_console_app(VerbWebBridgeTest PRODUCT_NAME "VerbWebBridgeTest")
  target_sources(VerbWebBridgeTest PRIVATE tests/WebBridgeTest.cpp ${VERB_PLUGIN_SOURCES})
endif()
if(VERB_WEB_UI_WIN)
  target_compile_definitions(VerbWebBridgeTest PRIVATE ${VERB_WEB_DEFINITIONS})
  target_include_directories(VerbWebBridgeTest PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
else()
  # The update checker compares the manifest against the plug-in version; without this define the bridge test falls back to
  # "development" (never older than a release) and the update tests report upToDate on non-Windows platforms.
  target_compile_definitions(VerbWebBridgeTest PRIVATE JUCE_WEB_BROWSER=0 "VERB_WEB_PLUGIN_VERSION=\"${PROJECT_VERSION}\"")
endif()
target_compile_definitions(VerbWebBridgeTest PRIVATE JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(VerbWebBridgeTest PRIVATE verbcore juce::juce_audio_utils juce::juce_recommended_config_flags)
add_test(NAME web_bridge COMMAND VerbWebBridgeTest)
set_tests_properties(web_bridge PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 120)
add_test(NAME e1_processor COMMAND VerbPluginTest)
set_tests_properties(e1_processor PROPERTIES ENVIRONMENT "VERB_E1_ONLY=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
# Historical E1 null check against local out/E1/reference/*.f32 baselines (pre-E2/E6 dev snapshots).
# CONFIGURATIONS Manual keeps it out of ordinary ctest runs; run manually via VERB_E1_NULL=1 / VERB_E1_CAPTURE=1.
add_test(NAME e1_neutral_null COMMAND VerbPluginTest CONFIGURATIONS Manual)
set_tests_properties(e1_neutral_null PROPERTIES ENVIRONMENT "VERB_E1_NULL=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)

# Path / orientation / Ambisonics / keep-alive suites (E9..E28). Each is selected by an environment variable of VerbPluginTest.
# Suites that read test scenes from out/ or test/ (not part of a clean checkout) are registered only when those files exist.
foreach(suite C1 E9 E16 E17 E18 E19 E21 E23 E28 F8 P4 P5 P6 P7 P8)
  set(need_fixture FALSE)
  if(suite STREQUAL "E9" AND NOT EXISTS "${CMAKE_SOURCE_DIR}/out/E9b/owner-repro-demo-motion.verbroom")
    set(need_fixture TRUE)
  endif()
  if(suite STREQUAL "E28" AND NOT EXISTS "${CMAKE_SOURCE_DIR}/test/Bake bag.verbroom")
    set(need_fixture TRUE)
  endif()
  if((suite STREQUAL "P5" OR suite STREQUAL "P6") AND NOT EXISTS "${CMAKE_SOURCE_DIR}/test/Flate.verbroom")
    set(need_fixture TRUE)
  endif()
  if((suite STREQUAL "P7" OR suite STREQUAL "P8") AND NOT EXISTS "${CMAKE_SOURCE_DIR}/out/vsl-hall/presets/VSL_Grand_Hall_Audience.verbroom")
    set(need_fixture TRUE)
  endif()
  if(need_fixture)
    message(STATUS "Test ${suite}_suite not registered: its fixture scene is not in this checkout")
  else()
    add_test(NAME ${suite}_suite COMMAND VerbPluginTest)
    if(suite STREQUAL "F8")
      set_tests_properties(F8_suite PROPERTIES ENVIRONMENT "VERB_ONLY_F8=1" TIMEOUT 360)
    elseif(suite STREQUAL "P7")
      set_tests_properties(${suite}_suite PROPERTIES ENVIRONMENT "VERB_ONLY_P7=1;VERB_P7_CTEST=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 900)
    elseif(suite STREQUAL "P8")
      set_tests_properties(${suite}_suite PROPERTIES ENVIRONMENT "VERB_ONLY_P8=1;VERB_P8_CTEST=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 900)
    else()
      set_tests_properties(${suite}_suite PROPERTIES ENVIRONMENT "VERB_ONLY_${suite}=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 900)
    endif()
  endif()
endforeach()

# Opt-in benchmark: ctest -C Benchmark -R ^P9_suite$ (or VERB_ONLY_P9=1 directly).
if(EXISTS "${CMAKE_SOURCE_DIR}/test/Flate.verbroom")
  add_test(NAME P9_suite COMMAND VerbPluginTest CONFIGURATIONS Benchmark)
  set_tests_properties(P9_suite PROPERTIES ENVIRONMENT "VERB_ONLY_P9=1" WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 600)
endif()

# E13 source profile state, bridge, undo/redo and acoustic integration.
juce_add_console_app(VerbDirectivityTest PRODUCT_NAME "VerbDirectivityTest")
target_sources(VerbDirectivityTest PRIVATE tests/E13Verification.cpp ${VERB_PLUGIN_SOURCES})
target_include_directories(VerbDirectivityTest PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(VerbDirectivityTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_MODAL_LOOPS_PERMITTED=1)
target_link_libraries(VerbDirectivityTest PRIVATE verbcore juce::juce_audio_utils juce::juce_recommended_config_flags)
add_test(NAME directivity_integration COMMAND VerbDirectivityTest)
set_tests_properties(directivity_integration PROPERTIES WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}" TIMEOUT 240)

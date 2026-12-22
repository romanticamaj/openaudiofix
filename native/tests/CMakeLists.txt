# Exercise the built VST3 through a separate host. Never link the processor into
# the host, or fall back to scanning a copy installed on the user's machine.
add_executable(afix_host_smoke HostSmoke.cpp)
target_compile_definitions(afix_host_smoke PRIVATE JUCE_PLUGINHOST_VST3=1 JUCE_MODAL_LOOPS_PERMITTED=1)
add_dependencies(afix_host_smoke OpenAudioFixPlugin_VST3)

# The VST3 host editor is a native window proxy. Render the actual JUCE component
# in a different executable so screenshots never capture the desktop.
add_executable(afix_editor_snapshot HostSmoke.cpp PresetTests.cpp)
target_compile_definitions(afix_editor_snapshot PRIVATE AFIX_EDITOR_SNAPSHOT=1)
target_link_libraries(afix_editor_snapshot PRIVATE OpenAudioFixPlugin afix_dsp afix_core)
# The snapshot tool holds the plug-in's code itself, so it looks for ONNX Runtime beside its own file.
if(AFIX_ONNXRUNTIME_LIBRARY)
    add_custom_command(TARGET afix_editor_snapshot POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${AFIX_ONNXRUNTIME_LIBRARY}"
            "$<TARGET_FILE_DIR:afix_editor_snapshot>/${AFIX_ONNXRUNTIME_LIBRARY_NAME}"
        VERBATIM)
endif()

foreach(target IN ITEMS afix_host_smoke afix_editor_snapshot)
    if(MSVC)
        target_compile_options(${target} PRIVATE /utf-8 /bigobj)
    elseif(MINGW)
        target_link_options("${target}" PRIVATE -municode)
    endif()
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_compile_definitions(${target} PRIVATE
        JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
    target_link_libraries(${target} PRIVATE
        juce::juce_audio_processors juce::juce_recommended_config_flags)
endforeach()

get_target_property(afix_bundle OpenAudioFixPlugin_VST3 JUCE_PLUGIN_ARTEFACT_FILE)
add_test(NAME afix_host_smoke COMMAND afix_host_smoke "${afix_bundle}")
set_tests_properties(afix_host_smoke PROPERTIES TIMEOUT 180)

add_test(NAME afix_editor_default COMMAND afix_editor_snapshot
    --screenshot "${CMAKE_CURRENT_BINARY_DIR}/editor-default.png")
add_test(NAME afix_editor_compact COMMAND afix_editor_snapshot
    --screenshot "${CMAKE_CURRENT_BINARY_DIR}/editor-compact.png" 704 428 --active)
add_test(NAME afix_editor_large COMMAND afix_editor_snapshot
    --screenshot "${CMAKE_CURRENT_BINARY_DIR}/editor-large.png" 1035 630 --active --zh-TW)

# A non-ASCII parent catches narrow argv conversion even if saving a mangled
# filename in an otherwise valid directory would have returned success.
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/語音 測試")
add_test(NAME afix_editor_unicode COMMAND afix_editor_snapshot
    --screenshot "${CMAKE_CURRENT_BINARY_DIR}/語音 測試/介面.png" --zh-TW)

add_test(NAME afix_editor_full COMMAND afix_editor_snapshot
    --screenshot "${CMAKE_CURRENT_BINARY_DIR}/editor-full.png" --full --active)
add_test(NAME afix_editor_full_zh COMMAND afix_editor_snapshot
    --screenshot "${CMAKE_CURRENT_BINARY_DIR}/editor-full-zh.png" 704 428 --full --zh-TW)
add_test(NAME afix_editor_controls COMMAND afix_editor_snapshot --controls)
add_test(NAME afix_preset_tests COMMAND afix_editor_snapshot --preset-tests)
set_tests_properties(afix_preset_tests PROPERTIES TIMEOUT 30)
set_tests_properties(afix_editor_controls afix_editor_full PROPERTIES TIMEOUT 120)

# The standalone native build needs no Python installation. Opt in with a
# Python interpreter from the offline app's environment.
set(AFIX_TEST_PYTHON "" CACHE FILEPATH "Python interpreter for preset interoperability tests")
if(AFIX_TEST_PYTHON)
    add_test(NAME afix_preset_exchange COMMAND "${AFIX_TEST_PYTHON}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/check_presets.py" "$<TARGET_FILE:afix_editor_snapshot>")
    set_tests_properties(afix_preset_exchange PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
endif()

# Full repair writes its takes here, never into the user's own data folder.
get_property(afix_tests DIRECTORY PROPERTY TESTS)
set_tests_properties(${afix_tests} PROPERTIES ENVIRONMENT "AFIX_VOICE_DATA=${CMAKE_CURRENT_BINARY_DIR}/takes")

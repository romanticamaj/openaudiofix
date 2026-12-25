set(voice_formats VST3)
if(APPLE)
    list(APPEND voice_formats AU)
endif()

juce_add_plugin(OpenAudioFixPlugin
    VERSION ${PROJECT_VERSION}
    COMPANY_NAME OpenAudioFix
    BUNDLE_ID org.openaudiofix.voice
    PLUGIN_MANUFACTURER_CODE Oafx
    PLUGIN_CODE Ofvx
    PRODUCT_NAME "OpenAudioFix Voice"
    # The app icon of the web app. JUCE makes the bundle icons from it: .icns on macOS, the folder icon
    # of the VST3 on Windows.
    ICON_BIG "${CMAKE_SOURCE_DIR}/native/assets/icon-1024.png"
    DESCRIPTION "Speech repair: live hum, plosive and sibilance control, and the full offline repair chain"
    FORMATS ${voice_formats}
    VST3_CATEGORIES Fx Restoration
    IS_SYNTH FALSE
    NEEDS_MIDI_INPUT FALSE
    NEEDS_MIDI_OUTPUT FALSE
    IS_MIDI_EFFECT FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(OpenAudioFixPlugin PRIVATE
    Processor.cpp Processor.h
    Editor.cpp Editor.h
    Preset.cpp Preset.h
    Studio.cpp Studio.h
    Model.cpp Model.h)
target_compile_features(OpenAudioFixPlugin PRIVATE cxx_std_17)
target_compile_definitions(OpenAudioFixPlugin PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
    AFIX_VOICE_VERSION="${PROJECT_VERSION}")
target_link_libraries(OpenAudioFixPlugin PRIVATE afix_dsp afix_core juce::juce_audio_processors
    juce::juce_cryptography
    PUBLIC juce::juce_recommended_config_flags)

if(MSVC)
    target_compile_options(OpenAudioFixPlugin PRIVATE /utf-8 /bigobj)
endif()

# Background repair runs its network through ONNX Runtime, which the plug-in opens by path at run time.
# The library travels inside each bundle: beside the binary, or in Contents/Frameworks on macOS.
foreach(format IN LISTS voice_formats)
    get_target_property(afix_artefact OpenAudioFixPlugin_${format} JUCE_PLUGIN_ARTEFACT_FILE)
    if(AFIX_ONNXRUNTIME_LIBRARY)
        if(APPLE)
            set(afix_runtime_dir "${afix_artefact}/Contents/Frameworks")
        else()
            set(afix_runtime_dir "$<TARGET_FILE_DIR:OpenAudioFixPlugin_${format}>")
        endif()
        add_custom_command(TARGET OpenAudioFixPlugin_${format} POST_BUILD
            COMMAND "${CMAKE_COMMAND}" -E make_directory "${afix_runtime_dir}"
            COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${AFIX_ONNXRUNTIME_LIBRARY}"
                "${afix_runtime_dir}/${AFIX_ONNXRUNTIME_LIBRARY_NAME}"
            VERBATIM)
        if(APPLE)
            add_custom_command(TARGET OpenAudioFixPlugin_${format} POST_BUILD
                COMMAND codesign --force --sign - "${afix_runtime_dir}/${AFIX_ONNXRUNTIME_LIBRARY_NAME}" VERBATIM)
        endif()
    endif()
    if(APPLE)
        # JUCE writes moduleinfo.json into the VST3 after it has signed the bundle, and the library above
        # arrives later still. Sign the bundle as the last step so a strict verification, and Gatekeeper,
        # accept it.
        add_custom_command(TARGET OpenAudioFixPlugin_${format} POST_BUILD
            COMMAND codesign --force --sign - "${afix_artefact}" VERBATIM)
    endif()
endforeach()

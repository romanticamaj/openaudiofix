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
    DESCRIPTION "Real-time mains hum, plosive and sibilance control for speech"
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
    Studio.cpp Studio.h)
target_compile_features(OpenAudioFixPlugin PRIVATE cxx_std_17)
target_compile_definitions(OpenAudioFixPlugin PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(OpenAudioFixPlugin PRIVATE afix_dsp afix_core juce::juce_audio_processors
    PUBLIC juce::juce_recommended_config_flags)

if(MSVC)
    target_compile_options(OpenAudioFixPlugin PRIVATE /utf-8 /bigobj)
endif()

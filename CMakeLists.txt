cmake_minimum_required(VERSION 3.22)

project(LateReactzVocalDoctor VERSION 1.0.0)

set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "" FORCE)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "" FORCE)
set(CMAKE_CXX_STANDARD 17)

include(FetchContent)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.8
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(JUCE)

juce_add_plugin(LateReactzVocalDoctor
    COMPANY_NAME                 "Late Reactz"
    PRODUCT_NAME                 "Late Reactz Vocal Doctor"
    BUNDLE_ID                    com.latereactz.vocaldoctor
    FORMATS                      AU VST3
    PLUGIN_MANUFACTURER_CODE     Lrtz
    PLUGIN_CODE                  Vdoc
    AU_MAIN_TYPE                 kAudioUnitType_Effect
    VST3_CATEGORIES              Fx
    IS_SYNTH                     FALSE
    NEEDS_MIDI_INPUT             FALSE
    NEEDS_MIDI_OUTPUT            FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS  FALSE
    COPY_PLUGIN_AFTER_BUILD      TRUE)

juce_generate_juce_header(LateReactzVocalDoctor)

target_sources(LateReactzVocalDoctor PRIVATE
    PluginProcessor.cpp
    PluginProcessor.h
    PluginEditor.cpp
    PluginEditor.h)

target_compile_definitions(LateReactzVocalDoctor PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0)

target_link_libraries(LateReactzVocalDoctor
    PRIVATE
        juce::juce_audio_utils
        juce::juce_dsp
    PUBLIC
        juce::juce_recommended_config_flags
        juce::juce_recommended_lto_flags
        juce::juce_recommended_warning_flags)

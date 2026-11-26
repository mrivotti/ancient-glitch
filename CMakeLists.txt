cmake_minimum_required(VERSION 3.22)

# The oldest macOS the binaries run on. Without it they need the build machine's own macOS version.
# It has to be set before project(). Pass -DCMAKE_OSX_DEPLOYMENT_TARGET=... to choose another.
if(NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Minimum macOS version" FORCE)
endif()

project(AncientGlitch VERSION 0.4.0)

# Windows: link the Visual C++ runtime into the plugin, so users don't have to install it.
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# JUCE is fetched automatically on first configure (needs git + network).
include(FetchContent)
FetchContent_Declare(
    JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG        8.0.4
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(JUCE)

# AU is macOS-only, so Windows builds get VST3 and Standalone.
if (APPLE)
    set(PLUGIN_FORMATS VST3 AU Standalone)
else()
    set(PLUGIN_FORMATS VST3 Standalone)
endif()

juce_add_plugin(AncientGlitch
    COMPANY_NAME                "Ancient Audio"
    COMPANY_WEBSITE             "https://audio.ancientbug.com"
    BUNDLE_ID                   "com.ancientaudio.ancientglitch"
    PLUGIN_MANUFACTURER_CODE    AnAu
    PLUGIN_CODE                 Gldr
    PRODUCT_NAME                "Ancient Glitch"
    FORMATS                     ${PLUGIN_FORMATS}
    IS_SYNTH                    TRUE
    NEEDS_MIDI_INPUT            TRUE
    NEEDS_MIDI_OUTPUT           FALSE
    IS_MIDI_EFFECT              FALSE
    EDITOR_WANTS_KEYBOARD_FOCUS FALSE
    COPY_PLUGIN_AFTER_BUILD     FALSE
)

juce_generate_juce_header(AncientGlitch)

target_sources(AncientGlitch PRIVATE
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/AncientUI.cpp
    Source/Header.h
    Source/Theme.h
    Source/Parameters.cpp
    Source/SampleBank.cpp
    Source/SampleCodec.cpp
    Source/GlitchEngine.cpp
)

target_compile_definitions(AncientGlitch PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_DISPLAY_SPLASH_SCREEN=0
)

target_link_libraries(AncientGlitch PRIVATE
    juce::juce_audio_basics
    juce::juce_audio_formats
    juce::juce_audio_processors
    juce::juce_audio_utils
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
)

# Offline render tests: drive the real processor with synthetic samples and check the output.
# Not part of the normal build; run it with: cmake --build build --target AncientGlitchTests
juce_add_console_app(AncientGlitchTests PRODUCT_NAME "AncientGlitchTests")
set_target_properties(AncientGlitchTests PROPERTIES EXCLUDE_FROM_ALL TRUE)
juce_generate_juce_header(AncientGlitchTests)
target_sources(AncientGlitchTests PRIVATE
    Tests/RenderTest.cpp
    Source/PluginProcessor.cpp
    Source/PluginEditor.cpp
    Source/AncientUI.cpp
    Source/Header.h
    Source/Theme.h
    Source/Parameters.cpp
    Source/SampleBank.cpp
    Source/SampleCodec.cpp
    Source/GlitchEngine.cpp
)
target_compile_definitions(AncientGlitchTests PRIVATE
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_STANDALONE_APPLICATION=1
    JUCE_MODAL_LOOPS_PERMITTED=1   # the async-load test runs the message loop for a moment
    JucePlugin_Name="Ancient Glitch"
)
target_link_libraries(AncientGlitchTests PRIVATE
    juce::juce_audio_basics
    juce::juce_audio_formats
    juce::juce_audio_processors
    juce::juce_audio_utils
    juce::juce_gui_basics
    juce::juce_gui_extra
    juce::juce_recommended_config_flags
    juce::juce_recommended_warning_flags
)

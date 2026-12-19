cmake_minimum_required(VERSION 3.22)
project(FeedBust VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/external/JUCE/CMakeLists.txt)
  add_subdirectory(external/JUCE)
else()
  include(FetchContent)
  FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.4 GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(JUCE)
endif()

# ---- RNNoise (neural noise suppressor, BSD) ----
file(GLOB RN_SRC external/rnnoise/src/celt_lpc.c external/rnnoise/src/denoise.c
     external/rnnoise/src/kiss_fft.c external/rnnoise/src/nnet.c external/rnnoise/src/nnet_default.c
     external/rnnoise/src/parse_lpcnet_weights.c external/rnnoise/src/pitch.c external/rnnoise/src/rnn.c
     external/rnnoise/src/rnnoise_tables.c external/rnnoise/src/rnnoise_data.c)
add_library(rnnoise STATIC ${RN_SRC})
set_target_properties(rnnoise PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_compile_definitions(rnnoise PRIVATE DISABLE_DEBUG_FLOAT)
target_compile_options(rnnoise PRIVATE -w -O2)
target_include_directories(rnnoise PUBLIC external/rnnoise/include PRIVATE external/rnnoise/src)

if(IOS)
  set(FB_FORMATS AUv3 Standalone)
elseif(APPLE)
  set(FB_FORMATS AU AUv3 VST3 Standalone)
else()
  set(FB_FORMATS VST3 Standalone)
endif()

juce_add_plugin(FeedBust
  COMPANY_NAME "FeedBust"
  BUNDLE_ID "com.feedbust.FeedBust"
  PLUGIN_MANUFACTURER_CODE Fdbs
  PLUGIN_CODE Fbst
  FORMATS ${FB_FORMATS}
  PRODUCT_NAME "FeedBust"
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE
  AU_MAIN_TYPE kAudioUnitType_Effect
  VST3_CATEGORIES Fx
  MICROPHONE_PERMISSION_ENABLED TRUE
  MICROPHONE_PERMISSION_TEXT "FeedBust processes your microphone to remove feedback."
  BACKGROUND_AUDIO_ENABLED TRUE
  REQUIRES_FULL_SCREEN FALSE
  IPHONE_SCREEN_ORIENTATIONS UIInterfaceOrientationLandscapeLeft UIInterfaceOrientationLandscapeRight
  IPAD_SCREEN_ORIENTATIONS UIInterfaceOrientationLandscapeLeft UIInterfaceOrientationLandscapeRight UIInterfaceOrientationPortrait UIInterfaceOrientationPortraitUpsideDown
  COPY_PLUGIN_AFTER_BUILD FALSE)

target_sources(FeedBust PRIVATE Source/PluginProcessor.cpp Source/PluginEditor.cpp)
target_include_directories(FeedBust PRIVATE Source)
target_compile_definitions(FeedBust PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0
  JUCE_DISPLAY_SPLASH_SCREEN=0)
target_link_libraries(FeedBust PRIVATE rnnoise juce::juce_audio_utils juce::juce_dsp
  PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags juce::juce_recommended_warning_flags)

# ---- offline closed-loop test (desktop only) ----
if(NOT IOS)
  juce_add_console_app(LoopTest PRODUCT_NAME "LoopTest")
  target_sources(LoopTest PRIVATE Tests/LoopTest.cpp)
  target_include_directories(LoopTest PRIVATE Source)
  target_compile_definitions(LoopTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(LoopTest PRIVATE rnnoise juce::juce_dsp juce::juce_audio_basics
    PUBLIC juce::juce_recommended_config_flags)
endif()

# ---- renders the editor to a PNG (desktop only, for docs/screenshots) ----
if(NOT IOS)
  juce_add_console_app(Snapshot PRODUCT_NAME "Snapshot")
  target_sources(Snapshot PRIVATE Tests/Snapshot.cpp Source/PluginProcessor.cpp Source/PluginEditor.cpp)
  target_include_directories(Snapshot PRIVATE Source)
  target_compile_definitions(Snapshot PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JucePlugin_Name="FeedBust" JUCE_MODAL_LOOPS_PERMITTED=1)
  target_link_libraries(Snapshot PRIVATE rnnoise juce::juce_audio_utils juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
endif()

if(NOT IOS)
  juce_add_console_app(CleanTest PRODUCT_NAME "CleanTest")
  target_sources(CleanTest PRIVATE Tests/CleanTest.cpp)
  target_include_directories(CleanTest PRIVATE Source)
  target_compile_definitions(CleanTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(CleanTest PRIVATE rnnoise juce::juce_dsp juce::juce_audio_formats PUBLIC juce::juce_recommended_config_flags)
endif()

if(NOT IOS)
  juce_add_console_app(CpuTest PRODUCT_NAME "CpuTest")
  target_sources(CpuTest PRIVATE Tests/CpuTest.cpp)
  target_include_directories(CpuTest PRIVATE Source)
  target_compile_definitions(CpuTest PRIVATE JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0)
  target_link_libraries(CpuTest PRIVATE rnnoise juce::juce_dsp PUBLIC juce::juce_recommended_config_flags)
endif()

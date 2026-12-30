cmake_minimum_required(VERSION 3.22)
project(TrackExit VERSION 3.1.0 LANGUAGES C CXX)
include(FetchContent)
FetchContent_Declare(JUCE URL https://codeload.github.com/juce-framework/JUCE/zip/refs/tags/8.0.6)
FetchContent_MakeAvailable(JUCE)
juce_add_plugin(TrackExit COMPANY_NAME Nea PLUGIN_MANUFACTURER_CODE Neaa PLUGIN_CODE TExi FORMATS VST3 PRODUCT_NAME "VB-CABLE Bridge")
target_sources(TrackExit PRIVATE Plugin.cpp)
target_compile_features(TrackExit PRIVATE cxx_std_17)
target_compile_definitions(TrackExit PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(TrackExit PRIVATE juce::juce_audio_processors juce::juce_audio_devices)




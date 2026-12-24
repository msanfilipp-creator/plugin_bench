cmake_minimum_required(VERSION 3.22)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "Oldest macOS supported")
set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "Apple silicon and Intel")
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()
project(PluginBench VERSION 0.1.0 LANGUAGES C CXX OBJC OBJCXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

include(FetchContent)
FetchContent_Declare(JUCE
    GIT_REPOSITORY https://github.com/juce-framework/JUCE.git
    GIT_TAG 8.0.15
    GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)

set(BENCH_DEFS
    JUCE_PLUGINHOST_VST3=1
    JUCE_PLUGINHOST_AU=1
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_MODAL_LOOPS_PERMITTED=1)

# The app
juce_add_gui_app(PluginBench
    PRODUCT_NAME "Plugin Bench"
    BUNDLE_ID com.msanfilippaudio.pluginbench
    COMPANY_NAME "MSanfilipp Audio"
    # Some plugins ask for the microphone when they open; macOS closes an app that has no explanation.
    MICROPHONE_PERMISSION_ENABLED TRUE
    MICROPHONE_PERMISSION_TEXT "A plugin you loaded is asking for audio input. Plugin Bench itself never records.")
target_sources(PluginBench PRIVATE Source/Main.cpp Source/Engine.cpp Source/SelfTest.cpp Source/Host.cpp)

# Text-only version, used for testing
juce_add_console_app(bench-cli PRODUCT_NAME "bench-cli")
target_sources(bench-cli PRIVATE Tools/Cli.cpp Source/Engine.cpp Source/SelfTest.cpp Source/Host.cpp)

foreach(t PluginBench bench-cli)
    target_include_directories(${t} PRIVATE Source)
    target_compile_definitions(${t} PRIVATE ${BENCH_DEFS})
    target_link_libraries(${t} PRIVATE
        juce::juce_audio_utils
        juce::juce_recommended_config_flags
        juce::juce_recommended_warning_flags)
endforeach()

enable_testing()
add_test(NAME KnownAnswers COMMAND bench-cli selftest)

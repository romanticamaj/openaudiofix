cmake_minimum_required(VERSION 3.22)
project(OpenAudioFixNative VERSION 1.0.0 LANGUAGES C CXX)

# The existing CLI and web app do not depend on this optional native build.
include(CTest)
option(AFIX_BUILD_PLUGIN "Build OpenAudioFix Voice and fetch the pinned JUCE dependency" ON)
option(AFIX_BUILD_HOST_TESTS "Test the compiled VST3 with an independent host" ON)

add_subdirectory(native/dsp)
add_subdirectory(native/core)

if(AFIX_BUILD_PLUGIN)
    include(FetchContent)
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    # An offline checkout can set FETCHCONTENT_SOURCE_DIR_JUCE to the extracted source.
    # Our evaluation ZIP contains this exact upstream source for offline rebuilds.
    set(afix_juce_url "https://codeload.github.com/juce-framework/JUCE/tar.gz/refs/tags/9.0.7")
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/vendor/JUCE-9.0.7.tar.gz")
        set(afix_juce_url "${CMAKE_CURRENT_SOURCE_DIR}/vendor/JUCE-9.0.7.tar.gz")
    endif()
    FetchContent_Declare(JUCE
        URL "${afix_juce_url}"
        DOWNLOAD_NAME JUCE-9.0.7.tar.gz
        URL_HASH SHA256=3c05d36036cd218d4102183e202175a73560b97b083ae3b31a39e02ea012d4d9)
    FetchContent_MakeAvailable(JUCE)

    add_subdirectory(native/plugin)
    if(BUILD_TESTING AND AFIX_BUILD_HOST_TESTS)
        add_subdirectory(native/tests)
    endif()
endif()

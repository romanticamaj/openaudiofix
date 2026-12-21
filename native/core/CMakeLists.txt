# JUCE-free port of the offline repair modules. The plug-in links it, and afix_core
# lets the Python parity gate run it on the same audio as the reference engine.
file(GLOB afix_core_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Chain.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/Declip*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Glitch*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/Hum.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Numeric.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/Speech*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Voice.cpp")

# The speech detector's weights (Silero VAD v5.1.2, MIT) are compiled in: the build turns the committed
# binary into a source file in the build tree. native/tools/extract_silero.py regenerates the binary.
set(afix_silero_bin "${CMAKE_CURRENT_SOURCE_DIR}/third_party/silero_vad_v5_16k.bin")
set(afix_silero_cpp "${CMAKE_CURRENT_BINARY_DIR}/generated/SileroVadData.cpp")
add_custom_command(
    OUTPUT "${afix_silero_cpp}"
    COMMAND "${CMAKE_COMMAND}" "-DINPUT=${afix_silero_bin}" "-DOUTPUT=${afix_silero_cpp}"
        -DNAMESPACE=afix::core::embedded -DSYMBOL=sileroVad -P "${CMAKE_CURRENT_SOURCE_DIR}/EmbedWords.cmake"
    DEPENDS "${afix_silero_bin}" "${CMAKE_CURRENT_SOURCE_DIR}/EmbedWords.cmake"
    COMMENT "Embedding the speech detector's weights"
    VERBATIM)

add_library(afix_core STATIC ${afix_core_sources} "${afix_silero_cpp}")
target_include_directories(afix_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(afix_core PUBLIC cxx_std_17)
# Declip solves its frames on several threads.
find_package(Threads REQUIRED)
target_link_libraries(afix_core PUBLIC Threads::Threads)
set_target_properties(afix_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(afix_core PRIVATE /utf-8 /bigobj)
    # Keep IEEE semantics: the parity gate compares against NumPy and SciPy.
    target_compile_options(afix_core PRIVATE /fp:precise)
else()
    target_compile_options(afix_core PRIVATE -ffp-contract=off)
endif()

add_executable(afix_core_cli Cli.cpp)
set_target_properties(afix_core_cli PROPERTIES OUTPUT_NAME afix_core)
target_link_libraries(afix_core_cli PRIVATE afix_core)

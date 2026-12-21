# JUCE-free port of the offline repair modules. The plug-in links it, and afix_core
# lets the Python parity gate run it on the same audio as the reference engine.
file(GLOB afix_core_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Chain.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/Declip*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Glitch*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/Hum.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Numeric.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/Voice.cpp")
add_library(afix_core STATIC ${afix_core_sources})
target_include_directories(afix_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(afix_core PUBLIC cxx_std_17)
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

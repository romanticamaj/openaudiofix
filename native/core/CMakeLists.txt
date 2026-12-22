# JUCE-free port of the offline repair modules. The plug-in links it, and afix_core
# lets the Python parity gate run it on the same audio as the reference engine.
file(GLOB afix_core_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/Chain.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/Declip*.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/Denoise*.cpp"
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

# The denoise module runs its network (MossFormer2_SE_48K) through ONNX Runtime (MIT). The core only compiles
# against the C API header and opens the library at run time by its path, so nothing links to it. The official
# prebuilt package is fetched here; whoever ships the core ships the library and its licence files with it:
#
#   AFIX_ONNXRUNTIME_LIBRARY       the runtime library of this platform, empty when there is no package for it
#   AFIX_ONNXRUNTIME_LIBRARY_NAME  the file name the core's tool expects beside itself
#   AFIX_ONNXRUNTIME_LICENSES      LICENSE and ThirdPartyNotices.txt of the package
#   AFIX_ONNXRUNTIME_INCLUDE_DIR   folder of onnxruntime_c_api.h
#
# An offline checkout can set FETCHCONTENT_SOURCE_DIR_AFIX_ONNXRUNTIME to the unpacked package.
set(AFIX_ONNXRUNTIME_VERSION 1.20.1)
set(afix_ort_package "")
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8 AND NOT CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|arm64|aarch64"
        AND NOT CMAKE_GENERATOR_PLATFORM MATCHES "ARM64|arm64")
    set(afix_ort_package "onnxruntime-win-x64-${AFIX_ONNXRUNTIME_VERSION}.zip")
    set(afix_ort_hash 78d447051e48bd2e1e778bba378bec4ece11191c9e538cf7b2c4a4565e8f5581)
    set(afix_ort_library "lib/onnxruntime.dll")
    set(afix_ort_name "onnxruntime.dll")
elseif(APPLE)
    set(afix_ort_package "onnxruntime-osx-universal2-${AFIX_ONNXRUNTIME_VERSION}.tgz")
    set(afix_ort_hash da4349e01a7e997f5034563183c7183d069caadc1d95f499b560961787813efd)
    set(afix_ort_library "lib/libonnxruntime.${AFIX_ONNXRUNTIME_VERSION}.dylib")
    set(afix_ort_name "libonnxruntime.dylib")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    set(afix_ort_package "onnxruntime-linux-x64-${AFIX_ONNXRUNTIME_VERSION}.tgz")
    set(afix_ort_hash 67db4dc1561f1e3fd42e619575c82c601ef89849afc7ea85a003abbac1a1a105)
    set(afix_ort_library "lib/libonnxruntime.so.${AFIX_ONNXRUNTIME_VERSION}")
    set(afix_ort_name "libonnxruntime.so")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    set(afix_ort_package "onnxruntime-linux-aarch64-${AFIX_ONNXRUNTIME_VERSION}.tgz")
    set(afix_ort_hash ae4fedbdc8c18d688c01306b4b50c63de3445cdf2dbd720e01a2fa3810b8106a)
    set(afix_ort_library "lib/libonnxruntime.so.${AFIX_ONNXRUNTIME_VERSION}")
    set(afix_ort_name "libonnxruntime.so")
endif()
set(afix_ort_root "")
if(afix_ort_package)
    include(FetchContent)
    if(POLICY CMP0135)
        cmake_policy(SET CMP0135 NEW)
    endif()
    # SOURCE_SUBDIR names a folder the package does not have, so it is unpacked and nothing in it is built.
    FetchContent_Declare(afix_onnxruntime
        URL "https://github.com/microsoft/onnxruntime/releases/download/v${AFIX_ONNXRUNTIME_VERSION}/${afix_ort_package}"
        URL_HASH SHA256=${afix_ort_hash}
        SOURCE_SUBDIR afix-not-built)
    FetchContent_MakeAvailable(afix_onnxruntime)
    set(afix_ort_root "${afix_onnxruntime_SOURCE_DIR}")
endif()
if(afix_ort_root)
    if(NOT EXISTS "${afix_ort_root}/include/onnxruntime_c_api.h" OR NOT EXISTS "${afix_ort_root}/${afix_ort_library}")
        message(FATAL_ERROR "No ONNX Runtime ${AFIX_ONNXRUNTIME_VERSION} package in ${afix_ort_root}")
    endif()
    set(AFIX_ONNXRUNTIME_LIBRARY "${afix_ort_root}/${afix_ort_library}" CACHE INTERNAL "ONNX Runtime library to ship")
    set(AFIX_ONNXRUNTIME_LIBRARY_NAME "${afix_ort_name}" CACHE INTERNAL "File name the shipped ONNX Runtime library gets")
    set(AFIX_ONNXRUNTIME_LICENSES "${afix_ort_root}/LICENSE;${afix_ort_root}/ThirdPartyNotices.txt" CACHE INTERNAL "ONNX Runtime licence files to ship")
    set(AFIX_ONNXRUNTIME_INCLUDE_DIR "${afix_ort_root}/include" CACHE INTERNAL "Folder of onnxruntime_c_api.h")
else()
    message(WARNING "No ONNX Runtime package for this platform: the denoise module will report that it cannot run")
    set(AFIX_ONNXRUNTIME_LIBRARY "" CACHE INTERNAL "ONNX Runtime library to ship")
    set(AFIX_ONNXRUNTIME_LIBRARY_NAME "" CACHE INTERNAL "File name the shipped ONNX Runtime library gets")
    set(AFIX_ONNXRUNTIME_LICENSES "" CACHE INTERNAL "ONNX Runtime licence files to ship")
    set(AFIX_ONNXRUNTIME_INCLUDE_DIR "" CACHE INTERNAL "Folder of onnxruntime_c_api.h")
endif()

add_library(afix_core STATIC ${afix_core_sources} "${afix_silero_cpp}")
target_include_directories(afix_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_features(afix_core PUBLIC cxx_std_17)
# Declip solves its frames on several threads.
find_package(Threads REQUIRED)
target_link_libraries(afix_core PUBLIC Threads::Threads)
target_link_libraries(afix_core PRIVATE ${CMAKE_DL_LIBS}) # dlopen for ONNX Runtime; empty on Windows
if(AFIX_ONNXRUNTIME_INCLUDE_DIR)
    # SYSTEM: the header is not ours to keep free of warnings.
    target_include_directories(afix_core SYSTEM PRIVATE "${AFIX_ONNXRUNTIME_INCLUDE_DIR}")
    target_compile_definitions(afix_core PRIVATE AFIX_HAVE_ONNXRUNTIME=1)
endif()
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
if(AFIX_ONNXRUNTIME_LIBRARY)
    # The tool looks for the library beside itself unless --denoise-runtime names another one.
    add_custom_command(TARGET afix_core_cli POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${AFIX_ONNXRUNTIME_LIBRARY}"
            "$<TARGET_FILE_DIR:afix_core_cli>/${AFIX_ONNXRUNTIME_LIBRARY_NAME}"
        VERBATIM)
endif()
